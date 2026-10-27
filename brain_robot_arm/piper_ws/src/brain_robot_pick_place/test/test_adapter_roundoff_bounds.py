"""Only one representable-float boundary difference may pass Jog admission."""
import math

import pytest

from test_piper_jog_adapter import make_adapter


def boundary_adapter(side, outside_fields, ulps=1, physical_residual=False):
    a = make_adapter()
    a.joint_min[4], a.joint_max[4] = -1.22108, 1.22108
    boundary = a.joint_max[4] if side == 'upper' else a.joint_min[4]
    direction = 1. if side == 'upper' else -1.
    outside = boundary
    for _ in range(ulps):
        outside = math.nextafter(outside, direction * math.inf)
    if physical_residual:
        outside = boundary + direction * .000017444  # One protocol millidegree.
    a.positions['joint5'] = outside if 'measured' in outside_fields else boundary
    a.targets['joint5'] = outside if 'current' in outside_fields else boundary
    a.visual_baseline = {'joint5': boundary}
    a.visual_joint_max_delta = [1.5, .2, .2, .05, .95, .05]
    return a, boundary, direction


@pytest.mark.parametrize('side', ['upper', 'lower'])
@pytest.mark.parametrize('fields', [('measured',), ('current',), ('measured', 'current')])
def test_one_ulp_boundary_allows_original_inward_step_without_changing_feedback_or_limits(side, fields):
    a, boundary, direction = boundary_adapter(side, fields)
    before_positions, before_targets = dict(a.positions), dict(a.targets)
    before_bounds = list(a.joint_min), list(a.joint_max)
    desired = boundary - direction * .0027
    assert a._limit_visual_target(4, 'joint5', desired) == desired
    assert a.positions == before_positions and a.targets == before_targets
    assert (a.joint_min, a.joint_max) == before_bounds


@pytest.mark.parametrize('side', ['upper', 'lower'])
def test_roundoff_does_not_allow_further_outward_motion(side):
    a, _, direction = boundary_adapter(side, ('measured', 'current'))
    measured = a.positions['joint5']
    assert a._limit_visual_target(4, 'joint5', measured + direction * .0027) == measured


@pytest.mark.parametrize('side', ['upper', 'lower'])
@pytest.mark.parametrize('fields', [('measured',), ('current',), ('measured', 'current')])
@pytest.mark.parametrize('physical_residual', [False, True])
def test_two_ulps_or_real_residual_remain_original_no_jog_recovery(side, fields, physical_residual):
    a, boundary, direction = boundary_adapter(side, fields, ulps=2,
                                               physical_residual=physical_residual)
    assert a._limit_visual_target(4, 'joint5', boundary - direction * .0027) == a.positions['joint5']


def test_recorded_driver_70_degree_conversion_no_longer_blocks_negative_j5_jog():
    a, boundary, _ = boundary_adapter('upper', ('measured', 'current'))
    a.positions['joint5'] = a.targets['joint5'] = (70000 / 1000) * .017444
    assert a.positions['joint5'] == math.nextafter(boundary, math.inf)
    desired = a.positions['joint5'] - .0027
    assert a._limit_visual_target(4, 'joint5', desired) == desired


@pytest.mark.parametrize('side', ['upper', 'lower'])
def test_large_inward_request_still_clipped_to_original_visual_envelope(side):
    a, boundary, direction = boundary_adapter(side, ('measured', 'current'))
    result = a._limit_visual_target(4, 'joint5', boundary - direction * 2.)
    assert result == boundary - direction * .95
    assert a.joint_min[4] <= result <= a.joint_max[4]
