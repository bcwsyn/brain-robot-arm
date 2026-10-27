"""Offline wiring/config regression. No ROS init, hardware or subprocesses."""
from pathlib import Path
import yaml

ROOT = Path(__file__).parents[2]
SOURCE = ROOT/'brain_robot_pick_place/src/visual_search_controller.cpp'
PROFILE = ROOT/'brain_robot_ball_pick/config/cube_task_real.yaml'


def test_near_view_within_original_limits_and_observe_in_search_range():
    task = yaml.safe_load(PROFILE.read_text())
    cfg = task['visual_search_controller']['ros__parameters']
    bounds = task['grasp_lift_executor']['ros__parameters']
    assert cfg['near_search_enabled'] is True
    assert cfg['initial_search_center_first'] is True
    assert cfg['vertical_search_max'] == cfg['observe_joint_positions'][4]
    assert cfg['vertical_search_max'] <= bounds['real_trajectory_joint_max'][4]
    for index, key in [(1, 'near_search_joint2_target'), (2, 'near_search_joint3_target')]:
        assert bounds['real_trajectory_joint_min'][index] <= cfg[key] <= bounds['real_trajectory_joint_max'][index]


def test_current_pose_resume_skips_initial_near_search_prefix():
    source = SOURCE.read_text()
    worker = source.split('  void PrepareWorker()', 1)[1].split('  bool CallServoService', 1)[0]
    skip = worker.split('    if (skip_this_prepare) {', 1)[1].split('    bool zero_reset', 1)[0]
    assert 'InitializeSearchLocked' in skip
    assert 'near_search_.Reset' not in skip
    assert 'return;' in skip
    assert 'near_search_.Reset' in worker


def test_fresh_target_preempts_near_prefix_and_stop_cancels_it():
    source = SOURCE.read_text()
    handler = source.split('  void HandleSearchLocked(bool local)', 1)[1].split('  void HandleLastPath', 1)[0]
    assert handler.index('TargetFreshLocked()') < handler.index('if (!local && near_search_.Active())')
    assert 'if (state_ != ControlState::NEAR_ALIGN_REFRAME &&' in handler
    assert handler.index('CancelPlannedSearchLocked();') < handler.index('StepNearSearchLocked();')
    cancel = source.split('  void CancelPlannedSearchLocked()', 1)[1].split('  void HandleSearchLocked', 1)[0]
    assert 'near_search_.Cancel();' in cancel
    assert 'search_plan_cancel_ = true;' in cancel


def test_planned_prefix_uses_original_planner_hold_bands_and_all_axis_arrival():
    source = SOURCE.read_text()
    request = source.split('  bool RequestPlannedSearchLocked(', 1)[1].split('  void PlanSearchSegment(', 1)[0]
    assert 'search::PairedStep' in request
    assert 'search_plan_thread_.joinable()' in request
    planner = source.split('  void PlanSearchSegment(', 1)[1].split('  bool IsSearchState(', 1)[0]
    assert 'near_segment ?' in planner and 'joint_name == "joint2" || joint_name == "joint3"' in planner
    assert 'search::MakeHoldBand' in planner
    assert 'move_group->plan(plan)' in planner
    assert 'search_segment_positions_ = segment_positions;' in planner
    assert 'for (const auto & target : search_segment_positions_)' in source


def test_trajectory_publication_is_serialized_with_stop_and_target_cancel():
    source = SOURCE.read_text()
    planner = source.split('  void PlanSearchSegment(', 1)[1].split('  bool IsSearchState(', 1)[0]
    publishing = planner.split('arm_trajectory_publisher_->publish(trajectory);', 1)[0]
    guard = publishing.rsplit('std::lock_guard<std::mutex> lock(mutex_);', 1)[1]
    assert '!search_plan_cancel_' in guard
    assert '!cancel_requested_' in guard
    assert 'IsSearchState(state_)' in guard
    assert 'JointStateFreshLocked()' in guard


def test_upper_limit_reframe_is_bounded_planned_and_cannot_declare_grasp_ready():
    source = SOURCE.read_text()
    align = source.split('  void HandleAlignLocked()', 1)[1].split('  void HandleGraspReadyLocked()', 1)[0]
    reframe = align.split('search::UpperLimitBlocksAlignment', 1)[1].split('near_align_blocked_since_ = SteadyTime{};', 1)[0]
    assert 'PublishAlignmentJointLocked(horizontal_velocity, 0.0);' in reframe
    assert 'near_align_reframe_used_' in reframe
    assert 'ALIGN_J5_LIMIT_NEAR_REFRAME_EXHAUSTED' in reframe
    assert 'SetStateLocked(ControlState::NEAR_ALIGN_REFRAME' in reframe
    assert 'SetStateLocked(ControlState::GRASP_READY' not in reframe
    assert 'SetStateLocked(ControlState::ALIGN_COMPLETE' not in reframe
    finish = source.split('if (phase == search::NearPhase::COMPLETE)', 1)[1].split('  void StepLocalSearchLocked', 1)[0]
    assert 'SetStateLocked(ControlState::ALIGN, "NEAR_ALIGN_REFRAME_COMPLETE")' in finish
    assert 'state == ControlState::NEAR_ALIGN_REFRAME' in source.split('  bool IsSearchState(', 1)[1].split('  void PublishHoldTrajectoryLocked', 1)[0]


def test_search_cancel_is_an_explicit_no_endpoint_message_not_outside_hold_pose():
    source = SOURCE.read_text()
    hold = source.split('  void PublishHoldTrajectoryLocked()', 1)[1].split('  void CancelPlannedSearchLocked()', 1)[0]
    assert 'trajectory.header.frame_id = "piper_cancel_and_hold"' in hold
    assert 'trajectory.header.stamp = now();' in hold
    assert 'trajectory.points.resize' not in hold and 'positions.push_back' not in hold


def test_segment_handoff_cancels_old_path_before_next_snapshot_and_preflights_fresh_start():
    source = SOURCE.read_text()
    arrival = source.split('if (horizontal && vertical && all_reached)', 1)[1].split(
        '} else if (SteadyClock::now() >= search_segment_deadline_)', 1)[0]
    assert arrival.index('PublishHoldTrajectoryLocked();') < arrival.index('search_trajectory_active_ = false;')
    assert 'search_plan_retry_time_' in arrival and 'return;' in arrival
    planner = source.split('  void PlanSearchSegment(', 1)[1].split('  bool IsSearchState(', 1)[0]
    assert planner.index('search::StartStillMatchesFeedback(') < planner.index('arm_trajectory_publisher_->publish(trajectory);')
    assert 'SEARCH_START_CHANGED_REPLAN_' in planner
    assert 'bounds.min_position_, bounds.max_position_' in planner
