"""Actual executor ledger methods and exact patch scope; no ROS/CAN/robot."""
from pathlib import Path
import subprocess

from test_settle_feedback_recovery import method

PACKAGE = Path(__file__).parents[1]
SOURCE = PACKAGE / 'src/grasp_lift_executor.cpp'
BEFORE = Path('/home/johnwick/brain_robot_logs/resume_travel_ledger_20261024.47vVL4'
              '/before/grasp_lift_executor.cpp')
SAVE = '''    const double previous_reviewed_travel = near_reviewed_camera_travel_m_;
    const double previous_travel_limit = near_path_max_travel_m_;
'''
RELEASE = '''      if (observation_unavailable_before_output &&
        !ReleaseUnissuedReviewedVisualCameraTravel(stage, completed != nullptr,
          previous_reviewed_travel, previous_travel_limit)) {return false;}
'''


def normalize_ledger_patch(text):
    baseline = BEFORE.read_text()
    text = text.replace(method(text, '  bool ReserveReviewedVisualCameraTravel('),
                        method(baseline, '  bool ReserveReviewedVisualCameraTravel('))
    text = text.replace(method(text, '  bool ReleaseUnissuedReviewedVisualCameraTravel(')+'\n\n', '')
    return text.replace(SAVE, '').replace(RELEASE, '')


def test_exact_scope_and_no_refund_after_publication():
    before, after = BEFORE.read_text(), SOURCE.read_text()
    assert after.count(SAVE) == after.count(RELEASE) == 1
    assert normalize_ledger_patch(after) == before
    assert method(after, '  bool ExecuteArmTrajectory(') == method(before, '  bool ExecuteArmTrajectory(')
    output = method(after, '  bool ExecuteArmTrajectory(')
    pre, post = output.split('arm_trajectory_publisher_->publish(trajectory);', 1)
    assert '*observation_unavailable_before_output=true' in pre
    assert '*observation_unavailable_before_output=true' not in post
    pose = method(after, '  bool ExecuteVisualPose(')
    assert pose.index('RealTrajectoryWithinLimits(') < pose.index(SAVE)
    assert pose.index(SAVE) < pose.index('ReserveReviewedVisualCameraTravel(')
    assert pose.index(RELEASE) < pose.index('*pre_output_replan=true', pose.index(RELEASE))
    release = method(after, '  bool ReleaseUnissuedReviewedVisualCameraTravel(')
    assert 'std::max(previous_reviewed, near_camera_travel_m_)' in release
    assert 'PersistFrozenModel()' in release
    for signature in ('  bool ReserveReviewedVisualCameraTravel(',
                      '  bool ReleaseUnissuedReviewedVisualCameraTravel('):
        body = method(after, signature)
        for forbidden in ('publish(', 'near_seed_stamp_ns_ =', 'locked_center_ =',
                          'checkpoint_resume_max_travel_m_ =', 'cancel_requested_ ='):
            assert forbidden not in body


