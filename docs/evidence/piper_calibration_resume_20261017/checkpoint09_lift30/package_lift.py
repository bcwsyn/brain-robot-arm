"""Offline provenance packaging for the authorized manual-grip lift test."""
import hashlib, json, math, shutil, sqlite3, sys, tarfile
from pathlib import Path
import numpy as np
from rclpy.serialization import deserialize_message
from rosidl_runtime_py.utilities import get_message
ROOT=Path(__file__).resolve().parent;REPO=Path('/mnt/hgfs/ub')
DEST=REPO/'docs/evidence/piper_calibration_resume_20261017/checkpoint09_lift30'
sys.path.insert(0,str(REPO/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/test'))
from collect_calibration_sdk import summarize
def load(p):return json.loads(p.read_text())
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def put(p,obj):
    with p.open('x') as f:json.dump(obj,f,indent=2,ensure_ascii=False,allow_nan=False)
def best_window(d):
    s=d['samples'];windows=[]
    for i in range(len(s)):
        for j in range(i+30,len(s)+1):
            part=s[i:j]
            if all(r['fresh_after_passive_connection'] for r in part) and summarize(part)['static_three_seconds_and_thirty_samples']:
                windows.append({'indices':[i,j],'quality':summarize(part)})
    return max(windows,key=lambda w:w['indices'][1]-w['indices'][0]) if windows else None
r=load(ROOT/'execution.json');before=load(ROOT/'sdk_before_escalated.json');after=load(ROOT/'sdk_after.json')
assert r['error'] is None and r['lift_trajectory_completed_original_tolerance'] and r['all_owned_sources_exited']
assert len(r['images'])==10 and r['gripper_commands']==0 and not r['automatic_return']
actual=load(ROOT/'actual_production_SHA_before.json')
afterhash=[]
for row in actual:
    new=sha(Path(row['path']));afterhash.append({'path':row['path'],'sha256':new,'unchanged':new==row['sha256']})
assert all(p['matches'] for p in actual) and all(p['unchanged'] for p in afterhash)
put(ROOT/'actual_production_SHA_after.json',afterhash)
con=sqlite3.connect('file:'+str(ROOT/'motion_bag/motion_bag_0.db3')+'?mode=ro',uri=True)
topics={i:(n,t) for i,n,t in con.execute('SELECT id,name,type FROM topics')}
counts={};gripper_fields=0;openings=[];commands=[];feedback=[];status_errors=set()
for tid,data in con.execute('SELECT topic_id,data FROM messages ORDER BY timestamp'):
    name,kind=topics[tid];counts[name]=counts.get(name,0)+1
    if name in ('/joint_commands','/joint_states_feedback','/arm_status'):
        msg=deserialize_message(data,get_message(kind))
        if name=='/joint_commands':
            gripper_fields+=int('gripper' in msg.name)
            commands.append(dict(zip(msg.name,msg.position)))
        elif name=='/joint_states_feedback':
            values=dict(zip(msg.name,msg.position));feedback.append(values)
            if 'gripper' in values:openings.append(values['gripper'])
        else:
            if hasattr(msg,'err_code'):status_errors.add(int(msg.err_code))
con.close()
assert counts.get('/brain_robot_grasp/arm_trajectory')==1
assert counts.get('/brain_robot_grasp/gripper_command',0)==0 and gripper_fields==0
assert openings and min(openings)==max(openings)==.0366
fresh=[s for s in after['samples'] if s['fresh_after_passive_connection']]
assert fresh and all(fresh[-1]['enabled']) and fresh[-1]['gripper_mm']==36.6
assert fresh[-1]['q_driver_rad']==r['arrived_feedback']['q']
qa=r['start_pose']['orientation'];qb=r['arrived_pose']['orientation']
av=np.array([qa[k] for k in ('x','y','z','w')]);bv=np.array([qb[k] for k in ('x','y','z','w')])
angle=math.degrees(2*math.acos(np.clip(abs(float(np.dot(av,bv))),0,1)))
assessment={'authorization_quote':'允许仅抬升30mm',
 'operator_after_lift_quote':'已离开支撑面，稳定夹住',
 'category':'manual-placement grip, previous original gentle close, now isolated lift validation',
 'not_a_new_autonomous_full_grasp_success':True,'autonomous_full_grasp_successes':0,
 'parent_commit':'485632c','sealed_pre_lift_pair':'checkpoint08_confirmed_pair03',
 'requested_base_translation_m':[0,0,.030],'planned_base_translation_m':r['planned_delta_base_m'],
 'actual_FK_base_translation_m':r['actual_FK_delta_base_m'],'FK_not_independent_metrology':True,
 'actual_model_orientation_change_deg':angle,'gripper_mm_before_and_after':36.6,
 'bag_counts':counts,'joint_commands_with_gripper_field':gripper_fields,
 'arm_status_err_code_values':sorted(status_errors),
 'path_fraction':load(ROOT/'original_cartesian_response.json')['fraction'],
 'planned_points':r['paths'][0]['validation']['points'],'planned_duration_s':r['paths'][0]['duration_s'],
 'unchanged_original_helpers_source':'docs/evidence/piper_board_handeye_20261016/attempt01/run03/executed_sampler.py',
 'existing_Cartesian_service_then_original_trajectory_topic_and_adapter':True,
 'same_geometry_MoveIt_timestamps_slowed_factor':50,
 'original_control_sources_rc':{e['source']:e['exit_code'] for e in r['events'] if 'source' in e},
 'driver_original_cleanup_2s_grace_then_SIGKILL':True,
 'original_control_error':r['error'],'execution_elapsed_s':r['elapsed_s'],'command_wrapper_elapsed_s':62.250261,
 'SDK_first_sandbox_attempt_rc':2,'SDK_first_sandbox_error':load(ROOT/'sdk_before.json')['error'],
 'SDK_first_attempt_no_fresh_hardware_claim':True,
 'SDK_before_escalated_rc':2,'SDK_before_full_quality':before['quality'],'SDK_before_original_static_slice':best_window(before),
 'SDK_after_rc':2,'SDK_after_full_quality':after['quality'],'SDK_after_original_static_slice':best_window(after),
 'last_passive_actual_feedback':fresh[-1],'all_owned_sources_exited':r['all_owned_sources_exited'],
 'camera_images_reviewed':['before_03.png','after_03.png'],
 'physical_lift_claim_basis':'Original RGB witnesses plus operator confirms off support and stable; FK alone insufficient',
 'production_unchanged_paths':len(actual),'readonly_collector_hashes_separate_from_production_hashes':True,
 'no_release_return_hardware_disable_reset_USB_CAN_recovery_or_TF_change':True,
 'cube_position_changed_after_sealed_pair':True,'postlift_frames_not_calibration_pair':True,
 'training_A_good_count':2,'training_required':5,'independent_heldout_good_count':1,
 'remaining_training_positions':['new_pair04','new_pair05','new_pair06'],
 'next':'No automatic further motion. Cube is held aloft; obtain explicit lowering/support/release scope before preparing next training position.'}
put(ROOT/'assessment.json',assessment)
DEST.mkdir(exist_ok=False)
for name in ('assessment.json','execution.json','planning_before_motion.json','original_cartesian_response.json',
             'actual_production_SHA_before.json','actual_production_SHA_after.json','run_authorized_lift.py','package_lift.py'):
    shutil.copyfile(ROOT/name,DEST/name)
for p in sorted(ROOT.glob('before_*.png'))+sorted(ROOT.glob('after_*.png')):shutil.copyfile(p,DEST/p.name)
members=[p for p in sorted(ROOT.rglob('*')) if p.is_file()]
manifest=[]
with tarfile.open(DEST/'runtime_originals.tar.gz','w:gz') as tar:
    for p in members:
        relative=str(p.relative_to(ROOT));tar.add(p,arcname=relative,recursive=False)
        manifest.append({'path':relative,'bytes':p.stat().st_size,'sha256':sha(p)})
with tarfile.open(DEST/'runtime_originals.tar.gz','r:gz') as tar:
    for row in manifest:
        data=tar.extractfile(row['path']).read();assert len(data)==row['bytes'] and hashlib.sha256(data).hexdigest()==row['sha256']
put(DEST/'runtime_manifest.json',{'member_count':len(manifest),'archive_sha256':sha(DEST/'runtime_originals.tar.gz'),
    'archive_bytes':(DEST/'runtime_originals.tar.gz').stat().st_size,'members':manifest})
print(json.dumps({'archive_members':len(manifest),'archive_bytes':(DEST/'runtime_originals.tar.gz').stat().st_size,
 'bag_counts':counts,'lift_confirmed':True,'actual_delta_m':r['actual_FK_delta_base_m'],
 'SDK_after_static_slice':assessment['SDK_after_original_static_slice'],'production_paths_unchanged':len(actual)},ensure_ascii=False))
