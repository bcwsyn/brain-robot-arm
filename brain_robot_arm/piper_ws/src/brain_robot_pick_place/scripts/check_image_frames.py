#!/usr/bin/env python3
"""Passive typed image check; never formats pixel arrays or controls cameras."""
import argparse
import collections
import json
import time


class FrameWindow:
    def __init__(self, topics, max_age=1.0):
        self.topics = set(topics)
        self.max_age = max_age
        self.last_valid = {}
        self.counts = collections.Counter()
        self.reasons = {t: 'NO_FRAME' for t in topics}

    def observe(self, topic, width, height, step, data_length, stamp_ns, now_ns, received):
        if topic not in self.topics:
            return False
        self.counts[topic] += 1
        age = (now_ns - stamp_ns) / 1e9
        if width <= 0 or height <= 0 or step < width or data_length < step * height:
            self.last_valid.pop(topic, None)
            self.reasons[topic] = 'EMPTY_OR_INVALID_IMAGE'
        elif stamp_ns <= 0 or age > self.max_age or age < -.25:
            self.last_valid.pop(topic, None)
            self.reasons[topic] = 'STALE_OR_FUTURE_IMAGE'
        else:
            self.last_valid[topic] = received
            self.reasons[topic] = 'FRESH_IMAGE'
        return self.ready(received)

    def ready(self, now):
        return all(t in self.last_valid and 0 <= now-self.last_valid[t] <= self.max_age
                   for t in self.topics)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--topic', action='append', required=True)
    parser.add_argument('--timeout', type=float, default=4)
    args = parser.parse_args()
    if args.timeout <= 0 or len(set(args.topic)) != len(args.topic):
        parser.error('positive timeout and distinct topics required')
    import rclpy
    from rclpy.qos import QoSProfile, ReliabilityPolicy
    from sensor_msgs.msg import Image
    rclpy.init(args=[])
    node = rclpy.create_node('passive_image_frame_check')
    window = FrameWindow(args.topic)
    subscriptions = []
    for topic in args.topic:
        def callback(message, topic=topic):
            stamp = message.header.stamp.sec * 1000000000 + message.header.stamp.nanosec
            window.observe(topic, message.width, message.height, message.step,
                           len(message.data), stamp, node.get_clock().now().nanoseconds,
                           time.monotonic())
        subscriptions.append(node.create_subscription(Image, topic, callback,
            QoSProfile(depth=1, reliability=ReliabilityPolicy.BEST_EFFORT)))
    deadline = time.monotonic() + args.timeout
    try:
        while rclpy.ok() and time.monotonic() < deadline and not window.ready(time.monotonic()):
            rclpy.spin_once(node, timeout_sec=min(.1, max(0, deadline-time.monotonic())))
        passed = window.ready(time.monotonic())
        checked_at = time.monotonic()
        ages = {t: (checked_at-window.last_valid[t] if t in window.last_valid else None)
                for t in args.topic}
        reasons = dict(window.reasons)
        for topic, age in ages.items():
            if age is not None and age > window.max_age:
                reasons[topic] = 'LAST_FRESH_FRAME_EXPIRED'
        print(json.dumps({'success': passed, 'topics': args.topic,
                          'frames_received': dict(window.counts), 'reasons': reasons,
                          'last_valid_receipt_age_s': ages,
                          'motion_commands': 0}), flush=True)
        return 0 if passed else 2
    finally:
        for sub in subscriptions:
            node.destroy_subscription(sub)
        node.destroy_node()
        if rclpy.ok():
            rclpy.shutdown()


if __name__ == '__main__':
    raise SystemExit(main())
