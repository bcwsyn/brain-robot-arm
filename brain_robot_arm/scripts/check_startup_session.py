#!/usr/bin/env python3
"""One startup-only DDS observer; queries use local snapshots, never robot APIs.

Reuses the original typed frame/feedback validators. The only service client
reads p4_gentle_gripper. No publishers, CAN, camera control or motion services.
"""
import argparse
import json
import math
import os
from pathlib import Path
import signal
import time

from check_image_frames import FrameWindow
from check_joint_feedback import FeedbackWindow

JOINTS = ('/joint_states', '/piper_moveit_joint_states')
IMAGES = ('/camera/depth/image_raw', '/camera/color/image_raw',
          '/brain_robot_vision/debug_image')


class ReadinessState:
    def __init__(self):
        self.joints = {topic: FeedbackWindow() for topic in JOINTS}
        self.images = {topic: FrameWindow([topic]) for topic in IMAGES}
        self.image_stamps = {}
        self.tf_received = self.tf_stamp = None

    def joint(self, topic, message, ros_ns, received):
        stamp = message.header.stamp.sec*10**9+message.header.stamp.nanosec
        self.joints[topic].observe(message.name, message.position, stamp, ros_ns, received)

    def image(self, topic, message, ros_ns, received):
        stamp = message.header.stamp.sec*10**9+message.header.stamp.nanosec
        self.image_stamps[topic] = stamp
        self.images[topic].observe(topic, message.width, message.height, message.step,
                                  len(message.data), stamp, ros_ns, received)

    def tf(self, message, ros_ns, received):
        for transform in message.transforms:
            if transform.header.frame_id == 'base_link' and transform.child_frame_id == 'link1':
                stamp = transform.header.stamp.sec*10**9+transform.header.stamp.nanosec
                if stamp > 0 and -.25 <= (ros_ns-stamp)*1e-9 <= 1.:
                    self.tf_received, self.tf_stamp = received, stamp

    def snapshot(self, now, ros_ns):
        return dict(
            pid=os.getpid(), monotonic_s=now,
            joints={topic: dict(first=w.first, last_received=w.last_received,
                last_stamp=w.last_stamp, count=w.count, received=w.received, rejected=w.rejected,
                source_age_s=(ros_ns-w.last_stamp)*1e-9 if w.last_stamp is not None else None,
                duration=w.duration, max_age=w.max_age, max_gap=w.max_gap, reason=w.reason)
                for topic, w in self.joints.items()},
            images={topic: dict(last_received=w.last_valid.get(topic), count=w.counts[topic],
                reason=w.reasons[topic], max_age=w.max_age,
                source_age_s=(ros_ns-self.image_stamps[topic])*1e-9 if topic in self.image_stamps else None)
                for topic, w in self.images.items()},
            tf=dict(last_received=self.tf_received,
                    source_age_s=(ros_ns-self.tf_stamp)*1e-9 if self.tf_stamp is not None else None))


def missing_requirements(request, snapshot, now):
    """Re-evaluate CURRENT evidence, never latch an earlier ready result."""
    elapsed = now-snapshot['monotonic_s']
    if snapshot['pid'] != request['pid'] or not 0 <= elapsed <= .5:
        raise ValueError('STARTUP_SESSION_SNAPSHOT_STALE_OR_WRONG_OWNER')
    missing = dict(nodes=sorted(set(request.get('nodes', []))-set(snapshot['nodes'])),
                   services=sorted(set(request.get('services', []))-set(snapshot['services'])),
                   joints=[], images=[], tf=[], parameter=[])
    for topic in request.get('joints', []):
        w = snapshot['joints'][topic]
        if (w['first'] is None or w['last_received'] is None or w['count'] < 3 or
                w['last_received']-w['first'] < w['duration'] or
                not 0 <= now-w['last_received'] <= w['max_gap'] or
                w['source_age_s'] is None or not -.25 <= w['source_age_s']+elapsed <= w['max_age']):
            missing['joints'].append(topic)
    for topic in request.get('images', []):
        w = snapshot['images'][topic]
        if (w['last_received'] is None or w['reason'] != 'FRESH_IMAGE' or
                not 0 <= now-w['last_received'] <= w['max_age'] or
                w['source_age_s'] is None or not -.25 <= w['source_age_s']+elapsed <= w['max_age']):
            missing['images'].append(topic)
    if request.get('tf'):
        w = snapshot['tf']
        if (w['last_received'] is None or not 0 <= now-w['last_received'] <= 1. or
                w['source_age_s'] is None or not -.25 <= w['source_age_s']+elapsed <= 1.):
            missing['tf'].append('base_link->link1')
    if request.get('gentle'):
        parameter = snapshot['parameter']
        if (parameter['value'] is not True or parameter['received'] is None or
                not 0 <= now-parameter['received'] <= 1. or
                '/piper_ctrl_single_node/get_parameters' not in snapshot['services']):
            missing['parameter'].append('p4_gentle_gripper=true')
    return missing


