"""Permanent positive-only J4 task envelope; unchanged original validators."""
import ast
import json
import math
from pathlib import Path
from types import SimpleNamespace

import pytest
import yaml

ROOT = next(p for p in Path(__file__).resolve().parents if (p / 'CODEX_TASK_PROMPT.md').exists())
PACKAGE = Path(__file__).parents[1]
TASK = PACKAGE.parent / 'brain_robot_ball_pick/config/cube_task_real.yaml'
FIXTURE = ROOT / 'docs/evidence/piper_calibration_resume_20261017/checkpoint12_lift_first_planning/profile_1_20.json'


def parameters():
    return yaml.safe_load(TASK.read_text())['grasp_lift_executor']['ros__parameters']


def test_only_authorized_j4_positive_envelope_changed():
    p = parameters()
    assert p['real_trajectory_joint_min'] == [-1.50, -0.30, -1.40, -0.80, -1.20, -3.14159265359]
    assert p['real_trajectory_joint_max'] == [1.50, 3.14159265359, 0.40, 1.20, 1.22108, 3.14159265359]


@pytest.mark.parametrize('height', [.05, .08, .10])
def test_complete_lift_uses_original_task_and_adapter_validation(height):
    from review_calibration_sampling import checked_trajectory
    data = json.loads(FIXTURE.read_text())
    row = next(r for r in data['lift_candidates'] if r['height_m'] == height)
    trajectory = row['raw_response']['solution']['joint_trajectory']
    assert row['fraction'] == 1 and row['error_code'] == 1
    checked_trajectory(trajectory['joint_names'], [p['positions'] for p in trajectory['points']],
                       data['actual_snapshot_q'], row['q_endpoint'], parameters())
    tree = ast.parse((PACKAGE / 'scripts/piper_jog_adapter.py').read_text())
    method = next(n for n in ast.walk(tree) if isinstance(n, ast.FunctionDef) and n.name == '_trajectory_rejection_reason')
    ns = {'math': math}
    exec(compile(ast.Module(body=[method], type_ignores=[]), '<original adapter validation>', 'exec'), ns)
    names = [f'joint{i}' for i in range(1, 7)]
    adapter = SimpleNamespace(joint_names=names, joint_min=parameters()['real_trajectory_joint_min'],
        joint_max=parameters()['real_trajectory_joint_max'], positions=dict(zip(names, data['actual_snapshot_q'])),
        trajectory_start_tolerance=.1, trajectory_max_joint_step=.35)
    msg = SimpleNamespace(joint_names=trajectory['joint_names'], points=[SimpleNamespace(
        positions=p['positions'], time_from_start=SimpleNamespace(**p['time_from_start'])) for p in trajectory['points']])
    assert ns['_trajectory_rejection_reason'](adapter, msg) is None
    adapter.joint_max = adapter.joint_max.copy()
    adapter.joint_max[3] = .8
    assert 'exceeds limit for joint4' in ns['_trajectory_rejection_reason'](adapter, msg)
