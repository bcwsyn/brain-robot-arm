"""Read-only comparison against checkpoint32, no ROS or device access."""
from pathlib import Path
import hashlib,json,re,subprocess
root=Path(__file__).resolve().parent;repo=Path('/mnt/hgfs/ub')
path='brain_robot_arm/piper_ws/src/brain_robot_pick_place/src/grasp_lift_executor.cpp'
old=subprocess.check_output(['git','-C',str(repo),'show','70d6d12:'+path],text=True)
new=(repo/path).read_text()
def method(t,n):
 s=re.search(r'^  (?:static )?(?:bool|void) '+n+r'\(',t,re.M).start();b=t.index('{',s);d=1;i=b+1
 while d:d+=(t[i]=='{')-(t[i]=='}');i+=1
 return t[s:i]
names=['ObserveLockedTarget','LockedRgbCorrection','FreshColorCaptureReferenceCovered',
 'AutomaticRgbApproach','GuardApproachView','GentleCloseGripper','EnsureRealTopDownLanding',
 'FinishGraspAndLift','ExecuteVisualPose','RealTrajectoryWithinLimits']
same={n:method(old,n)==method(new,n) for n in names};assert all(same.values()),same
paths=['brain_robot_arm/scripts/start_brain_robot_cube_real.sh',
 'brain_robot_arm/piper_ws/src/brain_robot_ball_pick/config/cube_task_real.yaml',
 'brain_robot_arm/piper_ws/src/brain_robot_ball_pick/config/cube_detector.yaml',
 'brain_robot_arm/piper_ws/src/brain_robot_ball_pick/launch/cube_visual_search.launch.py',
 'brain_robot_arm/piper_ws/src/brain_robot_pick_place/scripts/piper_jog_adapter.py']
hashes={}
for p in paths:
 data=(repo/p).read_bytes();assert data==subprocess.check_output(['git','-C',str(repo),'show','70d6d12:'+p]),p
 hashes[p]=hashlib.sha256(data).hexdigest()
r=dict(rollback='70d6d12',unchanged_methods=same,unchanged_paths_sha256=hashes,
       changed_behavior='Only FreshFaceInsideJaws automatic frozen association reuses approach mode; world lock, capture geometry and all bounds unchanged')
(root/'check_scope.json').write_text(json.dumps(r,indent=2)+'\n');print(json.dumps(r))