def serve(path):
    import rclpy
    from rclpy.qos import QoSProfile, ReliabilityPolicy
    from sensor_msgs.msg import Image, JointState
    from tf2_msgs.msg import TFMessage
    from rcl_interfaces.srv import GetParameters
    from rcl_interfaces.msg import ParameterType
    rclpy.init(args=[])
    node = rclpy.create_node('passive_startup_session_'+str(os.getpid()))
    state = ReadinessState()
    stopping = [False]
    signal.signal(signal.SIGTERM, lambda *_: stopping.__setitem__(0, True))
    signal.signal(signal.SIGINT, lambda *_: stopping.__setitem__(0, True))
    subs = []
    for topic in JOINTS:
        subs.append(node.create_subscription(JointState, topic,
            lambda msg, t=topic: state.joint(t, msg, node.get_clock().now().nanoseconds, time.monotonic()), 10))
    for topic in IMAGES:
        subs.append(node.create_subscription(Image, topic,
            lambda msg, t=topic: state.image(t, msg, node.get_clock().now().nanoseconds, time.monotonic()),
            QoSProfile(depth=1, reliability=ReliabilityPolicy.BEST_EFFORT)))
    subs.append(node.create_subscription(TFMessage, '/tf',
        lambda msg: state.tf(msg, node.get_clock().now().nanoseconds, time.monotonic()),
        QoSProfile(depth=10, reliability=ReliabilityPolicy.BEST_EFFORT)))
    client = node.create_client(GetParameters, '/piper_ctrl_single_node/get_parameters')
    parameter = dict(value=None, received=None)
    future = None
    sent = next_parameter = next_report = 0.
    temporary = path.with_suffix('.pending')
    print('STARTUP_SESSION_STARTED readonly=1 motion_commands=0', flush=True)
    try:
        while not stopping[0] and rclpy.ok():
            rclpy.spin_once(node, timeout_sec=.02)
            now = time.monotonic()
            if future is not None and future.done():
                try:
                    values = future.result().values
                    parameter = dict(value=values[0].bool_value if len(values)==1 and
                                     values[0].type==ParameterType.PARAMETER_BOOL else None, received=now)
                except Exception:
                    parameter = dict(value=None, received=None)
                future = None
                next_parameter = now+.5
            if future is not None and now-sent > 4.:
                client.remove_pending_request(future)
                future.cancel()
                future = None
                parameter = dict(value=None, received=None)
                next_parameter = now+.5
            if future is None and now >= next_parameter and client.service_is_ready():
                request = GetParameters.Request()
                request.names = ['p4_gentle_gripper']
                future = client.call_async(request)
                sent = now
            if now >= next_report:
                status = state.snapshot(now, node.get_clock().now().nanoseconds)
                status['nodes'] = [namespace.rstrip('/')+'/'+name
                                   for name, namespace in node.get_node_names_and_namespaces()]
                status['services'] = [name for name, _ in node.get_service_names_and_types()]
                status['parameter'] = parameter
                with temporary.open('w') as stream:
                    json.dump(status, stream)
                temporary.chmod(0o600)
                os.replace(temporary, path)
                next_report = now+.1
    finally:
        path.unlink(missing_ok=True)
        temporary.unlink(missing_ok=True)
        node.destroy_node()
        if rclpy.ok():
            rclpy.shutdown()
        print('STARTUP_SESSION_STOPPED motion_commands=0', flush=True)


def query(path, request, timeout):
    started = time.monotonic()
    deadline = started+timeout
    missing = {'session': ['NO_CURRENT_SNAPSHOT']}
    healthy = False
    snapshot = None
    while True:
        now = time.monotonic()
        try:
            os.kill(request['pid'], 0)  # Existence check, NOT a delivered signal.
            if path.stat().st_uid != os.geteuid():
                raise ValueError('STARTUP_SESSION_WRONG_FILE_OWNER')
            snapshot = json.loads(path.read_text())
            missing = missing_requirements(request, snapshot, time.monotonic())
            healthy = True
        except (OSError, ValueError, KeyError, TypeError) as error:
            healthy = False
            missing = {'session': [str(error)]}
        if healthy and not any(missing.values()):
            passed = True
            break
        if now >= deadline:
            passed = False
            break
        time.sleep(min(.05, max(0., deadline-time.monotonic())))
    result = dict(success=passed, missing=missing, elapsed_s=time.monotonic()-started,
                  shared_session_pid=request['pid'], motion_commands=0,
                  original_joint_continuity_s=2., max_data_age_s=1.)
    if passed and request.get('gentle'):
        result['parameter_value'] = snapshot['parameter']['value']
    print(json.dumps(result), flush=True)
    return 0 if passed else (2 if healthy else 3)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('serve', 'query'))
    parser.add_argument('--state', type=Path, required=True)
    parser.add_argument('--pid', type=int)
    parser.add_argument('--timeout', type=float, default=45.)
    parser.add_argument('--node', action='append', default=[])
    parser.add_argument('--service', action='append', default=[])
    parser.add_argument('--joint', action='append', default=[])
    parser.add_argument('--image', action='append', default=[])
    parser.add_argument('--tf', action='store_true')
    parser.add_argument('--gentle', action='store_true')
    args = parser.parse_args()
    if args.action == 'serve':
        serve(args.state)
        return 0
    if args.pid is None or args.pid <= 1 or not math.isfinite(args.timeout) or not 0 < args.timeout <= 60:
        parser.error('positive owner PID and finite bounded timeout required')
    if any(t not in JOINTS for t in args.joint) or any(t not in IMAGES for t in args.image):
        parser.error('unsupported startup topic')
    if any(not n.startswith('/') for n in args.node+args.service):
        parser.error('absolute graph names required')
    request = dict(pid=args.pid, nodes=args.node, services=args.service,
                   joints=args.joint, images=args.image, tf=args.tf, gentle=args.gentle)
    if not any(request[k] for k in ('nodes', 'services', 'joints', 'images', 'tf', 'gentle')):
        parser.error('at least one readiness requirement required')
    return query(args.state, request, args.timeout)


if __name__ == '__main__':
    raise SystemExit(main())
