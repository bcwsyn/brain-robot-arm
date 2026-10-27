#!/usr/bin/env python3
"""Startup-only passive JointState continuity check; no publishers/services/CAN."""
import argparse
import json
import math
import time


class FeedbackWindow:
    def __init__(self, duration=2.0, max_age=1.0, max_gap=1.0):
        self.duration, self.max_age, self.max_gap = duration, max_age, max_gap
        self.first = self.last_received = self.last_stamp = None
        self.count = self.received = self.rejected = 0
        self.reason = 'NO_MESSAGES'

    def reject(self, reason):
        self.first = self.last_received = None
        self.count = 0
        self.rejected += 1
        self.reason = reason
        return False

    def observe(self, names, positions, stamp_ns, now_ns, received):
        self.received += 1
        if len(names) != len(positions) or len(names) != len(set(names)):
            return self.reject('INVALID_ARRAYS')
        values = dict(zip(names, positions))
        try:
            if not all('joint' + str(i) in values and math.isfinite(float(values['joint' + str(i)])) for i in range(1, 7)):
                return self.reject('INCOMPLETE_OR_NONFINITE_SIX_AXES')
        except (ValueError, TypeError):
            return self.reject('INVALID_POSITIONS')
        age = (now_ns - stamp_ns) / 1e9
        if stamp_ns <= 0 or age > self.max_age or age < -0.25:
            return self.reject('STALE_OR_FUTURE_STAMP')
        if self.last_stamp is not None and stamp_ns <= self.last_stamp:
            return self.reject('NONADVANCING_STAMP')
        self.last_stamp = stamp_ns
        if self.last_received is not None and received - self.last_received > self.max_gap:
            self.reject('RECEIVE_GAP')
        if self.first is None:
            self.first = received
        self.last_received = received
        self.count += 1
        self.reason = 'COLLECTING_FRESH_FEEDBACK'
        if self.count >= 3 and received - self.first >= self.duration:
            self.reason = 'CONTINUOUS_FRESH_SIX_AXES'
            return True
        return False


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--topic', required=True)
    parser.add_argument('--timeout', type=float, default=45)
    args = parser.parse_args()
    if args.timeout <= 0:
        parser.error('timeout must be positive')
    # Do not use ROS CLI daemon, type inference, or repeated subprocesses.
    import rclpy
    from sensor_msgs.msg import JointState
    rclpy.init(args=[])
    node = rclpy.create_node('startup_joint_feedback_check')
    window = FeedbackWindow()
    passed = False

    def callback(message):
        nonlocal passed
        stamp = message.header.stamp.sec * 1000000000 + message.header.stamp.nanosec
        passed = window.observe(list(message.name), list(message.position), stamp,
                                node.get_clock().now().nanoseconds, time.monotonic())

    subscription = node.create_subscription(JointState, args.topic, callback, 10)
    deadline = time.monotonic() + args.timeout
    try:
        while not passed and rclpy.ok() and time.monotonic() < deadline:
            rclpy.spin_once(node, timeout_sec=min(.1, max(0, deadline-time.monotonic())))
        print(json.dumps({'success': passed, 'topic': args.topic, 'received': window.received,
                          'rejected': window.rejected, 'reason': window.reason,
                          'continuous_fresh_duration_required_s': window.duration,
                          'max_stamp_age_s': window.max_age, 'max_receive_gap_s': window.max_gap,
                          'motion_commands': 0}), flush=True)
        return 0 if passed else 2
    finally:
        node.destroy_subscription(subscription)
        node.destroy_node()
        if rclpy.ok():
            rclpy.shutdown()


if __name__ == '__main__':
    raise SystemExit(main())
