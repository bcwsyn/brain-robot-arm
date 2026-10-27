"""TF-wait replan routing; no ROS, CAN, camera or robot connections.

Compile the actual candidate-search method with a stubbed execution outcome.
This checks routing, not physical stopping or end-to-end grasp correctness.
"""
from pathlib import Path
import subprocess


EXECUTOR = Path(__file__).parents[1] / 'src/grasp_lift_executor.cpp'


def method(source, name):
    start = source.index('  bool ' + name + '(')
    opening = source.index('\n  {', start) + 3
    depth = 1
    end = opening + 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


def test_all_candidate_delegations_preserve_the_same_replan_pointer():
    body = method(EXECUTOR.read_text(), 'ExecuteVisualPose')
    calls = body.split('return SearchCoarseLocalAttitude(')[1:]
    assert len(calls) == 3
    for call in calls:
        assert call.split(';', 1)[0].rstrip().endswith(
            'planning_blocked,pre_output_replan,observation_replan)')


def test_actual_candidate_search_returns_interruption_without_trying_old_state_again(tmp_path):
    search = method(EXECUTOR.read_text(), 'SearchCoarseLocalAttitude')
    source = r'''
#include <Eigen/Core>
#include <array>
#include <cassert>
#include <cmath>
#include <memory>
#include <string>
namespace geometry_msgs { namespace msg { struct PoseStamped {}; } }
namespace moveit { namespace core { struct RobotState {}; } }
namespace trajectory_msgs { namespace msg { struct JointTrajectory {}; } }
struct Harness {
  bool cancel_requested_=false, coarse_depth_tracking_=true;
  bool coarse_motion_in_progress_=true, terminal_target_frozen_=false;
  double gripper_tip_offset_m_=.14;
  int calls=0, blocked_before_interrupt=0;
  bool interrupt=true;
  std::array<double,3> ApproachAnchor() {return {0,0,.14};}
  geometry_msgs::msg::PoseStamped LocalVisualAttitudeAtSameTip(
    const geometry_msgs::msg::PoseStamped &p,double,const Eigen::Vector3d&,
    double,const std::array<double,3>*) {return p;}
  void PublishDiagnostic(const std::string&) {}
  bool ExecuteVisualPose(const geometry_msgs::msg::PoseStamped&,
    const std::shared_ptr<moveit::core::RobotState>&,const std::string&,
    double,double,trajectory_msgs::msg::JointTrajectory*,
    geometry_msgs::msg::PoseStamped*,bool*,bool,bool,bool *blocked,
    bool *pre_output=nullptr,bool *replan=nullptr)
  {
    ++calls;
    *blocked=!interrupt || calls<=blocked_before_interrupt;
    if(pre_output) {*pre_output=false;}
    if(replan) {*replan=!*blocked;}
    return false;
  }
SEARCH_METHOD
};
int main() {
  const auto state=std::make_shared<moveit::core::RobotState>();
  geometry_msgs::msg::PoseStamped target;
  trajectory_msgs::msg::JointTrajectory completed;
  for(int planning_rejections : {0,2}) {
    Harness h; h.blocked_before_interrupt=planning_rejections;
    bool blocked=false, pre_output=false, replan=false;
    assert(!h.SearchCoarseLocalAttitude(target,state,"AUTOMATIC_RGB_STEP_COARSE_1",
      .005,.018,&completed,nullptr,nullptr,false,true,&blocked,&pre_output,&replan));
    assert(replan && !blocked && !pre_output);
    assert(h.calls==planning_rejections+1); // No second motion after interruption.
  }
  Harness h; h.interrupt=false;
  bool blocked=false, pre_output=false, replan=false;
  assert(!h.SearchCoarseLocalAttitude(target,state,"AUTOMATIC_RGB_STEP_COARSE_1",
    .005,.018,&completed,nullptr,nullptr,false,true,&blocked,&pre_output,&replan));
  assert(blocked && !replan && h.calls==8); // Ordinary planning search unchanged.
}
'''.replace('SEARCH_METHOD', search)
    cpp = tmp_path / 'candidate_replan.cpp'
    executable = tmp_path / 'candidate_replan'
    cpp.write_text(source)
    subprocess.run(['/usr/bin/c++', '-std=c++17', '-I/usr/include/eigen3',
                    str(cpp), '-o', str(executable)], check=True, timeout=30)
    subprocess.run([str(executable)], check=True, timeout=5)
