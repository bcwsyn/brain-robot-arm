"""Finite pre-close camera evidence; no robot command or driver startup."""
import hashlib
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import time

root = Path(sys.argv[1]) if len(sys.argv) > 1 else Path(__file__).resolve().parent
root.mkdir(exist_ok=True)
repo = Path('/mnt/hgfs/ub')
jobs = []
report = {
    'operator_confirmation': '这个位置就非常好非常适合闭爪',
    'operator_request': '先不闭爪，记录此刻情况；记录完之后可以执行闭爪并抬升',
    'scope': 'camera-only recording before any new gripper or arm command',
    'joint_snapshot': 'pre_record_sdk.json',
    'joint_snapshot_is_not_exact_image_stamp_synchronization': True,
    'events': [], 'error': None,
}
def launch(name, cmd, extra_env=None):
    env = os.environ.copy()
    env.update(extra_env or {})
    f = (root / (name + '.log')).open('x')
    p = subprocess.Popen(cmd, stdout=f, stderr=subprocess.STDOUT, env=env, start_new_session=True)
    jobs.append((name, p, f))
    report['events'].append({'launch': name, 'argv': cmd, 'epoch': time.time()})
    return p

try:
    launch('record_depth', ['ros2', 'launch', 'astra_camera', 'astra.launch.py'])
    deadline = time.monotonic() + 12
    while 'SENSOR_DEPTH is started' not in (root/'record_depth.log').read_text(errors='replace'):
        if time.monotonic() > deadline:
            raise RuntimeError('Original Astra startup not confirmed')
        time.sleep(.1)
    capture = launch('record_capture', ['/usr/bin/python3', str(repo/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/test/capture_scale_frames.py'), str(root/'before_close_capture')],
                     {'BRAIN_ROBOT_CAPTURE_MAX_SECONDS': '35', 'BRAIN_ROBOT_CAPTURE_MAX_MB': '12'})
    launch('record_color', ['/opt/ros/humble/lib/image_tools/cam2image', '--ros-args', '-p', 'burger_mode:=false', '-p', 'device_id:=0', '-p', 'frequency:=5.0', '-p', 'width:=320', '-p', 'height:=240', '-p', 'frame_id:=camera_color_optical_frame', '-r', 'image:=/camera/color/image_raw'])
    deadline = time.monotonic() + 18
    rows = []
    while time.monotonic() < deadline:
        index = root/'before_close_capture/frames.jsonl'
        if index.exists():
            rows = [json.loads(line) for line in index.read_text().splitlines() if line.strip()]
        rgb = [row for row in rows if row.get('kind') == 'rgb']
        if len(rgb) >= 5:
            report['rgb_frames'] = rgb
            break
        if capture.poll() is not None:
            raise RuntimeError('Read-only capture ended without five frames')
        time.sleep(.1)
    else:
        raise RuntimeError('Five fresh original RGB frames unavailable before close')
    report['selected_rgb'] = rgb[-1]
    report['selected_rgb_sha256'] = hashlib.sha256(Path(rgb[-1]['path']).read_bytes()).hexdigest()
except BaseException as exc:
    report['error'] = repr(exc)
finally:
    for name, p, f in reversed(jobs):
        if p.poll() is None:
            os.killpg(p.pid, signal.SIGINT)
            try:
                p.wait(timeout=3)
            except subprocess.TimeoutExpired:
                os.killpg(p.pid, signal.SIGKILL)
                p.wait(timeout=3)
        f.close()
        report['events'].append({'exit': name, 'code': p.returncode})
    report['all_owned_sources_exited'] = all(p.poll() is not None for _, p, _ in jobs)
    report['record_completed_epoch'] = time.time()
    (root/'good_pose_record.json').write_text(json.dumps(report, indent=2, ensure_ascii=False)+'\n')
print(json.dumps(report, ensure_ascii=False))
raise SystemExit(0 if report['error'] is None else 2)
