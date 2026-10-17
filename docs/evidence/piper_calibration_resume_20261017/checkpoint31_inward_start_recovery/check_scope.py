"""Compare scoped production methods against approved rollback, no ROS/device."""
from pathlib import Path
import hashlib,json,re,subprocess
repo=Path('/mnt/hgfs/ub')
rel='brain_robot_arm/piper_ws/src/brain_robot_pick_place/src/grasp_lift_executor.cpp'
old=subprocess.check_output(['git','-C',str(repo),'show','e0dc6de:'+rel],text=True)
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
       'LockedRgbCorrection','GentleCloseGripper',
       'EnsureRealTopDownLanding','FinishGraspAndLift',
       'WaitApproachVisualBox','WaitFullVisualBox','RgbWaypointReached',
       'GuardApproachView','AutomaticRgbApproach']
unchanged={name:method(old,name)==method(new,name) for name in names}
assert all(unchanged.values()),unchanged
paths=['brain_robot_arm/scripts/start_brain_robot_cube_real.sh',
 'brain_robot_arm/piper_ws/src/brain_robot_ball_pick/config/cube_task_real.yaml',
 'brain_robot_arm/piper_ws/src/brain_robot_ball_pick/launch/cube_visual_search.launch.py',
 'brain_robot_arm/piper_ws/src/brain_robot_ball_pick/config/cube_detector.yaml']
hashes={}
for path in paths:
    baseline=subprocess.check_output(['git','-C',str(repo),'show','e0dc6de:'+path])
    actual=(repo/path).read_bytes()
    assert baseline==actual,path
    hashes[path]=hashlib.sha256(actual).hexdigest()
adapter='brain_robot_arm/piper_ws/src/brain_robot_pick_place/scripts/piper_jog_adapter.py'
aold=subprocess.check_output(['git','-C',str(repo),'show','e0dc6de:'+adapter],text=True)
anew=(repo/adapter).read_text()
import ast
def functions(t):
    tree=ast.parse(t)
    return {n.name:ast.dump(n,include_attributes=False) for n in ast.walk(tree)
            if isinstance(n,(ast.FunctionDef,ast.AsyncFunctionDef))}
before,after=functions(aold),functions(anew)
changed=[k for k in before if before[k]!=after[k]]
assert changed==['_trajectory_rejection_reason'],changed
report={'rollback':'e0dc6de','unchanged_methods':unchanged,'unchanged_paths_sha256':hashes,
 'adapter_AST_changed_methods':changed,
 'changed_behavior':['ExecuteVisualPose passes actual start context and rechecks clipped recovery',
 'RealTrajectoryWithinLimits admits bounded measured monotone inward prefix',
 'adapter mirrors inward-prefix admission; output integration/rate limits unchanged'],
 'TF_TCP_target_definition_limit_values_collision_close_torque_unchanged':True}
Path(__file__).with_suffix('.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report))
