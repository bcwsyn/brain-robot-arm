"""Compare scoped production methods against approved rollback, no ROS/device."""
from pathlib import Path
import hashlib,json,re,subprocess
repo=Path('/mnt/hgfs/ub')
rel='brain_robot_arm/piper_ws/src/brain_robot_pick_place/src/grasp_lift_executor.cpp'
old=subprocess.check_output(['git','-C',str(repo),'show','4704482:'+rel],text=True)
new=(repo/rel).read_text()
def method(text,name):
    start=re.search(r'^  (?:static )?(?:bool|void) '+name+r'\(',text,re.M).start()
    brace=text.index('{',start);depth=1;i=brace+1
    while depth:
        if text[i]=='{':depth+=1
        if text[i]=='}':depth-=1
        i+=1
    return text[start:i]
names=['FreshFaceInsideJaws','FreshColorCaptureReferenceCovered','ObserveLockedTarget',
       'LockedRgbCorrection','GentleCloseGripper','RealTrajectoryWithinLimits',
       'EnsureRealTopDownLanding','FinishGraspAndLift','ExecuteVisualPose',
       'WaitApproachVisualBox','WaitFullVisualBox','RgbWaypointReached']
unchanged={name:method(old,name)==method(new,name) for name in names}
assert all(unchanged.values()),unchanged
paths=['brain_robot_arm/scripts/start_brain_robot_cube_real.sh',
 'brain_robot_arm/piper_ws/src/brain_robot_ball_pick/config/cube_task_real.yaml',
 'brain_robot_arm/piper_ws/src/brain_robot_ball_pick/launch/cube_visual_search.launch.py',
 'brain_robot_arm/piper_ws/src/brain_robot_pick_place/scripts/piper_jog_adapter.py']
hashes={}
for path in paths:
    baseline=subprocess.check_output(['git','-C',str(repo),'show','4704482:'+path])
    actual=(repo/path).read_bytes()
    assert baseline==actual,path
    hashes[path]=hashlib.sha256(actual).hexdigest()
report={'rollback':'4704482','unchanged_methods':unchanged,'unchanged_paths_sha256':hashes,
 'changed_behavior':['GuardApproachView desired RGB reference',
 'AutomaticRgbApproach progress reference and finite terminal continuation'],
 'TF_TCP_target_definition_limits_collision_close_torque_unchanged':True}
Path(__file__).with_suffix('.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report))
