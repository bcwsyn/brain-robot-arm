#pragma once

#include <chrono>
#include <cstring>
#include <rcl/service.h>
#include <rmw_fastrtps_shared_cpp/custom_service_info.hpp>
#include <rmw_fastrtps_shared_cpp/guid_utils.hpp>
#include "brain_robot_pick_place/start_acknowledgement.hpp"

namespace brain_robot_pick_place::startup
{
// Fast DDS returns RMW_RET_OK without sending when the requesting client is
// GONE. A successful rcl call alone must not authorize a deferred arm start.
// Check the SAME request's reader, not a count of unrelated subscribers.
inline ReplyStatus SendCheckedStartResponse(
  const rcl_service_t * service, const rmw_request_id_t & request,
  void * response, rcl_ret_t & code, const char * & detail)
{
  const auto raw = rcl_service_get_rmw_handle(service);
  if (!raw || !raw->implementation_identifier) {
    code = RCL_RET_ERROR;
    detail = "start service has no middleware handle";
    return ReplyStatus::ERROR;
  }
  const bool fastdds =
    std::strcmp(raw->implementation_identifier, "rmw_fastrtps_cpp") == 0 ||
    std::strcmp(raw->implementation_identifier, "rmw_fastrtps_dynamic_cpp") == 0;
  const bool reader_id = (static_cast<unsigned char>(request.writer_guid[15]) & 0x04U) != 0U;
  const auto presence = [&]() {
      auto info = static_cast<CustomServiceInfo *>(raw->data);
      if (!info || !info->pub_listener_) {
        return client_present_t::FAILURE;
      }
      eprosima::fastrtps::rtps::GUID_t reader;
      rmw_fastrtps_shared_cpp::copy_from_byte_array_to_fastrtps_guid(
        request.writer_guid, &reader);
      return info->pub_listener_->check_for_subscription(reader, std::chrono::nanoseconds(0));
    };
  const auto check = [&]() {
      const auto state = presence();
      if (state == client_present_t::YES) {
        return ReplyStatus::SENT;  // ready, not yet sent
      }
      code = state == client_present_t::MAYBE ? RCL_RET_TIMEOUT : RCL_RET_ERROR;
      detail = state == client_present_t::MAYBE ?
        "request response reader not matched yet" : "requesting client gone or presence unknown";
      return state == client_present_t::MAYBE ? ReplyStatus::READER_NOT_READY : ReplyStatus::ERROR;
    };
  if (fastdds && reader_id) {
    const auto ready = check();
    if (ready != ReplyStatus::SENT) {
      return ready;
    }
  }
  auto header = request;
  code = rcl_send_response(service, &header, response);
  if (code != RCL_RET_OK) {
    detail = "rcl_send_response failed";
    return code == RCL_RET_TIMEOUT ? ReplyStatus::READER_NOT_READY : ReplyStatus::ERROR;
  }
  // Covers disconnection racing with the send, including Fast DDS's OK/GONE.
  if (fastdds && reader_id) {
    const auto ready = check();
    if (ready != ReplyStatus::SENT) {
      return ready;
    }
  }
  detail = "response sent";
  return ReplyStatus::SENT;
}
}  // namespace brain_robot_pick_place::startup
