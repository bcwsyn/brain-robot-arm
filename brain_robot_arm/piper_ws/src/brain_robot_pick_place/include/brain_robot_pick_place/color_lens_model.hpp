#pragma once

#include <array>
#include <cmath>

namespace brain_robot_pick_place::color_lens
{
// OpenCV/ROS plumb_bob order, NOT the device's opaque raw r_k array.
using Distortion = std::array<double, 5>;  // k1,k2,p1,p2,k3

inline bool Valid(const Distortion & d)
{
  for (double v : d) {if (!std::isfinite(v)) {return false;}}
  return true;
}

inline bool Distort(double x, double y, const Distortion & d, double & u, double & v)
{
  if (!Valid(d) || !std::isfinite(x) || !std::isfinite(y)) {return false;}
  const double r2 = x*x+y*y;
  const double radial = 1+r2*(d[0]+r2*(d[1]+r2*d[4]));
  u = x*radial+2*d[2]*x*y+d[3]*(r2+2*x*x);
  v = y*radial+d[2]*(r2+2*y*y)+2*d[3]*x*y;
  return std::isfinite(u) && std::isfinite(v);
}

// Invert the same forward model; never silently return a distorted ray when
// inversion fails. Bounded Newton solve, checked against the forward residual.
inline bool Undistort(double u, double v, const Distortion & d, double & x, double & y)
{
  if (!Valid(d) || !std::isfinite(u) || !std::isfinite(v)) {return false;}
  x = u; y = v;
  for (int i = 0; i < 50; ++i) {
    double px, py;
    if (!Distort(x, y, d, px, py)) {return false;}
    const double ex = px-u, ey = py-v;
    if (std::hypot(ex, ey) <= 1e-12) {return true;}
    const double r2 = x*x+y*y;
    const double radial = 1+r2*(d[0]+r2*(d[1]+r2*d[4]));
    const double slope = d[0]+r2*(2*d[1]+3*r2*d[4]);
    const double a = radial+2*x*x*slope+2*d[2]*y+6*d[3]*x;
    const double b = 2*x*y*slope+2*d[2]*x+2*d[3]*y;
    const double c = radial+2*y*y*slope+6*d[2]*y+2*d[3]*x;
    const double det = a*c-b*b;
    if (!std::isfinite(det) || std::abs(det) < 1e-15) {return false;}
    x -= (c*ex-b*ey)/det;
    y -= (a*ey-b*ex)/det;
    if (!std::isfinite(x) || !std::isfinite(y)) {return false;}
  }
  double px, py;
  return Distort(x, y, d, px, py) && std::hypot(px-u, py-v) <= 1e-12;
}
}  // namespace brain_robot_pick_place::color_lens
