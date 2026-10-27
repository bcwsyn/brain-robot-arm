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
    assert 'const auto anchor = ApproachAnchor();' in capture
    assert 'center_observation::InsideJawsAtCenterDepth(' in capture
    assert 'local, anchor, opening, grasp_landing_tolerance_m_, center_capture_depth_tolerance_m_' in capture
    assert 'lookupTransform(end_effector_link_' in capture
    assert 'image_stamp)' in capture


def test_capture_depth_is_independent_of_unchanged_landing_tolerance():
    p = profile()
    assert p['grasp_landing_tolerance_m'] == .010
    assert p['center_capture_depth_tolerance_m'] == .002
    assert 0 < p['center_capture_depth_tolerance_m'] <= p['grasp_landing_tolerance_m']


def test_capture_reuses_same_frame_rgb_motion_correction_without_relocking():
    source = (PACKAGE / 'src/grasp_lift_executor.cpp').read_text()
    capture = source[source.index('bool FrozenCenterInsideJaws('):
                     source.index('bool FreshFaceInsideJaws(')]
    caller = source[source.index('bool FreshFaceInsideJaws('):
                    source.index('bool WaitForGripperCommand(')]
    assert 'FrozenCenterInsideJaws(capture_stamp, opening, &capture_view)' in caller
    assert 'capture_view->stamp_ns != image_stamp.nanoseconds()' in capture
    assert 'tool_from_reference.getBasis() *' in capture
    assert 'capture_view->correction' in capture
    assert 'center_observation::InsideJawsWithRgbPoseConsistency(' in capture
    assert 'near_depth_prediction_max_travel_m_' in capture
    assert 'return capture_inside;' in capture
    assert 'locked_center_ =' not in capture
    assert 'AUTO1_CENTER_CAPTURE_RGB_POSE_INCONSISTENT_NO_CLOSE' in capture


def test_terminal_corrected_motion_is_not_skipped_by_intermediate_tolerance():
    source = (PACKAGE / 'src/grasp_lift_executor.cpp').read_text()
    start = source.index('void AutomaticRgbApproach(')
    approach = source[start:source.index('void ', start+5)]
    assert 'const bool waypoint_reached = center_capture && capture_phase ?' in approach
    assert 'RgbCaptureWaypointReached(current, nominal, ApproachAnchor(), grasp_landing_tolerance_m_' in approach
    assert 'waypoint_angle_tolerance, center_capture_depth_tolerance_m_, selected)' in approach
    assert 'if (!view_motion && waypoint_reached)' in approach
    assert 'if (motion_steps >= motion_limit)' in approach
