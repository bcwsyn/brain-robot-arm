"""Verify unchanged deployment and carry only proved handled kernel events."""
from pathlib import Path
import hashlib,json,re,subprocess,sys,time
root=Path(__file__).resolve().parent
run=int(sys.argv[1]) if len(sys.argv)>1 else 1
assert 1<=run<=3
old=Path('/home/johnwick/brain_robot_logs/close_lift_good_pose_20261017.50Xgjq')
pre=json.loads((old/'close_entry_preflight.json').read_text())
boot=Path('/proc/sys/kernel/random/boot_id').read_text().strip()
assert boot==pre['boot_id']
marker=(root/'original_run02/gs_usb_echo_errors.handled') if run==3 else (old/'original_close/gs_usb_echo_errors.handled')
handled=int(marker.read_text())
assert handled==(15 if run==3 else 13)
if run==3:
    recovery=json.loads((root/'exact_recovery/exact_interface_recovery.json').read_text())
    assert recovery['after']['receiving'] is True and recovery['after']['identity']['boot_id']==boot
d=subprocess.run(['sudo','-n','dmesg','--color=never'],capture_output=True,text=True,check=True)
count=sum(bool(re.search(r'gs_usb .*Unexpected (out of range|unused) echo id',s)) for s in d.stdout.splitlines())
assert count>=handled
baseline=json.loads((old/'production_before.json').read_text())['production_SHA_before']
actual={p:hashlib.sha256(Path(p).read_bytes()).hexdigest() for p in baseline}
expected=json.loads((root/'deployment_verified.json').read_text())['production_SHA_after']
assert actual==expected
home=Path('/home/johnwick/start_brain_robot_cube_real.sh')
assert hashlib.sha256(home.read_bytes()).hexdigest()==actual['/mnt/hgfs/ub/brain_robot_arm/scripts/start_brain_robot_cube_real.sh']
o=json.loads((root/'open_original_feedback/execution.json').read_text())
assert o['opened'] and o['error'] is None and o['all_owned_sources_exited']
out=root/('original_run%02d'%run);out.mkdir(exist_ok=False)
(out/'gs_usb_echo_errors.handled').write_text(str(handled)+'\n')
report={'boot_id':boot,'prior_handled_marker':str(marker),
 'run_number':run,'prepared_epoch':time.time(),
 'handled':handled,'current_cumulative_echo_count':count,'new_unhandled_events_not_suppressed':count-handled,
 'production_SHA_before':actual,'entry':str(home),
 'run_kind':'same original visual automatic entry with approved separate final capture-reference point; approach geometry/TF/limits unchanged',
 'not_replaying_old_forward15_motion':True}
(root/('original_entry_preflight.json' if run==1 else 'original_entry_preflight_run%02d.json'%run)).write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report))
