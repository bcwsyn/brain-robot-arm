#pragma once

#include "brain_robot_pick_place/near_depth_tracking.hpp"

namespace brain_robot_pick_place::near_depth
{
// Compare like image evidence: the observed RGB enclosing box against the
// enclosing box of the SAME frozen cuboid at the current exact image pose.
// The old measured surface ray is not the current visible silhouette centre.
// Output is only a lateral pose correction at the frozen centre's model range;
// it never changes the frozen centre, vertices, measurement stamp or depth.
inline bool FrozenCuboidRgbResidual(
  const Calibration & c, const std::array<double, 3> & center,
  const std::array<std::array<double, 3>, 8> & corners,
  const visual_grasp::Box & observed, int width, int height,
  std::array<double, 3> & delta, Projection * model_reference = nullptr)
{
  Projection p;
  if (!visual_grasp::Valid(observed) || !Project(c, center, width, height, p, false)) {
    return false;
  }
  std::array<double, 3> mean{};
  double left = std::numeric_limits<double>::infinity(), top = left;
  double right = -left, bottom = -left;
  for (const auto & corner : corners) {
    Projection vertex;
    if (!Project(c, corner, width, height, vertex, false)) {return false;}
    left = std::min(left, vertex.x); right = std::max(right, vertex.x);
    top = std::min(top, vertex.y); bottom = std::max(bottom, vertex.y);
    for (std::size_t k = 0; k < 3; ++k) {mean[k] += corner[k]/8;}
  }
  if (!(left < right && top < bottom) ||
    std::hypot(std::hypot(mean[0]-center[0], mean[1]-center[1]), mean[2]-center[2]) > 1e-6)
  {return false;}
  const auto ray = [&](double nx, double ny, double & x, double & y) {
      double u = nx*width*(c.width-1)/(width-1);
      const double v = ny*height*(c.height-1)/(height-1);
      if (c.mirror) {u = c.width-1-u;}
      return color_lens::Undistort((u-c.cx)/c.fx, (v-c.cy)/c.fy, c.distortion, x, y);
    };
  double ox, oy, ex, ey;
  if (!ray((observed.left+observed.right)/2, (observed.top+observed.bottom)/2, ox, oy) ||
    !ray((left+right)/2, (top+bottom)/2, ex, ey)) {return false;}
  // Subtract colour rays at one model range, then use the exact inverse of
  // rounded factory R. Translation cancels; this is not a new range estimate.
  const std::array<double, 3> difference{(ox-ex)*p.z, (oy-ey)*p.z, 0};
  const auto & r = c.rotation;
  const std::array<double, 9> adj{r[4]*r[8]-r[5]*r[7], r[2]*r[7]-r[1]*r[8],
    r[1]*r[5]-r[2]*r[4], r[5]*r[6]-r[3]*r[8], r[0]*r[8]-r[2]*r[6],
    r[2]*r[3]-r[0]*r[5], r[3]*r[7]-r[4]*r[6], r[1]*r[6]-r[0]*r[7],
    r[0]*r[4]-r[1]*r[3]};
  const double determinant = r[0]*adj[0]+r[1]*adj[3]+r[2]*adj[6];
  std::array<double, 3> candidate{};
  for (std::size_t row = 0; row < 3; ++row) {
    for (std::size_t col = 0; col < 3; ++col) {
      candidate[row] += adj[row*3+col]*difference[col]/determinant;
    }
    if (!std::isfinite(candidate[row])) {return false;}
  }
  delta = candidate;
  if (model_reference) {*model_reference = {(left+right)/2, (top+bottom)/2, p.z};}
  return true;
}
}  // namespace brain_robot_pick_place::near_depth
