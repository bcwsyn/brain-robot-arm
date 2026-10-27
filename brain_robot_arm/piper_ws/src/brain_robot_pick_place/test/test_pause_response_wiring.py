"""Source wiring checks; actual callback scheduling is verified in isolated rclcpp."""
from pathlib import Path

SOURCE = Path(__file__).parents[1] / 'src/grasp_lift_executor.cpp'


def test_pause_response_group_is_retained_and_separate_from_default_callbacks():
    s = SOURCE.read_text()
    creation = s.split('observation_pause_callback_group_ = create_callback_group(', 1)[1]
    assert creation.startswith('\n      rclcpp::CallbackGroupType::MutuallyExclusive, false);')
    client = creation.split('adapter_observation_pause_client_ = create_client', 1)[1].split(';', 1)[0]
    assert 'rmw_qos_profile_services_default,' in client
    assert 'observation_pause_callback_group_' in client
    assert 'rclcpp::CallbackGroup::SharedPtr observation_pause_callback_group_;' in s


def test_only_pause_group_has_reserved_executor_and_shutdown_joins_after_worker():
    s = SOURCE.read_text()
    constructor = s.split('~GraspLiftExecutor()', 1)[0]
    setup = constructor.split('observation_pause_executor_ =', 1)[1]
    assert 'std::make_unique<rclcpp::executors::SingleThreadedExecutor>()' in setup
    assert 'observation_pause_executor_->add_callback_group(\n      observation_pause_callback_group_, get_node_base_interface());' in setup
    assert 'add_node(' not in setup
    assert 'observation_pause_thread_ = std::thread([this]()' in setup
    assert 'observation_pause_executor_->spin();' in setup
    assert 'cancel_requested_ = true;' in setup
    assert 'publish(' not in setup
    destructor = s.split('~GraspLiftExecutor()', 1)[1].split('void SetMoveItInterfaces(', 1)[0]
    assert destructor.index('cancel_requested_ = true;') < destructor.index('worker_.join();')
    assert destructor.index('worker_.join();') < destructor.index('observation_pause_executor_->cancel();')
    assert destructor.index('observation_pause_executor_->cancel();') < destructor.index('observation_pause_thread_.join();')


def test_pause_waits_for_reply_with_existing_budget_and_keeps_freshness_and_no_replay():
    s = SOURCE.read_text()
    pause = s.split('bool BeginMatchedObservationWait(', 1)[1].split('bool ObserveLockedTarget(', 1)[0]
    assert 'future.wait_for(std::chrono::milliseconds(600))' not in pause
    assert 'future.wait_for(std::chrono::milliseconds(20))' in pause
    assert 'matched_observation::AwaitPauseReply(' in pause
    assert 'std::chrono::steady_clock::now() >= reply_deadline' in pause
    assert 'remove_pending_request(future)' in pause
    assert 'std::chrono::duration<double>(trajectory_feedback_timeout_s_)' in pause
    assert 'ObservationWaitFeedbackStatus(&actual, &stamp_ns)' in pause
    assert 'matched_observation::StationaryWindow stability;' in pause
    guard = pause.split('if (feedback == matched_observation::Sample::FEEDBACK_UNAVAILABLE ||', 1)[1].split('else if', 1)[0]
    assert '!matched_observation::PauseTargetReached(actual, observation_pause_target_,\n          trajectory_feedback_tolerance_rad_)' in guard
    assert 'trajectory_feedback_tolerance_rad_ =' not in pause
    assert 'REPLAN_FROM_ACTUAL_NOT_OLD_ENDPOINT' in pause
    assert '{stability.Reset();}' in guard
    assert 'matched_observation::ParsePauseTarget(response->message, observation_pause_target_)' in pause
    assert 'stability.Observe(actual, stamp_ns,' in pause
    assert pause.index('RGB_TF_OLD_TRAJECTORY_CANCELLED_ACK_AND_SETTLED_NO_REPLAY') < pause.index(
        'PublishState("WAITING_FOR_MATCHED_RGB_TF")')
    assert 'cancel_requested_ = false' not in pause
    assert 'arm_trajectory_publisher_->publish' not in pause


def test_fatal_pause_rejections_remain_explicit_and_timing_is_not_admitted_as_fresh():
    s = SOURCE.read_text()
    pause = s.split('bool BeginMatchedObservationWait(', 1)[1].split('bool ObserveLockedTarget(', 1)[0]
    for reason in ['SERVICE_UNAVAILABLE', 'RESPONSE_WAIT_BUDGET_EXPIRED', 'RESPONSE_REJECTED',
                   'CANCELLED_OR_SHUTDOWN', 'INVALID_ACTUAL_FEEDBACK',
                   'SETTLE_TIMEOUT', 'INVALID_LAST_COMMAND_RECEIPT']:
        assert f'pause_rejected("{reason}")' in pause
    assert 'RGB_TF_PAUSE_ACK elapsed_ms=' in pause
    assert 'RGB_TF_PAUSE_FAILED reason=' in pause


def test_wait_feedback_exit_reports_original_snapshot_without_changing_the_gate():
    s = SOURCE.read_text()
    gate = s.split('matched_observation::Sample ObservationWaitFeedbackStatus(', 1)[1].split(
        'bool BeginMatchedObservationWait(', 1)[0]
    assert 'received, age, receipt_age, complete, target_timeout_s_' in gate
    assert 'std::isfinite(positions.back())' in gate
    for detail in ['stamp_ns=', 'source_age_s=', 'receipt_age_s=', 'fresh_limit_s=',
                   'trajectory_active=', 'pause_ack=']:
        assert detail in gate
    assert 'target_timeout_s_ =' not in gate
    assert 'publish(' not in gate
    assert 'sleep_for' not in gate


def test_wait_only_accepts_fresh_before_and_after_attempt_and_never_clears_external_stop():
    s = SOURCE.read_text()
    wait = s.split('bool ObserveLockedTarget(', 1)[1].split('bool ObserveLockedTargetOnce(', 1)[0]
    assert 'return rclcpp::ok() && !cancel_requested_;' in wait
    assert wait.index('const auto before = ObservationWaitFeedbackStatus();') < wait.index(
        'const bool observed = attempt();') < wait.index('const auto after = ObservationWaitFeedbackStatus();')
    assert 'if (before != matched_observation::Sample::READY) {return before;}' in wait
    assert 'if (after != matched_observation::Sample::READY) {return after;}' in wait
    assert 'near_observation_feedback_unavailable_' in wait
    assert 'cancel_requested_ = false' not in wait
    pause = s.split('bool BeginMatchedObservationWait(', 1)[1].split('bool ObserveLockedTarget(', 1)[0]
    assert 'if (!real_trajectory_paused_for_observation_)' in pause
    assert pause.index('future.get()') < pause.index('real_trajectory_paused_for_observation_ = true') < pause.index(
        'matched_observation::StationaryWindow stability;')
