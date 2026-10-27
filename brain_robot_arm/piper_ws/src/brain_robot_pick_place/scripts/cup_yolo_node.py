#!/usr/bin/env python3
"""Stamped YOLO cup perception. No device, CAN, service or motion interfaces.

Run with the isolated ML interpreter after sourcing ROS; do not install ML
packages into ROS. Outputs stay under /brain_robot_cup, not the cube controller.
Detection is RGB identity evidence only, NEVER a qualified metric grasp point.
"""
import argparse
import hashlib
import json
import math
from pathlib import Path
import time


def cup_classes(names):
    pairs = names.items() if isinstance(names, dict) else enumerate(names)
    result = [int(key) for key, name in pairs if str(name).lower() == 'cup']
    if not result:
        raise ValueError('Model has no explicit cup class; refusing class substitution')
    return result


def source_age(now_ns, stamp_ns, receipt_elapsed_s=0.):
    """Keep both source and processing age; never freshen old image stamps."""
    if stamp_ns <= 0 or not math.isfinite(receipt_elapsed_s) or receipt_elapsed_s < 0:
        return None
    age = (now_ns-stamp_ns)/1e9
    return max(age, receipt_elapsed_s) if age >= 0 else None


def unique_detection(boxes, scores, width, height):
    """Do not silently select another cup when identity is ambiguous."""
    if len(boxes) != len(scores):
        raise ValueError('Detection arrays differ')
    valid = []
    for box, score in zip(boxes, scores):
        if len(box) != 4 or not all(math.isfinite(float(x)) for x in [*box, score]):
            raise ValueError('Non-finite or malformed detection')
        x1, y1, x2, y2 = map(float, box)
        if not 0 <= x1 < x2 <= width or not 0 <= y1 < y2 <= height or not 0 <= score <= 1:
            raise ValueError('Detection outside original RGB bounds')
        valid.append(dict(box_xyxy=[x1, y1, x2, y2], confidence=float(score)))
    return (valid[0], 'UNIQUE_CUP') if len(valid) == 1 else (
        None, 'NO_CUP' if not valid else 'AMBIGUOUS_MULTIPLE_CUPS')


def decode_rgb(message):
    """Honor ROS row stride. Avoid cv_bridge/NumPy ABI mixing in the ML venv."""
    import numpy as np
    if message.encoding not in ('rgb8', 'bgr8') or message.width <= 0 or message.height <= 0:
        raise ValueError('Only original rgb8/bgr8 images are supported')
    if message.step < message.width*3 or len(message.data) != message.step*message.height:
        raise ValueError('Invalid ROS image stride/payload')
    rows = np.frombuffer(message.data, dtype=np.uint8).reshape(message.height, message.step)
    image = rows[:, :message.width*3].reshape(message.height, message.width, 3)
    return image.copy() if message.encoding == 'bgr8' else image[:, :, ::-1].copy()


