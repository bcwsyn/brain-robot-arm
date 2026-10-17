"""One approved passive check; existing collectors, <=30s including cleanup."""
import json
import os
from pathlib import Path
import signal
import subprocess
import time

ROOT = Path(__file__).resolve().parent
TEST = Path('/mnt/hgfs/ub/brain_robot_arm/piper_ws/src/brain_robot_pick_place/test')
env = dict(os.environ, PYTHONNOUSERSITE='1', PYTHONDONTWRITEBYTECODE='1',
           BRAIN_ROBOT_CAPTURE_MAX_SECONDS='23', BRAIN_ROBOT_CAPTURE_MAX_MB='8',
           FASTRTPS_DEFAULT_PROFILES_FILE='/home/johnwick/fastdds_udp_only.xml')
jobs = []
report = dict(authorization='同意先只读核验：测量前安排安全退离，一次最多30秒，不运动、不操作夹爪、不使能或失能', passive_only=True,
              formal_calibration_pair=False, control_sources_started=False,
              camera_retries=0, CAN_recovery=False, error=None, events=[])

def can_stats():
    return json.loads(subprocess.check_output(
        ['ip', '-j', '-s', 'link', 'show', 'can0'], text=True, timeout=1))[0]

def start(name, argv):
    stream = (ROOT / (name + '_log.txt')).open('xb')
    proc = subprocess.Popen(argv, env=env, stdout=stream,
                            stderr=subprocess.STDOUT, start_new_session=True)
    jobs.append((name, proc, stream))
    report['events'].append(dict(name=name, argv=argv, pid=proc.pid, epoch=time.time()))
    return proc

report['can_before'] = can_stats()
began = time.monotonic()
report['start_epoch'] = time.time()
try:
    recorder = start('images', ['/usr/bin/python3',
        '/home/johnwick/brain_robot_logs/partial_capture_20261017.NQgLqF/capture_repeat_frames.py',
        str(ROOT / 'capture')])
    depth = start('depth', ['ros2', 'launch', 'astra_camera', 'astra.launch.py'])
    while time.monotonic() - began < 3.5 and depth.poll() is None:
        if 'SENSOR_DEPTH is started' in (ROOT/'depth_log.txt').read_text(errors='replace'):
            break
        time.sleep(.05)
    start('color', ['/opt/ros/humble/lib/image_tools/cam2image', '--ros-args',
        '-p', 'burger_mode:=false', '-p', 'device_id:=0', '-p', 'frequency:=5.0',
        '-p', 'width:=320', '-p', 'height:=240', '-p', 'frame_id:=camera_color_optical_frame',
        '-r', 'image:=/camera/color/image_raw'])
    # Reuse the existing SDK collector. Block both SDK and python-can send
    # entrypoints before its factory can open a socket; no robot queries.
    sdk_code = (
        'import sys; from pathlib import Path; '
        f'sys.path.insert(0,{str(TEST)!r}); '
        "sys.path.append('/home/johnwick/.local/lib/python3.10/site-packages'); "
        'import can; from piper_sdk.hardware_port.can_encapsulation import C_STD_CAN; '
        'from collect_calibration_sdk import collect; '
        'exec("def refuse(*a, **k):\\n raise RuntimeError(\'CAN send blocked: passive check\')".replace("\\\\n", "\\n")); '
        'C_STD_CAN.SendCanMessage=refuse; '
        'from can.interfaces.socketcan.socketcan import SocketcanBus; SocketcanBus.send=refuse; '
        'sys.exit(collect(Path(sys.argv[1]),10.))')
    sdk = start('sdk', ['/usr/bin/python3', '-c', sdk_code, str(ROOT/'sdk.json')])
    while time.monotonic() - began < 25.5:
        if recorder.poll() is not None and sdk.poll() is not None:
            break
        time.sleep(.05)
except BaseException as exc:
    report['error'] = repr(exc)
finally:
    for _, proc, _ in jobs:
        if proc.poll() is None:
            os.killpg(proc.pid, signal.SIGINT)
    grace = time.monotonic() + 1.2
    while any(p.poll() is None for _, p, _ in jobs) and time.monotonic() < grace:
        time.sleep(.02)
    report['cleanup'] = []
    for name, proc, stream in jobs:
        forced = proc.poll() is None
        if forced:
            os.killpg(proc.pid, signal.SIGKILL)
        proc.wait(timeout=.4)
        stream.close()
        report['cleanup'].append(dict(name=name, returncode=proc.returncode, forced_kill=forced))
    report['elapsed_including_cleanup_s'] = time.monotonic() - began
    report['end_epoch'] = time.time()
    report['all_owned_sources_exited'] = all(p.poll() is not None for _, p, _ in jobs)
    report['within_30s'] = report['elapsed_including_cleanup_s'] <= 30
    report['can_after'] = can_stats()
    with (ROOT/'execution.json').open('x') as stream:
        json.dump(report, stream, indent=2)
print(json.dumps({k: report[k] for k in ['elapsed_including_cleanup_s', 'within_30s',
      'all_owned_sources_exited', 'cleanup', 'error']}))
