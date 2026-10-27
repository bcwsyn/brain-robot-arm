#!/usr/bin/env python3
"""Exact recorded-time TF queries from sqlite only; no ROS node or hardware."""
import argparse
import json
from pathlib import Path
import sqlite3


def export(database, observations, output, target='base_link'):
    if output.exists():
        raise FileExistsError(output)
    from rclpy.serialization import deserialize_message
    from rclpy.duration import Duration
    from rclpy.time import Time
    from tf2_ros import Buffer
    from tf2_msgs.msg import TFMessage
    from sensor_msgs.msg import CameraInfo
    buffer = Buffer(cache_time=Duration(seconds=600))
    infos, frames, count = [], set(), 0
    with sqlite3.connect(database.resolve().as_uri()+'?mode=ro', uri=True) as connection:
        ids = {row[0]: row[1] for row in connection.execute(
            "SELECT id,name FROM topics WHERE name IN ('/tf','/tf_static','/brain_robot_vision/raw_color_info')")}
        if not ids:
            raise ValueError('Recorded TF topics absent')
        placeholders = ','.join('?' for _ in ids)
        for topic_id, stamp, blob in connection.execute(
                f'SELECT topic_id,timestamp,data FROM messages WHERE topic_id IN ({placeholders}) ORDER BY timestamp',
                tuple(ids)):
            topic = ids.get(topic_id)
            if topic is None:
                continue
            if topic.endswith('raw_color_info'):
                info = deserialize_message(blob, CameraInfo)
                infos.append(dict(stamp_ns=str(info.header.stamp.sec*10**9+info.header.stamp.nanosec),
                                  frame=info.header.frame_id, k=list(info.k), d=list(info.d),
                                  size=[info.width, info.height]))
                continue
            for transform in deserialize_message(blob, TFMessage).transforms:
                frames.update((transform.header.frame_id, transform.child_frame_id))
                if topic == '/tf_static':
                    buffer.set_transform_static(transform, 'original_bag')
                else:
                    buffer.set_transform(transform, 'original_bag')
                count += 1
    rows = []
    for line in observations.read_text().splitlines():
        obs = json.loads(line)
        row = {'rgb': obs['images']['rgb']['path'], 'transforms': {}, 'errors': {}}
        for key in ('rgb', 'depth'):
            if key not in obs['images']:
                continue  # Original RGB-only review samples are not fabricated RGB-D pairs.
            stamp = obs['stamps_ns'][key]
            source = obs['images'][key]['frame']
            try:
                t = buffer.lookup_transform(target, source, Time(nanoseconds=stamp))
                v, q = t.transform.translation, t.transform.rotation
                row['transforms'][key] = dict(target=target, source=source, query_stamp_ns=str(stamp),
                    returned_stamp_ns=str(t.header.stamp.sec*10**9+t.header.stamp.nanosec),
                    translation=[v.x,v.y,v.z], quaternion_xyzw=[q.x,q.y,q.z,q.w])
            except Exception as error:
                row['errors'][key] = str(error)
        if infos:
            nearest = min(infos, key=lambda i: abs(int(i['stamp_ns'])-obs['stamps_ns']['rgb']))
            row['nearest_recorded_color_info'] = nearest
            row['color_info_delta_s'] = abs(int(nearest['stamp_ns'])-obs['stamps_ns']['rgb'])/1e9
        rows.append(row)
    result = dict(bag=str(database), target=target, transforms_loaded=count, frames=sorted(frames),
                  queries=rows, latest_tf_substitution=False, hardware_access=False)
    output.write_text(json.dumps(result, indent=2))
    return result


if __name__ == '__main__':
    parser = argparse.ArgumentParser()
    parser.add_argument('database', type=Path)
    parser.add_argument('observations', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    r = export(args.database, args.observations, args.output)
    print(json.dumps({'queries':len(r['queries']), 'errors':[q['errors'] for q in r['queries']]}))
