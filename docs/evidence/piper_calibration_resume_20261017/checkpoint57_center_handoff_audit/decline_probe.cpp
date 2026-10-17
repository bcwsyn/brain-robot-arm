#include <iostream>
#include "brain_robot_pick_place/rgbd_observation.hpp"

// Pure original policy call; no ROS initialisation, publishers or device access.
int main()
{
  namespace rgbd = brain_robot_pick_place::rgbd_observation;
  std::vector<rgbd::Snapshot> history(3);
  rgbd::Snapshot current;
  for (auto & s : history) {
    int qualified;
    if (!(std::cin >> qualified >> s.samples >> s.coverage >> s.span)) {return 2;}
    s.qualified = qualified;
  }
  int qualified;
  if (!(std::cin >> qualified >> current.samples >> current.coverage >> current.span)) {return 2;}
  current.qualified = qualified;
  std::cout << (rgbd::Declined(current, history) ? "true" : "false") << '\n';
}
