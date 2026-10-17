#!/usr/bin/env python3
"""Reduce this fixed trial only; never opens hardware or modifies raw evidence."""
import argparse
import collections
import hashlib
import json
import re
import struct
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('raw_dir', type=Path, help='existing original_association_verify trial directory')
ROOT = parser.parse_args().raw_dir.resolve()
RUN = ROOT / 'physical_run01'
OUT = ROOT / 'offline_review'
OUT.mkdir(exist_ok=True)

def read_json(path):
    return json.loads(path.read_text())

def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()

rows = [json.loads(line) for line in (RUN / 'capture/frames.jsonl').open()]
states = [r for r in rows if r['kind'] == 'state']
diagnostics = [r for r in rows if r['kind'] == 'grasp_diagnostic']
counts = collections.Counter(r['diagnostic'] for r in diagnostics)
closing = next(r['epoch'] for r in states if r['state'] == 'CLOSING_GRIPPER')
empty = next(r['epoch'] for r in diagnostics if r['diagnostic'] == 'P4_GRIPPER_EMPTY_NO_LIFT')
milestones = [r for r in states if r['state'] in {
    'CLOSING_GRIPPER', 'FAULT_GENTLE_CLOSE_NO_CONFIRMED_CONTACT'}]
selected_diagnostics = [r for r in diagnostics if r['diagnostic'] in {
    'GRASP_LANDING_STRICT_FEEDBACK_CONFIRMED',
    'AUTOMATIC_RGB_MODEL_CAPTURE_CONFIRMED', 'GRIPPER_CLOSE_REQUESTED',
    'P4_GRIPPER_EMPTY_NO_LIFT', 'P4_GENTLE_CLOSE_UNCONFIRMED_NO_LIFT'}]
post_close_trajectories = [r for r in rows if r['kind'] == 'arm_trajectory' and r['epoch'] >= closing]
max_internal_delta = max((abs(a-b) for r in post_close_trajectories
    for p in r['points'] for a,b in zip(p['positions'], r['points'][0]['positions'])), default=None)

samples = []
for line in (RUN / 'logs/gripper_can.log').open():
    match = re.match(r'\(([0-9.]+)\) can0 2A8#([0-9A-Fa-f]{16})', line)
    if not match:
        continue
    t = float(match[1])
    if closing <= t <= empty + .1:
        payload = bytes.fromhex(match[2])
        opening_um, effort_mNm = struct.unpack('>ih', payload[:6])
        samples.append({'epoch': t, 'opening_mm': opening_um/1000.,
                        'effort_Nm': effort_mNm/1000., 'status': payload[6]})
per_second = {}
for s in samples:
    per_second[int(s['epoch'])] = s
(OUT / 'gripper_per_second.json').write_text(json.dumps(list(per_second.values()), indent=2)+'\n')

usb = [json.loads(line) for line in (RUN / 'usb_observation.jsonl').open()]
ticks = [r for r in usb if r['kind'] == 'tick']
deltas = [b['counter']['rx']-a['counter']['rx'] for a,b in zip(ticks,ticks[1:])]
execution = read_json(RUN / 'run_execution.json')
before = json.loads(execution['can_before']['stdout'])[0]
after = json.loads(execution['can_after']['stdout'])[0]
deployment = read_json(ROOT / 'deployment_verified.json')
hash_results = {str(Path(p).relative_to('/home/johnwick')):
                {'expected': h, 'actual': sha(Path(p))}
                for p,h in deployment['checks_SHA256'].items()}

sdk_summaries = {}
for name in ['sdk_preflight', 'final_sdk']:
    d = read_json(ROOT / (name+'.json'))
    sdk_summaries[name] = {'read_only': d['read_only'], 'piper_init': d['piper_init'],
        'motion_commands_sent': d['motion_commands_sent'], 'quality': d['quality'],
        'error': d['error'], 'last_sample': d['samples'][-1],
        'static_quality_pass': False, 'collector_rc': 2}

log = (RUN / 'logs/visual_stack.log').read_text()
log_keys = ['AUTOMATIC_RGB_EARLY_CAPTURE_CONFIRMED', 'inside=true',
            'GRASP_LANDING frame=', 'MODEL_CAPTURE', 'CONTACT_CANDIDATE']
excerpts = [line for line in log.splitlines() if any(key in line for key in log_keys)]
(OUT / 'milestone_excerpts.log').write_text('\n'.join(excerpts)+'\n')

selected_images = {
    'preclose_rgb.png': '1792233612477172649_rgb.png',
    'preclose_depth_raw.png': '1792233612447177665_depth_raw.png',
    'near_decision_debug.png': '1792233611877173523_debug.png',
    'closing_rgb.png': '1792233613677132182_rgb.png',
    'after_empty_rgb.png': '1792233636877451446_rgb.png',
}
image_records = []
for target,source in selected_images.items():
    matches = [r for r in rows if r.get('path','').endswith(source)]
    image_records.append({'portable_name': target, 'source_basename': source,
                          'sha256': sha(RUN/'capture'/source), 'metadata': matches})

