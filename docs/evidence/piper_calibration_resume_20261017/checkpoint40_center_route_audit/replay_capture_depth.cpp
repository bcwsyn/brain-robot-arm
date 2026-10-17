#include <cassert>
#include <cmath>
#include <iomanip>
#include <iostream>
#include "brain_robot_pick_place/grasp_geometry.hpp"

// Offline only: exercise the unchanged production header. No ROS/CAN dependency.
int main()
{
  namespace gg = brain_robot_pick_place::grasp_geometry;
  const gg::Point accepted{.0057, -.0053, .1396};
  const gg::Point previous{.0078, -.0070, .1471};
  constexpr double tip = .1358, side = .0382, opening = .0996;
  assert(gg::FaceInsideJawCapture(accepted, tip, side, opening));
  assert(!gg::FaceInsideJawCapture(previous, tip, side, opening));
  // Diagnostic counterfactual, not a deployed gate or calibrated depth demand.
  assert(!gg::FaceInsideJawCapture(accepted, tip, side, opening, 0.0));
  assert(gg::FaceInsideJawCapture({0,0,tip+.008}, tip, side, opening));
  assert(!gg::FaceInsideJawCapture({0,0,tip+.00801}, tip, side, opening));
  assert(gg::FaceInsideJawCapture({0,0,tip-.012}, tip, side, opening));
  assert(gg::FaceInsideJawCapture({0,0,tip-.012}, tip, side, opening, 0.0));
  assert(!gg::FaceInsideJawCapture({0,opening,tip-.012}, tip, side, opening));
  assert(!gg::FaceInsideJawCapture({NAN,0,tip-.012}, tip, side, opening));
  std::cout << std::setprecision(12)
    << "{\"assertions\":9,\"actual_header_default_pass\":true,"
    << "\"counterfactual_zero_slack_pass\":false,"
    << "\"model_surface_ahead_of_tip_mm\":" << (accepted[2]-tip)*1000
    << ",\"default_forward_slack_mm\":8,"
    << "\"planned_surface_insertion_logged_mm\":12,"
    << "\"motion_commands_sent\":0,\"production_changes\":0}\n";
}
