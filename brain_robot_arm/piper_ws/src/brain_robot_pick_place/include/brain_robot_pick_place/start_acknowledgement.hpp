#pragma once

namespace brain_robot_pick_place::startup
{
enum class ReplyStatus {SENT, READER_NOT_READY, ERROR};

// Retry only the response for the SAME request, never HandleStart or motion.
// A transport acknowledgement is not trajectory-completion feedback.
template<typename SendReply, typename StartPrepare, typename CancelStart>
bool AcknowledgeStart(
  bool accepted, SendReply send_reply, StartPrepare start_prepare, CancelStart cancel_start)
{
  constexpr int max_response_attempts = 3;
  try {
    for (int attempt = 0; attempt < max_response_attempts; ++attempt) {
      const auto status = send_reply();
      if (status == ReplyStatus::SENT) {
        if (accepted) {
          start_prepare();
        }
        return true;
      }
      if (status != ReplyStatus::READER_NOT_READY) {
        break;
      }
    }
  } catch (...) {
    if (accepted) {
      cancel_start();
    }
    throw;
  }
  if (accepted) {
    cancel_start();
  }
  return false;
}
}  // namespace brain_robot_pick_place::startup
