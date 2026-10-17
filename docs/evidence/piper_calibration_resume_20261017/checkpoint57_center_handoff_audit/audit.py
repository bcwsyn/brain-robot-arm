"""Offline replay of retained observation and original eligibility/handoff policies.

The cloud is intentionally NOT reconstructed: rejection precedes its parser.
This proves eligibility, not historical cloud delivery or a complete arm replay.
"""
from copy import deepcopy
import hashlib
import json
from pathlib import Path
import re
import subprocess
import sys
from unittest.mock import patch

from diagnostic_msgs.msg import DiagnosticArray, DiagnosticStatus, KeyValue
from sensor_msgs.msg import PointCloud2
from std_msgs.msg import Header

ROOT = Path(__file__).resolve().parent
PACKAGE = Path('/home/johnwick/piper_ws/src/brain_robot_pick_place')
TRIAL = Path('/home/johnwick/brain_robot_logs/projected_capture_real_once_20261017.sJlr1B')
sys.path.insert(0, str(PACKAGE / 'scripts'))
from cube_center_node import center_observation

PIN = 1792252774818140264
rows = [json.loads(line) for line in (TRIAL/'capture/frames.jsonl').open() if line.strip()]
observations = {r['stamp_ns']: r for r in rows if r['kind'] == 'rgbd_observation'}
failed = observations[PIN]
log = (TRIAL/'logs/visual_stack.log').read_text()
seed_stamps = [int(s) for s in re.findall(r'NEAR_RGB_SCALE_SEED image_stamp=(\d+)', log)]
history = [observations[s] for s in seed_stamps[-3:]]
header = Header(frame_id=failed['frame'])
header.stamp.sec, header.stamp.nanosec = divmod(PIN, 1000000000)
observation = DiagnosticArray(header=header, status=[DiagnosticStatus(
    name='purple_cube_rgbd_observation/v2', level=bytes([0]),
    values=[KeyValue(key=k, value=v) for k, v in failed['values'].items()])])
cloud_header_only = PointCloud2(header=deepcopy(header))
with patch('cube_center_node.point_cloud2.read_points',
           side_effect=AssertionError('Cloud parsing must not be reached')) as reader:
    try:
        center_observation(observation, cloud_header_only, .029)
        raise AssertionError('Real failed packet unexpectedly eligible')
    except ValueError as error:
        rejection = str(error)
    assert rejection == 'Insufficient same-frame measured support'
    reader.assert_not_called()

policy_input = ''.join(' '.join(r['values'][key] for key in
    ('qualified', 'samples', 'coverage', 'span'))+'\n' for r in history+[failed])
result = subprocess.run([str(ROOT/'decline_probe')], input=policy_input,
                        text=True, capture_output=True, check=True)
assert result.stdout.strip() == 'true'
source = (PACKAGE/'src/grasp_lift_executor.cpp').read_text()
observe = source[source.index('  bool ObserveLockedTarget('):source.index('  bool ReadVisualBox(')]
wait_index = observe.index('AUTO1_CENTER_PAIR_WAIT')
handoff_index = observe.index('COARSE_RGBD_QUALITY_HANDOFF')
assert wait_index < handoff_index
assert 'if (coarse_depth_tracking_ && !coarse_motion_in_progress_' in observe
assert 'Freeze this step\'s measured point during planning/output monitoring.' in source
report = {
    'baseline': '36c0a94', 'production_changes': 0, 'hardware_access': False,
    'failed_observation': failed,
    'actual_center_function_rejection': rejection, 'cloud_parser_calls': reader.call_count,
    'cloud_limit': 'Header-only sentinel, not historical cloud reconstruction/delivery evidence',
    'history_basis': 'Three last actual executor NEAR_RGB_SCALE_SEED stamps, not adjacent centres',
    'history': [{ 'stamp_ns': str(r['stamp_ns']),
                 **{k: r['values'][k] for k in ('samples','coverage','span')}} for r in history],
    'original_cpp_declined_result': True,
    'source_branch_findings': {
        'pair_wait_precedes_original_quality_handoff': True,
        'original_handoff_excluded_during_coarse_motion': True,
        'original_comment_requires_depth_for_next_step_not_every_motion_tick': True},
    'interpretation': 'Failed frame cannot yield a centre under current support contract. '
        'It would trigger unchanged quality decline using the actual three accepted seeds, '
        'but new pair wait precedes handoff and motion excludes handoff. '
        'Actual historical cloud arrival/rejection log remains unknown.',
    'proposed_scope_not_implemented': 'Restore per-step fixed model RGB monitoring; '
        'evaluate original quality handoff before waiting for an ineligible new centre '
        'between settled steps. Never relabel stale depth or mix frame stamps.',
    'sha256': {str(p): hashlib.sha256(p.read_bytes()).hexdigest() for p in (
        PACKAGE/'src/grasp_lift_executor.cpp', PACKAGE/'scripts/cube_center_node.py',
        PACKAGE/'include/brain_robot_pick_place/rgbd_observation.hpp',
        TRIAL/'capture/frames.jsonl')},
    'limits': ['Not an executor-method or complete trajectory replay',
               'No production patch, deployment, new device capture or physical retry',
               'No evidence of completed physical grip/lift/release/return']}
(ROOT/'audit.json').write_text(json.dumps(report, ensure_ascii=False, indent=2)+'\n')
print(json.dumps({k: report[k] for k in ('actual_center_function_rejection',
    'cloud_parser_calls','history','original_cpp_declined_result','source_branch_findings',
    'production_changes','hardware_access')}, ensure_ascii=False))
