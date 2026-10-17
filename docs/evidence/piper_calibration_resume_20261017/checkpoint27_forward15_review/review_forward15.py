"""Numerical diagnostics only: no ROS init, CAN, publishers or motion services."""
from pathlib import Path
import sys,json,hashlib,xml.etree.ElementTree as ET,time
import numpy as np,yaml
from scipy.optimize import least_squares
from scipy.spatial.transform import Rotation

r=Path(__file__).resolve().parent;repo=Path('/mnt/hgfs/ub')
sys.path.insert(0,str(repo/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/test'))
from export_calibration_bundle import load_installed_model,base_tool_fk
started=time.monotonic()
urdf,task=load_installed_model();model=ET.fromstring(urdf)
assert hashlib.sha256(urdf.encode()).hexdigest()=='0b41516e87e9bafd2a1e9b2821666ac1f24e5641131b8062134520aae0326d82'
params=yaml.safe_load(task.read_text())['grasp_lift_executor']['ros__parameters']
lo=np.array(params['real_trajectory_joint_min']);hi=np.array(params['real_trajectory_joint_max'])
sdk=json.loads((r/'current_sdk.json').read_text());fresh=[s for s in sdk['samples'] if s['fresh_after_passive_connection']]
assert fresh and all(fresh[-1]['enabled']) and fresh[-1]['gripper_mm']>=95
q0=np.array(fresh[-1]['q_driver_rad']);prior=json.loads((repo/'docs/evidence/piper_calibration_resume_20261017/checkpoint26_regrip_and_observe/assessment.json').read_text())
assert np.max(np.abs(q0-np.array(prior['latest_extra5_attempt']['last_feedback']['q'])))<1e-9
def fk(q):return np.array(base_tool_fk(model,q))
start=fk(q0);radial=start[:3,3].copy();radial[2]=0;radial/=np.linalg.norm(radial)
delta=.015*radial;target=start.copy();target[:3,3]+=delta
tip=np.array([0.,0.,params['gripper_tip_offset_m']]);desired_tip=target[:3,3]+target[:3,:3]@tip
def errors(q,T):
    a=fk(q);return a[:3,3]-T[:3,3],Rotation.from_matrix(T[:3,:3].T@a[:3,:3]).as_rotvec()
def solve(T,seed,bounds):
    def res(q):
        p,v=errors(q,T);return np.r_[p,.1*v]
    seed=np.minimum(np.maximum(seed,bounds[0]+1e-8),bounds[1]-1e-8)
    x=least_squares(res,seed,bounds=bounds,max_nfev=220,ftol=1e-12,gtol=1e-12,xtol=1e-12)
    ep,er=errors(x.x,T)
    return {'q_rad':x.x.tolist(),'position_error_m':float(np.linalg.norm(ep)),
        'orientation_error_rad':float(np.linalg.norm(er)),
        'numeric_pose_matched':bool(np.linalg.norm(ep)<1e-5 and np.linalg.norm(er)<1e-4),
        'below_original_min_rad':np.maximum(lo-x.x,0).tolist(),
        'above_original_max_rad':np.maximum(x.x-hi,0).tolist(),'evaluations':x.nfev}
free=solve(target,q0,(-np.ones(6)*6.2,np.ones(6)*6.2))
rng=np.random.default_rng(2715)
seeds=[q0]+[lo+(hi-lo)*rng.uniform(.1,.9,6) for _ in range(3)]
bounded=[solve(target,s,(lo,hi)) for s in seeds]
candidates=[]
for deg in [-2.,2.,-5.,5.]:
    T=target.copy();T[:3,:3]=start[:3,:3]@Rotation.from_euler('y',deg,degrees=True).as_matrix()
    T[:3,3]=desired_tip-T[:3,:3]@tip
    fit=solve(T,q0,(lo,hi));candidates.append({'local_Y_rotation_deg':deg,
       'scope':'offline only; orientation change is NOT authorized for execution',
       'target_origin_base_m':T[:3,3].tolist(),'model_tip_goal_base_m':desired_tip.tolist(),
       'solution':fit})
report={'read_only':True,'ROS_initialized':False,'hardware_commands_sent':False,
    'motion_or_collision_checked_by_MoveIt':False,'production_changed':False,
    'source_current_sdk_sha256':hashlib.sha256((r/'current_sdk.json').read_bytes()).hexdigest(),
    'model_sha256':hashlib.sha256(urdf.encode()).hexdigest(),
    'task_sha256':hashlib.sha256(task.read_bytes()).hexdigest(),
    'actual_snapshot':fresh[-1],'snapshot_quality_original':sdk['quality'],
    'original_bounds_min_rad':lo.tolist(),'original_bounds_max_rad':hi.tolist(),
    'start_matrix':start.tolist(),'requested_horizontal_delta_base_m':delta.tolist(),
    'fixed_attitude_target_matrix':target.tolist(),'free_diagnostic_not_execution':free,
    'original_bound_numeric_trials':bounded,'offline_same_model_tip_orientation_candidates':candidates,
    'limits':['Numeric single/multiple seed failures do not prove no global IK exists.',
     'Free diagnostic is not a proposal to expand limits or an executable path.',
     'Candidate endpoints are not full Cartesian paths/collision checks or actual calibrated finger positions.',
     'Changing orientation requires separate scope approval; current request authorizes forward15mm and wait only.',
     'The latest user requirement to wait before closure remains; do not close or lift.'],
    'elapsed_s':time.monotonic()-started,'diagnostic_total_elapsed_s':None}
(r/'review_forward15.json').write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n')
print(json.dumps({'free_J3':free['q_rad'][2],'free_match':free['numeric_pose_matched'],
 'free_below_bounds':free['below_original_min_rad'],'bounded_matches':sum(x['numeric_pose_matched'] for x in bounded),
 'candidates':[{'deg':x['local_Y_rotation_deg'],'match':x['solution']['numeric_pose_matched'],'q3':x['solution']['q_rad'][2]} for x in candidates],
 'elapsed_s':report['elapsed_s']},ensure_ascii=False))
