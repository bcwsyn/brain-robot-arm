#pragma once

#include <vector>
#include "brain_robot_pick_place/grasp_geometry.hpp"

namespace brain_robot_pick_place::grasp_geometry
{
inline double Dot(const Point & a, const Point & b)
{
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

inline Point Cross(const Point & a, const Point & b)
{
  return {a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2],
    a[0] * b[1] - a[1] * b[0]};
}

inline Point Unit(const Point & p)
{
  const double squared = Dot(p, p);
  if (!std::isfinite(squared) || squared < 1e-12) {
    throw std::invalid_argument("Undefined approach direction");
  }
  const double norm = std::sqrt(squared);
  return {p[0] / norm, p[1] / norm, p[2] / norm};
}

inline Quaternion UnitQuaternion(Quaternion q)
{
  double squared = 0.0;
  for (const double v : q) {
    if (!std::isfinite(v)) {throw std::invalid_argument("Invalid approach quaternion");}
    squared += v * v;
  }
  if (!std::isfinite(squared) || squared < 1e-12) {
    throw std::invalid_argument("Undefined approach quaternion");
  }
  for (double & v : q) {v /= std::sqrt(squared);}
  return q;
}

inline Point Rotate(const Quaternion & orientation, const Point & p)
{
  const auto q = UnitQuaternion(orientation);
  const Point xyz{q[0], q[1], q[2]};
  const auto c = Cross(xyz, p);
  const auto cc = Cross(xyz, c);
  return {p[0] + 2 * (q[3] * c[0] + cc[0]),
    p[1] + 2 * (q[3] * c[1] + cc[1]), p[2] + 2 * (q[3] * c[2] + cc[2])};
}

// Shortest swing of the current tool +Z onto the desired direction. This
// preserves wrist twist as closely as possible, rather than choosing cube-edge yaw.
inline Quaternion AimTool(const Quaternion & reference, const Point & direction)
{
  const auto q = UnitQuaternion(reference);
  const auto from = Rotate(q, {0, 0, 1});
  const auto to = Unit(direction);
  const double cosine = std::clamp(Dot(from, to), -1.0, 1.0);
  if (cosine > 1.0 - 1e-12) {return q;}
  const auto axis = cosine < -1.0 + 1e-10 ?
    Rotate(q, {1, 0, 0}) : Unit(Cross(from, to));
  return UnitQuaternion(RotateOrientationAboutAxis(q, axis, std::acos(cosine)));
}

inline Quaternion Slerp(Quaternion a, Quaternion b, double s)
{
  if (!std::isfinite(s) || s < 0.0 || s > 1.0) {
    throw std::invalid_argument("Invalid approach progress");
  }
  a = UnitQuaternion(a);
  b = UnitQuaternion(b);
  double dot = 0.0;
  for (std::size_t i = 0; i < a.size(); ++i) {dot += a[i] * b[i];}
  if (dot < 0.0) {
    for (double & v : b) {v = -v;}
    dot = -dot;
  }
  double wa = 1.0 - s;
  double wb = s;
  if (dot < 1.0 - 1e-8) {
    const double angle = std::acos(std::clamp(dot, -1.0, 1.0));
    wa = std::sin((1.0 - s) * angle) / std::sin(angle);
    wb = std::sin(s * angle) / std::sin(angle);
  }
  Quaternion q{};
  for (std::size_t i = 0; i < q.size(); ++i) {q[i] = wa * a[i] + wb * b[i];}
  return UnitQuaternion(q);
}

inline double QuaternionDistance(const Quaternion & a, const Quaternion & b)
{
  const auto qa = UnitQuaternion(a);
  const auto qb = UnitQuaternion(b);
  double dot = 0.0;
  for (std::size_t i = 0; i < qa.size(); ++i) {dot += qa[i] * qb[i];}
  return 2.0 * std::acos(std::clamp(std::abs(dot), 0.0, 1.0));
}

struct DirectedPose
{
  Point origin;
  Quaternion orientation;
};

struct DirectedApproach
{
  std::vector<DirectedPose> pregrasp;
  std::vector<DirectedPose> descent;
};

inline Point ReferencePoint(const DirectedPose & pose, const Point & local)
{
  for (double v : local) {
    if (!std::isfinite(v)) {throw std::invalid_argument("Invalid local capture reference");}
  }
  const auto offset = Rotate(pose.orientation, local);
  return {pose.origin[0]+offset[0], pose.origin[1]+offset[1], pose.origin[2]+offset[2]};
}

// Failure-only descent alternative: preserve the nominal final capture TIP,
// not the wrist origin. Blend a small local-Y attitude change with tip travel;
// the caller must still collision/limit-check the entire candidate before use.
inline std::vector<DirectedPose> TipAnchoredDescentCandidate(
  const DirectedPose & start, const DirectedPose & nominal_end,
  const Point & local_reference, double local_y_angle_rad, double step_m)
{
  const double tip_offset_m = std::sqrt(Dot(local_reference, local_reference));
  if (!std::isfinite(tip_offset_m) || tip_offset_m <= 0 ||
    !std::isfinite(local_y_angle_rad) || !std::isfinite(step_m) || step_m < 1e-4)
  {
    throw std::invalid_argument("Invalid tip-anchored descent parameters");
  }
  for (const auto & p : {start.origin, nominal_end.origin}) {
    for (const double value : p) {
      if (!std::isfinite(value)) {throw std::invalid_argument("Non-finite descent origin");}
    }
  }
  const auto q0 = UnitQuaternion(start.orientation);
  const auto nominal_q = UnitQuaternion(nominal_end.orientation);
  const auto final_q = UnitQuaternion(RotateOrientationAboutAxis(
    nominal_q, Rotate(nominal_q, {0, 1, 0}), local_y_angle_rad));
  const auto first_tip = ReferencePoint(start, local_reference);
  const auto last_tip = ReferencePoint(nominal_end, local_reference);
  const Point travel{last_tip[0]-first_tip[0], last_tip[1]-first_tip[1],
    last_tip[2]-first_tip[2]};
  const double angle = QuaternionDistance(q0, final_q);
  const double wrist_bound = std::sqrt(Dot(travel, travel)) + tip_offset_m*angle;
  const auto count = static_cast<std::size_t>(std::max(1.,
      std::ceil(std::max(wrist_bound/step_m, angle/.02))));
  std::vector<DirectedPose> result;
  for (std::size_t i = 1; i <= count; ++i) {
    const double s = double(i)/count;
    const auto orientation = Slerp(q0, final_q, s);
    const auto offset = Rotate(orientation, local_reference);
    Point origin{};
    for (std::size_t k = 0; k < 3; ++k) {
      origin[k] = first_tip[k] + s*travel[k] - offset[k];
    }
    result.push_back({origin, orientation});
  }
  return result;
}

inline std::vector<DirectedPose> TipAnchoredDescentCandidate(
  const DirectedPose & start, const DirectedPose & end, double tip,
  double angle, double step)
{
  if (!std::isfinite(tip) || tip <= 0) {throw std::invalid_argument("Invalid tip");}
  return TipAnchoredDescentCandidate(start, end, Point{0, 0, tip}, angle, step);
}

// Explicit volume CENTER and local jaw capture reference. Unlike a surface
// input, this has NO half-edge/insertion correction. Do not replace center_tool
// with the nominal free fingertip or modify the production TCP to hide it.
inline DirectedApproach CenterDirectedApproach(
  const Point & start_origin, const Quaternion & start_orientation,
  const Point & center, const Point & center_tool, double clearance, double step,
  double downward_fraction)
{
  for (const auto & p : {start_origin, center, center_tool}) {
    for (double v : p) {
      if (!std::isfinite(v)) {throw std::invalid_argument("Non-finite center geometry");}
    }
  }
  if (!(clearance > 0 && step >= .0001 && std::isfinite(clearance) &&
    std::isfinite(step) && downward_fraction > 0 && downward_fraction <= 1.))
  {
    throw std::invalid_argument("Invalid center approach parameters");
  }
  const auto q0 = UnitQuaternion(start_orientation);
  const auto aimed = AimTool(q0, {center[0]-start_origin[0],
    center[1]-start_origin[1], center[2]-start_origin[2]});
  const auto final = Slerp(aimed, AimTool(aimed, {0, 0, -1}), downward_fraction);
  const auto axis = Rotate(final, {0, 0, 1});
  const auto rotated = Rotate(q0, center_tool);
  Point first{}, pre{};
  for (std::size_t i = 0; i < 3; ++i) {
    first[i] = start_origin[i] + rotated[i];
    pre[i] = center[i] - clearance*axis[i];
  }
  DirectedApproach result;
  const auto blend = [&](const Point & a, const Point & b,
      const Quaternion & qa, const Quaternion & qb, std::vector<DirectedPose> & out) {
      Point delta{b[0]-a[0], b[1]-a[1], b[2]-a[2]};
      const double angle = QuaternionDistance(qa, qb);
      const double bound = std::sqrt(Dot(delta, delta)) +
        std::sqrt(Dot(center_tool, center_tool))*angle;
      const auto count = static_cast<std::size_t>(std::max(1.,
          std::ceil(std::max(bound/step, angle/.02))));
      for (std::size_t i = 1; i <= count; ++i) {
        const double s = double(i)/count;
        const auto q = Slerp(qa, qb, s);
        const auto offset = Rotate(q, center_tool);
        Point origin{};
        for (std::size_t k = 0; k < 3; ++k) {origin[k] = a[k]+s*delta[k]-offset[k];}
        out.push_back({origin, q});
      }
    };
  blend(first, pre, q0, final, result.pregrasp);
  blend(pre, center, final, final, result.descent);
  return result;
}

// Establish the full downward attitude before crossing over the object or
// descending. Both local transverse axes (including the fingertip line) are
// horizontal once tool +Z is world -Z. Never use a surface insertion offset.
inline DirectedApproach LevelTopDownApproach(
  const Point & origin, const Quaternion & orientation, const Point & center,
  const Point & anchor, double clearance, double step, double yaw = 0.)
{
  for (const auto & p : {origin, center, anchor}) {
    for (double v : p) {
      if (!std::isfinite(v)) {throw std::invalid_argument("Non-finite level geometry");}
    }
  }
  if (!(std::isfinite(clearance) && clearance > 0 && std::isfinite(step) &&
    step >= .0001 && std::isfinite(yaw))) {
    throw std::invalid_argument("Invalid level approach parameters");
  }
  const auto initial = UnitQuaternion(orientation);
  const auto down = AimTool(initial, {0, 0, -1});
  const auto final = UnitQuaternion(RotateOrientationAboutAxis(down, {0, 0, 1}, yaw));
  const auto first = ReferencePoint({origin, initial}, anchor);
  // The rotation is above both the target and the complete nominal tool
  // lever arm. This is only a geometric candidate: full robot/table collision
  // planning remains mandatory and may reject it.
  const double high = std::max(first[2], center[2] + std::sqrt(Dot(anchor, anchor)) + clearance);
  const Point raised{first[0], first[1], high}, above{center[0], center[1], high};
  DirectedApproach result;
  const auto segment = [&](const Point & a, const Point & b,
      const Quaternion & qa, const Quaternion & qb, std::vector<DirectedPose> & out) {
      const Point delta{b[0]-a[0], b[1]-a[1], b[2]-a[2]};
      const double angle = QuaternionDistance(qa, qb);
      const double bound = std::sqrt(Dot(delta, delta)) + std::sqrt(Dot(anchor, anchor))*angle;
      const auto count = static_cast<std::size_t>(std::max(1.,
        std::ceil(std::max(bound/step, angle/.02))));
      for (std::size_t i=1; i<=count; ++i) {
        const double s=double(i)/count;
        const auto q=Slerp(qa, qb, s);
        const auto offset=Rotate(q, anchor);
        Point wrist{};
        for (std::size_t k=0; k<3; ++k) {wrist[k]=a[k]+s*delta[k]-offset[k];}
        out.push_back({wrist, q});
      }
    };
  segment(first, raised, initial, initial, result.pregrasp);
  segment(raised, raised, initial, final, result.pregrasp);
  segment(raised, above, final, final, result.pregrasp);
  segment(above, center, final, final, result.descent);
  return result;
}

// Keep local Y, the physical jaw opening/tip-line direction, world-horizontal.
// Pitch is independent: tool +Z need not be exactly world-down.
inline Quaternion LevelTool(const Quaternion & reference, const Point & direction)
{
  const auto z=Unit(direction);
  const auto aimed=AimTool(reference,z);
  const auto y=Rotate(aimed,{0,1,0});
  Point horizontal=Cross({0,0,1},z);
  if (Dot(horizontal,horizontal)<1e-12) {horizontal={y[0],y[1],0};}
  horizontal=Unit(horizontal);
  if (Dot(horizontal,y)<0) {for(double& v:horizontal) {v=-v;}}
  const double angle=std::atan2(Dot(z,Cross(y,horizontal)),Dot(y,horizontal));
  return UnitQuaternion(RotateOrientationAboutAxis(aimed,z,angle));
}

// Reorient about the ORIGINAL level jaw axis, not the previous candidate.
// The requested physical reference point stays fixed, including for RGB-
// corrected poses. This is geometry only: the caller must review all paths.
inline DirectedPose LevelPitchAtSameReference(const DirectedPose & pose,
  const Quaternion & baseline, const Point & anchor, double angle)
{
  const double rad=std::acos(-1.)/180.;
  double norm=0;
  for (double v:baseline) {if(!std::isfinite(v))throw std::invalid_argument("Bad baseline");norm+=v*v;}
  for (double v:pose.orientation) {if(!std::isfinite(v))throw std::invalid_argument("Bad pose");}
  for (const auto & p:{pose.origin,anchor})for(double v:p) {
    if(!std::isfinite(v))throw std::invalid_argument("Bad reference");
  }
  if(norm<1e-12 || !std::isfinite(angle) || std::abs(angle)>5.*rad+1e-12) {
    throw std::invalid_argument("Unbounded level pitch");
  }
  const auto q=UnitQuaternion(baseline);
  const auto y=Rotate(q,{0,1,0});
  if(std::abs(y[2])>1e-6)throw std::invalid_argument("Original jaw line not level");
  const auto adjusted=UnitQuaternion(RotateOrientationAboutAxis(q,y,angle));
  if(Rotate(adjusted,{0,0,1})[2]>-std::cos(15.*rad)+1e-12) {
    throw std::invalid_argument("Outside original near-down cone");
  }
  const auto tip=ReferencePoint(pose,anchor), offset=Rotate(adjusted,anchor);
  return {{tip[0]-offset[0],tip[1]-offset[1],tip[2]-offset[2]},adjusted};
}

// Level the fingers at the initial high point, then establish a small,
// explicitly bounded pitch while approaching the ABOVE-center pregrasp.
// The complete last clearance is vertical translation at a fixed attitude.
[[gnu::noinline]] inline DirectedApproach LevelNearDownApproach(
  const Point & origin, const Quaternion & orientation, const Point & center,
  const Point & anchor, double clearance, double step, double pitch, double bearing_yaw=0.)
{
  for(const auto& p:{origin,center,anchor})for(double v:p) {
    if(!std::isfinite(v))throw std::invalid_argument("Non-finite level geometry");
  }
  const double max_pitch=15.*std::acos(-1.)/180.;
  if(!(std::isfinite(clearance)&&clearance>0&&std::isfinite(step)&&step>=.0001&&
    std::isfinite(pitch)&&pitch>=0&&pitch<=max_pitch+1e-12&&std::isfinite(bearing_yaw))) {
    throw std::invalid_argument("Invalid near-down approach parameters");
  }
  const auto initial=UnitQuaternion(orientation);
  const auto first=ReferencePoint({origin,initial},anchor);
  const double high=std::max(first[2],center[2]+clearance);
  const Point raised{first[0],first[1],high},above{center[0],center[1],center[2]+clearance};
  auto horizontal=Point{center[0]-origin[0],center[1]-origin[1],0};
  if(Dot(horizontal,horizontal)<1e-12)horizontal={1,0,0};
  horizontal=Unit(horizontal);
  horizontal=Rotate(UnitQuaternion({0,0,std::sin(bearing_yaw/2),std::cos(bearing_yaw/2)}),horizontal);
  const Point final_axis{std::sin(pitch)*horizontal[0],std::sin(pitch)*horizontal[1],-std::cos(pitch)};
  const auto start_axis=Rotate(initial,{0,0,1});
  const auto level=LevelTool(initial,start_axis);
  DirectedApproach result;
  auto append=[&](const Point& tip,const Quaternion& q,auto& out) {
    const auto offset=Rotate(q,anchor);Point wrist{};
    for(int k=0;k<3;++k)wrist[k]=tip[k]-offset[k];
    out.push_back({wrist,q});
  };
  auto fixed=[&](const Point& a,const Point& b,const Quaternion& q,auto& out) {
    const Point d{b[0]-a[0],b[1]-a[1],b[2]-a[2]};
    const auto n=std::size_t(std::max(1.,std::ceil(std::sqrt(Dot(d,d))/step)));
    for(std::size_t i=1;i<=n;++i) {
      Point tip{};for(int k=0;k<3;++k)tip[k]=a[k]+double(i)/n*d[k];append(tip,q,out);
    }
  };
  fixed(first,raised,initial,result.pregrasp);
  const double roll_angle=QuaternionDistance(initial,level);
  const auto roll_n=std::size_t(std::max(1.,std::ceil(roll_angle/.02)));
  for(std::size_t i=1;i<=roll_n;++i)append(raised,Slerp(initial,level,double(i)/roll_n),result.pregrasp);
  const Point delta{above[0]-raised[0],above[1]-raised[1],above[2]-raised[2]};
  const auto final=LevelTool(level,final_axis);
  const double angle=QuaternionDistance(level,final);
  const auto n=std::size_t(std::max(1.,std::ceil(std::max(
    (std::sqrt(Dot(delta,delta))+std::sqrt(Dot(anchor,anchor))*angle)/step,angle/.02))));
  auto previous=level;
  for(std::size_t i=1;i<=n;++i) {
    const double s=double(i)/n;
    const auto interpolated=Slerp(level,final,s);
    const auto q=LevelTool(previous,Rotate(interpolated,{0,0,1}));
    Point tip{};for(int k=0;k<3;++k)tip[k]=raised[k]+s*delta[k];
    append(tip,q,result.pregrasp);previous=q;
  }
  fixed(above,center,previous,result.descent);
  return result;
}

// A static visible surface is the same reference throughout this approach.
// First aim the jaws, not the camera, without translating the wrist; then
// smoothly swing toward the tabletop entry direction while closing the gap.
// The wrist is recomputed for every attitude, so the tip remains on a ray to
// this same surface. Final insertion retains a nonzero wrist-to-surface ray.
// Failure-only paired alternative. Preserve every original model tip point,
// ramp the local-Y attitude through pregrasp and keep it during descent.
// Both resulting paths must be completely planned/checked by the caller.
inline DirectedApproach TipAnchoredApproachCandidate(
  const DirectedApproach & nominal, const Point & local_reference, double local_y_angle_rad)
{
  const double tip_offset_m = std::sqrt(Dot(local_reference, local_reference));
  if (!std::isfinite(tip_offset_m) || tip_offset_m <= 0 ||
    !std::isfinite(local_y_angle_rad) || nominal.pregrasp.empty() || nominal.descent.empty())
  {throw std::invalid_argument("Invalid paired attitude candidate");}
  const auto rotate = [&](const std::vector<DirectedPose> & poses, bool ramp) {
      std::vector<DirectedPose> result;
      for (std::size_t i = 0; i < poses.size(); ++i) {
        const auto & p = poses[i];
        for (const double value : p.origin) {
          if (!std::isfinite(value)) {throw std::invalid_argument("Invalid candidate origin");}
        }
        const auto q = UnitQuaternion(p.orientation);
        const auto tip = ReferencePoint(p, local_reference);
        const double s = ramp ? double(i + 1) / poses.size() : 1.;
        const auto turned = UnitQuaternion(RotateOrientationAboutAxis(
          q, Rotate(q, {0, 1, 0}), local_y_angle_rad * s));
        const auto offset = Rotate(turned, local_reference);
        Point origin{};
        for (std::size_t k = 0; k < 3; ++k) {origin[k] = tip[k] - offset[k];}
        result.push_back({origin, turned});
      }
      return result;
    };
  return {rotate(nominal.pregrasp, true), rotate(nominal.descent, false)};
}

inline DirectedApproach TipAnchoredApproachCandidate(
  const DirectedApproach & path, double tip, double angle)
{
  if (!std::isfinite(tip) || tip <= 0) {throw std::invalid_argument("Invalid tip");}
  return TipAnchoredApproachCandidate(path, Point{0, 0, tip}, angle);
}

inline DirectedApproach TargetDirectedApproach(
  const Point & start_origin, const Quaternion & start_orientation,
  const Point & surface, double tip_offset_m, double pregrasp_gap_m,
  double insertion_m, double step_m, double downward_fraction = 1.0,
  bool synchronize_turn_with_approach = false)
{
  for (const double v : {tip_offset_m, pregrasp_gap_m, insertion_m, step_m}) {
    if (!std::isfinite(v) || v <= 0.0) {
      throw std::invalid_argument("Invalid directed grasp lengths");
    }
  }
  if (insertion_m >= tip_offset_m || step_m < 1e-4) {
    throw std::invalid_argument("Invalid directed grasp insertion/step");
  }
  if (!std::isfinite(downward_fraction) || downward_fraction <= 0.0 ||
    downward_fraction > 1.0)
  {
    throw std::invalid_argument("Invalid target-directed downward fraction");
  }
  const Point delta{surface[0] - start_origin[0], surface[1] - start_origin[1],
    surface[2] - start_origin[2]};
  const auto ray = Unit(delta);
  const double start_radius = std::sqrt(Dot(delta, delta));
  const double pre_radius = tip_offset_m + pregrasp_gap_m;
  const double final_radius = tip_offset_m - insertion_m;
  if (start_radius <= pre_radius) {
    throw std::invalid_argument("Directed grasp start is inside the pregrasp gap");
  }
  const auto q0 = UnitQuaternion(start_orientation);
  const auto aimed = AimTool(q0, ray);
  // 1 is vertical entry; a smaller fraction is a geometry-derived slanted
  // entry, not a fixed joint angle. Full vertical entry may be unreachable.
  const auto final = Slerp(aimed, AimTool(aimed, {0, 0, -1}), downward_fraction);
  DirectedApproach result;
  if (synchronize_turn_with_approach) {
    // Keep the original final capture point/attitude. Avoid a separate
    // fixed-wrist aim that can cross the wrist's singular IK branch first.
    const auto start_tip = Tip(start_origin, Rotate(q0, {0, 0, 1}), tip_offset_m);
    const auto final_axis = Rotate(final, {0, 0, 1});
    const auto pre_origin = ToolOrigin(surface, final_axis, tip_offset_m, pregrasp_gap_m);
    const auto pre_tip = Tip(pre_origin, final_axis, tip_offset_m);
    const auto final_origin = ToolOrigin(surface, final_axis, tip_offset_m, -insertion_m);
    const auto final_tip = Tip(final_origin, final_axis, tip_offset_m);
    const auto blend = [&](const Point & first_tip, const Point & last_tip,
        const Quaternion & first_q, const Quaternion & last_q,
        std::vector<DirectedPose> & output) {
        const Point delta_tip{last_tip[0]-first_tip[0], last_tip[1]-first_tip[1],
          last_tip[2]-first_tip[2]};
        const double angle = QuaternionDistance(first_q, last_q);
        const double wrist_travel_bound = std::sqrt(Dot(delta_tip, delta_tip)) + tip_offset_m*angle;
        const auto count = static_cast<std::size_t>(std::max(1.0,
            std::ceil(std::max(wrist_travel_bound/step_m, angle/.02))));
        for (std::size_t i = 1; i <= count; ++i) {
          const double s = double(i)/count;
          const auto orientation = Slerp(first_q, last_q, s);
          const auto axis = Rotate(orientation, {0, 0, 1});
          Point origin{};
          for (std::size_t k = 0; k < 3; ++k) {
            origin[k] = first_tip[k] + s*delta_tip[k] - tip_offset_m*axis[k];
          }
          output.push_back({origin, orientation});
        }
      };
    blend(start_tip, pre_tip, q0, final, result.pregrasp);
    blend(pre_tip, final_tip, final, final, result.descent);
    return result;
  }
  const double angular_step = std::min(0.02, step_m / start_radius);
  const auto aim_steps = static_cast<std::size_t>(std::max(
      1.0, std::ceil(QuaternionDistance(q0, aimed) / angular_step)));
  for (std::size_t i = 1; i <= aim_steps; ++i) {
    result.pregrasp.push_back({start_origin, Slerp(q0, aimed, double(i) / aim_steps)});
  }
  const double swing = QuaternionDistance(aimed, final);
  const double total_radius_change = start_radius - final_radius;
  const double pre_progress = (start_radius - pre_radius) / total_radius_change;
  const auto add_segment = [&](double first, double last, std::vector<DirectedPose> & output) {
      const double travel_bound = total_radius_change + start_radius * swing;
      const auto count = static_cast<std::size_t>(std::max(1.0,
          std::ceil((last - first) * std::max(travel_bound / step_m, swing / angular_step))));
      for (std::size_t i = 1; i <= count; ++i) {
        const double s = first + (last - first) * double(i) / count;
        const auto orientation = Slerp(aimed, final, s);
        const auto axis = Rotate(orientation, {0, 0, 1});
        const double radius = start_radius - total_radius_change * s;
        output.push_back({ToolOrigin(surface, axis, tip_offset_m, radius - tip_offset_m),
          orientation});
      }
    };
  add_segment(0.0, pre_progress, result.pregrasp);
  add_segment(pre_progress, 1.0, result.descent);
  return result;
}
}  // namespace brain_robot_pick_place::grasp_geometry
