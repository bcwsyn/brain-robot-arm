"""Offline confirmed new_pair03 A/B provenance; no fit, ROS or controls."""
import hashlib,json,shutil,subprocess,sys,tarfile,time
from pathlib import Path
import numpy as np
ROOT=Path(__file__).resolve().parent
REPO=Path('/mnt/hgfs/ub')
DEST=REPO/'docs/evidence/piper_calibration_resume_20261017/checkpoint08_confirmed_pair03'
A=REPO/'docs/evidence/piper_calibration_resume_20261017/checkpoint01'
AR=REPO/'docs/evidence/piper_calibration_resume_20261017/checkpoint02/report.json'
B=ROOT/'B_capture'
sys.path.insert(0,str(REPO/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/test'))
from export_calibration_bundle import verify_bundle
def load(p):return json.loads(p.read_text())
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def put(p,v):p.write_text(json.dumps(v,indent=2,ensure_ascii=False,allow_nan=False)+'\n')
e=load(B/'execution.json');sdk=load(B/'sdk.json');review=load(B/'portable/depth_review.json')
assert e['error'] is None and e['saved_frames']==5 and e['capture_rc']==0
assert e['all_owned_sources_exited'] and e['within_35s_camera_bound'] and e['factory_rc']==0
assert e['original_static_slice']['quality']['static_three_seconds_and_thirty_samples']
assert load(B/'source_SHA_before.json')==load(B/'source_SHA_after.json')
for p,h in load(B/'source_SHA_before.json').items():assert sha(Path(p))==h
before=load(B/'can_before.json');after=load(B/'can_after.json')
assert after['rx']>before['after']['rx'] and after['tx']==before['before']['tx']
fresh=[p for p in sdk['samples'] if p['fresh_after_passive_connection']]
assert fresh and not np.ptp([p['q_driver_rad'] for p in fresh],axis=0).any()
q=fresh[-1]['q_driver_rad']
assert all(row['actual_q_rad']==q for row in review['frames'])
assert not any(review['joint_spread_rad'])
verify_bundle(B/'portable',load(B/'portable/manifest.json'))
verify_bundle(A/'portable_good20',load(A/'portable_good20/manifest.json'))
acal=load(A/'portable_good20/calibration.json');bcal=load(B/'portable/calibration.json')
assert acal==bcal
ar=load(AR);assert ar['generated_model_sha256']==review['urdf_sha256']
assert len(ar['points'])==20 and all(p['q_driver_rad']==ar['points'][0]['q_driver_rad'] for p in ar['points'])
assert all(np.array_equal(p['T_base_tool_observe_from_actual_q'],ar['points'][0]['T_base_tool_observe_from_actual_q']) for p in ar['points'])
assert all(np.array_equal(p['T_base_tool'],review['frames'][0]['T_base_tool']) for p in review['frames'])
freeze=load(A/'calibration_checkpoint.json');deployment=load(ROOT/'deployment.json')
new_start=sha(REPO/'brain_robot_arm/scripts/start_brain_robot_cube_real.sh')
for item in freeze['production_freeze_checks']['checks']:
    c=Path(item['canonical']);a=Path(item['active']);expected=item.get('unchanged_sha256',item.get('unchanged_this_turn_sha256'))
    assert sha(c)==sha(a)
    if c==REPO/'brain_robot_arm/scripts/start_brain_robot_cube_real.sh':assert sha(c)==new_start
    else:assert sha(c)==expected
assert sha(Path('/home/johnwick/piper_ws/build/brain_robot_pick_place/grasp_lift_executor'))==freeze['active_binary_sha256']
DEST.mkdir(exist_ok=False)
shutil.copytree(B/'portable',DEST/'B_portable')
confirmation={'pair_id':'new_pair03','role':'fit','acquisition_order':'A_then_B',
 'recorded_epoch':time.time(),'placement_quote':'已摆好，但尚未夹紧',
 'contact_and_same_point_quote':'已实际夹紧，仍贴桌且始终原位',
 'question_context':'After actual slow-close, relative to this new A: physical grip, on table, not moved/replaced',
 'same_point_confirmed':True,'actual_contact_confirmed':True,'still_on_table_confirmed':True,
 'SDK_alone_does_not_verify_physical_contact':True,'no_release_after_this_B_requested':True}
put(DEST/'operator_confirmation.json',confirmation)
d=np.median([p['camera_center_depth_candidate_m'] for p in ar['points']],axis=0)
r=np.asarray(acal['depth_to_color']['R_row_major']).reshape(3,3);t=np.asarray(acal['depth_to_color']['t_m'])
pair={'pair_id':'new_pair03','role':'fit','supersedes_old_failed_A_only_with_new_matching_B':True,
 'A_evidence':'docs/evidence/piper_calibration_resume_20261017/checkpoint01',
 'A_git_commit':'f549f38','A_manifest_sha256':sha(A/'portable_good20/manifest.json'),
 'A_quality_sha256':sha(A/'quality_all60/report.json'),'A_coordinate_report_sha256':sha(AR),
 'A_raw_frames':60,'A_original_good_top_frames':60,'A_selected_frames':20,
 'B_evidence':'docs/evidence/piper_calibration_resume_20261017/checkpoint08_confirmed_pair03/B_portable',
 'B_manifest_sha256':sha(B/'portable/manifest.json'),'B_raw_frames':5,
 'same_factory_values_and_serial':True,'urdf_sha256':review['urdf_sha256'],
 'T_base_gripper_base_observe_from_actual_q':ar['points'][0]['T_base_tool_observe_from_actual_q'],
 'T_base_gripper_base_grip_from_actual_q':review['frames'][0]['T_base_tool'],
 'A_q_driver_rad':ar['points'][0]['q_driver_rad'],'B_q_driver_rad':q,
 'camera_center_depth_componentwise_median_candidate_m':d.tolist(),
 'same_candidate_in_color_optical_m':(r@d+t).tolist(),
 'frame_contract':'D optical and C optical both explicit; current fitter accepts D. No repeated D-to-C.',
 'center_definition':'29mm nominal cube; observed top plane/square center minus half-edge along outward normal, not visible surface',
 'nominal_edge_mm':29,'caliper_verified':False,
 'physical_same_point_contact_and_on_table_confirmed':True,
 'gripper_base_cube_center_offset_m':None,'tool_point_to_be_estimated_jointly_after_full_cohort':True,
 'no_claim_of_release_after_B':True,'raw_pair_complete':True,
 'formal_calibration_approved':False,'fit_performed':False,'production_TF_modified':False,
 'old_B_used':False,'heldout_used_for_fit_or_selection':False}
put(DEST/'paired_sources.json',pair)
rows=json.loads(json.dumps(freeze['rows']))
for row in rows:
    if row['pair_id']=='new_pair03':
        row.update(current_source=pair['A_evidence']+'/quality_all60/report.json',original_good_top_frames=60,
                   original_raw_A_frames=60,new_matching_B_source=pair['B_evidence'],
                   same_point_contact_confirmed=True,raw_pair_complete=True,
                   superseded_old_A_source=row['current_source'],formal_pair_approved=False)
good=sum(row['role']=='fit' and row['original_good_top_frames']>=20 for row in rows)
assert good==2
put(DEST/'cohort_overlay.json',{'source_checkpoint_sha256':sha(A/'calibration_checkpoint.json'),
 'rows':rows,'training_qualified_A':good,'training_required':5,'heldout_qualified_A':1,'heldout_required':1,
 'missing_training_ids':['new_pair04','new_pair05','new_pair06'],'new03_raw_pair_complete':True,
 'not_six_accepted_calibration_pairs':True,'fit_performed':False,'production_TF_modified':False,
 'old_reports_and_bad_frames_preserved_not_rewritten':True})
assessment={'epoch':time.time(),'parent_commit':'da6c27e','authorization_quote':'同意这个局部修改并重试',
 'approved_stop_ack_only_deployed_sha256':new_start,'tests':deployment['tests'],'bash_syntax_passed':True,
 'original_entry_rc':1,'original_entry_elapsed_s':108.968629,'stop_servo_cli_rc':0,
 'stop_servo_response_success':True,'terminal_state':'P4_GRIPPER_TEST_CONTACT_CANDIDATE_NO_LIFT',
 'rc1_is_original_contact_candidate_exit_not_no_closure_or_grasp_success':True,
 'actual_opening_before_mm':99.4,'actual_opening_after_mm':fresh[-1]['gripper_mm'],
 'actual_width_not_caliper_verified':True,'new_arm_trajectory_or_lift_or_DisableArm':False,
 'B_capture_rc':0,'B_capture_wrapper_elapsed_s':26.273652,'B_camera_elapsed_s':e['camera_elapsed_s'],
 'B_original_SDK_rc':e['SDK_full_window_rc'],'B_SDK_quality':sdk['quality'],
 'B_original_static_slice':e['original_static_slice'],'B_RAW_RGBD_frames':5,
 'B_feedback_last_fresh':fresh[-1],'B_window_TX_delta':after['tx']-before['before']['tx'],
 'B_window_RX_delta':after['rx']-before['before']['rx'],'B_all_sources_exited':True,
 'raw_pair_complete':True,'operator_confirmation_file':'operator_confirmation.json',
 'only_approved_start_ack_changed_others_frozen':True,'active_binary_sha256':freeze['active_binary_sha256'],
 'physical_autonomous_grasp_successes':0,'no_calibration_fit_deployment_or_absolute_accuracy_claim':True,
 'next':'Only offline pair/cohort review now. Three training positions remain. Any opening/return needs next scoped motion authorization; do not automatically release or move this confirmed B.'}
put(DEST/'assessment.json',assessment)
for name in ('junit.xml','tests.log','deployment.json','original_entry_retry.log'):
    shutil.copyfile(ROOT/name,DEST/(name+'.txt' if name.endswith('.log') else name))
patch=subprocess.check_output(['git','diff','--','brain_robot_arm/scripts/start_brain_robot_cube_real.sh',
 'brain_robot_arm/piper_ws/src/brain_robot_pick_place/test/test_p4_gripper_only.py'],cwd=REPO)
(ROOT/'approved_change.patch').write_bytes(patch)
files=[]
for p in sorted(ROOT.rglob('*')):
    if not p.is_file() or '__pycache__' in p.parts or p.suffix in ('.pyc','.o'):continue
    if p.read_bytes()[:4]==b'\x7fELF':continue
    files.append(p)
assert sum(p.stat().st_size for p in files)<64<<20
entries=[];archive=DEST/'runtime_originals.tar.gz'
with tarfile.open(archive,'w:gz') as tar:
    for p in files:
        rel=p.relative_to(ROOT).as_posix();tar.add(p,arcname=rel,recursive=False)
        entries.append({'path':rel,'bytes':p.stat().st_size,'sha256':sha(p)})
with tarfile.open(archive) as tar:
    for row in entries:assert hashlib.sha256(tar.extractfile(row['path']).read()).hexdigest()==row['sha256']
put(DEST/'runtime_manifest.json',{'count':len(entries),'files':entries,'archive_bytes':archive.stat().st_size,
 'archive_sha256':sha(archive),'all_members_verified':True,'raw_deleted':False})
shutil.copyfile(Path(__file__),DEST/'package_confirmed_pair.py')
print(json.dumps({'evidence':str(DEST),'members':len(entries),'archive_bytes':archive.stat().st_size,
 'B_assets':len(load(B/'portable/manifest.json')['files']),'B_TX_delta':assessment['B_window_TX_delta'],
 'raw_pair_complete':True,'training_qualified_A':good,'heldout_qualified_A':1}))
