#!/usr/bin/env python3
"""Offline checkpoint39 capture-depth audit; no ROS, CAN, images, or hardware opened."""
import argparse
import hashlib
import json
import math
import re
import subprocess
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--repo', type=Path, default=Path('/mnt/hgfs/ub'))
parser.add_argument('--raw', type=Path, required=True)
parser.add_argument('--out', type=Path, required=True)
parser.add_argument('--compiled-replay', type=Path, required=True)
args = parser.parse_args()
args.out.mkdir(exist_ok=True)
repo = args.repo
raw = args.raw / 'physical_run01'
source = repo/'brain_robot_arm/piper_ws/src/brain_robot_pick_place'
header = source/'include/brain_robot_pick_place/grasp_geometry.hpp'
executor = source/'src/grasp_lift_executor.cpp'
log = (raw/'logs/visual_stack.log').read_text()
pattern = re.compile(r'JAW_CAPTURE mode=(\S+) source=(\S+) measurement_stamp=([\d.]+) image_stamp=([\d.]+) tf_stamp=([\d.]+) face=\(([^)]+)\) tip_z=([\d.]+) size=([\d.]+) opening=([\d.]+) inside=(true|false)')
captures = []
for m in pattern.finditer(log):
    mode,frame,measurement,image,tf,face,tip,size,opening,inside = m.groups()
    xyz = list(map(float,face.split(',')))
    captures.append({'mode':mode,'source_frame':frame,'measurement_stamp_printed':measurement,
        'image_stamp_printed':image,'tf_stamp_printed':tf,'face_gripper_m':xyz,
        'tip_z_m':float(tip),'cube_size_m':float(size),'opening_m':float(opening),
        'production_pass':inside=='true','surface_ahead_of_tip_mm':(xyz[2]-float(tip))*1000})
accepted = next(c for c in captures if c['production_pass'])
records = [json.loads(x) for x in (raw/'capture/frames.jsonl').open()]
matches = [r for r in records if r['kind']=='rgbd_observation' and
    abs(r['stamp_ns']/1e9-float(accepted['image_stamp_printed'])) < 1e-6]
assert len(matches)==1
fresh = matches[0]

# Reuse an already measured static transform, never query latest TF or create a new one.
pair_root = repo/'docs/evidence/piper_board_handeye_20261016/internal_tf_pair01'
historical = json.loads((pair_root/'live_mount_verification.json').read_text())
edge = next(t for t in historical['samples'][0]['transforms'] if
    t['header']['frame_id']=='gripper_base' and t['child_frame_id']=='camera_depth_optical_frame')
t = edge['transform']
x,y,z,w = [t['rotation'][k] for k in ['x','y','z','w']]
R = [[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w)],
     [2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w)],
     [2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y)]]
cam = [float(fresh['values'][k]) for k in ['x','y','z']]
local = [sum(a*b for a,b in zip(row,cam))+t['translation'][k]
         for row,k in zip(R,['x','y','z'])]
delta = [1000*(a-b) for a,b in zip(local,accepted['face_gripper_m'])]
def digest(p):
    return hashlib.sha256(p.read_bytes()).hexdigest()

deployment = json.loads((args.raw/'deployment_verified.json').read_text())
sha_checks = {}
for path,expected in deployment['checks_SHA256'].items():
    sha_checks[path]={'expected':expected,'actual':digest(Path(path))}
for path,expected in {
    '/home/johnwick/ros2_ws/src/astra_camera/src/ob_camera_node.cpp':'e916a45172dd6fc413a9652b61a438fe20049eda73ea5fbfd26865f5a080969b',
    '/home/johnwick/ros2_ws/install/astra_camera/lib/libastra_camera.so':'7dfeab6f3d61e27355abb5fdeebcde4d84f59c463ac54d23201deab8ac384911'
}.items():
    sha_checks[path]={'expected':expected,'actual':digest(Path(path))}
