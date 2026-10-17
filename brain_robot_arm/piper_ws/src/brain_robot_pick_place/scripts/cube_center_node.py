#!/usr/bin/env python3
"""AUTO1 perception only: exact-stamp native face cloud -> geometric centre.

The fitter is shared verbatim with the offline calibration review. This node
has no TF, motion, gripper or hardware client. Rejected input has no centre.
"""
from collections import OrderedDict
from copy import deepcopy
import math
import time

import numpy as np
from diagnostic_msgs.msg import DiagnosticArray, KeyValue
from sensor_msgs.msg import PointCloud2
from sensor_msgs_py import point_cloud2
import rclpy
from rclpy.node import Node

from cube_center_geometry import square_hypothesis

SCHEMA = 'purple_cube_geometric_center/v1'


def stamp_ns(header):
    return header.stamp.sec * 1000000000 + header.stamp.nanosec


def center_observation(observation, cloud, edge_m):
    """Single immutable snapshot; ROS receipt time is NOT measurement time."""
    if (len(observation.status) != 1 or
            observation.status[0].name != 'purple_cube_rgbd_observation/v2' or
            observation.status[0].level not in (bytes([0]), 0) or
            stamp_ns(observation.header) <= 0 or not observation.header.frame_id or
            observation.header != cloud.header):
        raise ValueError('Qualified exact-stamp/frame RGB-D/cloud pair required')
    values = {}
    for item in observation.status[0].values:
        number = float(item.value)
        if item.key in values or not math.isfinite(number):
            raise ValueError('Duplicate/nonfinite observation field')
        values[item.key] = number
    if (values['qualified'] != 1 or values['coverage'] < .5 or
            values['samples'] < 100 or values['z'] <= 0):
        raise ValueError('Insufficient same-frame measured support')
    sec, ns = values['depth_stamp_sec'], values['depth_stamp_nanosec']
    if (sec < 0 or ns < 0 or ns >= 1000000000 or sec != int(sec) or ns != int(ns) or
            sec * 1000000000 + ns <= 0 or
            abs(stamp_ns(observation.header) - (sec * 1000000000 + ns)) > 40000000):
        raise ValueError('Missing/unpaired native depth timestamp')
    # Humble overlays may return structured NumPy rows rather than tuples.
    points = np.asarray([tuple(p) for p in point_cloud2.read_points(
        cloud, field_names=('x', 'y', 'z'), skip_nans=False)], dtype=float)
    if (points.ndim != 2 or points.shape[1] != 3 or len(points) != values['samples'] or
            not np.isfinite(points).all() or np.any(points[:, 2] <= 0)):
        raise ValueError('Native point count/depth differs from observation')
    fitted = square_hypothesis(points, edge_m)
    center = np.array(fitted['cube_center_depth_m'])
    front = np.array(fitted['face_corners_depth_m'])
    normal = np.array(fitted['outward_normal_depth'])
    corners = np.vstack((front, front - edge_m * normal))
    output = deepcopy(observation)
    status = output.status[0]
    status.name = SCHEMA
    status.message = 'MEASURED_FACE_GEOMETRIC_CENTER_NOT_CALIBRATION_ACCEPTANCE'
    fields = {'nominal_edge_m': edge_m, 'plane_inliers': fitted['plane_inliers'],
              'plane_inlier_fraction': fitted['plane_inlier_fraction'],
              'plane_rms_m': fitted['plane_rms_m'],
              'square_boundary_rms_m': fitted['square_boundary_rms_m'],
              'absolute_center_verified': 0.}
    fields.update(zip(('center_x', 'center_y', 'center_z'), center))
    for i, corner in enumerate(corners):
        fields.update({f'corner_{i}_{axis}': value for axis, value in zip('xyz', corner)})
    for key, number in fields.items():
        status.values.append(KeyValue(key=key, value=format(float(number), '.17g')))
    return output


class ExactPairBuffer:
    """Bounded pairing, either callback order, no adjacent-frame substitution."""
    def __init__(self, capacity=24):
        self.capacity = capacity
        self.observations, self.clouds = OrderedDict(), OrderedDict()
        self.last_processed = 0

    def put(self, message, is_cloud, receipt):
        key = (stamp_ns(message.header), message.header.frame_id)
        if key[0] <= self.last_processed or not key[1]:
            return None
        mine, other = ((self.clouds, self.observations) if is_cloud
                       else (self.observations, self.clouds))
        # Repeated exact keys are not another independent observation.
        if key in mine:
            return None
        mine[key] = (message, receipt)
        while len(mine) > self.capacity:
            mine.popitem(last=False)
        if key not in other:
            return None
        a, b = mine.pop(key), other.pop(key)
        self.last_processed = key[0]
        return (b[0], a[0], min(a[1], b[1])) if is_cloud else (a[0], b[0], min(a[1], b[1]))


class CubeCenterNode(Node):
    def __init__(self):
        super().__init__('cube_center_estimator')
        self.edge = self.declare_parameter('nominal_cube_edge_m', .029).value
        if not math.isfinite(self.edge) or not .01 <= self.edge <= .10:
            raise ValueError('Explicit finite nominal cube edge required')
        self.timeout = self.declare_parameter('target_timeout_s', .60).value
        if not math.isfinite(self.timeout) or self.timeout <= 0:
            raise ValueError('Positive bounded input age required')
        self.pairs = ExactPairBuffer()
        self.output = self.create_publisher(
            DiagnosticArray, '/brain_robot_vision/geometric_center_observation', 1)
        self.create_subscription(DiagnosticArray, '/brain_robot_vision/rgbd_observation',
                                 lambda m: self.accept(m, False), 1)
        self.create_subscription(PointCloud2, '/brain_robot_vision/selected_face_points',
                                 lambda m: self.accept(m, True), 1)

    def fresh(self, header, receipt):
        age = (self.get_clock().now().nanoseconds - stamp_ns(header)) * 1e-9
        return 0 <= age <= self.timeout and time.monotonic() - receipt <= self.timeout

    def accept(self, message, is_cloud):
        pair = self.pairs.put(message, is_cloud, time.monotonic())
        if pair is None:
            return
        observation, cloud, receipt = pair
        try:
            if not self.fresh(observation.header, receipt):
                raise ValueError('Stale RGB-D/cloud pair')
            output = center_observation(observation, cloud, self.edge)
            if not self.fresh(output.header, receipt):
                raise ValueError('Centre computation exceeded existing freshness window')
            self.output.publish(output)
        except (ValueError, KeyError, TypeError, IndexError) as error:
            self.get_logger().debug(f'No geometric centre: {error}')


def main():
    rclpy.init()
    node = CubeCenterNode()
    try:
        rclpy.spin(node)
    finally:
        node.destroy_node()
        rclpy.shutdown()


if __name__ == '__main__':
    main()
