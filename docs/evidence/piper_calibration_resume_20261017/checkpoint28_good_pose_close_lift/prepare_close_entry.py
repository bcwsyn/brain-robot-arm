"""Carry only proved handled echo events; no control or recovery here."""
from pathlib import Path
import hashlib
import json
import re
import subprocess

root=Path(__file__).resolve().parent
old=Path('/home/johnwick/brain_robot_logs/deeper_grasp_retry_20261017.aGBiWZ')
boot=Path('/proc/sys/kernel/random/boot_id').read_text().strip()
old_preflight=json.loads((old/'original_close_preflight.json').read_text())
assert boot == old_preflight['boot_id']
handled=int((old/'original_close/gs_usb_echo_errors.handled').read_text())
assert handled == 13
raw=subprocess.run(['sudo','-n','dmesg','--color=never'],capture_output=True,text=True,check=True)
count=sum(bool(re.search(r'gs_usb .*Unexpected (out of range|unused) echo id',line)) for line in raw.stdout.splitlines())
assert count >= handled
paths=[Path('/home/johnwick/start_brain_robot_cube_real.sh'),Path('/mnt/hgfs/ub/brain_robot_arm/scripts/start_brain_robot_cube_real.sh')]
sha={str(p):hashlib.sha256(p.read_bytes()).hexdigest() for p in paths}
assert len(set(sha.values())) == 1 and next(iter(sha.values())) == '30e24f40a5e558db28865cf6ebc46ce316d08f8a019e40330491aedc02d14d54'
good=json.loads((root/'record_retry/good_pose_record.json').read_text())
assert good['error'] is None and good['all_owned_sources_exited']
rgb=Path(good['selected_rgb']['path'])
assert hashlib.sha256(rgb.read_bytes()).hexdigest() == good['selected_rgb_sha256']
out=root/'original_close'; out.mkdir(exist_ok=False)
(out/'gs_usb_echo_errors.handled').write_text(str(handled)+'\n')
report={'boot_id':boot,'verified_prior_handled':handled,'prior_marker_path':str(old/'original_close/gs_usb_echo_errors.handled'),
        'current_cumulative_echo_count':count,'new_events_left_for_original_recovery':count-handled,
        'production_entry_SHA256':sha,'pre_close_record_completed':True,
        'authorized_scope':'record first, then existing gentle close; separate original MoveIt 20mm lift if close contact candidate',
        'no_hardware_recovery_or_command_in_this_preparation':True}
(root/'close_entry_preflight.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report))
