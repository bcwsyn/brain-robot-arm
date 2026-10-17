#!/usr/bin/env python3
"""Replay the unchanged original static predicate; never open a device."""
from datetime import datetime, timezone, timedelta
from pathlib import Path
import hashlib
import json
import sys

ROOT = Path(__file__).resolve().parent
sys.path.insert(0, '/mnt/hgfs/ub/brain_robot_arm/piper_ws/src/brain_robot_pick_place/test')
from collect_calibration_sdk import summarize

source = ROOT / 'preflight_sdk.json'
data = json.loads(source.read_text())
rows = data['samples']
windows = []
longest = None
for i in range(len(rows)):
    for j in range(i + 1, len(rows) + 1):
        selected = rows[i:j]
        fresh = [r for r in selected if r['fresh_after_passive_connection']]
        if not fresh:
            continue
        speed_ok = all(max(abs(v) for v in r['speed_millirad_s']) <= 1 for r in fresh)
        spread = [max(v) - min(v) for v in zip(*(r['q_mdeg'] for r in fresh))]
        angle_ok = max(spread) / 1000. * .017444 <= .001
        if speed_ok and angle_ok:
            candidate = {'indices_half_open': [i, j], 'fresh_samples': len(fresh),
                         'span_s': fresh[-1]['epoch'] - fresh[0]['epoch']}
            if longest is None or candidate['span_s'] > longest['span_s']:
                longest = candidate
        if summarize(selected)['static_three_seconds_and_thirty_samples']:
            windows.append([i, j])
spikes = [{'index': i, 'epoch': r['epoch'], 'speed_millirad_s': r['speed_millirad_s']}
          for i, r in enumerate(rows) if r['fresh_after_passive_connection'] and
          max(abs(v) for v in r['speed_millirad_s']) > 1]
local = timezone(timedelta(hours=8))
result = {
    'source': source.name, 'source_sha256': hashlib.sha256(source.read_bytes()).hexdigest(),
    'started_local': datetime.fromtimestamp(rows[0]['epoch'], local).isoformat(),
    'ended_local': datetime.fromtimestamp(rows[-1]['epoch'], local).isoformat(),
    'original_probe_rc': 2, 'error': data['error'], 'quality': data['quality'],
    'original_predicate_all_contiguous_windows_checked': True,
    'qualifying_window_count': len(windows), 'longest_speed_and_angle_quiet_window': longest,
    'fresh_speed_spikes': spikes, 'last_snapshot_not_current': rows[-1],
    'no_added_full_six_second_or_ending_sample_requirement': True,
    'authorization': 'User requested 实机验证; one original-entry trial intended',
    'actual_start_key_sent': False, 'original_entry_started': False,
    'arm_or_gripper_commands_sent': False, 'interface_recovery_performed': False,
    'real_grasp_verification': 'NOT_RUN: original static preflight not satisfied',
    'cause_scope': 'SDK speed spikes with unchanged sampled angles; physical motion versus feedback anomaly unresolved',
    'next_scope': 'No automatic re-probe/retry, no threshold changes, no CAN recovery; preserve deployed handoff fix',
}
output = ROOT / 'preflight_analysis.json'
with output.open('x') as f:
    json.dump(result, f, indent=2, allow_nan=False)
print(json.dumps({k: result[k] for k in ('started_local', 'ended_local', 'quality',
    'qualifying_window_count', 'longest_speed_and_angle_quiet_window', 'fresh_speed_spikes',
    'real_grasp_verification')}, ensure_ascii=False))
