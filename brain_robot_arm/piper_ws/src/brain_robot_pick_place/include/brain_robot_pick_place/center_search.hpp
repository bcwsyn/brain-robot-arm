#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <vector>

namespace brain_robot_pick_place::search
{
struct Point
{
  double horizontal;
  double vertical;
};

struct Bounds
{
  double horizontal_min;
  double horizontal_max;
  double vertical_min;
  double vertical_max;

  Point Clamp(Point point) const
  {
    return {std::clamp(point.horizontal, horizontal_min, horizontal_max),
      std::clamp(point.vertical, vertical_min, vertical_max)};
  }
};

inline double BoundedStep(double current, double target, double maximum_step)
{
  return current + std::clamp(target - current, -maximum_step, maximum_step);
}

// Coordinated near-look segment: one common ratio keeps J2/J3 on the
// reviewed joint-space line instead of finishing the smaller delta first.
inline Point PairedStep(Point current, Point target, double maximum_step)
{
  for (double value : {current.horizontal, current.vertical, target.horizontal,
      target.vertical, maximum_step}) {
    if (!std::isfinite(value)) {
      throw std::invalid_argument("Non-finite paired search step");
    }
  }
  if (maximum_step <= 0.0) {
    throw std::invalid_argument("Non-positive paired search step");
  }
  const double dh = target.horizontal - current.horizontal;
  const double dv = target.vertical - current.vertical;
  const double distance = std::max(std::abs(dh), std::abs(dv));
  if (distance <= maximum_step) {return target;}
  const double ratio = maximum_step / distance;
  return {current.horizontal + dh * ratio, current.vertical + dv * ratio};
}

enum class NearPhase {INACTIVE, HOLD, MOVE, SETTLE, COMPLETE};

inline bool UpperLimitBlocksAlignment(double measured, double upper,
  double requested_velocity, double tolerance)
{
  return std::isfinite(measured) && std::isfinite(upper) &&
    std::isfinite(requested_velocity) && std::isfinite(tolerance) &&
    tolerance > 0.0 && requested_velocity > 0.0 && measured >= upper-tolerance;
}

// Publication preflight, not a new execution allowance. A plan computed from
// an older snapshot must not command its outside-bound prefix after feedback
// has already moved farther inward. Replan from feedback instead of altering
// a collision-checked waypoint or relaxing the physical adapter's validator.
inline bool StartStillMatchesFeedback(
  double planned, double measured, double lower, double upper, double tolerance)
{
  for (double value : {planned, measured, lower, upper, tolerance}) {
    if (!std::isfinite(value)) {return false;}
  }
  if (lower >= upper || tolerance <= 0.0 || std::abs(planned-measured) > tolerance) {
    return false;
  }
  if (planned >= lower && planned <= upper) {return true;}
  const auto violation = [lower, upper](double value) {
      return std::max({lower-value, value-upper, 0.0});
    };
  return violation(measured) > 0.0 && violation(measured) <= tolerance &&
    (planned < lower) == (measured < lower) &&
    violation(planned) <= violation(measured) + 1e-9;
}

// A one-shot prefix, never used by current-pose resume or target-loss scans.
// Arrival/settling are measured; elapsed travel time never counts as arrival.
class NearLook
{
public:
  void Reset(Point target, double hold_seconds, double now)
  {
    (void)PairedStep(target, target, 1.0);
    if (!std::isfinite(hold_seconds) || hold_seconds < 0.0 || !std::isfinite(now)) {
      throw std::invalid_argument("Invalid near-look timing");
    }
    target_ = target;
    hold_ = hold_seconds;
    ready_ = now + hold_;
    phase_ = NearPhase::HOLD;
  }

  NearPhase Tick(double now, Point measured, double tolerance)
  {
    if (!std::isfinite(now) || !std::isfinite(measured.horizontal) ||
      !std::isfinite(measured.vertical) || !std::isfinite(tolerance) || tolerance <= 0.0)
    {
      throw std::invalid_argument("Invalid near-look feedback");
    }
    if (!Active()) {return phase_;}
    if (phase_ == NearPhase::HOLD && now < ready_) {return phase_;}
    const bool arrived = std::abs(measured.horizontal-target_.horizontal) <= tolerance &&
      std::abs(measured.vertical-target_.vertical) <= tolerance;
    if (!arrived) {phase_ = NearPhase::MOVE; return phase_;}
    if (phase_ != NearPhase::SETTLE) {
      phase_ = NearPhase::SETTLE;
      ready_ = now + hold_;
    }
    if (now >= ready_) {phase_ = NearPhase::COMPLETE;}
    return phase_;
  }

