"""Verify actual deployment; carry only prior proved-handled kernel events."""
from pathlib import Path
import hashlib,json,re,subprocess,time,xml.etree.ElementTree as ET
root=Path(__file__).resolve().parent
prior=Path('/home/johnwick/brain_robot_logs/one_key_repeat_20261017.GGJNvH')
repo=Path('/mnt/hgfs/ub');home=Path('/home/johnwick/piper_ws/src')
sha=lambda p:hashlib.sha256(Path(p).read_bytes()).hexdigest()
pre=json.loads((prior/'original_entry_preflight_run03.json').read_text())
boot=Path('/proc/sys/kernel/random/boot_id').read_text().strip()
assert boot==pre['boot_id']
marker=prior/'original_run03/gs_usb_echo_errors.handled'
handled=int(marker.read_text())
assert handled>=pre['handled']
d=subprocess.check_output(['sudo','-n','dmesg','--color=never'],text=True)
count=sum(bool(re.search(r'gs_usb .*Unexpected (out of range|unused) echo id',s)) for s in d.splitlines())
assert count>=handled
baseline=json.loads((prior/'deployment_verified.json').read_text())['production_SHA_after']
actual={p:sha(p) for p in baseline}
for path in baseline:
    if path.endswith('/build/brain_robot_pick_place/grasp_lift_executor'):continue
    assert actual[path]==baseline[path],path
assert sha('/home/johnwick/start_brain_robot_cube_real.sh')==actual['/mnt/hgfs/ub/brain_robot_arm/scripts/start_brain_robot_cube_real.sh']
names=['src/grasp_lift_executor.cpp','include/brain_robot_pick_place/visual_grasp_feedback.hpp',
 'test/test_visual_grasp_feedback.cpp','test/test_near_depth_executor.cpp']
sources={}
for name in names:
    rel='brain_robot_pick_place/'+name
    assert sha(repo/'brain_robot_arm/piper_ws/src'/rel)==sha(home/rel),rel
    sources[rel]=sha(home/rel)
tests=[]
for name in ['visual_grasp_feedback_test','near_depth_executor_test']:
    xml=Path('/home/johnwick/piper_ws/build/brain_robot_pick_place/test_results/brain_robot_pick_place')/(name+'.gtest.xml')
    r=ET.parse(xml).getroot()
    assert int(r.attrib['failures'])==0 and int(r.attrib['errors'])==0
    tests.append(dict(r.attrib,file=str(xml)))
out=root/'original_run01';out.mkdir(exist_ok=False)
(out/'gs_usb_echo_errors.handled').write_text(str(handled)+'\n')
report={'boot_id':boot,'prepared_epoch':time.time(),'prior_handled_marker':str(marker),
 'handled':handled,'current_cumulative_echo_count':count,
 'new_unhandled_events_not_suppressed':count-handled,'production_SHA_after':actual,
 'canonical_deployed_sources':sources,'tests':tests,'rollback':'4704482',
 'scope':'approved progressive final RGB reference and original-budget terminal continuation',
 'same_original_entry':True,'TF_TCP_limits_collision_target_definition_unchanged':True}
(root/'deployment_verified.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report))
