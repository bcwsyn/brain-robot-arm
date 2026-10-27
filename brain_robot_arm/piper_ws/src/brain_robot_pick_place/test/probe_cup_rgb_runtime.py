#!/usr/bin/env python3
"""Opt-in bounded REAL RGB probe; starts no CAN, driver or motion process.

Use an explicitly isolated ROS_DOMAIN_ID with the ROS system interpreter.
Starts only its own cam2image and ML node, verifies wire stamps and loss expiry,
and cleans up those exact child groups. This is not a grasp test.
"""
import argparse
import json
import os
from pathlib import Path
import signal
import subprocess
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument('--live-camera', action='store_true')
    source.add_argument('--replay-image', type=Path)
    parser.add_argument('--model', type=Path, required=True)
    parser.add_argument('--sha256', required=True)
    parser.add_argument('--output', type=Path, required=True)
    args = parser.parse_args()
    if os.environ.get('ROS_DOMAIN_ID') != '146':
        raise RuntimeError('This bounded probe requires isolated ROS_DOMAIN_ID=146')
    if args.live_camera:
        camera = Path('/dev/v4l/by-id/usb-Sonix_Technology_Co.__Ltd._Dabai_DC1_CC1365304DG-video-index0')
        if not camera.exists() or camera.resolve() != Path('/dev/video0'):
            raise RuntimeError('Expected physical RGB camera identity is not device 0')
        for row in subprocess.check_output(['ps', '-eo', 'pid,args'], text=True).splitlines():
            words = row.split()
            if len(words) >= 2 and Path(words[1]).name in (
                    'grasp_lift_executor', 'cam2image', 'piper_ctrl_single_node_new'):
                raise RuntimeError('Existing device/controller owner: '+row)
        if subprocess.run(['fuser', str(camera.resolve())], stdout=subprocess.PIPE,
                          stderr=subprocess.PIPE).returncode == 0:
            raise RuntimeError('Camera is already open; refusing to compete')
    args.output.mkdir(parents=True, exist_ok=False)
    import rclpy
    from diagnostic_msgs.msg import DiagnosticArray
    from geometry_msgs.msg import PolygonStamped
    from sensor_msgs.msg import Image
    from rclpy.qos import qos_profile_sensor_data
    rclpy.init()
    observer = rclpy.create_node('cup_probe_receiver')
    replay_image, publisher = None, None
    if args.replay_image:
        import cv2
        replay_image = cv2.imread(str(args.replay_image))
        if replay_image is None:
            raise ValueError('Cannot read saved replay source')
        publisher = observer.create_publisher(Image, '/cup_probe/color', qos_profile_sensor_data)
    images, observations, boxes = set(), [], []
    def image(message):
        images.add(message.header.stamp.sec*10**9+message.header.stamp.nanosec)
    def observation(message):
        observations.append(dict(stamp_ns=message.header.stamp.sec*10**9+message.header.stamp.nanosec,
                                 frame_id=message.header.frame_id,
                                 name=message.status[0].name, reason=message.status[0].message))
    def box(message):
        boxes.append(dict(stamp_ns=message.header.stamp.sec*10**9+message.header.stamp.nanosec,
                          vertices=len(message.polygon.points)))
    observer.create_subscription(Image, '/cup_probe/color', image, qos_profile_sensor_data)
    observer.create_subscription(DiagnosticArray, '/brain_robot_cup/rgb_observation', observation, 1)
    observer.create_subscription(PolygonStamped, '/brain_robot_cup/raw_color_bbox', box, 1)
    children, handles = [], []
    def start(command, name):
        handle = (args.output/name).open('x'); handles.append(handle)
        child = subprocess.Popen(command, stdout=handle, stderr=subprocess.STDOUT, start_new_session=True)
        children.append(child)
        return child
    report = {}
    try:
        detector = start(['/home/johnwick/cup_yolo_eval_env/bin/python',
            str(Path(__file__).resolve().parents[1]/'scripts/cup_yolo_node.py'),
            '--model', str(args.model), '--sha256', args.sha256,
            '--output', str(args.output/'observations'), '--rgb-topic', '/cup_probe/color',
            '--duration-s', '14', '--maximum-frames', '0', '--save-images'], 'detector.log')
        cam = None
        if args.live_camera:
            cam = start(['/opt/ros/humble/lib/image_tools/cam2image', '--ros-args',
                '-p', 'burger_mode:=false', '-p', 'device_id:=0', '-p', 'frequency:=5.0',
                '-p', 'width:=320', '-p', 'height:=240', '-p', 'frame_id:=camera_color_optical_frame',
                '-r', 'image:=/cup_probe/color'], 'camera.log')
        started = time.monotonic()
        last_replay = 0.
        stopped_at = None
        while time.monotonic()-started < 24 and detector.poll() is None:
            rclpy.spin_once(observer, timeout_sec=.05)
            if (publisher is not None and stopped_at is None and
                    time.monotonic()-last_replay >= .2):
                message = Image()
                # This is a NEW synthetic transport-test message, NOT a fresh
                # sensor observation. A nonphysical frame forbids metric use.
                message.header.frame_id = 'cup_test_replay_only'
                message.header.stamp = observer.get_clock().now().to_msg()
                message.height, message.width = replay_image.shape[:2]
                message.encoding, message.step = 'bgr8', message.width*3
                message.data = replay_image.tobytes()
                publisher.publish(message)
                last_replay = time.monotonic()
            if stopped_at is None and time.monotonic()-started > 9:
                if cam is not None:
                    os.killpg(cam.pid, signal.SIGINT)
                stopped_at = time.monotonic()-started
        # Drain final reliable messages without creating another source.
        until = time.monotonic()+.5
        while time.monotonic() < until:
            rclpy.spin_once(observer, timeout_sec=.05)
        report = dict(detector_returncode=detector.poll(), source_stopped_after_s=stopped_at,
            source_mode='live_camera' if args.live_camera else 'saved_image_transport_replay',
            replay_source=str(args.replay_image) if args.replay_image else None,
            image_stamps=len(images), observations=observations, boxes=boxes,
            unmatched_observation_stamps=[r['stamp_ns'] for r in observations if r['stamp_ns'] not in images],
            expiry_received=any(r['reason'] == 'RGB_STREAM_EXPIRED' for r in observations),
            unique_received=sum(r['reason'] == 'UNIQUE_CUP' for r in observations),
            no_can_driver_or_motion_started=True, domain=146)
    finally:
        for child in reversed(children):
            if child.poll() is None:
                os.killpg(child.pid, signal.SIGINT)
                try:
                    child.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    os.killpg(child.pid, signal.SIGKILL); child.wait(timeout=2)
        report['children_returncodes'] = [p.returncode for p in children]
        for handle in handles:
            handle.close()
        observer.destroy_node()
        rclpy.shutdown()
        (args.output/'wire_report.json').write_text(json.dumps(report, indent=2))
    keys = ('detector_returncode', 'image_stamps', 'unique_received', 'expiry_received',
            'unmatched_observation_stamps')
    print(json.dumps(dict(evidence=str(args.output), **{k: report[k] for k in keys})))
    positive_ok = not args.replay_image or (report['unique_received'] > 0 and
        any(r['vertices'] == 4 for r in report['boxes']))
    return 0 if (report['detector_returncode'] == 0 and report['observations'] and positive_ok and
                 report['expiry_received'] and not report['unmatched_observation_stamps']) else 2


if __name__ == '__main__':
    raise SystemExit(main())
