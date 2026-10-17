// Controller-free transport integration, called by test_center_pipeline.py.
#include <fstream>
#include <iostream>
#include "brain_robot_pick_place/center_observation.hpp"
int main(int argc, char ** argv)
{
  if (argc != 2) {return 2;}
  std::ifstream input(argv[1]);
  diagnostic_msgs::msg::DiagnosticArray message;
  if (!(input >> message.header.stamp.sec >> message.header.stamp.nanosec >>
      message.header.frame_id)) {return 3;}
  diagnostic_msgs::msg::DiagnosticStatus status;
  status.name = "purple_cube_geometric_center/v1"; status.level = status.OK;
  diagnostic_msgs::msg::KeyValue value;
  while (input >> value.key >> value.value) {status.values.push_back(value);}
  message.status.push_back(status);
  namespace co = brain_robot_pick_place::center_observation;
  namespace gg = brain_robot_pick_place::grasp_geometry;
  co::Snapshot s;
  if (!co::Decode(message, s)) {return 4;}
  const gg::Point known{.005, -.002, .1348};  // SYNTHETIC only, not a c_G calibration.
  const gg::Point center{s.center.x, s.center.y, s.center.z};
  for (int i = 0; i < 3; ++i) {if (std::abs(center[i]-known[i]) > 1e-7) {return 5;}}
  const auto plan = gg::CenterDirectedApproach({0, 0, .5}, {0, 0, 0, 1},
    center, known, .035, .005, .5);
  const auto end = plan.descent.back();
  const auto achieved = gg::ReferencePoint(end, known);
  const auto inv = gg::Quaternion{-end.orientation[0], -end.orientation[1],
    -end.orientation[2], end.orientation[3]};
  const auto local = [&](const geometry_msgs::msg::Point & p) {
      const auto point = gg::Rotate(inv, {p.x-end.origin[0], p.y-end.origin[1], p.z-end.origin[2]});
      geometry_msgs::msg::Point result;
      result.x = point[0]; result.y = point[1]; result.z = point[2]; return result;
    };
  auto capture = s; capture.center = local(s.center);
  for (std::size_t i = 0; i < s.corners.size(); ++i) {capture.corners[i] = local(s.corners[i]);}
  for (int i = 0; i < 3; ++i) {if (std::abs(achieved[i]-center[i]) > 1e-12) {return 6;}}
  if (!co::InsideJaws(capture, known, .100, .010)) {return 7;}
  std::cout << "EXACT_CENTER_PLAN_CAPTURE_PASS\n";
  auto invalid = message;
  auto & fields = invalid.status[0].values;
  fields.erase(std::remove_if(fields.begin(), fields.end(),
    [](const auto & p) {return p.key == "center_z";}), fields.end());
  if (co::Decode(invalid, s)) {return 8;}
  std::cout << "NO_SURFACE_FALLBACK_PASS\n";
}
