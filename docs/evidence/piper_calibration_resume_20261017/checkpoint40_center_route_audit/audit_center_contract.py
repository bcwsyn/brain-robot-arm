#!/usr/bin/env python3
"""Bounded offline contract audit: existing AUTO1 recordings and centre helper only."""
import argparse
import ast
import hashlib
import json
import math
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--repo',type=Path,default=Path('/mnt/hgfs/ub'))
parser.add_argument('--raw',type=Path,required=True)
parser.add_argument('--output',type=Path,required=True)
args=parser.parse_args()
if args.output.exists():
    parser.error('Refusing to overwrite an earlier audit')
repo=args.repo
training_path=repo/'docs/evidence/piper_calibration_resume_20261017/checkpoint24_jaw_reference_review/training_reference_review.json'
training=json.loads(training_path.read_text())
digest=lambda p:hashlib.sha256(p.read_bytes()).hexdigest()
for item in training['source_files_SHA256'].values():
    assert digest(repo/item['path'])==item['sha256'],item['path']
refs=[{k:r[k] for k in ['pair_id','implied_cube_center_tool_m','raw_good_frames']}
      for r in training['records']]
assert len(refs)==2
separation=math.dist(*(r['implied_cube_center_tool_m'] for r in refs))
bound=separation/2
assert bound>.010

frames_path=args.raw/'physical_run01/capture/frames.jsonl'
rows=[json.loads(line) for line in frames_path.open()]
rgb=[r for r in rows if r['kind']=='rgb']
paired=[r for r in rgb if 'depth_path' in r]
capture_files=list((args.raw/'physical_run01/capture').iterdir())
info_files=[p.name for p in capture_files if p.suffix in ['.json','.yaml','.yml']]
assert not info_files
assert all('latest_feedback_not_image_time' in r for r in rgb)
assert all('images' not in r and 'q_rad' not in r for r in rgb)

launch=repo/'brain_robot_arm/piper_ws/src/brain_robot_ball_pick/launch/cube_visual_search.launch.py'
launch_text=launch.read_text()
function=next(n for n in ast.parse(launch_text).body if isinstance(n,ast.FunctionDef) and n.name=='_p4_overrides')
# Isolate exactly the original helper, not the ROS launch module. Loader returns
# an explicitly synthetic dictionary: no file/device/controller is opened.
synthetic={'schema':'p4_cube_center_v1','target_kind':'cube_center','frame_id':'base_link',
    'center_base_m':[.2,.1,.3],'cube_edge_m':.029,'provenance':'SYNTHETIC_OFFLINE_ONLY',
    'grasp_center_tool_m':[.02,-.01,.13],'grasp_reference_provenance':'SYNTHETIC_NOT_CALIBRATED'}
namespace={'math':math,'_load_yaml':lambda path:synthetic}
exec(compile(ast.Module(body=[function],type_ignores=[]),str(launch),'exec'),namespace)
disabled=namespace['_p4_overrides']({})
enabled=namespace['_p4_overrides']({'BRAIN_ROBOT_P4_OPEN_LOOP':'1',
    'BRAIN_ROBOT_P4_TARGET_CONFIG':'SYNTHETIC_NO_FILE'})
assert disabled==({}, {})
assert enabled[0]['stop_after_observe'] is True
assert enabled[1]['auto_release_after_lift'] is False
assert enabled[1]['p4_plan_only'] is True
assert enabled[1]['p4_target_kind']=='cube_center'
executor=repo/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/src/grasp_lift_executor.cpp'
assert 'if (!simulation_only_ && !p4_open_loop_enabled_ &&\n      fresh_jaw_capture_required_ && !FreshFaceInsideJaws())' in executor.read_text()
report={
    'baseline_commit':'0898bba','production_changes':0,'devices_opened':0,
    'same_scope_as':'checkpoint40 centre semantics audit; no proposed change implemented',
    'capture_reuse':{
        'RGB_saved':len(rgb),'RGB_with_near_depth':len(paired),
        'CameraInfo_JSON_YAML_files_in_capture':info_files,
        'capture_record_kinds':sorted(set(r['kind'] for r in rows)),
        'joint_metadata_label':'latest_feedback_not_image_time',
        'existing_formal_estimator_input_complete':False,
        'images_usable_for_diagnosis':True,
        'not_a_claim_that_the_images_can_never_be_recovered':True,
        'reason':'The lightweight motion recorder did not save CameraInfo or exact per-image TF/joint pairing required by the existing formal capture contract; do not fill these with historic/default metadata.',
    },
    'tool_reference_consistency':{
        'source_sha256':digest(training_path),'original_source_SHA_checks_pass':True,
        'records':refs,'candidate_separation_mm':separation*1000,
        'conditional_minimax_reference_residual_lower_bound_mm':bound*1000,
        'proof':'For fixed candidate points a,b and any common c, distance(a,b)<=distance(a,c)+distance(c,b)<=2*max_distance. Thus max_distance>=distance(a,b)/2.',
        'limitations':'This is conditional candidate consistency, NOT physical absolute error, NOT the heldout error, and NOT a proof that the requested heldout target is impossible. No reference mean adopted, no model fitted, no heldout used.',
        'qualified_training_pairs':2,'required_training_pairs':5,
        'independent_heldout_pair_retained':'07','actual_capture_reference_accepted':False,
    },
    'original_P4_helper_probe':{
        'method':'AST-extracted original function; explicit synthetic centre dictionary; no ROS import or target file/device access',
        'disabled_result':disabled,'synthetic_center_result':enabled,
        'assertions':6,'returncode':0,
        'changes_full_cycle':'P4 stops observation, defaults plan-only, disables auto release, and bypasses normal FreshFaceInsideJaws in FinishGraspAndLift',
        'not_authorized_solution':'Do not flip P4 to claim the normal AUTO1 centre integration complete.',
    },
    'required_single_center_contract':[
        'Measured complete face + outward normal + nominal/validated edge -> C = face_center - outward_normal*edge/2; preserve image timestamp, frame, input provenance and quality.',
        'C is the immutable cube geometric/volume centre; keep visible surface points and image contour centroids explicitly distinct.',
        'Plan pose with actual tool-local capture reference c_G using t=C-R*c_G; do not append old surface insertion or another half edge.',
        'Use the SAME C and c_G through planning, fresh final two-jaw capture checks and gentle closure; retain identity, exact TF, feedback, limits/collision and original torque.',
        'Keep original AUTO1 observation/search/release/return workflow; do not substitute isolated P4 candidate tests for full-cycle success.',
        'Missing or unaccepted C/c_G is not silently replaced by a surface point, nominal free fingertip, old snapshot or heldout-fitted value.',
    ],
    'proposal_status':'specific offline-only original-chain centre integration requested; awaiting explicit answer; no deployment or motion before calibration approval',
    'source_SHA256':{
        str(p.relative_to(repo)):digest(p) for p in [launch,executor,
        repo/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/scripts/prepare_p4_center_target.py',
        repo/'brain_robot_arm/piper_ws/src/brain_robot_pick_place/test/estimate_calibration_cube_center.py']},
    'raw_record_SHA256':digest(frames_path),
}
args.output.write_text(json.dumps(report,ensure_ascii=False,indent=2)+'\n')
print(json.dumps({'paired_saved_images':len(paired),'formal_input_complete':False,
    'conditional_reference_bound_mm':bound*1000,'P4_contract_assertions':6,
    'production_changes':0,'proposal_status':report['proposal_status']},ensure_ascii=False))
