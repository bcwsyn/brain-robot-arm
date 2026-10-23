#!/usr/bin/env python3
"""Read-only RGB samples from an existing sqlite rosbag; never starts ROS nodes."""
import argparse
import hashlib
import json
from pathlib import Path
import sqlite3


def export(database, output, maximum=12, interval_s=10):
    if output.exists():
        raise FileExistsError(output)
    if not 1 <= maximum <= 30 or interval_s <= 0:
        raise ValueError('Expected 1..30 frames and a positive interval')
    import cv2
    import numpy as np
    from rclpy.serialization import deserialize_message
    from sensor_msgs.msg import Image

    rows = []
    with sqlite3.connect(database.resolve().as_uri() + '?mode=ro', uri=True) as connection:
        topic = connection.execute(
            'SELECT id,type FROM topics WHERE name=?', ('/camera/color/image_raw',)).fetchone()
        if topic is None or topic[1] != 'sensor_msgs/msg/Image':
            raise ValueError('Missing original color Image topic')
        output.mkdir(parents=True)
        last = None
        for stamp, blob in connection.execute(
                'SELECT timestamp,data FROM messages WHERE topic_id=? ORDER BY timestamp', (topic[0],)):
            if last is not None and stamp - last < interval_s * 1e9:
                continue
            image = deserialize_message(blob, Image)
            if image.encoding not in ('bgr8', 'rgb8') or image.is_bigendian:
                raise ValueError('Unsupported encoding; do not guess image layout')
            data = np.frombuffer(image.data, dtype=np.uint8)
            if image.step < image.width * 3 or data.size != image.height * image.step:
                raise ValueError('Invalid image stride or data size')
            bgr = data.reshape(image.height, image.step)[:, :image.width * 3].reshape(
                image.height, image.width, 3)
            if image.encoding == 'rgb8':
                bgr = cv2.cvtColor(bgr, cv2.COLOR_RGB2BGR)
            path = output / f'{len(rows):03}.png'
            if not cv2.imwrite(str(path), bgr):
                raise OSError('PNG write failed')
            rows.append({'path': str(path), 'bag_timestamp_ns': str(stamp),
                         'source_stamp_ns': str(image.header.stamp.sec * 10**9 + image.header.stamp.nanosec),
                         'frame': image.header.frame_id, 'size': [image.width, image.height],
                         'sha256': hashlib.sha256(path.read_bytes()).hexdigest()})
            last = stamp
            if len(rows) >= maximum:
                break
    report = {'bag': str(database), 'read_only': True, 'topic': '/camera/color/image_raw',
              'hardware_access': False, 'frames': rows, 'interval_s': interval_s,
              'note': 'Unlabelled samples; group by recording/view, not random frame split'}
    (output / 'manifest.json').write_text(json.dumps(report, indent=2))
    return report


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('database', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--maximum', type=int, default=12)
    parser.add_argument('--interval-s', type=float, default=10)
    args = parser.parse_args()
    result = export(args.database, args.output, args.maximum, args.interval_s)
    print(json.dumps({'frames': len(result['frames']), 'output': str(args.output)}))
