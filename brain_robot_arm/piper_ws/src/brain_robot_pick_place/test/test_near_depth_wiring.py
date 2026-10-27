"""Focused wiring regressions; numerical/shape behavior is tested in C++."""
from pathlib import Path
import yaml

PACKAGE = Path(__file__).parents[1]
EXECUTOR = PACKAGE / 'src/grasp_lift_executor.cpp'


def test_tf_transport_is_latest_dynamic_but_keeps_original_exact_time_gates():
    s = EXECUTOR.read_text()
    assert '*tf_buffer_, this, true, tf2_ros::DynamicListenerQoS(1).best_effort()' in s
    observe = s.split('bool ObserveLockedTarget(', 1)[1].split('bool ReadVisualBox(', 1)[0]
    assert 'lookupTransform(target, source, image_time,' in observe
    assert 'tf2::TimePointZero' not in observe
    assert 'image_age > target_timeout_s_' in observe


def test_pre_output_retry_discards_plan_and_cannot_replay_after_publication():
    s = EXECUTOR.read_text()
    execution = s.split('bool ExecuteArmTrajectory(', 1)[1].split('bool TrajectoryFeedbackReached(', 1)[0]
    before, after = execution.split('arm_trajectory_publisher_->publish(trajectory);', 1)
    assert '*observation_unavailable_before_output=false' in before
    assert 'simulation_only_ || cancel_requested_ || !rclcpp::ok()' in before
    assert '*observation_unavailable_before_output=true' in before
    assert '*observation_unavailable_before_output=true' not in after
    assert 'software_stop_publisher_->publish(stop)' in after
    assert 'cancel_requested_ = true' in after
    coarse = s.split('bool planning_blocked=false,pre_output_replan=false,observation_replan=false;', 1)[1]
    retry = coarse.split('if (!cancel_requested_ && pre_output_replan && rclcpp::ok())', 1)[1].split(
        'if (cancel_requested_ || !planning_blocked', 1)[0]
    assert 'DISCARD_PLAN_NO_OUTPUT' in retry and 'continue;' in retry
    assert 'ExecuteArmTrajectory' not in retry and 'publish(' not in retry
    approach = s.split('bool DepthApproachAndFreezeTerminal()', 1)[1].split(
        '[[gnu::noinline]] bool PlanLevelCenterApproach(', 1)[0]
    assert 'if (!WaitCoarseDepthView(reference, view))' in approach
    assert 'step != 0 && !WaitCoarseDepthView' not in approach


def test_rgb_callbacks_are_independent_of_default_group_without_relaxing_freshness():
    s = EXECUTOR.read_text()
    assert 'rgb_observation_group_ = create_callback_group(rclcpp::CallbackGroupType::MutuallyExclusive)' in s
    assert 'rgb_options.callback_group = rgb_observation_group_' in s
    subscriptions = s.split('raw_bbox_subscription_ =', 1)[1].split('if (near_depth_rgb_tracking_enabled_', 1)[0]
    assert subscriptions.count('}, rgb_options);') == 6
    assert 'std::mutex visual_mutex_' in s
    observe = s.split('bool ObserveLockedTarget(', 1)[1].split('bool ReadVisualBox(', 1)[0]
    assert 'image_age > target_timeout_s_' in observe and 'receipt_age > target_timeout_s_' in observe
    assert 'RGB_FRESHNESS_REJECT selected_stamp=' in observe
    assert 'return reject("STALE_RGB")' in observe


def test_calibration_response_has_independent_bounded_recovery_and_seed_uses_fresh_acquisition():
    s = EXECUTOR.read_text()
    read = s.split('if (near_depth_rgb_tracking_enabled_ && !simulation_only_) {', 1)[1].split(
        'target_point_subscription_ =', 1)[0]
    assert 'rmw_qos_profile_parameters, calibration_callback_group_' in read
    assert '}, calibration_callback_group_);' in read
    assert 'calibration_request_count_ >= 3' in read
    assert 'std::chrono::seconds(5)' in read
    assert 'generation != calibration_request_generation_' in read
    assert 'if (!near_depth::Valid(c))' in read
    seed = s.split('void PointGraspAndLift()', 1)[1].split('near_depth_tracking_active_ = true;', 1)[0]
    assert 'WaitCoarseDepthView(observed, seed_view)' in seed
    assert 'milliseconds(600)' not in seed
    wait = s.split('bool WaitCoarseDepthView(', 1)[1].split('bool CommitTerminalDepthLock(', 1)[0]
    assert 'std::chrono::duration<double>(scene_wait_s_)' in wait
    assert 'feedback_age<=target_timeout_s_' in wait
    assert 'feedback_receipt_age<=target_timeout_s_' in wait
    assert 'coarse_depth_quality_declined_' in wait
    assert 'near_last_command_image_stamp_ns_' in wait
    assert 'PublishTrajectory' not in wait and 'CommandRealGripper' not in wait


def test_feedback_delivery_is_independent_and_stale_acquisition_waits_without_output():
    s = EXECUTOR.read_text()
    feedback = s.split('feedback_observation_group_ = create_callback_group', 1)[1].split(
        'emergency_stop_subscription_ =', 1)[0]
    assert 'feedback_options.callback_group = feedback_observation_group_' in feedback
    assert feedback.count('}, feedback_options);') == 3
    assert feedback.count('rclcpp::SensorDataQoS().keep_last(1)') == 3
    assert 'latest_joint_state_ = *message' in feedback
    assert 'message->header.stamp =' not in feedback
    wait = s.split('bool WaitCoarseDepthView(', 1)[1].split('bool CommitTerminalDepthLock(', 1)[0]
    invalid = wait.split('if (!feedback_valid)', 1)[1].split('bool predicted', 1)[0]
    assert 'NO_MOTION_OUTPUT' in invalid and 'continue;' in invalid
    assert 'return true' not in invalid and 'return false' not in invalid
    assert 'feedback_age<=target_timeout_s_' in wait


