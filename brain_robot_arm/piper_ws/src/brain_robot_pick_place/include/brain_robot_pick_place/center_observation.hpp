#pragma once
#include "brain_robot_pick_place/rgbd_observation.hpp"
#include "brain_robot_pick_place/target_directed_grasp.hpp"

namespace brain_robot_pick_place::center_observation
{
// A rough step may opportunistically collect its exact-frame fitted center.
// Reserve the final quarter of the EXISTING freshness budget for TF/review;
// absence after this window is rough-only evidence, never closure evidence.
inline bool OptionalPairWindowOpen(double image_age, double receipt_age, double timeout)
{
  return std::isfinite(image_age) && std::isfinite(receipt_age) &&
    std::isfinite(timeout) && timeout > 0.0 && image_age >= 0.0 && receipt_age >= 0.0 &&
    std::max(image_age, receipt_age) < .75*timeout;
}

// Visible point remains RGB identity evidence; center/corners are inferred
// from its native measured face. Neither is a calibrated contact measurement.
struct Snapshot
{
  Snapshot() {}  // ROS message defaults, not aggregate conversion of explicit message constructors.
  rgbd_observation::Snapshot source;
  geometry_msgs::msg::Point center;
  std::array<geometry_msgs::msg::Point, 8> corners;
  double edge_m{};
};

inline bool Decode(const diagnostic_msgs::msg::DiagnosticArray & input, Snapshot & out)
{
  if (input.status.size() != 1 ||
    input.status[0].name != "purple_cube_geometric_center/v1") {return false;}
  auto source = input;
  source.status[0].name = "purple_cube_rgbd_observation/v2";
  Snapshot s;
  if (!rgbd_observation::Decode(source, s.source) || !s.source.qualified ||
    s.source.coverage < .5 || s.source.samples < 100) {return false;}
  const int64_t image_ns = int64_t(s.source.header.stamp.sec)*1000000000 +
    s.source.header.stamp.nanosec;
  const int64_t depth_ns = int64_t(s.source.depth_stamp.sec)*1000000000 +
    s.source.depth_stamp.nanosec;
  if (depth_ns <= 0 || std::abs(image_ns-depth_ns) > 40000000) {return false;}
  std::map<std::string, double> v;
  try {
    for (const auto & kv : input.status[0].values) {v.emplace(kv.key, std::stod(kv.value));}
    s.edge_m = v.at("nominal_edge_m");
    if (s.edge_m < .01 || s.edge_m > .10 || v.at("plane_inliers") < 100 ||
      v.at("plane_inlier_fraction") < .6 || v.at("plane_inlier_fraction") > 1 ||
      v.at("plane_rms_m") < 0 || v.at("plane_rms_m") > .004 ||
      v.at("square_boundary_rms_m") < 0 || v.at("square_boundary_rms_m") > .0025 ||
      v.at("absolute_center_verified") != 0) {return false;}
    s.center.x = v.at("center_x"); s.center.y = v.at("center_y"); s.center.z = v.at("center_z");
    if (s.center.z <= 0) {return false;}
    grasp_geometry::Point mean{};
    for (std::size_t i = 0; i < s.corners.size(); ++i) {
      const auto prefix = "corner_" + std::to_string(i) + "_";
      auto & p = s.corners[i];
      p.x = v.at(prefix+"x"); p.y = v.at(prefix+"y"); p.z = v.at(prefix+"z");
      if (p.z <= 0) {return false;}
      mean[0] += p.x/8; mean[1] += p.y/8; mean[2] += p.z/8;
    }
    if (std::hypot(std::hypot(mean[0]-s.center.x, mean[1]-s.center.y),
      mean[2]-s.center.z) > 1e-6) {return false;}
    const auto delta = [&](std::size_t i) {
        return grasp_geometry::Point{s.corners[i].x-s.corners[0].x,
          s.corners[i].y-s.corners[0].y, s.corners[i].z-s.corners[0].z};
      };
    const auto a = delta(1), b = delta(3), c = delta(4);
    for (const auto & edge : {a, b, c}) {
      if (std::abs(std::sqrt(grasp_geometry::Dot(edge, edge))-s.edge_m) > 1e-6) {return false;}
    }
    if (std::abs(grasp_geometry::Dot(a, b)) > 1e-8 ||
      std::abs(grasp_geometry::Dot(a, c)) > 1e-8 ||
      std::abs(grasp_geometry::Dot(b, c)) > 1e-8) {return false;}
    for (std::size_t i = 0; i < s.corners.size(); ++i) {
      const auto actual = delta(i);
      const std::size_t face = i%4;
      for (std::size_t k = 0; k < 3; ++k) {
        const double expected = (face == 1 || face == 2 ? a[k] : 0) +
          (face >= 2 ? b[k] : 0) + (i >= 4 ? c[k] : 0);
        if (std::abs(actual[k]-expected) > 1e-6) {return false;}
      }
    }
    out = s; return true;
  } catch (const std::exception &) {return false;}
}

// Existing landing tolerance, not a new physical calibration acceptance.
// Every reconstructed vertex must fit between the measured open fingers.
inline bool InsideJaws(const Snapshot & local, const grasp_geometry::Point & center_tool,
  double opening_m, double position_tolerance_m)
{
  for (double x : center_tool) {if (!std::isfinite(x)) {return false;}}
  if (!std::isfinite(opening_m) || opening_m <= 0 || !std::isfinite(position_tolerance_m) ||
    position_tolerance_m <= 0 ||
    !std::isfinite(local.center.x) || !std::isfinite(local.center.y) ||
    !std::isfinite(local.center.z)) {return false;}
  const double distance = std::hypot(std::hypot(local.center.x-center_tool[0],
    local.center.y-center_tool[1]), local.center.z-center_tool[2]);
  if (distance > position_tolerance_m) {return false;}
  for (const auto & p : local.corners) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) ||
      std::abs(p.y) + .002 > opening_m/2) {return false;}
  }
  return true;
}

