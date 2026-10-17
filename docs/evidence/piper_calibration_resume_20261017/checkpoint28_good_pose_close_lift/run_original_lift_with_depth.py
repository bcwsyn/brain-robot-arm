"""Invoke unchanged previously verified 20mm lift; original RGB-D order only.

No close, return, reset, hardware disable, production or geometry edit.
"""
from pathlib import Path
import json
import os
import signal
import subprocess
import time

root=Path(__file__).resolve().parent
script=Path('/home/johnwick/brain_robot_logs/current_grasp_attempt_20261017.CMLFnB/run_lift20.py')
report={'original_invocation':str(script),'requested_lift_base_z_m':.020,
        'operator_authorization':'记录此刻情况，记录完之后就可以执行闭爪并抬升',
        'error':None,'child_returncode':None,'depth_cleanup_returncode':None}
with (root/'lift_depth.log').open('x') as output:
    depth=subprocess.Popen(['ros2','launch','astra_camera','astra.launch.py'],stdout=output,stderr=subprocess.STDOUT,start_new_session=True)
    try:
        deadline=time.monotonic()+12
        while 'SENSOR_DEPTH is started' not in (root/'lift_depth.log').read_text(errors='replace'):
            if time.monotonic()>deadline or depth.poll() is not None:
                raise RuntimeError('Original Astra depth startup failed')
            time.sleep(.1)
        child=subprocess.run(['/usr/bin/python3',str(script),str(root/'lift20')])
        report['child_returncode']=child.returncode
    except BaseException as exc:
        report['error']=repr(exc)
    finally:
        if depth.poll() is None:
            os.killpg(depth.pid,signal.SIGINT)
            try: depth.wait(timeout=3)
            except subprocess.TimeoutExpired:
                os.killpg(depth.pid,signal.SIGKILL);depth.wait(timeout=3)
        report['depth_cleanup_returncode']=depth.returncode
        (root/'lift_original_invocation.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report))
raise SystemExit(report['child_returncode'] if report['error'] is None and report['child_returncode'] is not None else 2)