assessment = {
    'scope': 'one pre-motion environment failure then one original AUTO1 physical trial; offline review only afterward',
    'baseline_commit': 'd0ae00a', 'production_source_commit': '59d1c06',
    'production_changes': 0, 'deployed_hashes': hash_results,
    'reused_tests': deployment['reused_executor_tests'],
    'physical_success': False,
    'onsite_user_observation': '仍在桌上，看起来没有夹实',
    'state_records': milestones, 'diagnostic_records': selected_diagnostics,
    'association_confirmation_count': counts['JAW_CAPTURE_AUTOMATIC_ASSOCIATION_CONFIRMED_LOCK_UNCHANGED'],
    'early_capture': {'waypoint_cursor': 61, 'total_waypoints': 65,
        'measurement_stamp': '1792233541.876870632',
        'image_stamp': '1792233612.877172232', 'tf_stamp': '1792233612.877172232',
        'face_in_model_m': [.0057,-.0053,.1396], 'model_tip_z_m': .1358,
        'model_cube_size_m': .0382, 'opening_m': .0996,
        'interpretation': 'original model checks passed; not external TCP calibration or proof of physical grasp'},
    'gripper': {'result': 'EMPTY', 'closing_to_empty_s': empty-closing,
        'CAN_2A8_samples_in_window': len(samples),
        'opening_min_mm': min(s['opening_mm'] for s in samples),
        'opening_max_mm': max(s['opening_mm'] for s in samples),
        'max_abs_effort_Nm': max(abs(s['effort_Nm']) for s in samples),
        'effort_signed_min_Nm': min(s['effort_Nm'] for s in samples),
        'effort_signed_max_Nm': max(s['effort_Nm'] for s in samples),
        'status_counts': dict(collections.Counter(s['status'] for s in samples)),
        'contact_candidate_diagnostic_count': sum(n for k,n in counts.items() if 'CONTACT_CANDIDATE' in k),
        'effort_limit_Nm': .5,
        'policy_default_cube_edge_m': .029, 'policy_minimum_m': .025,
        'note': 'full CAN samples are not the exact 20ms ROS samples consumed by GentleGripper; no invented exact callback replay'},
    'post_close_arm_trajectories': {'count': len(post_close_trajectories),
        'max_internal_point_difference_rad': max_internal_delta,
        'note': 'constant-position hold trajectories are not lift; no LIFT state in state records'},
    'can': {'ifindex_before': before['ifindex'], 'ifindex_after': after['ifindex'],
        'rx_packets_delta': after['stats64']['rx']['packets']-before['stats64']['rx']['packets'],
        'tx_packets_delta': after['stats64']['tx']['packets']-before['stats64']['tx']['packets'],
        'can_guard_log_bytes': (RUN/'logs/can_health.log').stat().st_size,
        'tick_count': len(ticks), 'nonpositive_rx_tick_deltas': sum(d <= 0 for d in deltas),
        'min_rx_tick_delta': min(deltas),
        'max_tick_interval_s': max(b['epoch']-a['epoch'] for a,b in zip(ticks,ticks[1:])),
        'max_tick_observed_USB_completion_age_s': max(r['last_rx_completion_age_s'] for r in ticks),
        'USB_text_lost': 482,
        'limitation': 'sampled counter growth is not an exact per-frame gap; usbmon lost events prevents complete USB accounting; no root-fix claim'},
    'entry': {'rc': execution['original_entry_rc'],
        'elapsed_s': execution['original_entry_ended_epoch']-next(e['started_epoch'] for e in execution['events'] if e['label']=='original_entry'),
        'stop_reason': 'agent TERM after observed EMPTY/fault, original keep-enabled cleanup; not CAN guard or deadline',
        'all_owned_sources_exited': execution['all_owned_sources_exited'],
        'cleanup': execution['cleanup'], 'usbmon_unload_rc': execution['usbmon_unload']['rc']},
    'sdk': sdk_summaries, 'selected_images': image_records,
    'offline_visual_comparison': {
        'prior': 'checkpoint28_good_pose_close_lift/before_close_good_pose.png',
        'finding': 'cube higher in current image than prior successful sample; different poses and capture times prevent direct calibrated millimeter correction',
        'current_preclose_image_is_exact_decision_image': False,
        'preclose_image_stamp': '1792233612.477172649',
        'decision_image_stamp': '1792233612.877172232'},
    'remaining_unknown': 'why model-allowed capture region did not produce physical two-sided contact; no approved TF/TCP or geometry correction inferred',
    'next_scope': 'offline model-versus-real-jaw/contact review only; no automatic retry, opening, extra squeeze, lift, return, Disable or Reset',
}
(OUT / 'assessment.json').write_text(json.dumps(assessment,ensure_ascii=False,indent=2)+'\n')
raw_paths = ['run_execution.json','original_entry.log','preflight_result.json','deployment_verified.json',
             'sdk_preflight.json','final_sdk.json','physical_run01/run_execution.json',
             'physical_run01/capture/frames.jsonl','physical_run01/usb_observation.jsonl',
             'physical_run01/logs/visual_stack.log','physical_run01/logs/piper_driver.log',
             'physical_run01/logs/gripper_can.log','physical_run01/logs/can_health.log']
manifest = [{'path': p, 'bytes': (ROOT/p).stat().st_size, 'sha256': sha(ROOT/p)} for p in raw_paths]
(OUT / 'private_raw_manifest.json').write_text(json.dumps(manifest,indent=2)+'\n')
print(json.dumps({'physical_success': False, 'gripper': assessment['gripper'],
                  'can': assessment['can'], 'post_close': assessment['post_close_arm_trajectories'],
                  'hashes_unchanged': all(d['expected']==d['actual'] for d in hash_results.values())},ensure_ascii=False))