// The generic landing sphere is not a sufficient insertion-depth test: it
// admitted closing 8.64mm before the frozen center on the 2026-10-20 trial.
// Keep that original sphere and every open-jaw vertex check, then require
// the CURRENT center to reach the PLANNED center's local tool-Z depth.
// This is a software model-reference condition, not physical TCP accuracy.
inline bool InsideJawsAtCenterDepth(
  const Snapshot & local, const grasp_geometry::Point & center_tool,
  double opening_m, double position_tolerance_m, double depth_tolerance_m)
{
  if (!std::isfinite(depth_tolerance_m) || depth_tolerance_m <= 0. ||
    depth_tolerance_m > position_tolerance_m ||
    !InsideJaws(local, center_tool, opening_m, position_tolerance_m)) {return false;}
  return std::abs(local.center.z-center_tool[2]) <= depth_tolerance_m;
}

// The automatic motion branch applies a bounded RGB translation to its pose.
// Keep the original landing sphere/corner clearance, but evaluate final depth
// at the same corrected pose used by motion. Applying the 2mm depth gate to
// both old and corrected goals would reject a correctly reached new goal
// whenever the correction's axial component exceeded 2mm.
// Translate a temporary geometric copy only: the measured
// source point, frame, timestamp and frozen world model remain untouched.
inline bool InsideJawsWithRgbPoseConsistency(
  const Snapshot & local, const grasp_geometry::Point & center_tool,
  double opening_m, double position_tolerance_m, double depth_tolerance_m,
  const grasp_geometry::Point & correction_tool, double correction_limit_m)
{
  if (!std::isfinite(correction_limit_m) || correction_limit_m <= 0.) {return false;}
  for (double x : correction_tool) {if (!std::isfinite(x)) {return false;}}
  if (std::hypot(std::hypot(correction_tool[0], correction_tool[1]), correction_tool[2]) >
    correction_limit_m ||
    !InsideJaws(local, center_tool, opening_m, position_tolerance_m)) {return false;}
  auto corrected = local;
  const auto translate = [&](geometry_msgs::msg::Point & p) {
      p.x += correction_tool[0]; p.y += correction_tool[1]; p.z += correction_tool[2];
    };
  translate(corrected.center);
  for (auto & p : corrected.corners) {translate(p);}
  return InsideJawsAtCenterDepth(corrected, center_tool, opening_m,
    position_tolerance_m, depth_tolerance_m);
}
}  // namespace brain_robot_pick_place::center_observation