def test_actual_ledger_preserves_absolute_cap_and_issued_cost(tmp_path):
    text = SOURCE.read_text()
    harness = r'''
#include <cassert>
#include <cmath>
#include <string>
#include <vector>
#include "brain_robot_pick_place/near_depth_tracking.hpp"
namespace near_depth=brain_robot_pick_place::near_depth;
namespace grasp_geometry=brain_robot_pick_place::grasp_geometry;
#define RCLCPP_INFO(...) ((void)0)
#define RCLCPP_ERROR(...) ((void)0)
struct Harness {
 bool eligible=true,near_path_allowance_ready_=true,checkpoint_resume_active_=true,persist=true;
 double near_reviewed_camera_travel_m_=.131111595,near_path_max_travel_m_=.162796021;
 double near_camera_travel_m_=.108539138,checkpoint_resume_max_travel_m_=.162796021;
 double near_depth_prediction_max_travel_m_=.03;
 int saves=0;std::vector<std::string> events;
 bool CanRetryVisualTranslation(const std::string &,bool automatic){return eligible&&automatic;}
 void PublishDiagnostic(const std::string &s){events.push_back(s);}
 bool PersistFrozenModel(){++saves;return persist;}
RESERVE
RELEASE_METHOD
 bool reserve(double arc){return ReserveReviewedVisualCameraTravel("AUTOMATIC_RGB_STEP_TEST",true,{{0,0,0},{arc,0,0}});}
 bool release(double reviewed,double cap){return ReleaseUnissuedReviewedVisualCameraTravel("AUTOMATIC_RGB_STEP_TEST",true,reviewed,cap);}
};
static bool eq(double a,double b){return std::abs(a-b)<1e-12;}
int main(){
 {Harness h;assert(h.reserve(.003));assert(eq(h.near_reviewed_camera_travel_m_,.134111595));
  assert(eq(h.near_path_max_travel_m_,.162796021));
  assert(h.reserve(.02));assert(h.reserve(.008684426));
  assert(eq(h.near_reviewed_camera_travel_m_,h.checkpoint_resume_max_travel_m_));
  assert(!h.reserve(.0001));assert(eq(h.near_path_max_travel_m_,.162796021));}
 {Harness h;const double old=h.near_reviewed_camera_travel_m_;assert(!h.reserve(.04));
  assert(eq(h.near_reviewed_camera_travel_m_,old));}
 {Harness h;h.near_camera_travel_m_=.15;assert(h.reserve(.005));
  assert(eq(h.near_reviewed_camera_travel_m_,.155));assert(!h.reserve(.008));}
 {Harness h;h.near_camera_travel_m_=NAN;assert(!h.reserve(.001));}
 {Harness h;h.checkpoint_resume_max_travel_m_=NAN;assert(!h.reserve(.001));}
 {Harness h;h.checkpoint_resume_max_travel_m_=-1;assert(!h.reserve(.001));}
 {Harness h;double old=h.near_reviewed_camera_travel_m_,cap=h.near_path_max_travel_m_;
  for(int i=0;i<100;i++){assert(h.reserve(.003));assert(h.release(old,cap));}
  assert(eq(h.near_reviewed_camera_travel_m_,old));assert(h.saves==100);}
 {Harness h;double old=h.near_reviewed_camera_travel_m_,cap=h.near_path_max_travel_m_;
  assert(h.reserve(.003));h.near_camera_travel_m_=.14;assert(h.release(old,cap));
  assert(eq(h.near_reviewed_camera_travel_m_,.14));assert(eq(h.near_path_max_travel_m_,cap));}
 {Harness h;double old=h.near_reviewed_camera_travel_m_,cap=h.near_path_max_travel_m_;
  assert(h.reserve(.003));h.persist=false;assert(!h.release(old,cap));assert(h.saves==1);}
 {Harness h;h.checkpoint_resume_active_=false;assert(h.reserve(.04));
  assert(eq(h.near_reviewed_camera_travel_m_,.171111595));assert(eq(h.near_path_max_travel_m_,.201111595));}
 {Harness h;h.eligible=false;assert(h.reserve(.5));assert(h.release(-1,-1));
  assert(eq(h.near_reviewed_camera_travel_m_,.131111595));assert(h.saves==0);}
}
'''.replace('RESERVE', method(text, '  bool ReserveReviewedVisualCameraTravel(')).replace(
        'RELEASE_METHOD', method(text, '  bool ReleaseUnissuedReviewedVisualCameraTravel('))
    cpp, binary = tmp_path/'ledger.cpp', tmp_path/'ledger'
    cpp.write_text(harness)
    subprocess.run(['/usr/bin/c++', '-std=c++17', '-I', str(PACKAGE/'include'),
                    str(cpp), '-o', str(binary)], check=True, timeout=30)
    subprocess.run([str(binary)], check=True, timeout=8)