def test_coarse_stage_waits_opportunistically_for_exact_center_but_terminal_remains_strict():
    s = EXECUTOR.read_text()
    body = s.split('// Pin THIS RGB stamp', 1)[1].split('// Waiting never renews', 1)[0]
    assert 'center_observations_.find(image_time.nanoseconds())' in body
    assert '!coarse_localization_active_ || collecting_terminal_center_ ||' in body
    assert 'center_observation::OptionalPairWindowOpen(age, receipt_age_now, target_timeout_s_)' in body
    assert 'PAIR_FRESHNESS_EXPIRED' in body and 'if (!feedback_fresh())' in body
    assert 'NO_FINAL_CENTER_NO_CLOSE' in body
    assert 'now()' in body and 'image_time =' not in body


def test_near_depth_is_in_original_executor_and_search_depth_contract_unchanged():
    p = yaml.safe_load((PACKAGE.parent / 'brain_robot_ball_pick/config/cube_task_real.yaml').read_text())
    grasp = p['grasp_lift_executor']['ros__parameters']
    # 8b019a5 restores the static-target descent path after the live regression.
    assert not grasp['near_depth_rgb_tracking_enabled'] or grasp['automatic_rgb_approach_enabled']
    assert grasp['static_target_lock'] and grasp['fresh_jaw_capture_required']
    assert not grasp['preserve_aligned_grasp_orientation']
    assert not grasp['visual_microsteps_enabled']
    d = yaml.safe_load((PACKAGE.parent / 'brain_robot_ball_pick/config/cube_detector.yaml').read_text())
    assert d['cube_detector']['ros__parameters']['require_depth_for_target_valid']


def test_prediction_retains_lock_and_measurement_stamp_and_uses_exact_tf():
    s = EXECUTOR.read_text()
    body = s[s.index('bool ObserveLockedTarget('):s.index('bool ReadVisualBox(')]
    # The approved coarse RGB-D stage may refresh the same identity; RGB
    # prediction after the deliberate terminal commit must remain immutable.
    coarse_start = body.index('if (coarse_depth_tracking_ && !coarse_motion_in_progress_) {')
    coarse_end = body.index('geometry_msgs::msg::PointStamped camera;', coarse_start)
    assert 'locked_target_reference_ = reference;' in body[coarse_start:coarse_end]
    assert 'locked_target_reference_ =' not in body[:coarse_start] + body[coarse_end:]
    assert 'measured_same_image = !terminal_target_frozen_' in body
    assert 'depth_valid_ =' not in body and 'target_valid_ =' not in body
    assert 'tf2::TimePointZero' not in body
    assert 'image_time,' in body
    assert 'latest_joint_state_' in body
    assert 'near_seed_stamp_ns_ = rclcpp::Time(reference.header.stamp).nanoseconds()' in body
    assert 'if (!near_seed_.valid || (coarse_depth_tracking_ && !coarse_motion_in_progress_))' in body
    seed = body.index('near_seed_stamp_ns_ =')
    assert body.index('if (measured_same_image)') < seed < body.index('if (!measured_same_image)', seed)
    assert 'return reject("MEASURED_TARGET_CHANGED")' in body
    assert 'near_depth::PredictionRejection' in body
    # A clipped raw contour can only RECOVER an already qualified identity;
    # it cannot seed a new lock or supply a fabricated colour/depth centroid.
    assert 'near_last_full_rgb_view_.valid && raw_box_valid_' in body
    assert 'near_depth::Cropped(raw_box_' in body
    assert 'view.recovering = recovering' in body
    commit = s[s.index('bool CommitTerminalDepthLock('):s.index('bool RemeasureTerminalTarget(')]
    assert '!coarse_depth_tracking_ || terminal_target_frozen_' in commit
    assert 'coarse_depth_tracking_ = false;' in commit
    assert 'terminal_target_frozen_ = true;' in commit


def test_actual_adapter_stop_and_final_capture_checks_remain():
    s = EXECUTOR.read_text()
    execute = s[s.index('bool ExecuteArmTrajectory('):s.index('bool TrajectoryFeedbackReached(')]
    assert execute.index('const bool initial_observation_ok = observation_ok()') < execute.index('arm_trajectory_publisher_->publish')
    assert 'if (!initial_observation_ok || matched_observation_generation_ != generation)' in execute
    assert 'if (!current_observation_ok)' in execute
    assert 'adapter_disarm_client_->async_send_request' in execute
    assert 'response->success' in execute
    assert execute.index('software_stop_publisher_->publish(stop)') < execute.index(
        'adapter_disarm_client_->async_send_request')
    assert 'DisableArm(' not in execute and 'ResetPiper(' not in execute
    capture = s[s.index('bool FreshFaceInsideJaws()'):s.index('bool WaitForGripperCommand(')]
    assert 'ObserveLockedTarget(face, capture_stamp, predicted, nullptr, &capture_info, nullptr,' in capture
    assert '&capture_view, partial_approach_capture)' in capture
    assert 'FaceInsideJawCapture(' in capture
    assert 'opening = JointPosition(latest_gripper_feedback_' in capture
    assert 'measurement_stamp=' in capture and 'MODEL_MOUNT_NOT_EXTERNAL_CALIBRATION' in capture
    finish = s[s.index('void FinishGraspAndLift('):s.index('bool VerifyGraspContact(')]
    assert finish.index('!FreshFaceInsideJaws()') < finish.index('near_depth_tracking_active_ = false')
    assert finish.index('near_depth_tracking_active_ = false') < finish.index('CommandRealGripper(false)')
