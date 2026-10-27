#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <sstream>
#include <string>
#include <vector>

namespace brain_robot_pick_place::matched_observation {
enum class Sample {READY, TIMING_UNAVAILABLE, FEEDBACK_UNAVAILABLE, REJECTED};
enum class ReplyWait {READY, CANCELLED, EXPIRED};

inline bool ParsePauseTarget(const std::string & message, std::vector<double> & target)
{
  target.clear();
  std::istringstream input(message);
  std::string tag, extra;
  int count = -1;
  if (!(input >> tag >> count) || tag != "CANCELLED_NO_OUTPUT_V1" ||
    (count != 0 && count != 6)) {return false;}
  for (int i=0; i<count; ++i) {
    double value=0.;
    if (!(input >> value) || !std::isfinite(value)) {target.clear(); return false;}
    target.push_back(value);
  }
  if (input >> extra) {target.clear(); return false;}
  return true;
}

inline bool PauseTargetReached(const std::vector<double> & actual,
  const std::vector<double> & target, double maximum_error = .002)
{
  if (!std::isfinite(maximum_error) || maximum_error <= 0 ||
    actual.size()!=6 || !std::all_of(actual.begin(), actual.end(),
      [](double v) {return std::isfinite(v);})) {return false;}
  if (target.empty()) {return true;}  // No position has ever been emitted this arm session.
  if (target.size()!=6) {return false;}
  for (std::size_t i=0; i<6; ++i) {
    if (!std::isfinite(target[i]) || std::abs(actual[i]-target[i]) > maximum_error) {return false;}
  }
  return true;
}

// Wait for a real service reply, not an invented acknowledgement. Ready may
// poll briefly; cancellation and the caller's existing overall deadline win
// even if a reply arrives during that poll. No motion or retry API is present.
template<class Active, class Ready, class Expired, class Tick>
ReplyWait AwaitPauseReply(Active active, Ready ready, Expired expired, Tick tick)
{
  while (active()) {
    if (expired()) {return ReplyWait::EXPIRED;}
    const bool arrived=ready();
    if (!active()) {return ReplyWait::CANCELLED;}
    if (expired()) {return ReplyWait::EXPIRED;}
    if (arrived) {return ReplyWait::READY;}
    tick();
  }
  return ReplyWait::CANCELLED;
}

// Classification never renews a stamp or admits old data as READY.
inline Sample FeedbackSample(bool received, double source_age, double receipt_age,
  bool complete_and_finite, double maximum_age)
{
  if (!received) {return Sample::FEEDBACK_UNAVAILABLE;}
  if (!complete_and_finite || !std::isfinite(source_age) || !std::isfinite(receipt_age) ||
    source_age < 0 || receipt_age < 0 || !std::isfinite(maximum_age) || maximum_age <= 0)
  {return Sample::REJECTED;}
  return source_age > maximum_age || receipt_age > maximum_age ?
    Sample::FEEDBACK_UNAVAILABLE : Sample::READY;
}

class StationaryWindow {
public:
  void Reset() {anchor_.clear();}
  bool Observe(const std::vector<double> & actual, int64_t source_stamp_ns, double steady_s)
  {
    if (actual.size() != 6 || source_stamp_ns <= 0 || !std::isfinite(steady_s) ||
      !std::all_of(actual.begin(), actual.end(), [](double q) {return std::isfinite(q);}))
    {Reset(); return false;}
    bool stable = anchor_.size() == actual.size() && source_stamp_ns >= anchor_stamp_ns_ &&
      steady_s >= anchor_steady_s_;
    for (std::size_t i=0; stable && i<actual.size(); ++i) {
      stable = std::abs(actual[i]-anchor_[i]) <= .002;
    }
    if (!stable) {
      anchor_=actual; anchor_stamp_ns_=source_stamp_ns; anchor_steady_s_=steady_s;
      return false;
    }
    // Re-reading one cached sample cannot establish half a second of measured stability.
    return steady_s-anchor_steady_s_ >= .5 && source_stamp_ns-anchor_stamp_ns_ >= 500000000;
  }
private:
  std::vector<double> anchor_;
  int64_t anchor_stamp_ns_{0};
  double anchor_steady_s_{0};
};

// Attempts validate independent current snapshots; no age extension or motion.
template<class Active, class Attempt, class Hold, class Tick, class Ready>
bool Wait(Active active, Attempt attempt, Hold hold, Tick tick, Ready ready)
{
  bool waiting = false;
  while (active()) {
    const auto sample = attempt();
    if (!active()) {return false;}
    if (sample == Sample::READY) {ready(waiting); return active();}
    if (sample == Sample::REJECTED) {return false;}
    // A later feedback gap invalidates the previous settling window, even
    // when the adapter has already cancelled the path and remains paused.
    if (!waiting || sample == Sample::FEEDBACK_UNAVAILABLE) {
      if (!hold()) {return false;}
      waiting = true;
    }
    tick();
  }
  return false;
}
}  // namespace brain_robot_pick_place::matched_observation
