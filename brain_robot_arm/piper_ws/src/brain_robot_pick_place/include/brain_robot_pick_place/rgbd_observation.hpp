#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <sstream>
#include <iomanip>
#include <stdexcept>
#include <string>
#include <vector>
#include <diagnostic_msgs/msg/diagnostic_array.hpp>
#include <geometry_msgs/msg/point.hpp>
#include <geometry_msgs/msg/vector3.hpp>

namespace brain_robot_pick_place::rgbd_observation
{
inline std::array<int, 2> ColorReferencePixel(double u, double v, int width, int height)
{
  if (!std::isfinite(u) || !std::isfinite(v) || u < 0 || u > 1 || v < 0 || v > 1 ||
    width <= 0 || height <= 0) {throw std::invalid_argument("Invalid color capture reference");}
  return {std::min(width-1, static_cast<int>(u*width)),
    std::min(height-1, static_cast<int>(v*height))};
}

// A single stamped standard diagnostic carries the observation AND its quality.
// Existing raw point, Bool and SEARCH interfaces remain unchanged.
struct Snapshot
{
  std_msgs::msg::Header header;
  builtin_interfaces::msg::Time depth_stamp;  // Native paired depth, never relabelled as RGB time.
  bool qualified{false};
  bool color_center_covered{false};  // Original RGB contour; independent of depth quality.
  bool capture_reference_present{false};
  bool capture_reference_covered{false};
  double capture_reference_u{.5}, capture_reference_v{.5};
  geometry_msgs::msg::Point point;
  geometry_msgs::msg::Vector3 size;
  double samples{0}, coverage{0}, span{0}, mad_m{0};
};

inline diagnostic_msgs::msg::DiagnosticArray Encode(const Snapshot & s)
{
  diagnostic_msgs::msg::DiagnosticArray message;
  message.header = s.header;
  diagnostic_msgs::msg::DiagnosticStatus status;
  status.name = "purple_cube_rgbd_observation/v2";
  status.level = s.qualified ? status.OK : status.WARN;
  status.message = s.qualified ? "QUALIFIED_SAME_FRAME_RGBD" : "RGBD_NOT_QUALIFIED";
  for (const auto & entry : std::vector<std::pair<std::string, double>>{
    {"qualified", s.qualified ? 1. : 0.}, {"x", s.point.x}, {"y", s.point.y}, {"z", s.point.z},
    {"depth_stamp_sec", s.depth_stamp.sec}, {"depth_stamp_nanosec", s.depth_stamp.nanosec},
    {"color_center_covered", s.color_center_covered ? 1. : 0.},
    {"size_x", s.size.x}, {"size_y", s.size.y}, {"size_z", s.size.z},
    {"samples", s.samples}, {"coverage", s.coverage}, {"span", s.span}, {"mad_m", s.mad_m}})
  {
    diagnostic_msgs::msg::KeyValue value;
    value.key = entry.first;
    std::ostringstream text; text << std::setprecision(17) << entry.second;
    value.value = text.str(); status.values.push_back(value);
  }
  if (s.capture_reference_present) {
    for (const auto & entry : std::vector<std::pair<std::string, double>>{
      {"capture_reference_u", s.capture_reference_u}, {"capture_reference_v", s.capture_reference_v},
      {"capture_reference_covered", s.capture_reference_covered ? 1. : 0.}})
    {
      diagnostic_msgs::msg::KeyValue value; value.key = entry.first;
      std::ostringstream text; text << std::setprecision(17) << entry.second;
      value.value = text.str(); status.values.push_back(value);
    }
  }
  message.status.push_back(status);
  return message;
}

inline bool Decode(const diagnostic_msgs::msg::DiagnosticArray & m, Snapshot & out)
{
  if (m.status.size() != 1 || m.status[0].name != "purple_cube_rgbd_observation/v2" ||
    m.header.frame_id.empty() || (m.header.stamp.sec == 0 && m.header.stamp.nanosec == 0))
  {return false;}
  std::map<std::string, double> values;
  try {
    for (const auto & entry : m.status[0].values) {
      std::size_t end = 0;
      const double number = std::stod(entry.value, &end);
      if (end != entry.value.size() || !std::isfinite(number) ||
        !values.emplace(entry.key, number).second) {return false;}
    }
    Snapshot s; s.header = m.header;
    if (values.count("depth_stamp_sec") || values.count("depth_stamp_nanosec")) {
      const double sec = values.at("depth_stamp_sec"), ns = values.at("depth_stamp_nanosec");
      if (sec < 0 || sec > 2147483647 || ns < 0 || ns >= 1000000000 ||
        sec != std::floor(sec) || ns != std::floor(ns)) {return false;}
      s.depth_stamp.sec = static_cast<int32_t>(sec);
      s.depth_stamp.nanosec = static_cast<uint32_t>(ns);
    }
    const double qualified = values.at("qualified");
    if (qualified != 0 && qualified != 1) {return false;}
    s.qualified = qualified == 1;
    const double center = values.at("color_center_covered");
    if (center != 0 && center != 1) {return false;}
    s.color_center_covered = center == 1;
    const auto reference_fields = values.count("capture_reference_u") +
      values.count("capture_reference_v") + values.count("capture_reference_covered");
    if (reference_fields != 0 && reference_fields != 3) {return false;}
    if (reference_fields == 3) {
      s.capture_reference_u = values.at("capture_reference_u");
      s.capture_reference_v = values.at("capture_reference_v");
      const double covered = values.at("capture_reference_covered");
      if (s.capture_reference_u < 0 || s.capture_reference_u > 1 ||
        s.capture_reference_v < 0 || s.capture_reference_v > 1 ||
        (covered != 0 && covered != 1)) {return false;}
      s.capture_reference_present = true; s.capture_reference_covered = covered == 1;
    }
    if (m.status[0].level != (s.qualified ? m.status[0].OK : m.status[0].WARN)) {return false;}
    s.point.x = values.at("x"); s.point.y = values.at("y"); s.point.z = values.at("z");
    s.size.x = values.at("size_x"); s.size.y = values.at("size_y"); s.size.z = values.at("size_z");
    s.samples = values.at("samples"); s.coverage = values.at("coverage");
    s.span = values.at("span"); s.mad_m = values.at("mad_m");
    if (s.samples < 0 || s.coverage < 0 || s.coverage > 1 || s.span < 0 || s.span > 1 ||
      s.mad_m < 0 || (s.qualified && (s.point.z <= 0 || s.size.x <= 0 ||
      s.size.y <= 0 || s.samples <= 0 || s.coverage <= 0 || s.span <= 0))) {return false;}
    out = s; return true;
  } catch (const std::exception &) {return false;}
}

// A decline requests a MODEL/RGB handoff, not a new motion-stop threshold.
// Ratios are relative to the same object's three latest qualified observations;
// no fixed distance, pixel count or cube size is used for this transition.
inline bool Declined(const Snapshot & current, const std::vector<Snapshot> & history)
{
  if (history.size() < 3) {return false;}
  std::array<double, 3> coverage{}, span{};
  for (std::size_t i = 0; i < 3; ++i) {
    if (!history[history.size()-3+i].qualified || history[history.size()-3+i].coverage <= 0 ||
      history[history.size()-3+i].span <= 0) {return false;}
    coverage[i] = history[history.size()-3+i].coverage;
    span[i] = history[history.size()-3+i].span;
  }
  if (!current.qualified) {return true;}
  std::sort(coverage.begin(), coverage.end()); std::sort(span.begin(), span.end());
  return current.coverage < .65*coverage[1] || current.span < .65*span[1];
}

// Qualification failures are acquisition failures, not proof that the sensor
// has reached its near-range limit. Confirm actual relative support loss on
// three distinct, qualified frames before committing an irreversible model.
class ConfirmedDecline
{
public:
  void Reset() {last_stamp_ns_ = 0; count_ = 0;}

