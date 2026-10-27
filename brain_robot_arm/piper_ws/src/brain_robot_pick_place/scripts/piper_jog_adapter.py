#!/usr/bin/env python3
"""Guarded JointJog-to-PiPER adapter for the physical arm.

MoveIt Servo publishes velocity-style JointJog messages, while the vendor
PiPER ROS node accepts absolute JointState positions on joint_ctrl_single.
This adapter integrates the velocities at a low rate and refuses to send
anything until the operator explicitly arms it through the Trigger service.
"""

import math
import time
import warnings

import rclpy
from control_msgs.msg import JointJog
from rclpy.node import Node
from sensor_msgs.msg import JointState
from std_msgs.msg import Bool
from std_srvs.srv import Trigger
from trajectory_msgs.msg import JointTrajectory
from checked_path import CheckedPath


def measured_finger_positions(opening_m):
    """Keep raw feedback; model allows <=3mm mechanical overrun at full open."""
    if opening_m is None or not math.isfinite(opening_m) or not 0.0 <= opening_m <= 0.103:
        return None
    model_opening = min(opening_m, 0.100)
    return {'joint7': model_opening / 2.0, 'joint8': -model_opening / 2.0}


class SameRequestReplyDelivery:
    """Retain only a response, never a callback, command or trajectory.

    The owner uses its single-threaded executor and polls only while idle.
    The existing client has a 35s handshake window; retries do not renew it.
    """
    def __init__(self, clock, notify):
        self.clock, self.notify, self.pending = clock, notify, None

    @staticmethod
    def _send_once(sender, response, header):
        with warnings.catch_warnings(record=True) as caught:
            warnings.simplefilter('always')
            sender(response, header)
        retry = False
        for item in caught:
            if (item.category is RuntimeWarning and
                    str(item.message).startswith('failed to send response (timeout):')):
                retry = True
            else:
                warnings.warn_explicit(str(item.message), item.category, item.filename, item.lineno)
                return 'ERROR'
        return 'READER_NOT_READY' if retry else 'SENT'

    def invalidate(self, reason):
        if self.pending is not None:
            self.notify('DROPPED', self.pending['stage'], reason)
        self.pending = None

    def send(self, stage, sender, response, header, valid):
        self.invalidate('new response superseded pending response')
        record = dict(stage=stage, sender=sender, response=response, header=header,
                      valid=valid, deadline=self.clock()+35., attempts=0)
        self._attempt(record)

    def _attempt(self, record):
        self.pending = None
        if self.clock() >= record['deadline'] or not record['valid']():
            self.notify('DROPPED', record['stage'], 'expired or state invalidated')
            return
        record['attempts'] += 1
        try:
            result = self._send_once(record['sender'], record['response'], record['header'])
        except BaseException:
            self.notify('ERROR', record['stage'], 'unknown send exception; no retry')
            raise
        if self.clock() >= record['deadline'] or not record['valid']():
            self.notify('DROPPED', record['stage'], 'state changed during response delivery')
            return
        if result == 'READER_NOT_READY':
            self.pending = record
            if record['attempts'] == 1:
                self.notify('DEFERRED', record['stage'], 'same request; callback is not repeated')
        elif result == 'SENT' and record['attempts'] > 1:
            self.notify('SENT', record['stage'], 'attempts='+str(record['attempts']))
        elif result == 'ERROR':
            self.notify('ERROR', record['stage'], 'unknown warning; no retry')

    def poll(self, idle):
        record = self.pending
        if record is None:
            return
        if self.clock() >= record['deadline'] or not record['valid']():
            self.invalidate('expired or state invalidated')
        elif idle():
            self._attempt(record)


