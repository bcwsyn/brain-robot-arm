"""Actual stop method with virtual time, plus exact worker/scope checks; no ROS/CAN."""
from pathlib import Path
import os
import subprocess
import pytest

from test_settle_feedback_recovery import method

PACKAGE = Path(__file__).parents[1]
SOURCE = PACKAGE / 'src/grasp_lift_executor.cpp'
BEFORE = Path('/home/johnwick/brain_robot_logs/servo_stop_wait_20261024.FKhfAa'
              '/before/grasp_lift_executor.cpp')
OLD_WORKER_STOP = '''    if (!StopServo()) {
      Fail("SERVO_STOP_FAILED");
      return;
    }'''
NEW_WORKER_STOP = '''    if (!StopServo(!simulation_only_ && automatic_rgb_approach_enabled_ && !p4_open_loop_enabled_)) {
      // The stop callback owns cancellation/ESTOP reporting. Do not append an
      // unrelated service fault that would veto an otherwise reviewed CAN recovery.
      if (!cancel_requested_ && rclcpp::ok()) {Fail("SERVO_STOP_FAILED");}
      return;
    }'''


def normalize_worker_stop(text):
    return text.replace(NEW_WORKER_STOP, OLD_WORKER_STOP)


def test_exact_scope_and_wait_is_opt_in_only_from_worker():
    from test_resume_travel_ledger import normalize_ledger_patch
    before, after = BEFORE.read_text(), SOURCE.read_text()
    after = normalize_ledger_patch(after)
    assert after.count(NEW_WORKER_STOP) == 1
    for text in (before, after):
        assert text.count('StopServo(') == 5  # definition and four original calls
    assert before.replace(method(before, '  bool StopServo('), '') == normalize_worker_stop(
        after.replace(method(after, '  bool StopServo('), ''))
    assert method(after, '  bool FreezeReliableDepthModel(') == method(
        before, '  bool FreezeReliableDepthModel(')
    worker = method(after, '  void PointGraspAndLift(')
    assert worker.index(NEW_WORKER_STOP) < worker.index('WaitForTargetModel(')
    assert worker.index(NEW_WORKER_STOP) < worker.index('WaitCoarseDepthView(')
    body = method(after, '  bool StopServo(')
    for forbidden in ('arm_trajectory_publisher_', 'gripper_command_publisher_',
                      'cancel_requested_ =', 'near_seed_', 'locked_center_', 'clear_fault'):
        assert forbidden not in body


def test_actual_stop_method_delayed_reply_cancel_reject_and_default(tmp_path):
    body = method(SOURCE.read_text(), '  bool StopServo(')
    harness = r'''
#include <cassert>
#include <chrono>
#include <future>
#include <memory>
#include <string>
#include <vector>
static double clock_s=0, cancel_at=-1, shutdown_at=-1;
static bool cancelled=false, running=true;
static void advance(double d) {
 clock_s+=d;
 if(cancel_at>=0 && clock_s>=cancel_at)cancelled=true;
 if(shutdown_at>=0 && clock_s>=shutdown_at)running=false;
}
namespace rclcpp {bool ok(){return running;}}
namespace std_srvs::srv {struct Trigger {struct Request {};};}
#define RCLCPP_WARN_THROTTLE(...) ((void)0)
#define RCLCPP_ERROR(...) ((void)0)
struct Response {bool success=true;std::string message="confirmed stop";};
struct Client {
 double service_after=0,reply_after=0;int sends=0,removes=0;
 std::shared_ptr<Response> response=std::make_shared<Response>();
 struct Future {
  Client *owner;
  template<class R,class P> std::future_status wait_for(std::chrono::duration<R,P> duration) {
   if(clock_s<owner->reply_after)advance(std::chrono::duration<double>(duration).count());
   return clock_s>=owner->reply_after ? std::future_status::ready : std::future_status::timeout;
  }
  auto get(){return owner->response;}
 };
 template<class R,class P> bool wait_for_service(std::chrono::duration<R,P> duration) {
  if(clock_s<service_after)advance(std::chrono::duration<double>(duration).count());
  return clock_s>=service_after;
 }
 Future async_send_request(std::shared_ptr<std_srvs::srv::Trigger::Request>) {++sends;return {this};}
 void remove_pending_request(Future &){++removes;}
};
struct Harness {
 bool &cancel_requested_=cancelled;
 std::shared_ptr<Client> servo_stop_client_=std::make_shared<Client>();
 std::vector<std::string> events;
 Harness(){clock_s=0;cancel_at=shutdown_at=-1;cancelled=false;running=true;}
 void PublishDiagnostic(const std::string &s){events.push_back(s);}
METHOD
};
int main(){
 {Harness h;h.servo_stop_client_->service_after=60;h.servo_stop_client_->reply_after=120;
  assert(h.StopServo(true));assert(clock_s>=120 && h.servo_stop_client_->sends==1);}
 {Harness h;h.servo_stop_client_->reply_after=4;
  assert(!h.StopServo());assert(clock_s==3 && h.servo_stop_client_->sends==1);
  assert(h.servo_stop_client_->removes==1);}
 {Harness h;h.servo_stop_client_->service_after=4;
  assert(!h.StopServo());assert(clock_s==3 && h.servo_stop_client_->sends==0);}
 {Harness h;h.servo_stop_client_->response->success=false;
  assert(!h.StopServo(true));assert(h.servo_stop_client_->sends==1);}
 {Harness h;h.servo_stop_client_->service_after=60;cancel_at=5;
  assert(!h.StopServo(true));assert(h.servo_stop_client_->sends==0 && clock_s<5.2);}
 {Harness h;h.servo_stop_client_->reply_after=120;cancel_at=5;
  assert(!h.StopServo(true));assert(h.servo_stop_client_->sends==1);
  assert(h.servo_stop_client_->removes==1 && clock_s<5.2);}
 {Harness h;h.servo_stop_client_->reply_after=120;shutdown_at=5;
  assert(!h.StopServo(true));assert(h.servo_stop_client_->sends==1);
  assert(h.servo_stop_client_->removes==1 && clock_s<5.2);}
 {Harness h;cancelled=true;assert(!h.StopServo(true));assert(h.servo_stop_client_->sends==0);}
 {Harness h;assert(h.StopServo());assert(h.servo_stop_client_->sends==1);}
}
'''.replace('METHOD', body)
    cpp, binary = tmp_path / 'servo_stop.cpp', tmp_path / 'servo_stop'
    cpp.write_text(harness)
    subprocess.run(['/usr/bin/c++', '-std=c++17', str(cpp), '-o', str(binary)],
                   check=True, timeout=30)
    subprocess.run([str(binary)], check=True, timeout=8)