def run(args):
    import cv2
    import rclpy
    from rclpy.node import Node
    from rclpy.qos import QoSProfile, ReliabilityPolicy, HistoryPolicy
    from diagnostic_msgs.msg import DiagnosticArray, DiagnosticStatus, KeyValue
    from geometry_msgs.msg import PolygonStamped, Point32
    from sensor_msgs.msg import Image
    from std_msgs.msg import Bool
    import torch
    from ultralytics import YOLO

    if not args.model.is_file():
        raise FileNotFoundError(args.model)  # No implicit downloads in a hardware session.
    digest = hashlib.sha256(args.model.read_bytes()).hexdigest()
    if args.sha256 and digest != args.sha256:
        raise ValueError('Model SHA-256 differs from approved artifact')
    torch.set_num_threads(1)
    model = YOLO(str(args.model))
    classes = cup_classes(model.names)
    args.output.mkdir(parents=True, exist_ok=False)
    stream = (args.output/'detections.jsonl').open('x')
    summary = dict(model=str(args.model.resolve()), model_sha256=digest, cup_classes=classes,
                   confidence=args.confidence, imgsz=320, input_topic=args.rgb_topic,
                   output_namespace='/brain_robot_cup', motion_interfaces=False,
                   metric_geometry_published=False, received=0, inferred=0, valid=0,
                   reasons={}, inference_seconds=[], saved_images=0)
    rclpy.init()

    class CupPerception(Node):
        def __init__(self):
            super().__init__('cup_yolo_perception')
            qos = QoSProfile(depth=1, history=HistoryPolicy.KEEP_LAST,
                             reliability=ReliabilityPolicy.BEST_EFFORT)
            self.valid = self.create_publisher(Bool, '/brain_robot_cup/rgb_candidate_valid', 1)
            self.box = self.create_publisher(PolygonStamped, '/brain_robot_cup/raw_color_bbox', 1)
            self.diagnostic = self.create_publisher(
                DiagnosticArray, '/brain_robot_cup/rgb_observation', 1)
            self.last_stamp = 0
            self.last_receipt = None
            self.last_header = None
            self.expired = False
            self.subscription = self.create_subscription(Image, args.rgb_topic, self.observe, qos)
            self.watchdog = self.create_timer(.1, self.expire)

        def publish(self, header, row):
            self.valid.publish(Bool(data=row['valid']))
            polygon = PolygonStamped(header=header)
            if row['valid']:
                x1, y1, x2, y2 = row['selected']['box_xyxy']
                polygon.polygon.points = [Point32(x=x, y=y) for x, y in
                    [(x1, y1), (x2, y1), (x2, y2), (x1, y2)]]
            self.box.publish(polygon)  # Empty stamped polygon invalidates a previous box.
            status = DiagnosticStatus(name='cup_rgb_observation/v1',
                level=DiagnosticStatus.OK if row['valid'] else DiagnosticStatus.WARN,
                message=row['reason'], values=[KeyValue(key=key, value=json.dumps(value))
                    for key, value in row.items()])
            self.diagnostic.publish(DiagnosticArray(header=header, status=[status]))

        def expire(self):
            if self.last_receipt is None or self.expired:
                return
            elapsed = time.monotonic()-self.last_receipt
            stamp = self.last_header.stamp
            age = source_age(self.get_clock().now().nanoseconds,
                             stamp.sec*10**9+stamp.nanosec, elapsed)
            if age is None or age > args.max_age_s:
                row = dict(valid=False, reason='RGB_STREAM_EXPIRED', source_age_s=age)
                self.publish(self.last_header, row)
                summary['reasons']['RGB_STREAM_EXPIRED'] = summary['reasons'].get('RGB_STREAM_EXPIRED', 0)+1
                stream.write(json.dumps(row)+'\n'); stream.flush()
                self.expired = True

        def observe(self, message):
            receipt = time.monotonic()
            summary['received'] += 1
            stamp = message.header.stamp.sec*10**9+message.header.stamp.nanosec
            row = dict(stamp_ns=stamp, frame_id=message.header.frame_id,
                       width=message.width, height=message.height, valid=False,
                       selected=None, boxes_xyxy=[], confidences=[], model_sha256=digest)
            image = None
            try:
                age = source_age(self.get_clock().now().nanoseconds, stamp)
                if not message.header.frame_id or age is None or age > args.max_age_s:
                    row['reason'] = 'INVALID_OR_STALE_RGB'
                elif stamp <= self.last_stamp:
                    row['reason'] = 'NONINCREASING_RGB_STAMP'
                else:
                    image = decode_rgb(message)
                    before = time.monotonic()
                    result = model.predict(image, classes=classes, conf=args.confidence,
                                           imgsz=320, device='cpu', verbose=False)[0]
                    elapsed = time.monotonic()-before
                    summary['inferred'] += 1
                    summary['inference_seconds'].append(elapsed)
                    row.update(inference_s=elapsed, boxes_xyxy=result.boxes.xyxy.cpu().tolist(),
                               confidences=result.boxes.conf.cpu().tolist())
                    selected, reason = unique_detection(row['boxes_xyxy'], row['confidences'],
                                                        message.width, message.height)
                    age = source_age(self.get_clock().now().nanoseconds, stamp,
                                     time.monotonic()-receipt)
                    row.update(selected=selected, reason=reason, source_age_s=age)
                    if age is None or age > args.max_age_s:
                        row['reason'] = 'INFERENCE_RESULT_EXPIRED'
                    else:
                        row['valid'] = selected is not None
            except Exception as error:
                row.update(valid=False, reason='PERCEPTION_ERROR', error=repr(error))
            self.last_stamp = max(self.last_stamp, stamp)
            self.last_receipt, self.last_header, self.expired = receipt, message.header, False
            self.publish(message.header, row)
            summary['valid'] += int(row['valid'])
            summary['reasons'][row['reason']] = summary['reasons'].get(row['reason'], 0)+1
            if args.save_images and image is not None and summary['saved_images'] < 20:
                name = f'{summary["received"]:04}_{stamp}.png'
                if not cv2.imwrite(str(args.output/name), image):
                    raise IOError('Failed to save original RGB')
                row['rgb_file'] = name
                row['rgb_sha256'] = hashlib.sha256((args.output/name).read_bytes()).hexdigest()
                summary['saved_images'] += 1
            stream.write(json.dumps(row)+'\n'); stream.flush()

    node = CupPerception()
    start = time.monotonic()
    try:
        while rclpy.ok() and (not args.duration_s or time.monotonic()-start < args.duration_s):
            if args.maximum_frames and summary['received'] >= args.maximum_frames:
                break
            rclpy.spin_once(node, timeout_sec=.1)
    finally:
        summary['elapsed_s'] = time.monotonic()-start
        node.valid.publish(Bool(data=False))
        node.destroy_node()
        if rclpy.ok():
            rclpy.shutdown()
        stream.close()
        (args.output/'summary.json').write_text(json.dumps(summary, indent=2))
    print(json.dumps({k: summary[k] for k in ('received', 'inferred', 'valid', 'reasons', 'elapsed_s')}))
    return 0 if summary['inferred'] else 2


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--model', required=True, type=Path)
    parser.add_argument('--sha256')
    parser.add_argument('--output', required=True, type=Path)
    parser.add_argument('--rgb-topic', default='/camera/color/image_raw')
    parser.add_argument('--confidence', default=.25, type=float)
    parser.add_argument('--max-age-s', default=1., type=float)
    parser.add_argument('--duration-s', default=30., type=float)
    parser.add_argument('--maximum-frames', default=12, type=int)
    parser.add_argument('--save-images', action='store_true')
    args = parser.parse_args()
    if (not 0 < args.confidence <= 1 or not math.isfinite(args.max_age_s) or
            args.max_age_s <= 0 or not math.isfinite(args.duration_s) or
            args.duration_s < 0 or args.maximum_frames < 0):
        parser.error('Invalid confidence, freshness or bounded run settings')
    return run(args)


if __name__ == '__main__':
    raise SystemExit(main())