assert all(v['expected']==v['actual'] for v in sha_checks.values())
assert digest(header)==digest(Path('/home/johnwick/piper_ws/src/brain_robot_pick_place/include/brain_robot_pick_place/grasp_geometry.hpp'))
replay = subprocess.run([str(args.compiled_replay)],capture_output=True,text=True,check=False)
assert replay.returncode==0, replay.stderr
replay_result = json.loads(replay.stdout)
slack_match = re.search(r'double depth_slack = ([0-9.]+)',header.read_text())
assert slack_match and float(slack_match[1])==.008
f = accepted['face_gripper_m']; tip = accepted['tip_z_m']; side=accepted['cube_size_m']; opening=accepted['opening_m']
components = {
    'x_with_original_slack':abs(f[0]) <= side*.5+.008,
    'y_opening_and_original_side_margin':abs(f[1])+side*.5+.002 <= opening*.5,
    'z_lower_original':f[2] >= tip-side-.008,
    'z_upper_original':f[2] <= tip+.008,
    'z_upper_without_forward_slack_diagnostic_only':f[2] <= tip,
    'positive_tip_past_surface_diagnostic_only':tip-f[2] > 0,
}
assert all(components[k] for k in ['x_with_original_slack','y_opening_and_original_side_margin','z_lower_original','z_upper_original'])
assert not components['positive_tip_past_surface_diagnostic_only']
out = {
    'question':'Which target semantics did the actual original AUTO1 trial consume, and why could its old surface gate permit early close?',
    'baseline_commit':'6fd1041','production_changes':0,'hardware_accessed':False,
    'actual_header_replay':replay_result,'actual_header_replay_rc':replay.returncode,
    'source_sha256':{str(p.relative_to(repo)):digest(p) for p in [header,executor,source/'src/cup_detector_node.cpp']},
    'deployment_checks':sha_checks,'original_gate_components':components,'accepted_capture':accepted,
    'unique_capture_images':len(set(c['image_stamp_printed'] for c in captures)),
    'capture_log_records':captures,
    'same_decision_frame_depth_diagnostic':{
        'matching_rule':'unique raw observation within 1 microsecond of log double-seconds; not exact nanosecond equality invented from floating-point printout',
        'raw_stamp_ns':fresh['stamp_ns'],'qualified':fresh['qualified'],
        'original_values':fresh['values'],'historical_static_T_G_depth':edge,
        'transform_validity':'same approved task mount and Astra source/library hashes; source bytes unchanged, no new live TF claimed',
        'fresh_point_gripper_m':local,'fresh_minus_frozen_local_mm':delta,
        'difference_norm_mm':math.sqrt(sum(d*d for d in delta)),
        'fresh_point_surface_ahead_of_tip_mm':(local[2]-tip)*1000,
        'limitation':'40 samples and 0.0057867 coverage are not independent cube-centre/TCP ground truth. Qualified production observation is preserved. No re-lock, correction, or invalidation of immutable target performed.'
    },
    'source_semantics':{
        'detector':'colour contour centre at measured depth, not a reconstructed volume centre; apparent image dimensions not calibrated cube volume',
        'nominal_path':'logged insertion 12 mm and 57 pregrasp plus 8 descent waypoints; early exit at cursor61 of65',
        'landing':'EnsureRealTopDownLanding checks last executed microgoal, not independent physical capture or remaining nominal insertion',
        'current_gate':'original coarse model bounds include 8 mm forward slack; newly reused as an early-close sufficiency condition',
        'proven':'logged accepted surface lies 3.8 mm beyond nominal fingertip; unchanged production header accepts it, rejects with zero slack; no positive insertion required',
        'not_proven':'unique physical root cause; calibrated actual contact depth; whether executing remaining waypoints would succeed; safe extra motion distance'
    },
    'formal_calibration_status':{
        'camera_board_handeye_9fit_1heldout':'approved deployed; not undone by this diagnostic',
        'physical_cube_training_pairs_complete':2,'physical_cube_training_pairs_required':5,
        'heldout_pair':'07 retained; not used here to fit or tune',
        'actual_jaw_reference_accepted':False,
        'new_failed_trial_added_as_training':False
    },
    'center_semantics_audit':{
        'user_correction':'不是说了目标不是表面而是经过计算后的几何中心吗',
        'agreed_target':'reconstructed cube volume/geometric centre, NOT visible surface point or image contour centroid',
        'prior_depth_gate_proposal':'WITHDRAWN, not approved or implemented; surface insertion adjustment must not substitute for requested centre semantics',
        'actual_normal_route':'cup_detector_node measured-depth contour point -> target_point_camera callback only TF -> locked_target_reference_ -> TargetDirectedPointGraspAndLift surface + SurfaceInsertion -> AutomaticRgbApproach -> FreshFaceInsideJaws',
        'actual_log_evidence':'TARGET_DIRECTED_VARIABLE_ATTITUDE surface=(0.4596,-0.1109,0.0243) insertion=0.0120 pre_waypoints=57 descent_waypoints=8',
        'existing_center_route':'prepare_p4_center_target.py -> explicit p4_cube_center_v1 target file -> _p4_overrides only if BRAIN_ROBOT_P4_OPEN_LOOP=1 -> P4OpenLoopGraspAndLift -> CenterDirectedApproach',
        'existing_center_equation':'t = C - R*c_G; no surface insertion or second half-edge addition',
        'normal_center_integration_complete':False,
        'existing_center_export_is_live':False,
        'existing_center_reference_candidate_not_calibrated_TCP':True,
        'proven_gap':'centre implementation exists in explicit P4 path but actual normal AUTO1 used old surface semantics; same entry script does not mean same algorithm branch',
        'not_proven':'centre-based normal path already implemented or validated; that switching branches alone would yield a correct physical grasp',
        'next':'audit/reuse existing face-normal centre estimator and explicit tool-local capture reference for SAME normal path; preserve timestamp/identity/feedback/limits/TF/torque; define minimal change and obtain approval, no blind P4 switch or stale target reuse',
    },
    'next_authority':'User objection is NOT approval of the withdrawn depth-gate proposal or centre integration. No production changes or new motion until the correct centre/C_G data contract and a specific scope are agreed.',
}
(args.out/'assessment.json').write_text(json.dumps(out,ensure_ascii=False,indent=2)+'\n')
lines=[line for line in log.splitlines() if 'JAW_CAPTURE mode=' in line or
    'AUTOMATIC_RGB_EARLY_CAPTURE_CONFIRMED' in line or 'TARGET_DIRECTED_VARIABLE_ATTITUDE surface=' in line or
    'GRASP_LANDING frame=' in line]
(args.out/'source_log_excerpts.txt').write_text('\n'.join(lines)+'\n')
print(json.dumps({'replay':replay_result,'same_frame_fresh_minus_lock_mm':delta,
    'difference_norm_mm':out['same_decision_frame_depth_diagnostic']['difference_norm_mm'],
    'qualified_original':fresh['qualified'],'depth_samples':fresh['values']['samples'],
    'depth_coverage':fresh['values']['coverage'],'all_deployed_hashes_unchanged':True},ensure_ascii=False))
