#include <rclcpp/rclcpp.hpp>
#include <stdexcept>
#include <sensor_msgs/msg/joint_state.hpp>
#include "brain_robot_pick_place/measured_state_filter.hpp"

namespace brain_robot_pick_place
{
class MeasuredJointStateRelay : public rclcpp::Node
{
public:
  MeasuredJointStateRelay() : Node("measured_joint_state_relay")
  {
    const auto input = declare_parameter<std::string>("input_topic", "/joint_states");
    const auto output = declare_parameter<std::string>(
      "output_topic", "/piper_moveit_joint_states");
    if (input == output) {throw std::invalid_argument("Feedback relay topics must differ");}
    // Same depth-one, reliable QoS as the original adapter's integer profile.
    const auto qos = rclcpp::QoS(rclcpp::KeepLast(1)).reliable();
    publisher_ = create_publisher<sensor_msgs::msg::JointState>(output, qos);
    subscription_ = create_subscription<sensor_msgs::msg::JointState>(
      input, qos, [this](const sensor_msgs::msg::JointState::SharedPtr message) {
        sensor_msgs::msg::JointState filtered;
        if (FilterMeasuredState(*message, filtered)) {
          publisher_->publish(filtered);
        } else {
          RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 5000,
            "Incomplete/invalid measured state; no fabricated feedback published");
        }
      });
    RCLCPP_INFO(get_logger(), "Measured-state relay only; no control publishers or CAN APIs");
  }
private:
  rclcpp::Publisher<sensor_msgs::msg::JointState>::SharedPtr publisher_;
  rclcpp::Subscription<sensor_msgs::msg::JointState>::SharedPtr subscription_;
};
}  // namespace brain_robot_pick_place

int main(int argc, char ** argv)
{
  rclcpp::init(argc, argv);
  rclcpp::spin(std::make_shared<brain_robot_pick_place::MeasuredJointStateRelay>());
  rclcpp::shutdown();
  return 0;
}