  bool Active() const
  {
    return phase_ != NearPhase::INACTIVE && phase_ != NearPhase::COMPLETE;
  }
  void Cancel() {phase_ = NearPhase::INACTIVE;}

private:
  Point target_{0.0, 0.0};
  double hold_{0.0};
  double ready_{0.0};
  NearPhase phase_{NearPhase::INACTIVE};
};

inline bool BoundaryReached(double current, double boundary, int direction, double tolerance)
{
  return direction > 0 ? current >= boundary - tolerance : current <= boundary + tolerance;
}

struct HoldBand
{
  double below;
  double above;
};

// Include the measured planning start AND the fixed scan anchor, without
// permitting cumulative drift or widening the existing feedback envelope.
inline std::optional<HoldBand> MakeHoldBand(
  double anchor, double measured, double maximum_drift, double margin = 0.001)
{
  if (!std::isfinite(anchor) || !std::isfinite(measured) ||
    !std::isfinite(maximum_drift) || !std::isfinite(margin) ||
    maximum_drift <= 0.0 || margin <= 0.0 ||
    std::abs(measured - anchor) > maximum_drift)
  {
    return std::nullopt;
  }
  const double lower = std::max(anchor - maximum_drift, std::min(anchor, measured) - margin);
  const double upper = std::min(anchor + maximum_drift, std::max(anchor, measured) + margin);
  return HoldBand{anchor - lower, upper - anchor};
}

enum class CenterPhase {INACTIVE, HOLD, LOCAL_SCAN, RETURN_CENTER, COMPLETE};

inline const char * PhaseName(CenterPhase phase)
{
  switch (phase) {
    case CenterPhase::HOLD: return "CENTER_HOLD";
    case CenterPhase::LOCAL_SCAN: return "CENTER_LOCAL_SCAN";
    case CenterPhase::RETURN_CENTER: return "CENTER_RETURN";
    case CenterPhase::COMPLETE: return "CENTER_COMPLETE";
    default: return "CENTER_INACTIVE";
  }
}

struct CenterAction
{
  CenterPhase phase;
  Point target;
  std::size_t index;
};

// Only the prefix to the existing full-search pattern. The caller checks fresh
// feedback and target acquisition FIRST, and plans every move through MoveIt.
class CenterFirstSearch
{
public:
  void Reset(Point center, Bounds bounds, double horizontal_range, double vertical_range,
    double hold_seconds, double now)
  {
    const double values[] = {center.horizontal, center.vertical, bounds.horizontal_min,
      bounds.horizontal_max, bounds.vertical_min, bounds.vertical_max, horizontal_range,
      vertical_range, hold_seconds, now};
    for (double value : values) {
      if (!std::isfinite(value)) {
        throw std::invalid_argument("Non-finite center search parameter");
      }
    }
    if (bounds.horizontal_min >= bounds.horizontal_max ||
      bounds.vertical_min >= bounds.vertical_max || horizontal_range <= 0.0 ||
      vertical_range <= 0.0 || hold_seconds < 0.0)
    {
      throw std::invalid_argument("Invalid center search bounds/range/hold");
    }
    center_ = bounds.Clamp(center);
    const double h = horizontal_range;
    const double v = vertical_range;
    // Both horizontal sides close to center, then the two nearby vertical
    // rows. A separate final CENTER_RETURN must be measured, not timed out.
    points_ = {{center_.horizontal + h, center_.vertical},
      {center_.horizontal - h, center_.vertical},
      {center_.horizontal, center_.vertical + v},
      {center_.horizontal + h, center_.vertical + v},
      {center_.horizontal - h, center_.vertical + v},
      {center_.horizontal, center_.vertical - v},
      {center_.horizontal + h, center_.vertical - v},
      {center_.horizontal - h, center_.vertical - v}};
    for (auto & point : points_) {
      point = bounds.Clamp(point);
    }
    index_ = 0;
    hold_until_ = now + hold_seconds;
    phase_ = CenterPhase::HOLD;
  }

  bool Active() const
  {
    return phase_ == CenterPhase::HOLD || phase_ == CenterPhase::LOCAL_SCAN ||
           phase_ == CenterPhase::RETURN_CENTER;
  }

  void Cancel() {phase_ = CenterPhase::INACTIVE;}

  CenterAction Tick(double now, Point measured, double tolerance)
  {
    if (!std::isfinite(now) || !std::isfinite(measured.horizontal) ||
      !std::isfinite(measured.vertical) || !std::isfinite(tolerance) || tolerance <= 0.0)
    {
      throw std::invalid_argument("Invalid measured center search state");
    }
    if (phase_ == CenterPhase::HOLD && now >= hold_until_) {
      phase_ = CenterPhase::LOCAL_SCAN;
    }
    if (phase_ == CenterPhase::LOCAL_SCAN && Reached(measured, points_[index_], tolerance)) {
      if (++index_ == points_.size()) {
        phase_ = CenterPhase::RETURN_CENTER;
      }
    }
    if (phase_ == CenterPhase::RETURN_CENTER && Reached(measured, center_, tolerance)) {
      phase_ = CenterPhase::COMPLETE;
    }
    return {phase_, phase_ == CenterPhase::LOCAL_SCAN ? points_[index_] : center_, index_};
  }

private:
  static bool Reached(Point actual, Point target, double tolerance)
  {
    return std::abs(actual.horizontal - target.horizontal) <= tolerance &&
           std::abs(actual.vertical - target.vertical) <= tolerance;
  }
  CenterPhase phase_{CenterPhase::INACTIVE};
  Point center_{0.0, 0.0};
  std::vector<Point> points_;
  std::size_t index_{0};
  double hold_until_{0.0};
};
}  // namespace brain_robot_pick_place::search