@pytest.mark.skipif(os.environ.get('PIPER_SERVO_STOP_DDS_TEST') != '1',
                    reason='explicit isolated ROS domain 79 only; no controller/CAN')
def test_actual_method_with_real_dds_reply_and_cancel(tmp_path):
    assert os.environ.get('ROS_DOMAIN_ID') == '79'
    body = method(SOURCE.read_text(), '  bool StopServo(')
    harness = r'''
#include <atomic>
#include <cassert>
#include <chrono>
#include <future>
#include <thread>
#include <rclcpp/rclcpp.hpp>
#include <std_srvs/srv/trigger.hpp>
using namespace std::chrono_literals;
struct StopFixture : rclcpp::Node {
 std::atomic_bool cancel_requested_{false};
 rclcpp::Client<std_srvs::srv::Trigger>::SharedPtr servo_stop_client_;
 StopFixture():Node("isolated_stop_client") {
  servo_stop_client_=create_client<std_srvs::srv::Trigger>("/isolated_servo_stop_fixture");
 }
 void PublishDiagnostic(const std::string &s){RCLCPP_INFO(get_logger(),"%s",s.c_str());}
METHOD
};
int main(int argc,char **argv) {
 assert(std::string(std::getenv("ROS_DOMAIN_ID"))=="79");rclcpp::init(argc,argv);
 auto node=std::make_shared<StopFixture>();auto server=std::make_shared<rclcpp::Node>("isolated_stop_server");
 std::atomic_int calls{0};
 auto service=server->create_service<std_srvs::srv::Trigger>("/isolated_servo_stop_fixture",
  [&](const std_srvs::srv::Trigger::Request::SharedPtr,std_srvs::srv::Trigger::Response::SharedPtr r){
   ++calls;std::this_thread::sleep_for(6s);r->success=true;r->message="isolated delayed stop acknowledgement";
  });
 rclcpp::executors::MultiThreadedExecutor executor(rclcpp::ExecutorOptions(),2);
 executor.add_node(node);executor.add_node(server);std::thread spin([&](){executor.spin();});
 auto first=std::async(std::launch::async,[&](){return node->StopServo(true);});
 assert(first.wait_for(10s)==std::future_status::ready && first.get());assert(calls==1);
 auto second=std::async(std::launch::async,[&](){return node->StopServo(true);});
 auto deadline=std::chrono::steady_clock::now()+3s;
 while(calls<2 && std::chrono::steady_clock::now()<deadline)std::this_thread::sleep_for(10ms);
 assert(calls==2);node->cancel_requested_=true;
 assert(second.wait_for(1s)==std::future_status::ready && !second.get());assert(calls==2);
 executor.cancel();spin.join();rclcpp::shutdown();
}
'''.replace('METHOD', body)
    (tmp_path / 'stop.cpp').write_text(harness)
    (tmp_path / 'CMakeLists.txt').write_text('''cmake_minimum_required(VERSION 3.16)
project(isolated_servo_stop CXX)
set(CMAKE_CXX_STANDARD 17)
find_package(ament_cmake REQUIRED)
find_package(rclcpp REQUIRED)
find_package(std_srvs REQUIRED)
add_executable(stop_fixture stop.cpp)
ament_target_dependencies(stop_fixture rclcpp std_srvs)
''')
    subprocess.run(['cmake', '-S', str(tmp_path), '-B', str(tmp_path/'build')],
                   check=True, timeout=30)
    subprocess.run(['cmake', '--build', str(tmp_path/'build'), '-j2'], check=True, timeout=60)
    subprocess.run([str(tmp_path/'build/stop_fixture')], check=True, timeout=25)
