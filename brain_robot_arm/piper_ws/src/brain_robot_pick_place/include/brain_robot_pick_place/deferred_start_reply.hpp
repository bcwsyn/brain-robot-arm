#pragma once

#include <chrono>
#include <cstddef>
#include "brain_robot_pick_place/start_acknowledgement.hpp"

namespace brain_robot_pick_place::startup
{
enum class ReplyProgress {PENDING, SENT, CANCELLED, EXPIRED, ERROR};

// One request, one response, one possible commit. The ROS owner calls Poll
// from a timer, allowing stop/emergency callbacks between transport attempts.
// This class never sleeps, retries HandleStart, or extends a motion deadline.
class DeferredStartReply
{
public:
  using Clock = std::chrono::steady_clock;
  DeferredStartReply(bool accepted, Clock::time_point deadline)
  : accepted_(accepted), deadline_(deadline) {}

  std::size_t attempts() const {return attempts_;}
  ReplyProgress progress() const {return progress_;}

  template<typename Now, typename MayStart, typename Send, typename Start, typename Cancel>
  ReplyProgress Poll(Now now, MayStart may_start, Send send, Start start, Cancel cancel)
  {
    if (progress_ != ReplyProgress::PENDING) {
      return progress_;
    }
    const auto fail = [&](ReplyProgress reason) {
        progress_ = reason;
        if (accepted_) {
          cancel();
        }
        return progress_;
      };
    try {
      if (accepted_ && !may_start()) {
        return fail(ReplyProgress::CANCELLED);
      }
      if (now() >= deadline_) {
        return fail(ReplyProgress::EXPIRED);
      }
      ++attempts_;
      const auto result = send();
      if (result == ReplyStatus::READER_NOT_READY) {
        return ReplyProgress::PENDING;
      }
      if (result != ReplyStatus::SENT) {
        return fail(ReplyProgress::ERROR);
      }
      // A send can block for the transport's existing ~100ms. Revalidate
      // after it returns; a late response must never commit stale motion.
      if (now() >= deadline_) {
        return fail(ReplyProgress::EXPIRED);
      }
      if (accepted_ && !may_start()) {
        return fail(ReplyProgress::CANCELLED);
      }
      progress_ = ReplyProgress::SENT;
      if (accepted_) {
        start();
      }
      return progress_;
    } catch (...) {
      // Record terminal state before cancelling, including worker failure.
      // A repeated Poll cannot resend the response or launch another worker.
      if (progress_ == ReplyProgress::PENDING || progress_ == ReplyProgress::SENT) {
        progress_ = ReplyProgress::ERROR;
        if (accepted_) {
          cancel();
        }
      }
      throw;
    }
  }

private:
  bool accepted_;
  Clock::time_point deadline_;
  std::size_t attempts_{0};
  ReplyProgress progress_{ReplyProgress::PENDING};
};
}  // namespace brain_robot_pick_place::startup
