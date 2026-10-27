"""Compile actual pause/recovery code with virtual time; no ROS or hardware."""
from pathlib import Path
import subprocess


PACKAGE = Path(__file__).parents[1]
SOURCE = PACKAGE / 'src/grasp_lift_executor.cpp'
BEFORE = Path('/home/johnwick/brain_robot_logs/settle_feedback_wait_20261024.xFAjvL'
              '/before/grasp_lift_executor.cpp')


def method(text, signature):
    start = text.index(signature)
    brace = text.index('\n  {', start) + 3
    depth, end = 1, brace + 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]


def test_actual_pause_and_settle_recovery_with_virtual_time(tmp_path):
    text = SOURCE.read_text()
    pause = method(text, '  bool BeginMatchedObservationWait(')
    start = text.index('      const auto measured = FreshMeasuredState(stage + "_SETTLE");')
    end = text.index('      bool reached = true;', start)
    settle = text[start:end]
    harness = r'''
#include <atomic>
#include <cassert>
#include <chrono>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
#include "brain_robot_pick_place/matched_observation_wait.hpp"
namespace matched_observation = brain_robot_pick_place::matched_observation;
static int64_t now_ns=0, cancel_at=-1;
static std::atomic_bool *cancel_slot=nullptr;
static void advance(std::chrono::nanoseconds amount) {
  now_ns+=amount.count();
  if(cancel_at>=0 && now_ns>=cancel_at && cancel_slot) {*cancel_slot=true;}
}
namespace std::chrono {
struct FakeClock {
  using rep=int64_t; using period=std::nano; using duration=nanoseconds;
  using time_point=std::chrono::time_point<FakeClock>; static constexpr bool is_steady=true;
  static time_point now() {return time_point(duration(now_ns));}
};
}
namespace std::this_thread {
template<class Rep,class Period> void fake_sleep_for(std::chrono::duration<Rep,Period> value) {
  ::advance(std::chrono::duration_cast<std::chrono::nanoseconds>(value));
}
}
#define steady_clock FakeClock
#define sleep_for fake_sleep_for
#define RCLCPP_INFO(...) ((void)0)
#define RCLCPP_ERROR(...) ((void)0)
#define RCLCPP_WARN_THROTTLE(...) ((void)0)
namespace rclcpp {bool ok() {return true;}}
namespace std_srvs::srv {struct Trigger {struct Request {};};}
struct Response {bool success=true; std::string message="CANCELLED_NO_OUTPUT_V1 6 0 0 0 0 0 0";};
struct Client {
  bool available=true; int sends=0,removes=0; double reply_after=0.;
  std::shared_ptr<Response> response=std::make_shared<Response>();
  struct Future {
    Client *owner;
    std::future_status wait_for(std::chrono::milliseconds step) {
      advance(step);
      return now_ns*1e-9>=owner->reply_after ? std::future_status::ready : std::future_status::timeout;
    }
    std::shared_ptr<Response> get() {return owner->response;}
  };
  bool service_is_ready() {return available;}
  Future async_send_request(std::shared_ptr<std_srvs::srv::Trigger::Request>) {++sends;return {this};}
  void remove_pending_request(Future &) {++removes;}
};
struct Arm {void *getRobotModel() {return this;}};
struct Harness {
  std::atomic_bool cancel_requested_{false};
  bool real_trajectory_paused_for_observation_=false, matched_observation_waiting_=false;
  bool automatic_rgb_approach_enabled_=true, near_depth_tracking_active_=true;
  bool simulation_only_=false, p4_open_loop_enabled_=false, invalid=false, fresh_initial=false;
  bool frozen_stamp=false;
  double gap_until=0.,trajectory_feedback_timeout_s_=45.,trajectory_feedback_tolerance_rad_=.035;
  std::mutex published_state_mutex_;
  std::string last_published_state_="ORIGINAL_STAGE",matched_observation_resume_state_;
  std::string target="original_target",stage="AUTOMATIC_RGB_STEP_COARSE_26";
  std::vector<std::string> diagnostic;
  std::vector<double> observation_pause_target_;
  std::shared_ptr<Client> adapter_observation_pause_client_=std::make_shared<Client>();
  std::shared_ptr<Arm> arm_=std::make_shared<Arm>();
  Harness() {now_ns=0;cancel_at=-1;cancel_slot=&cancel_requested_;}
  void PublishDiagnostic(const std::string &s) {diagnostic.push_back(s);}
  void PublishState(const std::string &) {}
  std::shared_ptr<int> FreshMeasuredState(const std::string &) {
    return fresh_initial ? std::make_shared<int>(1) : nullptr;
  }
  matched_observation::Sample ObservationWaitFeedbackStatus(
      std::vector<double> *actual=nullptr,int64_t *stamp=nullptr) {
    if(invalid) {return matched_observation::Sample::REJECTED;}
    if(now_ns*1e-9<gap_until) {return matched_observation::Sample::FEEDBACK_UNAVAILABLE;}
    if(actual) {*actual=std::vector<double>(6,0.);}
    if(stamp) {*stamp=frozen_stamp ? 1 : 1000000000+now_ns;}
    return matched_observation::Sample::READY;
  }
PAUSE_METHOD
  bool settle(bool *observation_replan) {
SETTLE_PREFIX
    return true;
  }
};
int main() {
  // Service discovery/request stays single: a >45s reply does not time out in
  // this opt-in recovery, and cannot authorize motion without a real reply.
  {Harness h;h.adapter_observation_pause_client_->reply_after=60.;bool replan=false;
   assert(!h.settle(&replan) && replan);
   assert(h.adapter_observation_pause_client_->sends==1);
   assert(now_ns>=60500000000LL && h.real_trajectory_paused_for_observation_);
   assert(h.target=="original_target");}
  // Absent feedback is NOT counted as physical settling time. Recovery waits
  // >2 original budgets, then requires original 0.5s advancing-stamp stability.
  {Harness h;h.gap_until=130.;bool replan=false;
   assert(!h.settle(&replan) && replan && now_ns>=130500000000LL);
   assert(h.adapter_observation_pause_client_->sends==1);}
  // Default, non-opt-in observation pause keeps its original finite behavior.
  {Harness h;h.adapter_observation_pause_client_->reply_after=60.;
   assert(!h.BeginMatchedObservationWait());
   assert(h.adapter_observation_pause_client_->removes==1 && now_ns<=45100000000LL);}
  {Harness h;h.gap_until=130.;assert(!h.BeginMatchedObservationWait());
   assert(now_ns<=45100000000LL);}
  // A physical mismatch and a cached single sample are NOT waiting-for-data.
  {Harness h;h.adapter_observation_pause_client_->response->message=
     "CANCELLED_NO_OUTPUT_V1 6 0.1 0 0 0 0 0";bool replan=false;
   assert(!h.settle(&replan) && !replan && now_ns<=45100000000LL);}
  {Harness h;h.frozen_stamp=true;bool replan=false;
   assert(!h.settle(&replan) && !replan && now_ns<=45100000000LL);}
  // Cancellation and invalid/model feedback cannot turn into an implicit retry.
  {Harness h;h.gap_until=130.;cancel_at=5000000000LL;bool replan=false;
   assert(!h.settle(&replan) && !replan && h.cancel_requested_);}
  {Harness h;h.adapter_observation_pause_client_->reply_after=60.;
   cancel_at=5000000000LL;bool replan=false;
   assert(!h.settle(&replan) && !replan);
   assert(h.adapter_observation_pause_client_->removes==1);}
  {Harness h;h.invalid=true;bool replan=false;assert(!h.settle(&replan) && !replan);
   assert(h.adapter_observation_pause_client_->sends==0);}
  {Harness h;h.arm_.reset();bool replan=false;assert(!h.settle(&replan) && !replan);
   assert(h.adapter_observation_pause_client_->sends==0);}
  {Harness h;h.adapter_observation_pause_client_->response->success=false;bool replan=false;
   assert(!h.settle(&replan) && !replan);}
  {Harness h;h.fresh_initial=true;bool replan=false;assert(h.settle(&replan) && !replan);
   assert(h.adapter_observation_pause_client_->sends==0);}
  {Harness h;bool replan=false;h.p4_open_loop_enabled_=true;
   assert(!h.settle(&replan) && !replan && h.adapter_observation_pause_client_->sends==0);}
}
'''.replace('PAUSE_METHOD', pause).replace('SETTLE_PREFIX', settle)
    cpp = tmp_path / 'settle_recovery.cpp'
    binary = tmp_path / 'settle_recovery'
    cpp.write_text(harness)
    subprocess.run(['/usr/bin/c++', '-std=c++17', '-pthread', '-I', str(PACKAGE/'include'),
                    str(cpp), '-o', str(binary)], check=True, timeout=30)
    subprocess.run([str(binary)], check=True, timeout=8)


