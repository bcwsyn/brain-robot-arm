"""Offline closeout only; no ROS/CAN/control imports or commands."""
import hashlib
import json
import re
from collections import Counter
from pathlib import Path
import sys

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, '/mnt/hgfs/ub/brain_robot_arm/piper_ws/src/brain_robot_pick_place/test')
from collect_calibration_sdk import summarize

def static_window(packet):
    rows = packet['samples']; windows = []
    # Original archived continuous-window rule; no changed threshold or end gate.
    for i in range(len(rows)):
        for j in range(i+30, len(rows)+1):
            part = rows[i:j]
            if all(row['fresh_after_passive_connection'] for row in part):
                quality = summarize(part)
                if quality['static_three_seconds_and_thirty_samples']:
                    windows.append({'indices': [i,j], 'quality': quality,
                                    'first_epoch': part[0]['epoch'], 'last_epoch': part[-1]['epoch']})
    return max(windows, key=lambda w:w['indices'][1]-w['indices'][0]) if windows else None

frames = [json.loads(line) for line in (ROOT/'capture/frames.jsonl').read_text().splitlines() if line]
log = (ROOT/'logs/visual_stack.log').read_text(errors='replace')
pin = 1792252774818140264
centers = [x for x in frames if x['kind']=='geometric_center']
previous = [x for x in centers if x['stamp_ns']<pin]
following = [x for x in centers if x['stamp_ns']>pin]
def identity(row):
    return {k:row[k] for k in ('stamp_ns','receipt_epoch','level')}

packets = {n:json.loads((ROOT/n).read_text()) for n in
           ('preflight_sdk.json','preflight_sdk_settled.json','motion_ready_sdk.json','final_sdk.json')}
sdk = {}
for name,p in packets.items():
    fresh = [row for row in p['samples'] if row['fresh_after_passive_connection']]
    sdk[name] = {'quality':p['quality'], 'error':p['error'],
                'last': {k:fresh[-1][k] for k in ('epoch','sdk_receipt_stamps','high_hz','joint_hz',
                  'q_driver_rad','enabled','speed_millirad_s','gripper_mm')} if fresh else None,
                'original_contiguous_static_window':static_window(p) if name!='motion_ready_sdk.json' else None}

actual_paths = [
 '/home/johnwick/start_brain_robot_cube_real.sh',
 '/home/johnwick/piper_ws/build/brain_robot_pick_place/cup_detector_node',
 '/home/johnwick/piper_ws/build/brain_robot_pick_place/grasp_lift_executor',
 '/home/johnwick/piper_ws/build/brain_robot_pick_place/visual_search_controller',
 '/mnt/hgfs/ub/brain_robot_arm/piper_ws/src/brain_robot_pick_place/test/test_near_depth_wiring.py']
report = {
 'baseline_commit':'fc031ec', 'user_authorization':'同意，仅实机一次',
 'actual_start_key_count':1, 'P4':False, 'production_changes':0,
 'startup_failure_before_motion':'invocation PYTHONNOUSERSITE hid installed python-can; archived before corrected PYTHONPATH',
 'static_rule_correction':'Full six-second requirement was mistakenly added by this agent, then removed per existing 2026-10-15 decision. Original SDK failures retained, original summarize and thresholds unchanged.',
 'sdk':sdk,
 'state_transitions':[{'epoch':float(t),'state_and_reason':v} for t,v in
                      re.findall(r'\[([0-9]+\.[0-9]+)\] \[visual_search_controller\]: STATE -> ([^\n]+)',log)],
 'prepare_trajectory':'15 points, 52.5 seconds planned; observed target reached before SEARCH/ALIGN',
 'coarse_steps_published':sorted(set(map(int,re.findall(r'AUTOMATIC_RGB_STEP_COARSE_(\d+) Cartesian path has',log)))),
 'center_pair_ready_count':log.count('AUTO1_CENTER_PAIR_READY'),
 'center_pair_reject_lines':[l for l in log.splitlines() if 'AUTO1_CENTER_PAIR_REJECT' in l],
 'failed_frame':{'rgb_stamp_ns':str(pin),
   'rgbd_records_at_independent_subscriber':sum(x['kind']=='rgbd_observation' and x.get('stamp_ns')==pin for x in frames),
   'center_records_at_independent_subscriber':sum(x.get('stamp_ns')==pin for x in centers),
   'previous_center':identity(previous[-1]) if previous else None,
   'next_center':identity(following[0]) if following else None,
   'cause_limit':'Missing at executor and this independent subscriber; no selected-face cloud capture or INFO rejection reason. Generation/pairing/transport cause unproven; adjacent center not substituted.'},
 'new_projected_capture_gate_reached':bool(re.search(r'AUTO1_PROJECTED_CAPTURE|AUTO1_CAPTURE_',log)),
 'grasp_fault':'FAULT_TERMINAL_DEPTH_STAGE_FAILED',
 'emergency_stop_source':'ExecuteArmTrajectory observation_ok() rejection publishes original software_stop, then original adapter disarm; controller generic EOG_OR_EXTERNAL_EMERGENCY_STOP is not evidence of operator stop.',
 'closed_or_lifted':False, 'released_or_safely_returned':False,
 'frame_record_counts':dict(Counter(x['kind'] for x in frames)),
 'counts_not_full_manual_image_review':True,
 'cleanup':json.loads((ROOT/'cleanup.json').read_text()),
 'cleanup_post':json.loads((ROOT/'post_cleanup.json').read_text()),
 'actual_sha256':{p:hashlib.sha256(Path(p).read_bytes()).hexdigest() for p in actual_paths},
 'goal_complete':False, 'github_synced':False,
 'next':'No second actual trial. Localize missing exact RGB-D/selected-face cloud -> center input without changing reference, TF, thresholds or CAN root-cause scope.'}
(ROOT/'summary.json').write_text(json.dumps(report,indent=2,ensure_ascii=False)+'\n')
print(json.dumps({'states':report['state_transitions'], 'coarse_steps':report['coarse_steps_published'],
                  'ready':report['center_pair_ready_count'], 'failed_frame':report['failed_frame'],
                  'new_gate_reached':report['new_projected_capture_gate_reached'],
                  'final_sdk':sdk['final_sdk.json']}))
