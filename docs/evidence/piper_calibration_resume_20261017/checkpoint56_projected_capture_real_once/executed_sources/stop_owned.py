"""Stop this one failed test; no recovery, motion, reset or disable."""
from pathlib import Path
import json
import os
import signal
import subprocess
import time

ROOT = Path(__file__).resolve().parent
report = {'services': [], 'signals': [], 'no_disable_or_reset': True}
for service in ('/visual_search_controller/stop', '/servo_node/stop_servo',
                '/piper_jog_adapter/disarm'):
    try:
        result = subprocess.run(['ros2', 'service', 'call', service,
                                 'std_srvs/srv/Trigger', '{}'],
                                capture_output=True, text=True, timeout=7)
        report['services'].append({'service': service, 'returncode': result.returncode,
                                   'output': (result.stdout+result.stderr)[-1500:]})
    except subprocess.TimeoutExpired:
        report['services'].append({'service': service, 'timeout_s': 7})
marker = b'ROS_LOG_DIR=' + str(ROOT/'logs/ros').encode()
owned = []
for proc in Path('/proc').iterdir():
    if not proc.name.isdigit():
        continue
    try:
        if marker in (proc/'environ').read_bytes().split(b'\0'):
            owned.append({'pid': int(proc.name), 'pgid': os.getpgid(int(proc.name))})
    except (PermissionError, FileNotFoundError, ProcessLookupError):
        pass
report['owned_before'] = owned
groups = sorted({row['pgid'] for row in owned})
assert os.getpgrp() not in groups
for group in groups:
    try:
        os.killpg(group, signal.SIGTERM)
        report['signals'].append({'group': group, 'signal': 'TERM'})
    except ProcessLookupError:
        pass
time.sleep(1.5)
for row in owned:
    try:
        os.kill(row['pid'], 0)
        os.kill(row['pid'], signal.SIGKILL)
        report['signals'].append({'pid': row['pid'], 'signal': 'KILL'})
    except ProcessLookupError:
        pass
time.sleep(.3)
report['surviving_pids'] = [r['pid'] for r in owned if Path('/proc',str(r['pid'])).exists()]
(ROOT/'cleanup.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report))
