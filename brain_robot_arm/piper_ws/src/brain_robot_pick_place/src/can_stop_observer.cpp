#include <algorithm>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <rclcpp/rclcpp.hpp>
#include <std_msgs/msg/bool.hpp>

// Passive supervisor-lifetime observer, including the gap between attempts.
// It never publishes or owns a CAN socket. Unknown stop sources always veto.
class CanStopObserver : public rclcpp::Node
{
public:
  CanStopObserver(const std::string & ready, const std::string & veto)
  : Node("cube_can_stop_observer"), veto_(veto)
  {
    subscription_ = create_subscription<std_msgs::msg::Bool>(
      "/brain_robot_control/emergency_stop", rclcpp::QoS(10),
      [this](const std_msgs::msg::Bool::SharedPtr message, const rclcpp::MessageInfo & info) {
        if (!message->data) {return;}
        const auto & source = info.get_rmw_message_info().publisher_gid;
        bool owned = false;
        for (const auto & endpoint : get_publishers_info_by_topic("/brain_robot_control/emergency_stop")) {
          const auto & gid = endpoint.endpoint_gid();
          if (endpoint.node_name() == "grasp_lift_executor" &&
            std::equal(gid.begin(), gid.end(), source.data)) {owned = true; break;}
        }
        if (!owned) {
          std::ofstream out(veto_, std::ios::out | std::ios::trunc);
          out << "{\"reason\":\"EXTERNAL_STOP\"}\n";
          out.flush();
          if (!out) {throw std::runtime_error("Cannot persist external stop veto");}
        }
      });
    std::ofstream out(ready);
    out << "ready\n";
    out.flush();
    if (!out) {throw std::runtime_error("Cannot signal observer readiness");}
  }
private:
  std::string veto_;
  rclcpp::Subscription<std_msgs::msg::Bool>::SharedPtr subscription_;
};

int main(int argc, char ** argv)
{
  if (argc < 3) {return 2;}
  const std::string ready(argv[1]), veto(argv[2]);
  rclcpp::init(argc, argv);
  rclcpp::spin(std::make_shared<CanStopObserver>(ready, veto));
  rclcpp::shutdown();
  return 0;
}
