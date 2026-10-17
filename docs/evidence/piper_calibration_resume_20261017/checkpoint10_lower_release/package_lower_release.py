"""Offline evidence for approved reverse-lift lowering and in-place opening."""
import ast,hashlib,json,math,shutil,sqlite3,sys,tarfile
from pathlib import Path
import numpy as np
from rclpy.serialization import deserialize_message
from rosidl_runtime_py.utilities import get_message
ROOT=Path(__file__).resolve().parent;REPO=Path('/mnt/hgfs/ub')
DEST=REPO/'docs/evidence/piper_calibration_resume_20261017/checkpoint10_lower_release'
sys.path.insert(0,str(REPO/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/test'))
from collect_calibration_sdk import summarize
old=REPO/'docs/evidence/piper_calibration_resume_20261017/checkpoint09_lift30'
names={'load','sha','put','best_window'}
defs=[n for n in ast.parse((old/'package_lift.py').read_text()).body if isinstance(n,ast.FunctionDef) and n.name in names]
assert len(defs)==len(names)
exec(compile(ast.fix_missing_locations(ast.Module(body=defs,type_ignores=[])),'<unchanged original archive helpers>','exec'),globals())
r=load(ROOT/'execution.json');before=load(ROOT/'sdk_before.json');after=load(ROOT/'sdk_after.json');prior=load(old/'execution.json')
assert r['error'] is None and r['lowered_and_released'] and r['all_owned_sources_exited']
assert len(r['images'])==10 and r['gripper_commands']==1 and not r['automatic_return']
assert r['original_gripper_effort_nm']==.5
forward=prior['paths'][0]['trajectory']['points'];reverse=r['paths'][0]['trajectory']['points']
reverse_error=max(abs(x-y) for a,b in zip(forward,reversed(reverse)) for x,y in zip(a['positions'],b['positions']))
assert len(forward)==len(reverse)==9 and reverse_error==0
assert all(p['valid'] for p in r['reversed_each_point_validity'])
actual=load(old/'actual_production_SHA_after.json');afterhash=[]
for row in actual:
    new=sha(Path(row['path']));afterhash.append({'path':row['path'],'sha256':new,'unchanged':new==row['sha256']})
assert all(p['unchanged'] for p in afterhash)
put(ROOT/'actual_production_SHA_after.json',afterhash)
con=sqlite3.connect('file:'+str(ROOT/'motion_bag/motion_bag_0.db3')+'?mode=ro',uri=True)
topics={i:(n,t) for i,n,t in con.execute('SELECT id,name,type FROM topics')}
counts={};gripper_fields=0;gripper_targets=[];gripper_efforts=[];openings=[];status_errors=set()
for tid,data in con.execute('SELECT topic_id,data FROM messages ORDER BY timestamp'):
    name,kind=topics[tid];counts[name]=counts.get(name,0)+1
    if name in ('/joint_commands','/joint_states_feedback','/arm_status'):
        msg=deserialize_message(data,get_message(kind))
        if name=='/joint_commands' and 'gripper' in msg.name:
            gripper_fields+=1;i=list(msg.name).index('gripper');gripper_targets.append(msg.position[i])
            if len(msg.effort)>i:gripper_efforts.append(msg.effort[i])
        elif name=='/joint_states_feedback':
            values=dict(zip(msg.name,msg.position))
            if 'gripper' in values:openings.append(values['gripper'])
        elif name=='/arm_status' and hasattr(msg,'err_code'):status_errors.add(int(msg.err_code))
con.close()
assert counts.get('/brain_robot_grasp/arm_trajectory')==1
assert counts.get('/brain_robot_grasp/gripper_command')==1 and 0<gripper_fields<=80
assert min(gripper_targets)==max(gripper_targets)==.1
assert min(gripper_efforts)==max(gripper_efforts)==.5
fresh=[s for s in after['samples'] if s['fresh_after_passive_connection']]
assert fresh and all(fresh[-1]['enabled']) and abs(fresh[-1]['gripper_mm']-100)<=3
assert fresh[-1]['q_driver_rad']==r['released_feedback']['q']
to_start=(np.array([r['arrived_pose']['position'][k] for k in ('x','y','z')])-
          np.array([prior['start_pose']['position'][k] for k in ('x','y','z')]))
assessment={'authorization_quote':'允许原路径下放并原位张爪','parent_commit':'3821652',
 'previous_goal_turn_classification':'progress: actual30mm lift and operator-confirmed object off support',
 'current_goal_turn_classification':'progress: exact reverse path executed and100mm in-place release verified',
 'original_reverse_path_max_joint_difference_rad':reverse_error,'reverse_points':len(reverse),
 'all_reversed_points_original_MoveIt_valid':True,'duration_s':r['paths'][0]['duration_s'],
 'actual_lower_FK_delta_base_m':r['actual_FK_delta_base_m'],'actual_FK_error_from_pre_lift_position_m':to_start.tolist(),
 'FK_not_independent_support_contact_metrology':True,
 'original_feedback_tolerance_and_settled_before_opening_passed':True,
 'opened_actual_mm':r['released_feedback']['gap_m']*1000,'one100mm_request_after_lowering':True,
 'gripper_effort_Nm':.5,'bag_counts':counts,'bounded_gripper_joint_frames':gripper_fields,
 'opening_feedback_range_mm':[min(openings)*1000,max(openings)*1000],
 'arm_status_err_code_values':sorted(status_errors),
 'execution_elapsed_s':r['elapsed_s'],'wrapper_elapsed_s':62.147398,'wrapper_rc':0,
 'all_owned_sources_exited':r['all_owned_sources_exited'],
 'original_sources_exit_codes':{e['source']:e['exit_code'] for e in r['events'] if 'source' in e},
 'SDK_before_rc':0,'SDK_before_quality':before['quality'],'SDK_before_original_static_slice':best_window(before),
 'SDK_after_rc':2,'SDK_after_quality':after['quality'],'SDK_after_original_static_slice':best_window(after),
 'last_passive_actual_feedback':fresh[-1],
 'after_RGB_reviewed':'after_03.png; open fingers and cube remaining on checkerboard',
 'no_new_grasp_search_observation_return_hardware_disable_reset_USB_CAN_recovery_or_production_change':True,
 'production_paths_unchanged':len(afterhash),'prelift_pair03_data_preserved':True,
 'postlift_data_not_paired_with_old_A':True,'training_A_good_count':2,'training_required':5,
 'independent_heldout07_good_count':1,'autonomous_full_grasp_successes':0,
 'next_manual_step_requested':'new_pair04 new cube position; supported manual teach placement, no hard dragging enabled joints; placement/contact/table facts pending',
 'actual_manual_placement_not_yet_confirmed':True,'no_automatic_continuation':True}
put(ROOT/'assessment.json',assessment)
DEST.mkdir(exist_ok=False)
for name in ('assessment.json','execution.json','planning_before_motion.json','production_SHA_before.json',
             'production_SHA_after.json','actual_production_SHA_after.json','run_authorized_lower_release.py','package_lower_release.py'):
    shutil.copyfile(ROOT/name,DEST/name)
for p in sorted(ROOT.glob('before_*.png'))+sorted(ROOT.glob('after_*.png')):shutil.copyfile(p,DEST/p.name)
members=[p for p in sorted(ROOT.rglob('*')) if p.is_file()];manifest=[]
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
 'lowered_and_opened_mm':assessment['opened_actual_mm'],'bag_counts':counts,'gripper_frames':gripper_fields,
 'after_sdk_static_slice':assessment['SDK_after_original_static_slice'],'q_after':fresh[-1]['q_mdeg'],
 'all_original_source_rc':assessment['original_sources_exit_codes']},ensure_ascii=False))
