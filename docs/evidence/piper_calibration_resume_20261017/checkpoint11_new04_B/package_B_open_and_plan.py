"""Offline new_pair04 B provenance, explicit release, isolated J4 diagnosis."""
import ast,hashlib,json,shutil,sqlite3,sys,tarfile
from pathlib import Path
import numpy as np
from rclpy.serialization import deserialize_message
from rosidl_runtime_py.utilities import get_message
ROOT=Path(__file__).resolve().parent;REPO=Path('/mnt/hgfs/ub')
OPEN=Path('/home/johnwick/brain_robot_logs/new_pair04_open_only_20261017.oXGtg6')
PLAN=Path('/home/johnwick/brain_robot_logs/new_pair04_J4_readonly_20261017.bCQzqK')
DEST=REPO/'docs/evidence/piper_calibration_resume_20261017/checkpoint11_new04_B'
sys.path.insert(0,str(REPO/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/test'))
from collect_calibration_sdk import summarize
from export_calibration_bundle import verify_bundle
names={'load','sha','put','best_window'}
prior=REPO/'docs/evidence/piper_calibration_resume_20261017/checkpoint09_lift30/package_lift.py'
defs=[n for n in ast.parse(prior.read_text()).body if isinstance(n,ast.FunctionDef) and n.name in names]
exec(compile(ast.fix_missing_locations(ast.Module(body=defs,type_ignores=[])),'<unchanged original archive helpers>','exec'),globals())
b=ROOT/'B_capture';e=load(b/'execution.json');sdk=load(b/'sdk.json');review=load(b/'portable/depth_review.json')
o=load(OPEN/'open_only/execution.json');p0=load(PLAN/'planning_only.json');p1=load(PLAN/'inward_diagnostic_profile/planning_only.json')
assert e['error'] is None and e['saved_frames']==5 and e['capture_rc']==0 and e['factory_rc']==0
assert e['all_owned_sources_exited'] and e['within_35s_camera_bound']
assert e['original_static_slice']['quality']['static_three_seconds_and_thirty_samples']
assert e['current_B_contact_confirmed'] and not e['same_point_with_future_A_confirmed']
verify_bundle(b/'portable',load(b/'portable/manifest.json'))
q=e['actual_pre_sample']['q_driver_rad']
assert all(np.array_equal(row['actual_q_rad'],q) for row in review['frames']) and not any(review['joint_spread_rad'])
assert o['opened'] and o['error'] is None and o['all_owned_sources_exited']
assert all(x==0 for x in o['final_q_delta_rad']) and o['final_measured']['gripper_mm']==99.4
assert p0['MoveIt_error_code'] if 'MoveIt_error_code' in p0 else p0['error']=="RuntimeError('J4_inward_snapshot_only plan failed -17')"
assert p1['error'] is None and p1['MoveIt_error_code']==1 and not p1['original_task_admission_passed']
assert p1['points']==82 and p1['max_other_axis_deviation_rad']==0 and p1['J4_max_outward_step_rad']<0
assert p0['all_owned_sources_exited'] and p1['all_owned_sources_exited']
baseline=load(ROOT/'production_SHA_before.json');after={p:sha(Path(p)) for p in baseline};assert after==baseline
put(ROOT/'production_SHA_after.json',after)
def bag_review(db):
    con=sqlite3.connect('file:'+str(db)+'?mode=ro',uri=True)
    topics={i:(n,t) for i,n,t in con.execute('SELECT id,name,type FROM topics')};counts={};qs=[];cmds=[];openings=[];states=[];errors=set()
    for tid,data in con.execute('SELECT topic_id,data FROM messages ORDER BY timestamp'):
        n,t=topics[tid];counts[n]=counts.get(n,0)+1
        if n in ('/joint_commands','/joint_states_feedback','/brain_robot_grasp/state','/arm_status'):
            m=deserialize_message(data,get_message(t))
            if n=='/brain_robot_grasp/state':states.append(m.data)
            elif n=='/arm_status':errors.add(int(m.err_code))
            else:
                v=dict(zip(m.name,m.position));ordered=[v['joint'+str(i)] for i in range(1,7)]
                (cmds if n=='/joint_commands' else qs).append(ordered)
                if n=='/joint_states_feedback':openings.append(v['gripper'])
    con.close()
    return {'counts':counts,'states':states,'arm_status_err_codes':sorted(errors),
       'feedback_q_ptp_rad':np.ptp(qs,axis=0).tolist() if qs else None,
       'command_q_ptp_rad':np.ptp(cmds,axis=0).tolist() if cmds else None,
       'feedback_J4_range_rad':[float(np.min(np.asarray(qs)[:,3])),float(np.max(np.asarray(qs)[:,3]))] if qs else None,
       'command_J4_range_rad':[float(np.min(np.asarray(cmds)[:,3])),float(np.max(np.asarray(cmds)[:,3]))] if cmds else None,
       'gripper_feedback_range_mm':[min(openings)*1000,max(openings)*1000] if openings else None}
closebag=bag_review(ROOT/'gripper_witness_bag/gripper_witness_bag_0.db3')
openbag=bag_review(OPEN/'open_only/open_witness_bag/open_witness_bag_0.db3')
assert closebag['counts'].get('/brain_robot_grasp/arm_trajectory',0)==0
assert 'P4_GRIPPER_TEST_CONTACT_CANDIDATE_NO_LIFT' in closebag['states']
assert closebag['command_J4_range_rad'][0]>.8
assert openbag['counts'].get('/brain_robot_grasp/arm_trajectory',0)==0
assert openbag['counts'].get('/brain_robot_grasp/gripper_command')==1
facts={'pair_id':'new_pair04','capture_order':'B_before_future_A',
 'placement_quote':'已摆好，尚未夹紧，方块贴桌',
 'postclose_contact_quote':'已实际夹紧，仍贴桌，未被带动或重摆',
 'open_then_manual_handoff_authorization':'允许先张爪，我随后托稳手动复位',
 'manual_reset_completion_not_reported':True,
 'latest_question':'复位是要到什么位置？不能你自己用代码复位吗',
 'A_capture_present':False,'future_A_same_point_confirmation_pending':True,
 'not_paired_with_old_failed_new04_A':True}
put(ROOT/'operator_facts.json',facts)
assessment={'parent_commit':'83ba4f3','pair_id':'new_pair04','B_complete_contact_confirmed':True,
 'A_missing':True,'old_failed_A_B_not_reused':True,'nominal_cube_edge_mm':29,'caliper_verified':False,
 'original_entry_rc':1,'original_entry_elapsed_s':107.845347,
 'original_contact_candidate_rc1_preserved_not_no_closure':True,'stop_servo_ack_rc0':True,
 'full_open_then_original_gentle_close':True,'gentle_effort_Nm':.5,
 'grip_B_actual_q_driver_rad':q,'grip_B_actual_opening_mm':e['actual_pre_sample']['gripper_mm'],
 'T_base_tool_grip_actual':review['frames'][0]['T_base_tool'],'gripper_cube_center_offset_unknown':True,
 'urdf_sha256':review['urdf_sha256'],'B_original_RGBD_frames':5,'B_portable_files':19,
 'B_camera_elapsed_s':e['camera_elapsed_s'],'B_wrapper_elapsed_s':23.812132,
 'B_SDK_original_rc':e['SDK_full_window_rc'],'B_SDK_quality':sdk['quality'],'B_original_static_slice':e['original_static_slice'],
 'B_source_verification_passed':True,'B_generic_preview_and_future_pairing_flags_preserved':True,
 'B_native_target_depth_not_A_quality_gate':True,'B_raw_depth_unfilled':True,
 'gripper_close_bag':closebag,'small_actual_arm_settling_not_claimed_zero':True,
 'existing_outside_feedback_hold_used_no_clipping_J4_to_bound':True,
 'original_entry_old_echo_marker5_reused_same_ifindex9':True,
 'original_entry_CAN_log_excerpt':'复用已处于1Mbps/0.75且RX持续增长的can0',
 'original_driver_startup_gap_s':.07,'new_CAN_recovery_performed':False,
 'open_authorized_after_B':True,'open_only_wrapper_rc':0,'open_only_elapsed_s':28.502696,
 'open_actual_mm':99.4,'open_six_joint_change_rad':o['final_q_delta_rad'],
 'open_bag':openbag,'open_original_static_window':o['original_static_window'],
 'open_sdk_rcs':{x['sdk']:x['returncode'] for x in o['events'] if 'sdk' in x},
 'open_sdk_last_quality':load(OPEN/'open_only/sdk_after_open.json')['quality'],
 'open_sdk_last_static_slice':best_window(load(OPEN/'open_only/sdk_after_open.json')),
 'all_B_and_open_owned_sources_exited':True,
 'planning_original_profile_error':p0['error'],'planning_original_profile_wrapper_rc':2,
 'planning_log_cause':'start state joints outside their position limits: joint4',
 'planning_model_URDF_J4_limits':p0['URDF_J4_limit'],'production_J4_task_limits':[-.8,.8],
 'diagnostic_private_only_planner_J4_upper':1.01,'diagnostic_MoveIt_error_code':p1['MoveIt_error_code'],
 'diagnostic_points':p1['points'],'diagnostic_other_axes_max_delta_rad':p1['max_other_axis_deviation_rad'],
 'diagnostic_J4_range_rad':p1['J4_range_rad'],'diagnostic_max_outward_step_rad':p1['J4_max_outward_step_rad'],
 'original_task_admission_still_rejected':p1['original_admission_rejection'],
 'planning_domain':78,'planning_no_CAN_no_execution_client_or_publisher':True,
 'planning_parent_rcs':[2,0],
 'planning_child_shutdown_minus11_preserved':[('exit code -11' in (base/'isolated_original_nodes.log').read_text()) for base in (PLAN,PLAN/'inward_diagnostic_profile')],
 'no_physical_J4_recovery_or_observation_return_executed':True,
 'no_production_code_limits_TF_TCP_or_approach_change':True,'production_paths_unchanged':len(after),
 'next_pending_approval':'default-off one-shot J4 inward recovery only; ordinary limits unchanged; no implementation or execution yet',
 'manual_reset_not_required_whole_arm_user_advised_hold_current_pose':True,
 'training_A_good_count':2,'independent_heldout07_good_count':1,'remaining_training_A_ids':['new_pair04','new_pair05','new_pair06'],
 'autonomous_full_grasp_successes':0,'calibration_fit_performed':False,'heldout_used_for_selection':False}
put(ROOT/'assessment.json',assessment)
DEST.mkdir(exist_ok=False);shutil.copytree(b/'portable',DEST/'B_portable')
for n in ['assessment.json','operator_facts.json','production_SHA_before.json','production_SHA_after.json','package_B_open_and_plan.py']:
    shutil.copyfile(ROOT/n,DEST/n)
for name,src in [('original_planning_only.json',PLAN/'planning_only.json'),('diagnostic_planning_only.json',PLAN/'inward_diagnostic_profile/planning_only.json'),('original_entry.log.txt',ROOT/'original_entry.log.txt')]:shutil.copyfile(src,DEST/name)
members=[]
for prefix,base in [('B_preparation',ROOT),('authorized_open',OPEN),('isolated_planning',PLAN)]:
    for p in sorted(base.rglob('*')):
        if p.is_file():members.append((prefix+'/'+str(p.relative_to(base)),p))
manifest=[]
with tarfile.open(DEST/'runtime_originals.tar.gz','w:gz') as tar:
    for relative,p in members:
        tar.add(p,arcname=relative,recursive=False);manifest.append({'path':relative,'bytes':p.stat().st_size,'sha256':sha(p)})
with tarfile.open(DEST/'runtime_originals.tar.gz','r:gz') as tar:
    for row in manifest:
        data=tar.extractfile(row['path']).read();assert len(data)==row['bytes'] and hashlib.sha256(data).hexdigest()==row['sha256']
put(DEST/'runtime_manifest.json',{'members':manifest,'member_count':len(manifest),
 'archive_bytes':(DEST/'runtime_originals.tar.gz').stat().st_size,'archive_sha256':sha(DEST/'runtime_originals.tar.gz')})
print(json.dumps({'B_verified':True,'B_q':q,'B_opening_mm':assessment['grip_B_actual_opening_mm'],
 'open_actual_mm':99.4,'archive_members':len(manifest),'archive_bytes':(DEST/'runtime_originals.tar.gz').stat().st_size,
 'open_q_change':o['final_q_delta_rad'],'open_sdk_static_slice':assessment['open_sdk_last_static_slice'],
 'planning_82_monotone_points_not_executed':True,'production_paths_unchanged':len(after)},ensure_ascii=False))