class PiperJogAdapter(Node):
    def __init__(self):
        super().__init__('piper_jog_adapter')
        self.declare_parameter('motion_enabled', False)
        self.declare_parameter('input_topic', '/servo_node/delta_joint_cmds')
        self.declare_parameter('joint_state_topic', '/joint_states')
        self.declare_parameter('filtered_joint_state_topic', '/piper_moveit_joint_states')
        self.declare_parameter('publish_filtered_joint_states', True)
        self.declare_parameter('output_topic', '/joint_commands')
        self.declare_parameter('emergency_stop_topic', '/brain_robot_control/emergency_stop')
        self.declare_parameter('armed_status_topic', '/brain_robot_control/adapter_armed')
        self.declare_parameter('command_timeout_s', 0.20)
        self.declare_parameter('joint_state_timeout_s', 0.30)
        self.declare_parameter('publish_rate_hz', 50.0)
        self.declare_parameter('max_velocity_rad_s', 0.035)
        self.declare_parameter('trajectory_start_tolerance_rad', 0.10)
        self.declare_parameter('trajectory_max_joint_step_rad', 0.35)
        self.declare_parameter('gripper_effort_nm', 1.0)
        self.declare_parameter('gripper_command_repeats', 5)
        self.declare_parameter('joint_min', [-1.50, -0.30, -1.40, -0.80, -1.20, -3.14159265359])
        self.declare_parameter('joint_max', [1.50, 3.14159265359, 0.40, 0.80, 1.20, 3.14159265359])
        self.declare_parameter(
            'visual_joint_max_delta_rad', [0.12, 0.02, 0.02, 0.05, 0.10, 0.05])
        self.declare_parameter('arm_trajectory_topic', '/brain_robot_grasp/arm_trajectory')
        self.declare_parameter('gripper_command_topic', '/brain_robot_grasp/gripper_command')

        self.joint_names = ['joint1', 'joint2', 'joint3', 'joint4', 'joint5', 'joint6']
        self.last_gripper_model_warning = 0.0
        self.motion_enabled = bool(self.get_parameter('motion_enabled').value)
        self.command_timeout_s = float(self.get_parameter('command_timeout_s').value)
        self.joint_state_timeout_s = float(self.get_parameter('joint_state_timeout_s').value)
        self.publish_rate_hz = float(self.get_parameter('publish_rate_hz').value)
        self.max_velocity = float(self.get_parameter('max_velocity_rad_s').value)
        self.trajectory_start_tolerance = float(
            self.get_parameter('trajectory_start_tolerance_rad').value)
        self.trajectory_max_joint_step = float(
            self.get_parameter('trajectory_max_joint_step_rad').value)
        self.gripper_effort_nm = float(self.get_parameter('gripper_effort_nm').value)
        self.gripper_command_repeats = int(
            self.get_parameter('gripper_command_repeats').value)
        self.joint_min = list(self.get_parameter('joint_min').value)
        self.joint_max = list(self.get_parameter('joint_max').value)
        self.visual_joint_max_delta = list(
            self.get_parameter('visual_joint_max_delta_rad').value)
        if len(self.joint_min) != 6 or len(self.joint_max) != 6:
            raise ValueError('joint_min and joint_max must each contain six values')
        if len(self.visual_joint_max_delta) != 6 or any(
                float(value) < 0.0 for value in self.visual_joint_max_delta):
            raise ValueError('visual_joint_max_delta_rad must contain six non-negative values')
        if self.max_velocity <= 0.0 or self.publish_rate_hz <= 0.0:
            raise ValueError('max_velocity_rad_s and publish_rate_hz must be positive')
        if self.trajectory_start_tolerance <= 0.0 or self.trajectory_max_joint_step <= 0.0:
            raise ValueError('trajectory safety tolerances must be positive')
        if not 0.5 <= self.gripper_effort_nm <= 3.0:
            raise ValueError('gripper_effort_nm must stay within the driver range 0.5..3.0')
        if not 1 <= self.gripper_command_repeats <= 100:
            raise ValueError('gripper_command_repeats must stay within 1..100')

        self.positions = {}
        self.targets = {}
        self.visual_baseline = {}
        self.pending_gripper_target = None
        self.pending_gripper_frames = 0
        self.trajectory = None
        self.trajectory_start = 0.0
        self.command_hold_paused = False
        self.cancel_stamp_ns = 0
        self.last_motion_stamp_ns = 0
        self.velocities = {name: 0.0 for name in self.joint_names}
        self.last_state_time = 0.0
        self.last_command_time = 0.0
        self.last_tick = time.monotonic()
        self.armed = False

        qos = 10
        # This is a live measured-state relay, not a historical sample queue.
        # Preserve the source header while dropping superseded queued states.
        feedback_qos = 1
        self.create_subscription(
            JointState, str(self.get_parameter('joint_state_topic').value),
            self._joint_state, feedback_qos)
        self.create_subscription(
            JointJog, str(self.get_parameter('input_topic').value),
            self._joint_jog, qos)
        self.create_subscription(
            Bool, str(self.get_parameter('emergency_stop_topic').value),
            self._emergency_stop, qos)
        self.create_subscription(
            JointTrajectory, str(self.get_parameter('arm_trajectory_topic').value),
            self._trajectory, qos)
        self.create_subscription(
            JointState, str(self.get_parameter('gripper_command_topic').value),
            self._gripper_command, qos)
        self.command_publisher = self.create_publisher(
            JointState, str(self.get_parameter('output_topic').value), qos)
        self.status_publisher = self.create_publisher(
            Bool, str(self.get_parameter('armed_status_topic').value), qos)
        # Real launch uses an independent measured-only relay. A blocking
        # rclpy publish can otherwise retain the GIL and delay control/services.
        # Keep legacy standalone behavior unless that relay is explicitly wired.
        self.filtered_joint_state_publisher = (
            self.create_publisher(
                JointState, str(self.get_parameter('filtered_joint_state_topic').value), feedback_qos)
            if self.get_parameter('publish_filtered_joint_states').value else None)
        self._motion_reply_epoch = 0
        self._motion_reply_delivery = SameRequestReplyDelivery(time.monotonic, self._motion_reply_log)
        self.arm_service = self._motion_service('~/arm', self._arm)
        self.disarm_service = self._motion_service('~/disarm', self._disarm)
        self.enable_service = self._motion_service('~/enable_motion', self._enable_motion)
        self.disable_service = self._motion_service('~/disable_motion', self._disable_motion)
        self.create_timer(.05, self._poll_motion_replies)
        self.observation_pause_service = self.create_service(
            Trigger, '~/pause_for_observation', self._pause_for_observation)
        self.create_timer(1.0 / self.publish_rate_hz, self._tick)
        self._publish_armed_status()
        self.get_logger().warn(
            'PiPER physical adapter is disarmed. Set motion_enabled=true and call '
            '/piper_jog_adapter/arm only after the workspace is clear.')

    def _motion_reply_log(self, event, stage, detail):
        self.get_logger().info('MOTION_REPLY_'+event+' service='+stage+' '+detail)

    def _motion_reply_token(self):
        return (self._motion_reply_epoch, self.motion_enabled, self.armed,
                self.cancel_stamp_ns, self.last_motion_stamp_ns)

    def _motion_service(self, name, callback):
        def once(request, response):
            self._motion_reply_epoch += 1
            self._motion_reply_delivery.invalidate('new control request')
            return callback(request, response)  # Exactly the original business operation.
        service = self.create_service(Trigger, name, once)
        sender = service.send_response
        def send_response(response, header):
            token = self._motion_reply_token()
            def valid():
                if token != self._motion_reply_token():
                    return False
                if name == '~/arm' and response.success:
                    return (self._state_fresh() and all(
                        joint in self.positions and math.isfinite(self.positions[joint])
                        for joint in self.joint_names))
                return True
            self._motion_reply_delivery.send(name, sender, response, header, valid)
        service.send_response = send_response
        return service

    def _motion_reply_idle(self):
        return (self.trajectory is None and self.pending_gripper_frames == 0 and
                all(value == 0. for value in self.velocities.values()))

    def _poll_motion_replies(self):
        self._motion_reply_delivery.poll(self._motion_reply_idle)

    def destroy_node(self):
        if hasattr(self, '_motion_reply_delivery'):
            self._motion_reply_delivery.invalidate('node shutdown')
        return super().destroy_node()

    def _joint_state(self, message):
        count = min(len(message.name), len(message.position))
        filtered = JointState()
        filtered.header = message.header
        for index in range(count):
            name = message.name[index]
            if name in self.joint_names:
                position = float(message.position[index])
                self.positions[name] = position
                filtered.name.append(name)
                filtered.position.append(position)
        if len(filtered.name) == len(self.joint_names) and self.filtered_joint_state_publisher is not None:
            opening = next((float(message.position[index]) for index in range(count)
                            if message.name[index] == 'gripper'), None)
            fingers = measured_finger_positions(opening)
            if fingers is not None:
                for name, position in fingers.items():
                    filtered.name.append(name)
                    filtered.position.append(position)
                self.filtered_joint_state_publisher.publish(filtered)
            elif time.monotonic() - self.last_gripper_model_warning > 5.0:
                self.last_gripper_model_warning = time.monotonic()
                self.get_logger().warn(
                    'No valid measured gripper opening; not publishing a fabricated finger state.')
        self.last_state_time = time.monotonic()
        if not self.armed:
            self.targets.update(self.positions)

    def _joint_jog(self, message):
        if not self.armed:
            return
        if not self._state_fresh():
            self._disarm_internal('joint state stale')
            return
        if (getattr(self, 'cancel_stamp_ns', 0) > 0 and
                self._stamp_ns(message.header.stamp) <= self.cancel_stamp_ns):
            return
        values = {name: 0.0 for name in self.joint_names}
        for index, name in enumerate(message.joint_names):
            if name in values and index < len(message.velocities):
                value = float(message.velocities[index])
                if not math.isfinite(value):
                    return
                values[name] = max(-self.max_velocity, min(self.max_velocity, value))
        if getattr(self, 'command_hold_paused', False):
            # Late/cached, unsupported-axis, or zero Jog cannot restart a
            # cancelled path. A newer valid nonzero command rebases on actual
            # feedback; ordinary bounds/envelope integration remains intact.
            if (self._stamp_ns(message.header.stamp) <= self.cancel_stamp_ns or
                    not any(value != 0.0 for value in values.values())):
                return
            self.command_hold_paused = False
            self.targets.update(self.positions)
        self.velocities = values
        self.last_command_time = time.monotonic()
        if any(value != 0.0 for value in values.values()):
            self.last_motion_stamp_ns = max(getattr(self, 'last_motion_stamp_ns', 0),
                                            self._stamp_ns(message.header.stamp))
            self._release_completed_hold_for_jog(message)

    @staticmethod
    def _stamp_ns(stamp):
        return int(stamp.sec)*1000000000 + int(stamp.nanosec)

    def _release_completed_hold_for_jog(self, message):
        trajectory = self.trajectory
        if trajectory is None or len(trajectory.points) != 2:
            return
        first, final = trajectory.points
        # Match the controller's SEARCH_HOLD, not an ordinary moving path.
        if (set(trajectory.joint_names) != set(self.joint_names)
                or list(first.positions) != list(final.positions)
                or first.time_from_start.sec != 0 or first.time_from_start.nanosec != 0
                or final.time_from_start.sec != 0 or final.time_from_start.nanosec != 100000000):
            return
        now = time.monotonic()
        horizon = min(self.command_timeout_s, self.joint_state_timeout_s)
        if now - self.trajectory_start < .1 or not 0.0 <= now - self.last_state_time <= horizon:
            return
        ros_now = self.get_clock().now().to_msg()
        command_age = ((ros_now.sec - message.header.stamp.sec)
                       + (ros_now.nanosec - message.header.stamp.nanosec) * 1e-9)
        if not 0.0 <= command_age <= self.command_timeout_s:
            return
        # Existing controller arrival tolerance, only for handing an expired
        # stationary hold back to visual Jog. Moving trajectories keep 1e-4.
        errors = [abs(self.positions[name] - position)
                  for name, position in zip(trajectory.joint_names, final.positions)]
        if len(errors) != len(self.joint_names) or any(not math.isfinite(e) or e > .01 for e in errors):
            return
        self.trajectory = None
        self._integrating_trajectory = None
        self.targets.update(self.positions)
        self.get_logger().info(
            f'COMPLETED_HOLD_RELEASED_TO_FRESH_JOG tolerance_rad=0.010 '
            f'max_feedback_error_rad={max(errors):.9f}')

    def _pause_for_observation(self, _request, response):
        # Confirm cancellation, not hardware stationarity. No disarm, position,
        # mode command or implicit re-arming; retain the original marker rules.
        marker = JointTrajectory()
        marker.header.frame_id = 'piper_cancel_and_hold'
        marker.header.stamp = self.get_clock().now().to_msg()
        marker.joint_names = list(self.joint_names)
        self._trajectory(marker)
        response.success = bool(
            self.armed and self._state_fresh() and self.command_hold_paused
            and self.trajectory is None)
        # Cancellation is not physical arrival. The executor must compare
        # fresh actual feedback with this last emitted target before resuming.
        previous = getattr(self, '_last_published_targets', None)
        response.message = ('CANCELLED_NO_OUTPUT_V1 0' if previous is None else
                            'CANCELLED_NO_OUTPUT_V1 6 '+
                            ' '.join(format(previous[n], '.17g') for n in self.joint_names))
        if not response.success:
            response.message = 'Pause not confirmed; no re-arm attempted'
        return response

    def _trajectory(self, message):
        if message.header.frame_id == 'piper_cancel_and_hold':
            if message.points or list(message.joint_names) != list(self.joint_names):
                self._disarm_internal('malformed cancel-and-hold marker')
                return
            stamp = self._stamp_ns(message.header.stamp)
            if stamp == 0:
                stamp = self._stamp_ns(self.get_clock().now().to_msg())
            if stamp < getattr(self, 'last_motion_stamp_ns', 0):
                return  # delayed cancellation predating a newer valid command
            self.cancel_stamp_ns = max(stamp, getattr(self, 'cancel_stamp_ns', 0))
            self.command_hold_paused = True
            self.trajectory = None
            self._integrating_trajectory = None
            self.velocities = {name: 0.0 for name in self.joint_names}
            self.targets.update(self.positions)
            self.pending_gripper_target = None
            self.pending_gripper_frames = 0
            self.get_logger().info('EXPLICIT_CANCEL_AND_HOLD no position/enable/mode command')
            return
        if not self.armed or not self._state_fresh():
            return
        if not message.joint_names or not message.points:
            return
        if (getattr(self, 'cancel_stamp_ns', 0) > 0 and
                0 < self._stamp_ns(message.header.stamp) <= self.cancel_stamp_ns):
            return
        rejection = self._trajectory_rejection_reason(message)
        if rejection is not None:
            self.get_logger().error(f'Rejecting trajectory: {rejection}')
            self._disarm_internal(f'invalid trajectory: {rejection}')
            return
        self.command_hold_paused = False
        # Unknown producer stamp cannot establish causality: never discard a
        # later cancellation merely because this callback was delivered late.
        self.last_motion_stamp_ns = max(getattr(self, 'last_motion_stamp_ns', 0),
                                        self._stamp_ns(message.header.stamp))
        self.trajectory = message
        self.trajectory_start = time.monotonic()
        # The prepare trajectory establishes the observation pose. Visual
        # limits must be measured from that pose, not from the pre-arm posture.
        final_point = message.points[-1]
        for index, name in enumerate(message.joint_names):
            if index < len(final_point.positions) and name in self.visual_baseline:
                self.visual_baseline[name] = float(final_point.positions[index])
        self.velocities = {name: 0.0 for name in self.joint_names}
        self.last_command_time = time.monotonic()
        self.get_logger().info(
            f'REAL ARM trajectory accepted: {len(message.points)} points')

    def _trajectory_rejection_reason(self, message):
        if len(set(message.joint_names)) != len(message.joint_names):
            return 'duplicate joint name'
        if any(name not in self.joint_names for name in message.joint_names):
            return 'unknown joint name'

        previous_positions = None
        previous_time = None
        recovering = set()
        for point_index, point in enumerate(message.points):
            if len(point.positions) != len(message.joint_names):
                return f'point {point_index} position count mismatch'
            point_time = (
                float(point.time_from_start.sec) +
                float(point.time_from_start.nanosec) * 1e-9)
            if not math.isfinite(point_time) or point_time < 0.0:
                return f'point {point_index} invalid time_from_start'
            if previous_time is not None and point_time <= previous_time:
                return f'point {point_index} time_from_start is not strictly increasing'

            current_positions = []
            for index, name in enumerate(message.joint_names):
                position = float(point.positions[index])
                if not math.isfinite(position):
                    return f'point {point_index} non-finite position for {name}'
                joint_index = self.joint_names.index(name)
                lower, upper = self.joint_min[joint_index], self.joint_max[joint_index]
                if position < lower or position > upper:
                    # A fresh measured start is not a new requested endpoint.
                    # Admit only its monotone inward prefix; all endpoints and
                    # every point after re-entry retain the original bounds.
                    violation = lambda q: max(lower - q, q - upper, 0.0)
                    inward = False
                    if len(message.points) >= 2 and point_index + 1 < len(message.points):
                        measured = self.positions.get(name)
                        if point_index == 0:
                            inward = (measured is not None and math.isfinite(measured)
                                      and 0.0 < violation(measured) <= self.trajectory_start_tolerance
                                      and point_time == 0.0
                                      and abs(position - measured) <= self.trajectory_start_tolerance
                                      and violation(position) <= violation(measured) + 1e-9
                                      and (position < lower) == (measured < lower))
                        elif name in recovering:
                            before = previous_positions[index]
                            inward = (violation(position) <= violation(before) + 1e-9
                                      and (position < lower) == (before < lower))
                    if not inward:
                        return f'point {point_index} exceeds limit for {name}'
                    recovering.add(name)
                else:
                    recovering.discard(name)
                if point_index == 0:
                    measured = self.positions.get(name)
                    if measured is None or abs(position - measured) > self.trajectory_start_tolerance:
                        return f'point 0 start mismatch for {name}'
                elif abs(position - previous_positions[index]) > self.trajectory_max_joint_step:
                    return f'point {point_index} joint jump for {name}'
                current_positions.append(position)
            previous_positions = current_positions
            previous_time = point_time
        return None


    def _gripper_command(self, message):
        if not message.position:
            self.get_logger().error('Rejected gripper command without a position value')
            return
        if not self.armed:
            self.get_logger().error('Rejected gripper command while adapter is disarmed')
            return
        if not self._state_fresh():
            self.get_logger().error(
                'Rejected gripper command because joint feedback is stale')
            return
        if (getattr(self, 'cancel_stamp_ns', 0) > 0 and
                self._stamp_ns(message.header.stamp) <= self.cancel_stamp_ns):
            return
        if getattr(self, 'command_hold_paused', False):
            if self._stamp_ns(message.header.stamp) <= self.cancel_stamp_ns:
                return
            # A new explicit gripper request may resume the existing measured
            # arm hold, but cannot resurrect the cancelled arm trajectory or
            # an old gripper burst. No arm coordinate is clipped to a limit.
            self.command_hold_paused = False
            self.targets.update(self.positions)
            self.last_motion_stamp_ns = max(getattr(self, 'last_motion_stamp_ns', 0),
                                            self._stamp_ns(message.header.stamp))
        value = float(message.position[0])
        self.pending_gripper_target = max(0.0, min(0.100, value))
        self.pending_gripper_frames = self.gripper_command_repeats
        self.last_command_time = time.monotonic()
        self.get_logger().info(
            f'Accepted bounded gripper command: target={self.pending_gripper_target:.6f} m '
            f'frames={self.pending_gripper_frames}')

    def _state_fresh(self):
        return bool(self.positions) and time.monotonic() - self.last_state_time <= self.joint_state_timeout_s

    def _arm(self, _request, response):
        if not self.motion_enabled:
            response.success = False
            response.message = 'motion_enabled=false; physical motion remains locked.'
            return response
        if not self._state_fresh() or any(name not in self.positions for name in self.joint_names):
            response.success = False
            response.message = 'Fresh feedback for all six joints is required.'
            return response
        self.targets = {name: self.positions[name] for name in self.joint_names}
        # Software re-arm does not prove a physical drive-session reset.
        # Discard the path, but retain the last wire-target continuity reference.
        self._last_published_targets = getattr(self, '_last_published_targets', None)
        self._last_published_at = getattr(self, '_last_published_at', None)
        self.visual_baseline = {name: self.positions[name] for name in self.joint_names}
        self.velocities = {name: 0.0 for name in self.joint_names}
        # Re-arming is a new feedback-anchored hold, not a resume request.
        self.trajectory = None
        # Arming the six-axis motion path must not move the gripper. The grasp
        # executor sends an explicit bounded open/close burst when needed.
        self.pending_gripper_target = None
        self.pending_gripper_frames = 0
        self.last_command_time = 0.0
        self.armed = True
        self._publish_armed_status()
        response.success = True
        response.message = 'Adapter armed; only clamped low-speed JointJog commands are forwarded.'
        self.get_logger().warn('PHYSICAL MOTION ARMED')
        return response

    def _enable_motion(self, _request, response):
        self.motion_enabled = True
        response.success = True
        response.message = 'Motion gate enabled; call /piper_jog_adapter/arm to start output.'
        self.get_logger().warn('PHYSICAL MOTION GATE ENABLED; adapter is still disarmed')
        return response

    def _disable_motion(self, _request, response):
        self.motion_enabled = False
        self._disarm_internal('motion gate disabled')
        response.success = True
        response.message = 'Motion gate disabled and adapter disarmed.'
        return response

    def _disarm(self, _request, response):
        self._disarm_internal('operator disarm')
        response.success = True
        response.message = 'Adapter disarmed; command output is held at feedback.'
        return response

    def _disarm_internal(self, reason):
        if hasattr(self, '_motion_reply_delivery'):
            self._motion_reply_epoch += 1
            self._motion_reply_delivery.invalidate(reason)
        self.armed = False
        self.trajectory = None
        self.pending_gripper_target = None
        self.pending_gripper_frames = 0
        self.velocities = {name: 0.0 for name in self.joint_names}
        self.targets.update(self.positions)
        self._publish_armed_status()
        self.get_logger().warn(f'PHYSICAL MOTION DISARMED: {reason}')

    def _publish_armed_status(self):
        if not hasattr(self, 'status_publisher'):
            return
        message = Bool()
        message.data = bool(self.armed)
        self.status_publisher.publish(message)

    def _emergency_stop(self, message):
        if message.data:
            self._disarm_internal('external emergency stop')

    def _tick(self):
        now = time.monotonic()
        dt = max(0.0, min(now - self.last_tick, 0.10))
        self.last_tick = now
        if not self.armed:
            return
        if not self._state_fresh():
            self._disarm_internal('joint state timeout')
            return
        if getattr(self, 'command_hold_paused', False):
            return
        horizon = min(self.command_timeout_s, self.joint_state_timeout_s)
        if not 0.0 <= now-self.last_state_time <= horizon:
            return  # No cached-feedback target; no path time is consumed.
        published_at = getattr(self, '_last_published_at', None)
        output_dt = dt if published_at is None else max(0., min(now-published_at, .10))
        # A publisher or scheduler stall is not time available for the NEXT
        # command. Integrate only time since the last publish completed, and
        # never catch up more than the original tick/100ms budget. Apply the
        # same budget to all joints on the original checked path.
        dt = min(dt, output_dt)
        before_targets = dict(self.targets)
        trajectory_active = self.trajectory is not None
        keep_trajectory = True
        if trajectory_active:
            keep_trajectory = self._apply_trajectory(now, dt)
            if not self.armed:
                return
        if not trajectory_active and now - self.last_command_time > self.command_timeout_s:
            self.velocities = {name: 0.0 for name in self.joint_names}
            # Hold the last requested position, not a moving feedback value.
        if not trajectory_active:
            for index, name in enumerate(self.joint_names):
                current = self.targets.get(name, self.positions[name])
                if self.velocities[name] == 0.0:
                    continue  # Idle is an unchanged command, not measured-position tracking.
                target = current + self.velocities[name] * dt
                bounded = self._limit_visual_target(
                    index, name, target, allow_measured_inward=self.velocities[name] != 0.0)
                # A blocked Jog must not turn the limiter's measured-hold
                # sentinel into an implicit re-anchor of a different target.
                if bounded == self.positions[name] and current != bounded and target != bounded:
                    continue
                self.targets[name] = bounded
        previous = getattr(self, '_last_published_targets', None)
        reference = self.positions if previous is None else previous
        if any(abs(self.targets[n]-self.positions[n]) > self.trajectory_start_tolerance+1e-12
               for n in self.joint_names):
            self._disarm_internal('actual state incompatible with held command target')
            return
        # Reject a proposal, never alter it into an unreviewed joint-space
        # point. A short handoff can wait within the original 100ms step cap.
        if any(abs(self.targets[n]-reference[n]) > self.max_velocity*output_dt+1e-12
               for n in self.joint_names):
            self.targets = before_targets
            return
        # Scheduling can also pause this callback after its entry checks.
        # Recheck immediately before message preparation; an expired proposal
        # must not consume path progress or pending gripper frames.
        if not 0.0 <= time.monotonic()-self.last_state_time <= horizon:
            self.targets = before_targets
            return
        command = JointState()
        command.header.stamp = self.get_clock().now().to_msg()
        command.name = list(self.joint_names)
        command.position = [self.targets[name] for name in self.joint_names]
        self._append_pending_gripper(command)
        self.command_publisher.publish(command)
        self._last_published_targets = dict(self.targets)
        self._last_published_at = time.monotonic()
        if trajectory_active:
            self._checked_cursor.commit(self._checked_proposal)
            self._checked_cursor_started = True
            if not keep_trajectory:
                self.trajectory = None

    def _append_pending_gripper(self, command):
        if self.pending_gripper_target is None or self.pending_gripper_frames <= 0:
            return False
        command.name.append('gripper')
        command.position.append(self.pending_gripper_target)
        # The vendor driver intentionally calls GripperCtrl only when the
        # explicit gripper command also carries a seventh effort entry. Keep
        # ordinary arm-only frames free of gripper data, and provide the
        # configured 1 N.m only during this short bounded burst.
        command.effort = [0.0] * len(self.joint_names) + [self.gripper_effort_nm]
        # Unit tests exercise this pure message helper without constructing
        # the rclpy Node base. Runtime instances always have ``_logger``.
        if hasattr(self, '_logger'):
            self.get_logger().debug(
                f'Emitting bounded gripper frame: target={self.pending_gripper_target:.6f} m '
                f'effort={self.gripper_effort_nm:.3f} N.m '
                f'remaining={self.pending_gripper_frames - 1}')
        self.pending_gripper_frames -= 1
        if self.pending_gripper_frames == 0:
            self.pending_gripper_target = None
        return True

    def _limit_visual_target(self, index, name, desired, allow_measured_inward=False):
        measured = self.positions.get(name, desired)
        # A hand-guided pose can be outside the task's software envelope.
        # Holding it must not become an implicit move to the nearest limit.
        # Only an explicit live nonzero Jog may return a small measured
        # overrun inside the unchanged bounds. Idle/timeout/cancel never snap.
        # Feedback conversion can land one representable float beyond an
        # identical YAML bound (70 * .017444 vs 1.22108). Recognize only that
        # single-ULP roundoff here; clamp targets to the unchanged bounds below.
        comparison_lower = math.nextafter(self.joint_min[index], -math.inf)
        comparison_upper = math.nextafter(self.joint_max[index], math.inf)
        current = self.targets.get(name, measured)
        reentering = not comparison_lower <= measured <= comparison_upper
        if reentering:
            lower, upper = self.joint_min[index], self.joint_max[index]
            violation = max(lower-measured, measured-upper, 0.0)
            inward = ((measured > upper and desired < current <= measured)
                      or (measured < lower and desired > current >= measured))
            if not (allow_measured_inward and inward
                    and all(math.isfinite(v) for v in (measured, current, desired))
                    and 0.0 < violation <= self.trajectory_start_tolerance
                    and abs(current-measured) <= self.trajectory_start_tolerance
                    and lower <= desired <= upper
                    and abs(desired-current) <= self.max_velocity*.10):
                return measured
        if not reentering and not comparison_lower <= current <= comparison_upper:
            return measured
        if desired == current:
            return current
        baseline = self.visual_baseline.get(name, self.positions.get(name, desired))
        delta = float(self.visual_joint_max_delta[index])
        lower = max(self.joint_min[index], baseline - delta)
        upper = min(self.joint_max[index], baseline + delta)
        if lower > upper:
            return measured
        bounded = max(lower, min(upper, desired))
        # Clipping may shorten a requested step, never reverse or enlarge it.
        result = max(min(current, desired), min(max(current, desired), bounded))
        # The exceptional measured start is not permission to emit a new
        # out-of-bounds target, even if its violation would be smaller.
        if reentering and not self.joint_min[index] <= result <= self.joint_max[index]:
            return measured
        return result

    def _apply_trajectory(self, now, dt):
        horizon = min(self.command_timeout_s, self.joint_state_timeout_s)
        if not 0.0 <= now-self.last_state_time <= horizon:
            return True
        names = self.trajectory.joint_names
        actual = [self.positions[n] for n in names]
        if getattr(self, '_checked_cursor_owner', None) is not self.trajectory:
            samples = [(p.time_from_start.sec+p.time_from_start.nanosec*1e-9,
                        list(p.positions)) for p in self.trajectory.points]
            # Preserve the adapter's pre-existing single-target/positive-start
            # semantics. Normal planned paths already contain their t=0 start.
            if len(samples) == 1:
                samples = [(0., actual), (max(samples[0][0], 1./self.publish_rate_hz
                    if hasattr(self, 'publish_rate_hz') else .02), samples[0][1])]
            elif samples[0][0] > 0.:
                samples.insert(0, (0., actual))
            self._checked_cursor = CheckedPath(samples, self.max_velocity,
                                              self.trajectory_start_tolerance)
            self._checked_cursor_owner = self.trajectory
            self._checked_cursor_started = False
        cursor = self._checked_cursor
        previous = getattr(self, '_last_published_targets', None) or self.positions
        if not self._checked_cursor_started and any(
                abs(previous[n]-q) > 1e-12 for n, q in zip(names, cursor.current())):
            proposal = (cursor.current(), cursor.segment, cursor.alpha)
        else:
            try:
                proposal = cursor.propose(max(0., min(dt, .10)), actual)
            except ValueError:
                self._disarm_internal('actual state incompatible with checked path')
                return True
        self._checked_proposal = proposal
        for n, q in zip(names, proposal[0]):
            self.targets[n] = q
        final = self.trajectory.points[-1].positions
        complete = (proposal[1] >= len(cursor.samples)-1 and
                    all(abs(self.positions[n]-q) <= 1e-4 for n, q in zip(names, final)))
        return not complete


def main(args=None):
    rclpy.init(args=args)
    node = None
    try:
        node = PiperJogAdapter()
        rclpy.spin(node)
    except (KeyboardInterrupt, ValueError) as exc:
        if node is not None:
            node.get_logger().error(str(exc))
    finally:
        if node is not None:
            node.destroy_node()
        if rclpy.ok():
            rclpy.shutdown()


if __name__ == '__main__':
    main()
