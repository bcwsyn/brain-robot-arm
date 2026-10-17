"""User-selected distal midpoint: offline config/wiring checks, no device access."""
from pathlib import Path

import yaml


PACKAGE = Path(__file__).resolve().parents[1]


def profile():
    path = PACKAGE.parent / 'brain_robot_ball_pick/config/cube_task_real.yaml'
    if not path.exists():  # Private isolated build layout.
        path = PACKAGE.parent / 'ball/config/cube_task_real.yaml'
    return yaml.safe_load(path.read_text())['grasp_lift_executor']['ros__parameters']


def test_explicit_tip_mode_does_not_claim_actual_calibration_or_accept_centroid():
    p = profile()
    assert p['geometric_center_grasp_enabled']
    assert p['grasp_capture_reference_mode'] == 'model_fingertip_midpoint_experiment'
    assert p['grasp_capture_reference_approved'] is False
    assert p['grasp_capture_reference_id'] == 'MODEL_FINGERTIP_MIDPOINT_NOT_CALIBRATED'
    assert 'grasp_capture_reference_tool_m' not in p
    assert p['gripper_tip_offset_m'] == .1358
    assert p['end_effector_link'] == 'link6'  # Original MoveIt semantic chain, unchanged.


def test_original_route_and_safety_configuration_remain_enabled():
    p = profile()
    for key in ('static_target_lock', 'fresh_jaw_capture_required',
                'near_depth_rgb_tracking_enabled', 'automatic_rgb_approach_enabled',
                'top_down_grasp_enabled', 'target_directed_grasp_enabled',
                'auto_release_after_lift'):
        assert p[key], key
    assert not p['candidate_grasp_enabled']
    assert not p['visual_microsteps_enabled']
    assert not p['allow_open_feedback_unconfirmed_for_approach']


def test_center_planning_and_final_check_share_the_same_owning_anchor():
    source = (PACKAGE / 'src/grasp_lift_executor.cpp').read_text()
    plan_start = source.index('void TargetDirectedPointGraspAndLift(')
    plan = source[plan_start:source.index('void ', plan_start+5)]
    assert 'grasp_geometry::CenterDirectedApproach(' in plan
    assert 'ApproachAnchor(), top_down_pregrasp_clearance_m_' in plan
    capture = source[source.index('bool FrozenCenterInsideJaws('):
                     source.index('bool FreshFaceInsideJaws(')]
    assert 'local, ApproachAnchor(), opening, grasp_landing_tolerance_m_' in capture
    assert 'lookupTransform(end_effector_link_' in capture
    assert 'image_stamp)' in capture