  bool Observe(const Snapshot & current, bool declined, bool model_consistent,
    double max_frame_gap_s)
  {
    const auto stamp = static_cast<std::int64_t>(current.header.stamp.sec)*1000000000LL +
      current.header.stamp.nanosec;
    if (stamp <= 0 || !std::isfinite(max_frame_gap_s) || max_frame_gap_s <= 0.) {
      Reset(); return false;
    }
    if (stamp < last_stamp_ns_) {return false;}
    const bool evidence = current.qualified && declined && model_consistent;
    if (stamp == last_stamp_ns_) {return evidence && count_ >= 3;}
    if (!evidence || (last_stamp_ns_ > 0 &&
      (stamp-last_stamp_ns_)*1e-9 > max_frame_gap_s)) {count_ = 0;}
    last_stamp_ns_ = stamp;
    if (evidence && count_ < 3) {++count_;}
    return count_ >= 3;
  }

private:
  std::int64_t last_stamp_ns_{0};
  unsigned count_{0};
};

// Reuse the existing landing tolerance for three world-frame estimates;
// consistency is not a claim of absolute calibration or a table-height snap.
inline bool ConsistentCenters(const std::array<geometry_msgs::msg::Point, 3> & centers,
  double tolerance_m)
{
  if (!std::isfinite(tolerance_m) || tolerance_m <= 0.) {return false;}
  for (const auto & p : centers) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z)) {return false;}
  }
  for (std::size_t i = 0; i < centers.size(); ++i) {
    for (std::size_t j = i+1; j < centers.size(); ++j) {
      if (std::hypot(std::hypot(centers[i].x-centers[j].x,
          centers[i].y-centers[j].y), centers[i].z-centers[j].z) > tolerance_m) {return false;}
    }
  }
  return true;
}
}  // namespace brain_robot_pick_place::rgbd_observation
