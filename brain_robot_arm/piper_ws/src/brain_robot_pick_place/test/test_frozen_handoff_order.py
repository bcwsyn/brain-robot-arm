"""Exact patch scope and original no-output-before-reviewed-observation wiring."""
from pathlib import Path

from test_settle_feedback_recovery import method

SOURCE = Path(__file__).parents[1] / 'src/grasp_lift_executor.cpp'
BEFORE = Path('/home/johnwick/brain_robot_logs/frozen_handoff_order_20261024.Qj8vm9'
              '/before/grasp_lift_executor.cpp')


def test_only_freeze_handoff_changed_in_production():
    from test_servo_stop_wait import normalize_worker_stop
    from test_resume_travel_ledger import normalize_ledger_patch
    before, after = BEFORE.read_text(), SOURCE.read_text()
    after = normalize_ledger_patch(after)
    # The subsequent stop-ack patch has its own exact scope regression.
    before = before.replace(method(before, '  bool StopServo('), '')
    after = normalize_worker_stop(after.replace(method(after, '  bool StopServo('), ''))
    signature = '  bool FreezeReliableDepthModel('
    assert before.replace(method(before, signature), '') == after.replace(method(after, signature), '')
    commit = method(after, '  bool CommitTerminalDepthLock(')
    assert commit == method(before, '  bool CommitTerminalDepthLock(')
    body = method(after, signature)
    assert body.index('ObserveLockedTarget(') < body.index('CommitTerminalDepthLock(')
    defer = body.split('if (!p4_open_loop_enabled_', 1)[1].split('// Other modes', 1)[0]
    assert 'target_directed_grasp_enabled_' in defer and 'LevelTopDownActive()' in defer
    assert '!visual_microsteps_enabled_' in defer
    assert 'near_camera_travel_m_ =' in defer and 'live.camera_origin_reference-model.view' in defer
    assert 'near_last_image_stamp_ns_ = live.stamp_ns' in defer
    assert 'PersistFrozenModel()' in defer
    for forbidden in ('near_seed_stamp_ns_ =', 'near_seed_image_stamp_ns_ =',
                      'near_path_allowance_ready_ =', 'near_path_max_travel_m_ =',
                      'near_path_max_age_s_ =', 'Execute', 'publish(', 'locked_center_ =',
                      'locked_target_reference_ ='):
        assert forbidden not in defer


def test_full_checked_plans_then_original_live_observation_then_output():
    source = SOURCE.read_text()
    directed = method(source, '  void TargetDirectedPointGraspAndLift(')
    level = directed.split('if (LevelTopDownActive())', 1)[1].split('\n    try {', 1)[0]
    assert level.index('PlanLevelCenterApproach(') < level.index('AutomaticRgbApproach(')
    planning = method(source, '  [[gnu::noinline]] bool PlanLevelCenterApproach(')
    assert planning.count('PlanArmCartesianWaypointsFromState(') >= 2
    assert planning.count('RealTrajectoryWithinLimits(') >= 2
    assert 'publish(' not in planning and 'ExecuteArmTrajectory' not in planning
    automatic = method(source, '  void AutomaticRgbApproach(')
    assert automatic.index('near_path_allowance_ready_ = true') < automatic.index('LockedRgbCorrection(')
    assert automatic.index('LockedRgbCorrection(') < automatic.index('ExecuteVisualPose(')
    assert 'consumed_travel+camera_arc+extra' in automatic
    assert '(now().nanoseconds()-near_seed_stamp_ns_)*1e-9' in automatic
    correction = method(source, '  bool LockedRgbCorrection(')
    assert 'ObserveLockedTarget(' in correction
    output = method(source, '  bool ExecuteArmTrajectory(')
    pre_output = output.split('arm_trajectory_publisher_->publish(trajectory);', 1)[0]
    assert 'ObserveLockedTarget(' in pre_output
    assert 'cancel_requested_' in pre_output
