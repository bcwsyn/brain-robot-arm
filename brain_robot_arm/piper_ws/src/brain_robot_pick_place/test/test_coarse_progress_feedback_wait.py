"""Compile the actual wait method in a command-free, ROS-free harness."""
from pathlib import Path
import re
import subprocess


SOURCE = Path(__file__).parents[1] / 'src/grasp_lift_executor.cpp'


def wait_method(text):
    start = text.index('  std::shared_ptr<moveit::core::RobotState> WaitForCoarseProgressFeedback()')
    opening = text.index('\n  {', start) + 3
    depth, end = 1, opening + 1
    while depth:
        depth += (text[end] == '{') - (text[end] == '}')
        end += 1
    return text[start:end]


def test_actual_wait_keeps_target_and_repeats_until_real_receipt_or_cancel(tmp_path):
    source = r'''
#include <atomic>
#include <cassert>
#include <chrono>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>
namespace moveit { namespace core { struct RobotState { int sample; }; } }
namespace rclcpp { bool ok() {return true;} }
#define RCLCPP_INFO(...) ((void)0)
#define RCLCPP_WARN_THROTTLE(...) ((void)0)
using namespace std::chrono_literals;
struct Harness {
  std::mutex feedback_mutex_;
  std::chrono::steady_clock::time_point joint_state_received_time_{};
  std::atomic_bool cancel_requested_{false};
  std::vector<std::string> diagnostics;
  std::string target="frozen_original_target", stage="DEPTH_GUIDED_COARSE_APPROACH";
  bool model_valid=true;
  int sample=0, conversions=0;
  void PublishDiagnostic(const std::string & s) {diagnostics.push_back(s);}
  void Receive(int value) {
    std::lock_guard<std::mutex> lock(feedback_mutex_);
    sample=value;joint_state_received_time_=std::chrono::steady_clock::now();
  }
  std::shared_ptr<moveit::core::RobotState> FreshMeasuredState(const std::string & s) {
    assert(s=="COARSE_MEASURED_FORWARD_PROGRESS");++conversions;
    std::lock_guard<std::mutex> lock(feedback_mutex_);
    if(!model_valid || joint_state_received_time_==std::chrono::steady_clock::time_point{} ||
       std::chrono::duration<double>(std::chrono::steady_clock::now()-joint_state_received_time_).count()>1.)
      return nullptr;
    return std::make_shared<moveit::core::RobotState>(moveit::core::RobotState{sample});
  }
WAIT_METHOD
};
int main() {
  // No artificial delay on a usable real receipt.
  Harness ready;ready.Receive(7);
  auto state=ready.WaitForCoarseProgressFeedback();assert(state && state->sample==7);
  assert(ready.diagnostics.empty() && ready.conversions==1);
  // A short outage must not be accepted as fresh; a long wait must not expire
  // just because the original one-second freshness threshold has elapsed.
  Harness h;
  auto result=std::async(std::launch::async,[&]{return h.WaitForCoarseProgressFeedback();});
  assert(result.wait_for(1200ms)==std::future_status::timeout);
  h.Receive(8);assert(result.wait_for(250ms)==std::future_status::ready);
  assert(result.get()->sample==8);
  assert(h.target=="frozen_original_target" && h.stage=="DEPTH_GUIDED_COARSE_APPROACH");
  assert(h.diagnostics.size()==2 && h.conversions==1);
  // Repeatable local recovery, no trajectory replay or target replacement.
  for(int i=0;i<4;++i) {
    {std::lock_guard<std::mutex> lock(h.feedback_mutex_);
     h.joint_state_received_time_=std::chrono::steady_clock::now()-2s;}
    auto again=std::async(std::launch::async,[&]{return h.WaitForCoarseProgressFeedback();});
    assert(again.wait_for(40ms)==std::future_status::timeout);
    h.Receive(20+i);assert(again.wait_for(250ms)==std::future_status::ready);
    assert(again.get()->sample==20+i);
    assert(h.target=="frozen_original_target" && h.stage=="DEPTH_GUIDED_COARSE_APPROACH");
  }
  Harness cancelled;
  auto pending=std::async(std::launch::async,[&]{return cancelled.WaitForCoarseProgressFeedback();});
  assert(pending.wait_for(40ms)==std::future_status::timeout);
  cancelled.cancel_requested_=true;
  assert(pending.wait_for(150ms)==std::future_status::ready && !pending.get());
  assert(cancelled.conversions==0 && cancelled.diagnostics.back()==
    "COARSE_PROGRESS_FEEDBACK_WAIT_CANCELLED_NO_OUTPUT");
  // A structural/model rejection is not disguised as an endless receipt wait.
  Harness invalid;invalid.Receive(9);invalid.model_valid=false;
  assert(!invalid.WaitForCoarseProgressFeedback() && invalid.diagnostics.empty());
}
'''.replace('WAIT_METHOD', wait_method(SOURCE.read_text()))
    cpp = tmp_path / 'coarse_wait.cpp'
    binary = tmp_path / 'coarse_wait'
    cpp.write_text(source)
    subprocess.run(['/usr/bin/c++', '-std=c++17', '-pthread', str(cpp), '-o', str(binary)],
                   check=True, timeout=30)
    subprocess.run([str(binary)], check=True, timeout=8)


def test_only_settled_progress_callsite_waits_and_no_command_or_model_mutation():
    text = SOURCE.read_text()
    method = wait_method(text)
    assert text.count('WaitForCoarseProgressFeedback();') == 1
    assert 'receipt_age_s <= 1.0' in method
    assert 'rclcpp::ok() && !cancel_requested_' in method
    assert 'FreshMeasuredState("COARSE_MEASURED_FORWARD_PROGRESS")' in method
    assert 'milliseconds(20)' in method
    for forbidden in ('arm_trajectory_publisher_', 'gripper_command_publisher_',
                      'ObserveLockedTarget(', 'WaitCoarseDepthView(',
                      'FreezeReliableDepthModel(', 'cancel_requested_ = false',
                      'header.stamp ='):
        assert forbidden not in method
    assert not re.search(r'joint_state_received_time_\s*=(?!=)', method)
    wiring = text.split('if (!ExecuteVisualPose(target, state, "AUTOMATIC_RGB_STEP_COARSE_"', 1)[1]
    assert wiring.index('WaitForCoarseProgressFeedback();') < wiring.index('const auto capture=ApproachAnchor();')


def test_feedback_group_runs_on_reserved_executor_and_joins_after_worker():
    text = SOURCE.read_text()
    creation = text.split('feedback_observation_group_ = create_callback_group(', 1)[1]
    assert creation.startswith('\n      rclcpp::CallbackGroupType::MutuallyExclusive, false);')
    constructor = text.split('~GraspLiftExecutor()', 1)[0]
    setup = constructor.split('feedback_observation_executor_ =', 1)[1]
    assert 'feedback_observation_group_, get_node_base_interface()' in setup
    assert 'feedback_observation_executor_->spin();' in setup
    assert 'arm_trajectory_publisher_' not in setup
    destructor = text.split('~GraspLiftExecutor()', 1)[1].split('void SetMoveItInterfaces(', 1)[0]
    assert destructor.index('worker_.join();') < destructor.index('feedback_observation_executor_->cancel();')
    assert destructor.index('feedback_observation_executor_->cancel();') < destructor.index('feedback_observation_thread_.join();')