def test_change_scope_and_original_freshness_and_target_logic():
    from test_servo_stop_wait import normalize_worker_stop
    from test_resume_travel_ledger import normalize_ledger_patch
    before, after = BEFORE.read_text(), SOURCE.read_text()
    after = normalize_ledger_patch(after)
    before = before.replace(method(before, '  bool StopServo('), '')
    after = normalize_worker_stop(after.replace(method(after, '  bool StopServo('), ''))
    # The later frozen-handoff patch has its own exact scope/admission tests.
    for signature in ('  bool BeginMatchedObservationWait(', '  bool ExecuteVisualPose(',
                      '  bool FreezeReliableDepthModel('):
        before = before.replace(method(before, signature), '')
        after = after.replace(method(after, signature), '')
    assert before == after
    source = SOURCE.read_text()
    prefix = source.split('const auto measured = FreshMeasuredState(stage + "_SETTLE");', 1)[1]
    prefix = prefix.split('bool reached = true;', 1)[0]
    assert 'BeginMatchedObservationWait(true)' in prefix
    assert prefix.index('BeginMatchedObservationWait(true)') < prefix.index('*observation_replan = true')
    for forbidden in ('arm_trajectory_publisher_', 'gripper_command_publisher_',
                      'cancel_requested_ = false', 'FreezeReliableDepthModel(',
                      'header.stamp =', 'joint_state_received_time_ ='):
        assert forbidden not in prefix
