#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <utility>
#include <sensor_msgs/msg/joint_state.hpp>

namespace brain_robot_pick_place
{
// Measurement-only conversion equivalent to the original Python relay for
// valid inputs. Preserve source header; do not invent fingers or restamp.
inline bool FilterMeasuredState(
  const sensor_msgs::msg::JointState & input, sensor_msgs::msg::JointState & output)
{
  sensor_msgs::msg::JointState filtered;
  filtered.header = input.header;
  std::array<bool, 6> seen{};
  bool has_opening = false;
  double opening = 0.;
  const auto count = std::min(input.name.size(), input.position.size());
  for (std::size_t i = 0; i < count; ++i) {
    const auto & name = input.name[i];
    if (name.size() == 6 && name.compare(0, 5, "joint") == 0 &&
      name[5] >= '1' && name[5] <= '6')
    {
      const auto joint = static_cast<std::size_t>(name[5]-'1');
      if (seen[joint] || !std::isfinite(input.position[i])) {return false;}
      seen[joint] = true;
      filtered.name.push_back(name);
      filtered.position.push_back(input.position[i]);
    } else if (name == "gripper" && !has_opening) {
      opening = input.position[i];
      has_opening = true;
    }
  }
  if (filtered.name.size() != 6 || !has_opening || !std::isfinite(opening) ||
    opening < 0. || opening > .103)
  {
    return false;
  }
  // Original model mapping only: raw physical opening is NOT rewritten.
  const auto half_opening = std::min(opening, .100)/2.;
  filtered.name.insert(filtered.name.end(), {"joint7", "joint8"});
  filtered.position.insert(filtered.position.end(), {half_opening, -half_opening});
  output = std::move(filtered);
  return true;
}
}  // namespace brain_robot_pick_place
