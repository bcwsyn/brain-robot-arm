#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <future>
#include <limits>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include <geometry_msgs/msg/point_stamped.hpp>
#include <geometry_msgs/msg/pose_stamped.hpp>
#include <geometry_msgs/msg/polygon_stamped.hpp>
#include <geometry_msgs/msg/vector3_stamped.hpp>
#include <moveit/move_group_interface/move_group_interface.h>
#include <moveit/planning_scene_interface/planning_scene_interface.h>
#include <moveit/robot_state/conversions.h>
#include <moveit/robot_model/revolute_joint_model.h>
#include <moveit_msgs/msg/attached_collision_object.hpp>
#include <moveit_msgs/msg/collision_object.hpp>
#include <moveit_msgs/msg/move_it_error_codes.hpp>
#include <moveit_msgs/msg/robot_trajectory.hpp>
#include <moveit_msgs/srv/get_position_ik.hpp>
#include <rclcpp/rclcpp.hpp>
#include "brain_robot_pick_place/matched_observation_wait.hpp"
#include <rclcpp/parameter_client.hpp>
#include <sensor_msgs/msg/camera_info.hpp>
#include <sensor_msgs/msg/image.hpp>
#include <sensor_msgs/msg/joint_state.hpp>
#include <std_msgs/msg/bool.hpp>
#include <std_msgs/msg/string.hpp>
#include <std_msgs/msg/u_int8.hpp>
#include <std_srvs/srv/set_bool.hpp>
#include <std_srvs/srv/trigger.hpp>
#include <trajectory_msgs/msg/joint_trajectory.hpp>
#include <tf2_geometry_msgs/tf2_geometry_msgs.hpp>
#include <tf2/LinearMath/Matrix3x3.h>
#include <tf2/LinearMath/Transform.h>
#include <tf2/LinearMath/Vector3.h>
#include <tf2_ros/buffer.h>
#include <tf2_ros/transform_listener.h>
#include "brain_robot_pick_place/target_directed_grasp.hpp"
#include "brain_robot_pick_place/gentle_gripper.hpp"

#include "brain_robot_pick_place/grasp_geometry.hpp"
#include "brain_robot_pick_place/target_model_wait.hpp"
#include "brain_robot_pick_place/visual_grasp_feedback.hpp"
#include "brain_robot_pick_place/near_depth_tracking.hpp"
#include "brain_robot_pick_place/frozen_cuboid_rgb.hpp"
#include "brain_robot_pick_place/rgbd_observation.hpp"
#include "brain_robot_pick_place/center_observation.hpp"
#include "brain_robot_pick_place/runtime_recovery_journal.hpp"
#include "brain_robot_pick_place/frozen_model_checkpoint.hpp"
#include "brain_robot_pick_place/deferred_start_reply.hpp"
#include "brain_robot_pick_place/start_response_transport.hpp"

namespace brain_robot_pick_place
{

using MoveGroupInterface = moveit::planning_interface::MoveGroupInterface;
using PlanningSceneInterface = moveit::planning_interface::PlanningSceneInterface;

class GraspLiftExecutor : public rclcpp::Node
{
  friend struct NearDepthReplayAccess;  // Isolated tests exercise the actual observation methods.
public:
  explicit GraspLiftExecutor(const rclcpp::NodeOptions & options)
  : Node("grasp_lift_executor", options)
  {
    LoadParameters();
    const auto environment=[](const char * name) {
        const auto value=std::getenv(name);return value ? std::string(value) : std::string();};
    checkpoint_session_=environment("BRAIN_ROBOT_FROZEN_RESUME_SESSION");
    checkpoint_output_=environment("BRAIN_ROBOT_FROZEN_RESUME_OUTPUT");
    checkpoint_input_=environment("BRAIN_ROBOT_FROZEN_RESUME_INPUT");
    checkpoint_permit_=environment("BRAIN_ROBOT_FROZEN_RESUME_PERMIT");
    checkpoint_veto_=environment("BRAIN_ROBOT_FROZEN_RESUME_VETO");
    checkpoint_geometry_=ParameterOr<std::string>("frozen_resume_geometry_sha256","");
    tf_buffer_ = std::make_unique<tf2_ros::Buffer>(get_clock());
    // Dynamic robot states are time-sensitive: do not queue a hundred old
    // samples or wait for their retransmission before receiving current TF.
    // Keep the dedicated listener thread and original reliable/transient-local
    // static TF subscription. Buffer history and exact-time checks are unchanged.
    tf_listener_ = std::make_shared<tf2_ros::TransformListener>(
      *tf_buffer_, this, true, tf2_ros::DynamicListenerQoS(1).best_effort());

    scene_ready_publisher_ = create_publisher<std_msgs::msg::Bool>(
      scene_ready_topic_, rclcpp::QoS(1).transient_local());
    state_publisher_ = create_publisher<std_msgs::msg::String>(
      state_topic_, rclcpp::QoS(1).transient_local());
    target_pose_publisher_ = create_publisher<geometry_msgs::msg::PoseStamped>(
      "/brain_robot_grasp/target_pose", rclcpp::QoS(1).transient_local());
    current_pose_publisher_ = create_publisher<geometry_msgs::msg::PoseStamped>(
      "/brain_robot_grasp/current_pose", rclcpp::QoS(1).transient_local());
    diagnostic_publisher_ = create_publisher<std_msgs::msg::String>(
      "/brain_robot_grasp/diagnostic", rclcpp::QoS(1).transient_local());
    arm_trajectory_publisher_ = create_publisher<trajectory_msgs::msg::JointTrajectory>(
      "/brain_robot_grasp/arm_trajectory", rclcpp::QoS(1));
    gripper_command_publisher_ = create_publisher<sensor_msgs::msg::JointState>(
      "/brain_robot_grasp/gripper_command", rclcpp::QoS(1));
    software_stop_publisher_ = create_publisher<std_msgs::msg::Bool>(
      emergency_stop_topic_, rclcpp::QoS(10));
    reacquire_publisher_ = create_publisher<std_msgs::msg::Bool>(
      grasp_reacquire_topic_, rclcpp::QoS(10));
    rgbd_observation_subscription_ = create_subscription<diagnostic_msgs::msg::DiagnosticArray>(
      "/brain_robot_vision/rgbd_observation", rclcpp::QoS(1).reliable(),
      [this](const diagnostic_msgs::msg::DiagnosticArray::SharedPtr message) {
        rgbd_observation::Snapshot observation;
        if (!rgbd_observation::Decode(*message, observation)) {return;}
        std::lock_guard<std::mutex> lock(target_mutex_);
        rgbd_observations_[rclcpp::Time(observation.header.stamp).nanoseconds()] =
          {observation, std::chrono::steady_clock::now()};
        while (rgbd_observations_.size() > 24) {rgbd_observations_.erase(rgbd_observations_.begin());}
      });
    center_observation_subscription_ = create_subscription<diagnostic_msgs::msg::DiagnosticArray>(
      "/brain_robot_vision/geometric_center_observation", rclcpp::QoS(1).reliable(),
      [this](const diagnostic_msgs::msg::DiagnosticArray::SharedPtr message) {
        center_observation::Snapshot observation;
        if (!center_observation::Decode(*message, observation)) {
          RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 2000,
            "AUTO1_CENTER_INPUT_REJECT reason=CENTER_DECODE_INVALID image_stamp=%ld frame=%s",
            rclcpp::Time(message->header.stamp).nanoseconds(), message->header.frame_id.c_str());
          return;
        }
        const auto age = (now()-rclcpp::Time(observation.source.header.stamp)).seconds();
        if (age < 0 || age > target_timeout_s_) {
          RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 2000,
            "AUTO1_CENTER_INPUT_REJECT reason=CENTER_SOURCE_AGE image_stamp=%ld age_s=%.6f",
            rclcpp::Time(observation.source.header.stamp).nanoseconds(), age);
          return;
        }
        std::lock_guard<std::mutex> lock(target_mutex_);
        center_observations_[rclcpp::Time(observation.source.header.stamp).nanoseconds()] =
          {observation, std::chrono::steady_clock::now()};
        while (center_observations_.size() > 24) {center_observations_.erase(center_observations_.begin());}
      });
    visual_state_subscription_ = create_subscription<std_msgs::msg::String>(
      visual_state_topic_, rclcpp::QoS(1).transient_local(),
      [this](const std_msgs::msg::String::SharedPtr message) {
        {
          std::lock_guard<std::mutex> lock(state_mutex_);
          last_visual_state_ = message->data;
        }
        HandleVisualState(message->data);
      });
    // The four-thread executor cannot parallelize entities in its DEFAULT
    // mutually-exclusive group. Keep short RGB reception independent from
    // high-rate feedback/MoveIt/service work, but serialize RGB callbacks
    // with each other and retain visual_mutex_ for worker-side snapshots.
    rgb_observation_group_ = create_callback_group(rclcpp::CallbackGroupType::MutuallyExclusive);
    rclcpp::SubscriptionOptions rgb_options;
    rgb_options.callback_group = rgb_observation_group_;
    raw_bbox_subscription_ = create_subscription<geometry_msgs::msg::PolygonStamped>(
      "/brain_robot_vision/raw_color_bbox", rclcpp::QoS(1).reliable(),
      [this](const geometry_msgs::msg::PolygonStamped::SharedPtr message) {
        std::lock_guard<std::mutex> lock(visual_mutex_);
        const auto & points = message->polygon.points;
        const auto stamp = rclcpp::Time(message->header.stamp);
        if (points.size() != 4 || stamp.nanoseconds() <= 0) {
          raw_box_valid_ = false;
          raw_full_frames_ = 0;
          return;
        }
        const visual_grasp::Box box{points[0].x, points[0].y, points[2].x, points[2].y};
        if (!visual_grasp::Valid(box) || stamp.nanoseconds() <= raw_box_stamp_ns_) {
          raw_full_frames_ = 0;
          return;
        }
        const bool continuous = raw_box_valid_ && visual_grasp::Associated(raw_box_, box);
        raw_full_frames_ = visual_grasp::FullView(box) ? (continuous ? raw_full_frames_ + 1 : 1) : 0;
        raw_box_ = box;
        raw_box_valid_ = true;
        raw_box_stamp_ns_ = stamp.nanoseconds();
        raw_box_received_ = std::chrono::steady_clock::now();
      }, rgb_options);
    raw_projection_subscription_ = create_subscription<geometry_msgs::msg::PointStamped>(
      "/brain_robot_vision/raw_target_projection", rclcpp::QoS(1).reliable(),
      [this](const geometry_msgs::msg::PointStamped::SharedPtr message) {
        std::lock_guard<std::mutex> lock(visual_mutex_);
        raw_target_projection_ = *message;
      }, rgb_options);
    qualified_bbox_subscription_ = create_subscription<geometry_msgs::msg::PolygonStamped>(
      "/brain_robot_vision/qualified_color_bbox", rclcpp::QoS(1).reliable(),
      [this](const geometry_msgs::msg::PolygonStamped::SharedPtr message) {
        std::lock_guard<std::mutex> lock(visual_mutex_);
        qualified_box_message_ = *message;  // Empty explicitly invalidates the last shape.
        qualified_box_received_ = std::chrono::steady_clock::now();
      }, rgb_options);
    raw_info_subscription_ = create_subscription<sensor_msgs::msg::CameraInfo>(
      "/brain_robot_vision/raw_color_info", rclcpp::QoS(1).reliable(),
      [this](const sensor_msgs::msg::CameraInfo::SharedPtr message) {
        std::lock_guard<std::mutex> lock(visual_mutex_);
        raw_image_info_ = *message;
      }, rgb_options);
    qualified_mask_subscription_ = create_subscription<sensor_msgs::msg::Image>(
      "/brain_robot_vision/qualified_color_mask", rclcpp::QoS(1).reliable(),
      [this](const sensor_msgs::msg::Image::SharedPtr message) {
        std::lock_guard<std::mutex> lock(visual_mutex_);
        qualified_masks_[rclcpp::Time(message->header.stamp).nanoseconds()] =
          {message, std::chrono::steady_clock::now()};
        while (qualified_masks_.size() > 24) {qualified_masks_.erase(qualified_masks_.begin());}
      }, rgb_options);
    raw_mask_subscription_ = create_subscription<sensor_msgs::msg::Image>(
      "/brain_robot_vision/raw_color_mask", rclcpp::QoS(1).reliable(),
      [this](const sensor_msgs::msg::Image::SharedPtr message) {
        std::lock_guard<std::mutex> lock(visual_mutex_);
        raw_masks_[rclcpp::Time(message->header.stamp).nanoseconds()] =
          {message, std::chrono::steady_clock::now()};
        while (raw_masks_.size() > 24) {raw_masks_.erase(raw_masks_.begin());}
      }, rgb_options);
    if (near_depth_rgb_tracking_enabled_ && !simulation_only_) {
      calibration_callback_group_ = create_callback_group(rclcpp::CallbackGroupType::MutuallyExclusive);
      detector_parameters_ = std::make_shared<rclcpp::AsyncParametersClient>(this, "/cube_detector",
        rmw_qos_profile_parameters, calibration_callback_group_);
      calibration_timer_ = create_wall_timer(std::chrono::milliseconds(500), [this]() {
          if (calibration_request_pending_) {
            if (std::chrono::steady_clock::now()-calibration_request_started_ <
              std::chrono::seconds(5)) {return;}
            calibration_request_pending_ = false;
            ++calibration_request_generation_;  // Ignore a late superseded reply.
            RCLCPP_WARN(get_logger(), "DETECTOR_CALIBRATION_REQUEST_TIMEOUT attempt=%u NO_OUTPUT",
              calibration_request_count_);
          }
          if (calibration_request_count_ >= 3) {
            calibration_timer_->cancel();
            PublishDiagnostic("DETECTOR_CALIBRATION_RETRIES_EXHAUSTED_NO_OUTPUT");
            return;
          }
          if (!detector_parameters_->service_is_ready()) {
            RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 5000,
              "DETECTOR_CALIBRATION_SERVICE_NOT_READY_NO_OUTPUT");
            return;
          }
          calibration_request_pending_ = true;
          calibration_request_started_ = std::chrono::steady_clock::now();
          const auto generation = ++calibration_request_generation_;
          ++calibration_request_count_;
          RCLCPP_INFO(get_logger(), "DETECTOR_CALIBRATION_REQUEST attempt=%u", calibration_request_count_);
          detector_parameters_->get_parameters({"software_registration_enabled",
            "color_calibration_width", "color_calibration_height", "color_fx", "color_fy",
            "color_cx", "color_cy", "color_mirror_horizontal", "depth_to_color_rotation",
            "depth_to_color_translation_m", "color_distortion"},
            [this, generation](std::shared_future<std::vector<rclcpp::Parameter>> future) {
              if (generation != calibration_request_generation_) {return;}
              calibration_request_pending_ = false;
              try {
                const auto p = future.get();
                if (p.size() != 11 || !p[0].as_bool()) {
                  RCLCPP_WARN(get_logger(), "DETECTOR_CALIBRATION_INVALID_PARAMETER_SET_NO_OUTPUT");
                  return;
                }
                const auto r = p[8].as_double_array(), t = p[9].as_double_array();
                const auto d = p[10].as_double_array();
                if (r.size() != 9 || t.size() != 3 || d.size() != 5) {
                  RCLCPP_WARN(get_logger(), "DETECTOR_CALIBRATION_INVALID_ARRAYS_NO_OUTPUT");return;
                }
                near_depth::Calibration c;
                c.width = p[1].as_int(); c.height = p[2].as_int();
                c.fx = p[3].as_double(); c.fy = p[4].as_double();
                c.cx = p[5].as_double(); c.cy = p[6].as_double(); c.mirror = p[7].as_bool();
                std::copy(r.begin(), r.end(), c.rotation.begin());
                std::copy(t.begin(), t.end(), c.translation.begin());
                std::copy(d.begin(), d.end(), c.distortion.begin());
                if (!near_depth::Valid(c)) {
                  RCLCPP_WARN(get_logger(), "DETECTOR_CALIBRATION_INVALID_MODEL_NO_OUTPUT");return;
                }
                {
                  std::lock_guard<std::mutex> lock(visual_mutex_);
                  near_calibration_ = c;
                  near_calibration_ready_ = true;
                }
                calibration_timer_->cancel();
                PublishDiagnostic("NEAR_RGB_FACTORY_CALIBRATION_FROM_RUNNING_DETECTOR");
              } catch (const std::exception & error) {
                RCLCPP_WARN(get_logger(), "Cannot read detector calibration: %s", error.what());
              }
            });
        }, calibration_callback_group_);
    }
    target_point_subscription_ = create_subscription<geometry_msgs::msg::PointStamped>(
      target_point_topic_, rclcpp::QoS(1).reliable(),
      [this](const geometry_msgs::msg::PointStamped::SharedPtr message) {
        if (depth_only_target_enabled_) {
          return;
        }
        geometry_msgs::msg::PointStamped target_reference;
        bool target_reference_valid = false;
        const std::string target_frame = message->header.frame_id.empty() ?
          camera_optical_frame_ : message->header.frame_id;
        const auto & source_stamp_msg = message->header.stamp;
        if (source_stamp_msg.sec == 0 && source_stamp_msg.nanosec == 0) {
          RCLCPP_WARN_THROTTLE(
            get_logger(), *get_clock(), 2000,
            "Cannot save target in %s: source=%s has zero stamp; latest-TF fallback disabled",
            lift_reference_frame_.c_str(), target_frame.c_str());
        } else {
          const rclcpp::Time source_stamp(source_stamp_msg);
          try {
            const auto reference_from_target = tf_buffer_->lookupTransform(
              lift_reference_frame_, target_frame, source_stamp);
            tf2::doTransform(*message, target_reference, reference_from_target);
            target_reference_valid = true;
            RCLCPP_INFO_THROTTLE(
              get_logger(), *get_clock(), 5000,
              "TARGET_TF source=%s image_stamp=%.9f tf_stamp=%.9f "
              "camera_xyz=(%.4f,%.4f,%.4f) reference=%s xyz=(%.4f,%.4f,%.4f)",
              target_frame.c_str(), source_stamp.seconds(),
              rclcpp::Time(reference_from_target.header.stamp).seconds(),
              message->point.x, message->point.y, message->point.z,
              lift_reference_frame_.c_str(), target_reference.point.x,
              target_reference.point.y, target_reference.point.z);
          } catch (const tf2::TransformException & exception) {
            RCLCPP_WARN_THROTTLE(
              get_logger(), *get_clock(), 2000,
              "Cannot save target in %s at image_stamp=%.9f from %s; "
              "latest-TF fallback disabled: %s",
              lift_reference_frame_.c_str(), source_stamp.seconds(),
              target_frame.c_str(), exception.what());
          }
        }
        std::lock_guard<std::mutex> lock(target_mutex_);
        target_point_camera_ = *message;
        target_point_received_time_ = std::chrono::steady_clock::now();
        if (target_reference_valid) {
          if (target_reference_received_time_ != std::chrono::steady_clock::time_point{}) {
            previous_target_point_reference_ = target_point_reference_;
            previous_target_reference_received_time_ = target_reference_received_time_;
          }
          target_point_reference_ = target_reference;
          target_reference_received_time_ = target_point_received_time_;
        }
      });
    target_size_subscription_ = create_subscription<geometry_msgs::msg::Vector3Stamped>(
      target_size_topic_, rclcpp::QoS(1).reliable(),
      [this](const geometry_msgs::msg::Vector3Stamped::SharedPtr message) {
        if (depth_only_target_enabled_) {
          return;
        }
        std::lock_guard<std::mutex> lock(target_mutex_);
        target_size_ = *message;
        target_size_received_time_ = std::chrono::steady_clock::now();
      });
    target_error_subscription_ = create_subscription<geometry_msgs::msg::Vector3Stamped>(
      "/brain_robot_vision/pixel_error", rclcpp::SensorDataQoS(),
      [this](const geometry_msgs::msg::Vector3Stamped::SharedPtr message) {
        std::lock_guard<std::mutex> lock(target_mutex_);
        if (depth_only_target_enabled_) {
          return;
        }
        target_error_ratio_ = message->vector.z;
        target_error_received_time_ = std::chrono::steady_clock::now();
      });
    target_valid_subscription_ = create_subscription<std_msgs::msg::Bool>(
      "/brain_robot_vision/target_valid", rclcpp::SensorDataQoS(),
      [this](const std_msgs::msg::Bool::SharedPtr message) {
        std::lock_guard<std::mutex> lock(target_mutex_);
        if (depth_only_target_enabled_) {
          return;
        }
        target_valid_ = message->data;
        target_valid_received_time_ = std::chrono::steady_clock::now();
      });
    depth_valid_subscription_ = create_subscription<std_msgs::msg::Bool>(
      depth_valid_topic_, rclcpp::QoS(1).reliable(),
      [this](const std_msgs::msg::Bool::SharedPtr message) {
        std::lock_guard<std::mutex> lock(target_mutex_);
        if (depth_only_target_enabled_) {
          return;
        }
        depth_valid_ = message->data;
        depth_valid_received_time_ = std::chrono::steady_clock::now();
      });
    depth_only_point_subscription_ = create_subscription<geometry_msgs::msg::PointStamped>(
      depth_only_point_topic_, rclcpp::QoS(1).reliable(),
      [this](const geometry_msgs::msg::PointStamped::SharedPtr message) {
        if (!depth_only_target_enabled_) {
          return;
        }
        geometry_msgs::msg::PointStamped target_reference;
        bool target_reference_valid = false;
        const std::string target_frame = message->header.frame_id.empty() ?
          camera_optical_frame_ : message->header.frame_id;
        try {
          const auto reference_from_target = tf_buffer_->lookupTransform(
            lift_reference_frame_, target_frame, tf2::TimePointZero);
          tf2::doTransform(*message, target_reference, reference_from_target);
          target_reference_valid = true;
        } catch (const tf2::TransformException & exception) {
          RCLCPP_WARN_THROTTLE(
            get_logger(), *get_clock(), 2000,
            "Cannot save depth-only target in %s: %s",
            lift_reference_frame_.c_str(), exception.what());
        }
        std::lock_guard<std::mutex> lock(target_mutex_);
        target_point_camera_ = *message;
        target_point_received_time_ = std::chrono::steady_clock::now();
        if (target_reference_valid) {
          if (target_reference_received_time_ != std::chrono::steady_clock::time_point{}) {
            previous_target_point_reference_ = target_point_reference_;
            previous_target_reference_received_time_ = target_reference_received_time_;
          }
          target_point_reference_ = target_reference;
          target_reference_received_time_ = target_point_received_time_;
        }
      });
    depth_only_size_subscription_ = create_subscription<geometry_msgs::msg::Vector3Stamped>(
      depth_only_size_topic_, rclcpp::QoS(1).reliable(),
      [this](const geometry_msgs::msg::Vector3Stamped::SharedPtr message) {
        if (!depth_only_target_enabled_) {
          return;
        }
        std::lock_guard<std::mutex> lock(target_mutex_);
        target_size_ = *message;
        target_size_received_time_ = std::chrono::steady_clock::now();
      });
    depth_only_error_subscription_ = create_subscription<geometry_msgs::msg::Vector3Stamped>(
      depth_only_error_topic_, rclcpp::SensorDataQoS(),
      [this](const geometry_msgs::msg::Vector3Stamped::SharedPtr message) {
        if (!depth_only_target_enabled_) {
          return;
        }
        std::lock_guard<std::mutex> lock(target_mutex_);
        target_error_ratio_ = message->vector.z;
        target_error_received_time_ = std::chrono::steady_clock::now();
      });
    depth_only_valid_subscription_ = create_subscription<std_msgs::msg::Bool>(
      depth_only_valid_topic_, rclcpp::SensorDataQoS(),
      [this](const std_msgs::msg::Bool::SharedPtr message) {
        if (!depth_only_target_enabled_) {
          return;
        }
        std::lock_guard<std::mutex> lock(target_mutex_);
        target_valid_ = message->data;
        depth_valid_ = message->data;
        target_valid_received_time_ = std::chrono::steady_clock::now();
        depth_valid_received_time_ = target_valid_received_time_;
      });
    // Actual feedback must not queue behind target/model/service callbacks.
    // Keep only the newest received sample, without changing its source stamp
    // or the downstream freshness checks; this group never commands motion.
    feedback_observation_group_ = create_callback_group(
      rclcpp::CallbackGroupType::MutuallyExclusive, false);
    rclcpp::SubscriptionOptions feedback_options;
    feedback_options.callback_group = feedback_observation_group_;
    joint_state_subscription_ = create_subscription<sensor_msgs::msg::JointState>(
      "/joint_states", rclcpp::SensorDataQoS().keep_last(1),
      [this](const sensor_msgs::msg::JointState::SharedPtr message) {
        std::lock_guard<std::mutex> lock(feedback_mutex_);
        latest_joint_state_ = *message;
        joint_state_received_time_ = std::chrono::steady_clock::now();
      }, feedback_options);
    gripper_feedback_subscription_ = create_subscription<sensor_msgs::msg::JointState>(
      gripper_feedback_topic_, rclcpp::SensorDataQoS().keep_last(1),
      [this](const sensor_msgs::msg::JointState::SharedPtr message) {
        std::lock_guard<std::mutex> lock(feedback_mutex_);
        latest_gripper_feedback_ = *message;
        gripper_feedback_received_time_ = std::chrono::steady_clock::now();
      }, feedback_options);
    if (gentle_gripper_enabled_) {
      p4_gripper_status_subscription_ = create_subscription<std_msgs::msg::UInt8>(
        "/piper/gripper_status", rclcpp::SensorDataQoS().keep_last(1),
        [this](const std_msgs::msg::UInt8::SharedPtr message) {
          std::lock_guard<std::mutex> lock(feedback_mutex_);
          p4_gripper_status_ = message->data;
        }, feedback_options);
    }
    emergency_stop_subscription_ = create_subscription<std_msgs::msg::Bool>(
      emergency_stop_topic_, rclcpp::QoS(10),
      [this](const std_msgs::msg::Bool::SharedPtr message, const rclcpp::MessageInfo & info) {
        if (!message->data) {
          return;
        }
        const auto & own_gid = software_stop_publisher_->get_gid();
        const auto & source_gid = info.get_rmw_message_info().publisher_gid;
        RecordRecoveryEvent(std::memcmp(own_gid.data, source_gid.data, RMW_GID_STORAGE_SIZE) == 0 ?
          "SOFTWARE_STOP" : "EXTERNAL_STOP");
        if (p4_open_loop_enabled_) {p4_emergency_stop_latched_ = true;}
        cancel_requested_ = true;
        const auto arm = arm_;
        const auto gripper = gripper_;
        if (arm) {
          arm->stop();
        }
        if (gripper) {
          gripper->stop();
        }
        PublishSceneReady(false);
        RestoreUnattachedCup();
        PublishState("FAULT_ESTOP");
      });
    can_fault_stop_subscription_ = create_subscription<std_msgs::msg::Bool>(
      "/brain_robot_control/can_fault_stop", rclcpp::QoS(10),
      [this](const std_msgs::msg::Bool::SharedPtr message) {
        if (!message->data) {return;}
        RecordRecoveryEvent("CAN_FAULT_STOP");
        // Use the original stop path; only its provenance is distinguished.
        // No latch is cleared and no motion is resumed by this callback.
        software_stop_publisher_->publish(*message);
      });
    cup_follow_client_ = create_client<std_srvs::srv::SetBool>(cup_follow_service_);
    servo_stop_client_ = create_client<std_srvs::srv::Trigger>(servo_stop_service_);
    adapter_disarm_client_ = create_client<std_srvs::srv::Trigger>("/piper_jog_adapter/disarm");
    observation_pause_callback_group_ = create_callback_group(
      rclcpp::CallbackGroupType::MutuallyExclusive, false);
    adapter_observation_pause_client_ = create_client<std_srvs::srv::Trigger>(
      "/piper_jog_adapter/pause_for_observation", rmw_qos_profile_services_default,
      observation_pause_callback_group_);
    compute_ik_client_ = create_client<moveit_msgs::srv::GetPositionIK>("/compute_ik");
    execute_service_ = create_service<std_srvs::srv::Trigger>(
      "~/execute", [this](
        const std_srvs::srv::Trigger::Request::SharedPtr,
        std_srvs::srv::Trigger::Response::SharedPtr response) {
        if (p4_gripper_test_only_) {
          response->success = false;
          response->message = "Gripper-only mode cannot start an arm/grasp sequence.";
          return;
        }
        std::string visual_state;
        {
          std::lock_guard<std::mutex> lock(state_mutex_);
          visual_state = last_visual_state_;
          if (worker_active_) {
            response->success = false;
            response->message = "A grasp sequence is already running.";
            return;
          }
          if (p4_open_loop_enabled_ && (!configuration_ok_ || !arm_ || !planning_scene_)) {
            response->success = false;
            response->message = "P4 configuration or MoveIt interfaces are not ready.";
            return;
          }
          if (p4_open_loop_enabled_ && (p4_emergency_stop_latched_ || visual_state == "FAULT")) {
            response->success = false;
            response->message = "P4 cannot clear an emergency stop or start from a controller fault.";
            return;
          }
          if (!real_grasp_enabled_ || (!p4_open_loop_enabled_ &&
            visual_state != "ALIGN_COMPLETE" && visual_state != "GRASP_READY")) {
            response->success = false;
            response->message =
              "Real sequence requires real_grasp_enabled=true and completed visual alignment.";
            return;
          }
          if (!p4_open_loop_enabled_ && !DepthStillTrusted()) {
            response->success = false;
            response->message =
              "Grasp requires a fresh, stable, unclipped RGB-D target; continue visual tracking.";
            return;
          }
          grasp_requested_ = true;
          cancel_requested_ = false;
          prepared_ = true;
        }
        StartWorker();
        response->success = true;
        response->message = p4_open_loop_enabled_ ?
          "P4 sequence started from the explicitly frozen board/RGB target." :
          "Real grasp sequence started from the camera target.";
      });

    frozen_resume_service_=create_service<std_srvs::srv::Trigger>("~/resume_frozen",
      [this](const rclcpp::Service<std_srvs::srv::Trigger>::SharedPtr service,
        const std::shared_ptr<rmw_request_id_t> header,
        const std_srvs::srv::Trigger::Request::SharedPtr) {
        auto response=std::make_shared<std_srvs::srv::Trigger::Response>();
        if (pending_frozen_reply_) {
          response->success=false;response->message="Frozen resume reply pending; no second request accepted.";
          SendFrozenResumeReply(service,header,response);return;
        }
        response->success=FrozenResumeRequestReady();
        response->message=response->success ? "Frozen resume accepted; current RGB/TF, original planning and jaw checks still required." :
          "Frozen resume rejected: missing permit, model, feedback, interfaces, or cancelled/busy controller.";
        if (response->success) {checkpoint_resume_consumed_=true;}
        pending_frozen_reply_=std::make_shared<PendingFrozenReply>(service,header,response,
          std::chrono::steady_clock::now()+std::chrono::seconds(2));
        PollFrozenResumeReply();
      });
    frozen_reply_timer_=create_wall_timer(std::chrono::milliseconds(50),[this](){PollFrozenResumeReply();});

    if (p4_open_loop_enabled_ && p4_gripper_test_only_) {
      gripper_test_service_ = create_service<std_srvs::srv::Trigger>(
        "~/test_gentle_gripper", [this](
          const std_srvs::srv::Trigger::Request::SharedPtr,
          std_srvs::srv::Trigger::Response::SharedPtr response) {
          {
            std::lock_guard<std::mutex> lock(state_mutex_);
            if (worker_active_ || !configuration_ok_ || !arm_ || !planning_scene_ ||
              !real_grasp_enabled_ || p4_plan_only_ || p4_emergency_stop_latched_ ||
              last_visual_state_ == "FAULT")
            {
              response->success = false;
              response->message = "Gripper test is busy, preview-only, stopped or not ready.";
              return;
            }
            prepared_ = true;
            grasp_requested_ = true;
            cancel_requested_ = false;
          }
          StartWorker();
          response->success = true;
          response->message = "Explicit gripper-only test started; no arm trajectory or lift.";
        });
    }
    PublishSceneReady(false);
    PublishState(p4_open_loop_enabled_ ? "P4_WAITING_FOR_EXPLICIT_EXECUTE" : "WAITING_FOR_LEVEL_ALIGN");
    // A separate group in the main four-thread executor still competes with
    // image/TF/MoveIt callbacks. Reserve this executor for the pause reply only;
    // it cannot publish motion or acknowledge cancellation on the adapter's behalf.
    observation_pause_executor_ =
      std::make_unique<rclcpp::executors::SingleThreadedExecutor>();
    observation_pause_executor_->add_callback_group(
      observation_pause_callback_group_, get_node_base_interface());
    // Measured feedback must keep running even when the shared executor is
    // occupied by perception/model callbacks. This executor only stores real
    // samples; source stamps, QoS and all motion freshness gates are unchanged.
    feedback_observation_executor_ =
      std::make_unique<rclcpp::executors::SingleThreadedExecutor>();
    feedback_observation_executor_->add_callback_group(
      feedback_observation_group_, get_node_base_interface());
    // Start last, and unwind both threads if thread creation itself fails.
    try {
      feedback_observation_thread_ = std::thread([this]() {
        try {
          feedback_observation_executor_->spin();
        } catch (const std::exception & exception) {
          cancel_requested_ = true;
          RCLCPP_ERROR(get_logger(), "Measured feedback executor stopped: %s", exception.what());
        }
      });
      observation_pause_thread_ = std::thread([this]() {
        try {
          observation_pause_executor_->spin();
        } catch (const std::exception & exception) {
          cancel_requested_ = true;
          RCLCPP_ERROR(get_logger(), "Pause response executor stopped: %s", exception.what());
        }
      });
    } catch (...) {
      cancel_requested_ = true;
      feedback_observation_executor_->cancel();
      observation_pause_executor_->cancel();
      if (feedback_observation_thread_.joinable()) {feedback_observation_thread_.join();}
      if (observation_pause_thread_.joinable()) {observation_pause_thread_.join();}
      throw;
    }
  }

  ~GraspLiftExecutor() override
  {
    cancel_requested_ = true;
    if (arm_) {
      arm_->stop();
    }
    if (gripper_) {
      gripper_->stop();
    }
    if (worker_.joinable()) {
      worker_.join();
    }
    feedback_observation_executor_->cancel();
    if (feedback_observation_thread_.joinable()) {
      feedback_observation_thread_.join();
    }
    // Keep response handling alive until the cancelled worker has finished.
    observation_pause_executor_->cancel();
    if (observation_pause_thread_.joinable()) {
      observation_pause_thread_.join();
    }
  }

  void SetMoveItInterfaces(
    std::shared_ptr<MoveGroupInterface> arm,
    std::shared_ptr<MoveGroupInterface> gripper,
    std::shared_ptr<PlanningSceneInterface> planning_scene)
  {
    arm_ = std::move(arm);
    gripper_ = std::move(gripper);
    planning_scene_ = std::move(planning_scene);
    ConfigureMoveGroups();
    if (p4_open_loop_enabled_ && configuration_ok_) {
      PublishState("P4_READY_FOR_EXPLICIT_EXECUTE");
    }
  }

  const std::string & ArmGroup() const {return arm_group_;}
  const std::string & GripperGroup() const {return gripper_group_;}
  bool SimulationOnly() const {return simulation_only_;}

private:
  template<typename T>
  T ParameterOr(const std::string & name, const T & fallback)
  {
    T value = fallback;
    get_parameter_or(name, value, fallback);
    return value;
  }

  void LoadParameters()
  {
    simulation_only_ = ParameterOr<bool>("simulation_only", true);
    real_grasp_enabled_ = ParameterOr<bool>("real_grasp_enabled", false);
    // Opt-in baseline only: no detector callback can replace this base-frame input.
    p4_open_loop_enabled_ = ParameterOr<bool>("p4_open_loop_enabled", false);
    gentle_gripper_enabled_ = ParameterOr<bool>("gentle_gripper_enabled", false) ||
      p4_open_loop_enabled_;
    p4_plan_only_ = ParameterOr<bool>("p4_plan_only", true);
    p4_gripper_test_only_ = ParameterOr<bool>("p4_gripper_test_only", false);
    p4_surface_base_m_ = ParameterOr<std::vector<double>>("p4_surface_base_m", {});
    p4_target_kind_ = ParameterOr<std::string>("p4_target_kind", "surface");
    p4_center_base_m_ = ParameterOr<std::vector<double>>("p4_center_base_m", {});
    p4_grasp_center_tool_m_ = ParameterOr<std::vector<double>>("p4_grasp_center_tool_m", {});
    p4_cube_edge_m_ = ParameterOr<double>("p4_cube_edge_m", 0.029);
    p4_target_provenance_ = ParameterOr<std::string>("p4_target_provenance", "");
    geometric_center_grasp_enabled_ = ParameterOr<bool>("geometric_center_grasp_enabled", false);
    grasp_capture_reference_mode_ = ParameterOr<std::string>(
      "grasp_capture_reference_mode", "calibrated");
    grasp_capture_reference_approved_ = ParameterOr<bool>("grasp_capture_reference_approved", false);
    grasp_capture_reference_id_ = ParameterOr<std::string>("grasp_capture_reference_id", "");
    grasp_capture_reference_tool_m_ = ParameterOr<std::vector<double>>("grasp_capture_reference_tool_m", {});
    nominal_cube_edge_m_ = ParameterOr<double>("nominal_cube_edge_m", .029);
    auto_execute_ = ParameterOr<bool>("auto_execute", true);
    prepare_on_grasp_ready_ = ParameterOr<bool>("prepare_on_grasp_ready", false);
    candidate_grasp_enabled_ = ParameterOr<bool>("candidate_grasp_enabled", false);
    candidate_grasp_order_ = ParameterOr<std::vector<std::string>>(
      "candidate_grasp_order", {"TOP_DOWN", "DIAGONAL_LEFT", "DIAGONAL_RIGHT"});
    top_down_grasp_enabled_ = ParameterOr<bool>("top_down_grasp_enabled", false);
    diagonal_side_grasp_enabled_ = ParameterOr<bool>("diagonal_side_grasp_enabled", false);
    grasp_contact_check_enabled_ = ParameterOr<bool>("grasp_contact_check_enabled", false);
    arm_group_ = ParameterOr<std::string>("arm_group", "arm");
    gripper_group_ = ParameterOr<std::string>("gripper_group", "gripper");
    end_effector_link_ = ParameterOr<std::string>("end_effector_link", "gripper_base");
    gripper_touch_links_ = ParameterOr<std::vector<std::string>>(
      "gripper_touch_links", {"link6", "gripper_base", "link7", "link8"});
    cup_name_ = ParameterOr<std::string>("cup_name", "medicine_cup");
    open_target_ = ParameterOr<std::string>("open_target", "open");
    close_target_ = ParameterOr<std::string>("close_target", "close");
    lift_reference_frame_ = ParameterOr<std::string>("lift_reference_frame", "world");
    camera_optical_frame_ = ParameterOr<std::string>(
      "camera_optical_frame", "wrist_camera_optical_frame");
    target_point_topic_ = ParameterOr<std::string>(
      "target_point_topic", "/brain_robot_vision/target_point_camera");
    target_size_topic_ = ParameterOr<std::string>(
      "target_size_topic", "/brain_robot_vision/target_size");
    depth_only_target_enabled_ = ParameterOr<bool>("depth_only_target_enabled", false);
    depth_only_valid_topic_ = ParameterOr<std::string>(
      "depth_only_valid_topic", "/brain_robot_vision/depth_candidate_valid");
    depth_only_point_topic_ = ParameterOr<std::string>(
      "depth_only_point_topic", "/brain_robot_vision/depth_candidate_point");
    depth_only_size_topic_ = ParameterOr<std::string>(
      "depth_only_size_topic", "/brain_robot_vision/depth_candidate_size");
    depth_only_error_topic_ = ParameterOr<std::string>(
      "depth_only_error_topic", "/brain_robot_vision/depth_candidate_error");
    depth_valid_topic_ = ParameterOr<std::string>(
      "depth_valid_topic", "/brain_robot_vision/depth_valid");
    adaptive_size_enabled_ = ParameterOr<bool>("adaptive_size_enabled", false);
    min_object_size_m_ = ParameterOr<double>("min_object_size_m", 0.01);
    max_object_size_m_ = ParameterOr<double>("max_object_size_m", 0.25);
    target_timeout_s_ = ParameterOr<double>("target_timeout_s", 0.60);
    static_target_lock_ = ParameterOr<bool>("static_target_lock", false);
    preserve_aligned_grasp_orientation_ = ParameterOr<bool>(
      "preserve_aligned_grasp_orientation", false);
    target_directed_grasp_enabled_ = ParameterOr<bool>("target_directed_grasp_enabled", false);
    target_directed_downward_fraction_ = ParameterOr<double>(
      "target_directed_downward_fraction", 0.5);
    aligned_grasp_pitch_down_rad_ = ParameterOr<double>("aligned_grasp_pitch_down_rad", 0.0);
    grasp_height_offset_m_ = ParameterOr<double>("grasp_height_offset_m", 0.0);
    gripper_tip_offset_m_ = ParameterOr<double>("gripper_tip_offset_m", 0.1358);
    grasp_center_offset_m_ = ParameterOr<double>(
      "grasp_center_offset_m", gripper_tip_offset_m_);
    grasp_contact_tolerance_m_ = ParameterOr<double>("grasp_contact_tolerance_m", 0.025);
    gripper_open_value_ = ParameterOr<int>("gripper_open_value", 50000);
    allow_open_feedback_unconfirmed_for_approach_ = ParameterOr<bool>(
      "allow_open_feedback_unconfirmed_for_approach", false);
    gripper_close_value_ = ParameterOr<int>("gripper_close_value", 40000);
    gripper_settle_s_ = ParameterOr<double>("gripper_settle_s", 2.0);
    fresh_jaw_capture_required_ = ParameterOr<bool>("fresh_jaw_capture_required", false);
    final_capture_reference_uv_ = ParameterOr<std::vector<double>>(
      "final_capture_reference_uv", {.5, .5});
    near_depth_rgb_tracking_enabled_ = ParameterOr<bool>("near_depth_rgb_tracking_enabled", false);
    automatic_rgb_approach_enabled_ = ParameterOr<bool>("automatic_rgb_approach_enabled", false);
    terminal_depth_stage_enabled_ = ParameterOr<bool>("terminal_depth_stage_enabled", true);
    quality_driven_depth_stage_enabled_ = ParameterOr<bool>("quality_driven_depth_stage_enabled", true);
    terminal_depth_lock_range_m_ = ParameterOr<double>("terminal_depth_lock_range_m", .20);
    near_depth_prediction_max_age_s_ = ParameterOr<double>("near_depth_prediction_max_age_s", 30.0);
    near_depth_prediction_max_travel_m_ = ParameterOr<double>(
      "near_depth_prediction_max_travel_m", .030);
    visual_microsteps_enabled_ = ParameterOr<bool>("visual_microsteps_enabled", false);
    visual_microstep_m_ = ParameterOr<double>("visual_microstep_m", .005);
    visual_microstep_angle_rad_ = ParameterOr<double>("visual_microstep_angle_rad", .01745329252);
    visual_view_recovery_angle_rad_ = ParameterOr<double>("visual_view_recovery_angle_rad", .01745329252);
    visual_view_recovery_steps_ = ParameterOr<int>("visual_view_recovery_steps", 3);
    visual_microstep_max_steps_ = ParameterOr<int>("visual_microstep_max_steps", 4);
    visual_target_association_m_ = ParameterOr<double>("visual_target_association_m", .04);
    near_rgb_association_bad_frames_ = ParameterOr<int>(
      "near_rgb_association_bad_frames", 5);
    visual_jaw_image_roi_ = ParameterOr<std::vector<double>>("visual_jaw_image_roi", {});
    visual_jaw_image_roi_confirmed_ = ParameterOr<bool>("visual_jaw_image_roi_confirmed", false);
    gripper_feedback_topic_ = ParameterOr<std::string>(
      "gripper_feedback_topic", "/joint_states_feedback");
    if (gentle_gripper_enabled_) {
      // Explicit gentle mode must not inherit the legacy task YAML's
      // periodically re-stamped aggregate cache. Bind the proven CAN-frame
      // topic here as well as in launch, and expose the effective value.
      gripper_feedback_topic_ = "/piper/gripper_feedback";
      set_parameter(rclcpp::Parameter("gripper_feedback_topic", gripper_feedback_topic_));
    }
    gripper_feedback_timeout_s_ = ParameterOr<double>("gripper_feedback_timeout_s", 3.0);
    min_gripper_feedback_motion_rad_ = ParameterOr<double>(
      "min_gripper_feedback_motion_rad", 0.001);
    gripper_position_tolerance_m_ = ParameterOr<double>(
      "gripper_position_tolerance_m", 0.003);
    auto_release_after_lift_ = ParameterOr<bool>("auto_release_after_lift", false);
    hold_after_lift_s_ = ParameterOr<double>("hold_after_lift_s", 1.0);
    top_down_pregrasp_clearance_m_ = ParameterOr<double>(
      "top_down_pregrasp_clearance_m", 0.12);
    top_down_pregrasp_clearance_candidates_m_ = ParameterOr<std::vector<double>>(
      "top_down_pregrasp_clearance_candidates_m", {top_down_pregrasp_clearance_m_});
    top_down_grasp_clearance_m_ = ParameterOr<double>(
      "top_down_grasp_clearance_m", 0.005);
    top_down_surface_grasp_enabled_ = ParameterOr<bool>("top_down_surface_grasp_enabled", false);
    surface_insertion_fraction_ = ParameterOr<double>("surface_insertion_fraction", 0.4);
    surface_insertion_max_m_ = ParameterOr<double>("surface_insertion_max_m", 0.012);
    grasp_landing_tolerance_m_ = ParameterOr<double>("grasp_landing_tolerance_m", 0.008);
    center_capture_depth_tolerance_m_ = ParameterOr<double>(
      "center_capture_depth_tolerance_m", 0.002);
    grasp_landing_orientation_tolerance_rad_ = ParameterOr<double>(
      "grasp_landing_orientation_tolerance_rad", 0.05);
    grasp_landing_max_correction_m_ = ParameterOr<double>("grasp_landing_max_correction_m", 0.020);
    grasp_landing_feedback_tolerance_rad_ = ParameterOr<double>(
      "grasp_landing_feedback_tolerance_rad", 0.010);
    grasp_landing_feedback_timeout_s_ = ParameterOr<double>(
      "grasp_landing_feedback_timeout_s", 8.0);
    top_down_grasp_yaw_ = ParameterOr<double>("top_down_grasp_yaw", 0.0);
    top_down_yaw_candidates_ = ParameterOr<std::vector<double>>(
      "top_down_yaw_candidates", {0.0, 1.57079632679, -1.57079632679, 3.14159265359});
    top_down_tilt_candidates_ = ParameterOr<std::vector<double>>(
      "top_down_tilt_candidates", {0.0, 0.35, 0.70, 1.00});
    real_pose_planning_pipeline_ = ParameterOr<std::string>(
      "real_pose_planning_pipeline", "pilz_industrial_motion_planner");
    real_pose_planner_id_ = ParameterOr<std::string>("real_pose_planner_id", "PTP");
    diagonal_pregrasp_standoff_m_ = ParameterOr<double>(
      "diagonal_pregrasp_standoff_m", 0.17);
    diagonal_grasp_standoff_m_ = ParameterOr<double>(
      "diagonal_grasp_standoff_m", 0.045);
    diagonal_pregrasp_lift_m_ = ParameterOr<double>(
      "diagonal_pregrasp_lift_m", 0.10);
    diagonal_grasp_lift_m_ = ParameterOr<double>(
      "diagonal_grasp_lift_m", 0.04);
    diagonal_lateral_offset_m_ = ParameterOr<double>("diagonal_lateral_offset_m", 0.06);
    pregrasp_standoff_m_ = ParameterOr<double>("pregrasp_standoff_m", 0.16);
    grasp_depth_m_ = ParameterOr<double>("grasp_depth_m", 0.08);
    approach_microstep_m_ = ParameterOr<double>("approach_microstep_m", 0.008);
    approach_max_steps_ = ParameterOr<int>("approach_max_steps", 20);
    approach_prediction_horizon_s_ = ParameterOr<double>(
      "approach_prediction_horizon_s", 0.08);
    approach_max_target_speed_m_s_ = ParameterOr<double>(
      "approach_max_target_speed_m_s", 0.30);
    cartesian_eef_step_m_ = ParameterOr<double>("cartesian_eef_step_m", 0.005);
    cartesian_max_joint_step_rad_ = ParameterOr<double>(
      "cartesian_max_joint_step_rad", 0.35);
    linear_approach_velocity_scaling_ = ParameterOr<double>(
      "linear_approach_velocity_scaling", 0.025);
    lift_distance_m_ = ParameterOr<double>("lift_distance_m", 0.10);
    planning_time_s_ = ParameterOr<double>("grasp_planning_time_s", 8.0);
    planning_attempts_ = ParameterOr<int>("grasp_planning_attempts", 10);
    velocity_scaling_ = ParameterOr<double>("grasp_velocity_scaling", 0.05);
    acceleration_scaling_ = ParameterOr<double>("grasp_acceleration_scaling", 0.05);
    position_tolerance_ = ParameterOr<double>("grasp_position_tolerance", 0.01);
    orientation_tolerance_ = ParameterOr<double>("grasp_orientation_tolerance", 0.05);
    scene_wait_s_ = ParameterOr<double>("grasp_scene_wait_s", 10.0);
    trajectory_feedback_tolerance_rad_ = ParameterOr<double>(
      "trajectory_feedback_tolerance_rad", 0.04);
    trajectory_feedback_timeout_s_ = ParameterOr<double>(
      "trajectory_feedback_timeout_s", 12.0);
    real_trajectory_joint_min_ = ParameterOr<std::vector<double>>(
      "real_trajectory_joint_min", {-1.50, -0.30, -1.40, -0.80, -1.20, -3.14159265359});
    real_trajectory_joint_max_ = ParameterOr<std::vector<double>>(
      "real_trajectory_joint_max", {1.50, 3.14159265359, 0.40, 0.80, 1.20, 3.14159265359});
    real_trajectory_limit_margin_rad_ = ParameterOr<double>(
      "real_trajectory_limit_margin_rad", 0.005);
    joint_state_wait_timeout_s_ = ParameterOr<double>(
      "joint_state_wait_timeout_s", 25.0);
    visual_state_topic_ = ParameterOr<std::string>(
      "visual_state_topic", "/brain_robot_visual_control/state");
    scene_ready_topic_ = ParameterOr<std::string>(
      "grasp_scene_ready_topic", "/brain_robot_grasp/scene_ready");
    state_topic_ = ParameterOr<std::string>("grasp_state_topic", "/brain_robot_grasp/state");
    emergency_stop_topic_ = ParameterOr<std::string>(
      "emergency_stop_topic", "/brain_robot_control/emergency_stop");
    grasp_reacquire_topic_ = ParameterOr<std::string>(
      "grasp_reacquire_topic", "/brain_robot_grasp/reacquire");
    grasp_alignment_error_ratio_ = ParameterOr<double>(
      "grasp_alignment_error_ratio", 0.05);
    cup_follow_service_ = ParameterOr<std::string>(
      "cup_follow_service", "/brain_robot_pick_place/set_cup_follow");
    servo_stop_service_ = ParameterOr<std::string>(
      "servo_stop_service", "/servo_node/stop_servo");

    configuration_ok_ = (simulation_only_ ? auto_execute_ : real_grasp_enabled_) &&
      (!automatic_rgb_approach_enabled_ || (near_depth_rgb_tracking_enabled_ &&
      static_target_lock_ && target_directed_grasp_enabled_ && fresh_jaw_capture_required_ &&
      !visual_microsteps_enabled_ && std::isfinite(approach_microstep_m_) &&
      approach_microstep_m_ > 0 && approach_microstep_m_ <= .010)) &&
      (!near_depth_rgb_tracking_enabled_ ||
      (static_target_lock_ && !depth_only_target_enabled_ &&
      std::isfinite(near_depth_prediction_max_age_s_) && near_depth_prediction_max_age_s_ > 0 &&
      near_depth_prediction_max_age_s_ <= 30 &&
      std::isfinite(near_depth_prediction_max_travel_m_) &&
      near_depth_prediction_max_travel_m_ > 0 && near_depth_prediction_max_travel_m_ <= .030 &&
      near_rgb_association_bad_frames_ > 0 && near_rgb_association_bad_frames_ <= 10)) &&
      (!visual_microsteps_enabled_ ||
      (target_directed_grasp_enabled_ && static_target_lock_ && !depth_only_target_enabled_ &&
      std::isfinite(visual_microstep_m_) && visual_microstep_m_ > 0 && visual_microstep_m_ <= .005 &&
      std::isfinite(visual_microstep_angle_rad_) && visual_microstep_angle_rad_ > 0 &&
      visual_microstep_angle_rad_ <= .017453293 &&
      std::isfinite(visual_view_recovery_angle_rad_) && visual_view_recovery_angle_rad_ > 0 &&
      visual_view_recovery_angle_rad_ <= .017453293 && visual_view_recovery_steps_ >= 0 &&
      visual_view_recovery_steps_ <= 3 && visual_microstep_max_steps_ > 0 &&
      visual_microstep_max_steps_ <= 4 && std::isfinite(visual_target_association_m_) &&
      visual_target_association_m_ > 0 && visual_target_association_m_ <= .04 &&
      (!visual_jaw_image_roi_confirmed_ || (visual_jaw_image_roi_.size() == 4 &&
      visual_grasp::Valid({visual_jaw_image_roi_[0], visual_jaw_image_roi_[1],
        visual_jaw_image_roi_[2], visual_jaw_image_roi_[3]}))))) &&
      lift_distance_m_ > 0.0 &&
      grasp_depth_m_ > 0.0 && pregrasp_standoff_m_ > grasp_depth_m_ &&
      approach_microstep_m_ > 0.0 && approach_max_steps_ > 0 &&
      approach_prediction_horizon_s_ >= 0.0 && approach_max_target_speed_m_s_ > 0.0 &&
      cartesian_eef_step_m_ > 0.0 && cartesian_max_joint_step_rad_ > 0.0 &&
      grasp_height_offset_m_ >= 0.0 &&
      std::isfinite(aligned_grasp_pitch_down_rad_) && aligned_grasp_pitch_down_rad_ >= 0.0 &&
      (!target_directed_grasp_enabled_ ||
      (top_down_surface_grasp_enabled_ && !preserve_aligned_grasp_orientation_ &&
      std::isfinite(target_directed_downward_fraction_) &&
      target_directed_downward_fraction_ > 0.0 && target_directed_downward_fraction_ <= 1.0)) &&
      gripper_tip_offset_m_ > 0.0 && top_down_pregrasp_clearance_m_ > 0.0 &&
      grasp_center_offset_m_ > 0.0 && grasp_contact_tolerance_m_ > 0.0 &&
      final_capture_reference_uv_.size() == 2 &&
      std::all_of(final_capture_reference_uv_.begin(), final_capture_reference_uv_.end(),
        [](double v) {return std::isfinite(v) && v >= 0 && v <= 1;}) &&
      top_down_grasp_clearance_m_ >= 0.0 &&
      (!top_down_surface_grasp_enabled_ ||
      (top_down_grasp_enabled_ && !candidate_grasp_enabled_ &&
      static_target_lock_ && adaptive_size_enabled_ &&
      grasp_height_offset_m_ == 0.0 && surface_insertion_fraction_ > 0.0 &&
      surface_insertion_fraction_ < 0.5 && surface_insertion_max_m_ > 0.0 &&
      std::isfinite(surface_insertion_max_m_))) &&
      (simulation_only_ || !top_down_grasp_enabled_ ||
      (grasp_landing_tolerance_m_ > 0.0 &&
      std::isfinite(center_capture_depth_tolerance_m_) &&
      center_capture_depth_tolerance_m_ > 0.0 &&
      center_capture_depth_tolerance_m_ <= grasp_landing_tolerance_m_ &&
      grasp_landing_orientation_tolerance_rad_ > 0.0 &&
      grasp_landing_orientation_tolerance_rad_ <= orientation_tolerance_ &&
      grasp_landing_max_correction_m_ >= grasp_landing_tolerance_m_ &&
      std::isfinite(grasp_landing_max_correction_m_))) &&
      top_down_pregrasp_clearance_m_ > top_down_grasp_clearance_m_ &&
      !top_down_pregrasp_clearance_candidates_m_.empty() &&
      std::all_of(
        top_down_pregrasp_clearance_candidates_m_.begin(),
        top_down_pregrasp_clearance_candidates_m_.end(),
        [this](double clearance) {
          return clearance > top_down_grasp_clearance_m_;
        }) &&
      !top_down_yaw_candidates_.empty() &&
      (simulation_only_ ||
      (!real_pose_planning_pipeline_.empty() && !real_pose_planner_id_.empty())) &&
      (!candidate_grasp_enabled_ || !candidate_grasp_order_.empty()) &&
      diagonal_pregrasp_standoff_m_ > diagonal_grasp_standoff_m_ &&
      diagonal_grasp_standoff_m_ > 0.0 && diagonal_pregrasp_lift_m_ >= 0.0 &&
      diagonal_grasp_lift_m_ >= 0.0 && diagonal_lateral_offset_m_ >= 0.0 &&
      target_timeout_s_ > 0.0 &&
      min_object_size_m_ > 0.0 && max_object_size_m_ >= min_object_size_m_ &&
      planning_time_s_ > 0.0 && planning_attempts_ > 0 && velocity_scaling_ > 0.0 &&
      velocity_scaling_ <= 1.0 && acceleration_scaling_ > 0.0 &&
      acceleration_scaling_ <= 1.0 && linear_approach_velocity_scaling_ > 0.0 &&
      linear_approach_velocity_scaling_ <= velocity_scaling_ && gripper_settle_s_ > 0.0 &&
      hold_after_lift_s_ >= 0.0 &&
      gripper_feedback_timeout_s_ > 0.0 && min_gripper_feedback_motion_rad_ >= 0.0 &&
      gripper_position_tolerance_m_ > 0.0 &&
      trajectory_feedback_tolerance_rad_ > 0.0 && trajectory_feedback_timeout_s_ > 0.0 &&
      real_trajectory_joint_min_.size() == 6U && real_trajectory_joint_max_.size() == 6U &&
      std::equal(
        real_trajectory_joint_min_.begin(), real_trajectory_joint_min_.end(),
        real_trajectory_joint_max_.begin(),
        [this](double lower, double upper) {
          return lower + real_trajectory_limit_margin_rad_ <
                 upper - real_trajectory_limit_margin_rad_;
        }) &&
      real_trajectory_limit_margin_rad_ >= 0.0 &&
      joint_state_wait_timeout_s_ > 0.0;
    if (p4_open_loop_enabled_) {
      const auto finite3 = [](const auto & v) {
          return v.size() == 3 &&
                 std::all_of(v.begin(), v.end(), [](double x) {return std::isfinite(x);});
        };
      const bool target_ok = p4_gripper_test_only_ || (p4_target_kind_ == "surface" ? finite3(p4_surface_base_m_) :
        p4_target_kind_ == "cube_center" && finite3(p4_center_base_m_) &&
        finite3(p4_grasp_center_tool_m_) &&
        std::all_of(p4_grasp_center_tool_m_.begin(), p4_grasp_center_tool_m_.end(),
          [](double x) {return std::abs(x) <= .25;}));
      configuration_ok_ = configuration_ok_ && !simulation_only_ &&
        lift_reference_frame_ == "base_link" && target_ok &&
        std::isfinite(p4_cube_edge_m_) && p4_cube_edge_m_ >= .01 && p4_cube_edge_m_ <= .05 &&
        !p4_target_provenance_.empty();
    }
    if (!configuration_ok_) {
      RCLCPP_ERROR(
        get_logger(),
        "Grasp execution is locked. Enable the selected simulation/real profile and all motion parameters.");
    }
  }

  void ConfigureMoveGroups()
  {
    if (!arm_ || (simulation_only_ && !gripper_)) {
      return;
    }
    arm_->setPlanningTime(planning_time_s_);
    arm_->setNumPlanningAttempts(static_cast<unsigned int>(planning_attempts_));
    arm_->setMaxVelocityScalingFactor(velocity_scaling_);
    arm_->setMaxAccelerationScalingFactor(acceleration_scaling_);
    arm_->setGoalPositionTolerance(position_tolerance_);
    if (!arm_->setEndEffectorLink(end_effector_link_)) {
      configuration_ok_ = false;
      RCLCPP_ERROR(
        get_logger(), "Grasp execution is locked: end-effector link %s is invalid for group %s.",
        end_effector_link_.c_str(), arm_group_.c_str());
      return;
    }
    arm_->setGoalOrientationTolerance(orientation_tolerance_);
    if (gripper_) {
      gripper_->setPlanningTime(planning_time_s_);
      gripper_->setMaxVelocityScalingFactor(velocity_scaling_);
      gripper_->setMaxAccelerationScalingFactor(acceleration_scaling_);
    }
  }

  void HandleVisualState(const std::string & visual_state)
  {
    // P4 starts only through ~/execute, never through LEVEL_ALIGN/GRASP_READY.
    // Preserve the original stop/fault path and the independent E-stop callback.
    if (p4_open_loop_enabled_ && visual_state != "FAULT" && visual_state != "STOPPED") {
      return;
    }
    if (!configuration_ok_ || !arm_ || !planning_scene_ ||
      (simulation_only_ && !gripper_)) {
      return;
    }
    if (visual_state == "PREPARE" || visual_state == "STOPPED") {
      std::lock_guard<std::mutex> lock(state_mutex_);
      alignment_handoff_consumed_ = false;
    }
    if (visual_state == "LEVEL_ALIGN") {
      bool start_worker = false;
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (!prepared_ && !worker_active_) {
          grasp_requested_ = false;
          cancel_requested_ = false;
          start_worker = true;
        }
      }
      if (start_worker) {
        StartWorker();
      }
      return;
    }
    if (visual_state == "ALIGN_COMPLETE" || visual_state == "GRASP_READY") {
      if (!auto_execute_) {
        return;
      }
      bool start_worker = false;
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        if (visual_state == "ALIGN_COMPLETE" && alignment_handoff_consumed_) {return;}
        grasp_requested_ = true;
        cancel_requested_ = false;
        start_worker = !worker_active_ && (prepared_ || prepare_on_grasp_ready_);
        if (start_worker && visual_state == "ALIGN_COMPLETE") {alignment_handoff_consumed_ = true;}
      }
      if (start_worker) {
        StartWorker();
      }
      return;
    }
    if (visual_state == "FAULT" || visual_state == "STOPPED") {
      cancel_requested_ = true;
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        grasp_requested_ = false;
      }
      PublishSceneReady(false);
      RestoreUnattachedCup();
    }
  }

  void StartWorker()
  {
    if (worker_.joinable()) {
      worker_.join();
    }
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      if (worker_active_) {
        return;
      }
      worker_active_ = true;
    }
    worker_ = std::thread([this]() {
      const bool frozen_resume=checkpoint_resume_requested_.exchange(false);
      bool needs_prepare = false;
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        needs_prepare = !prepared_;
      }
      if (needs_prepare && simulation_only_) {
        PrepareScene();
      } else if (needs_prepare) {
        std::lock_guard<std::mutex> lock(state_mutex_);
        prepared_ = true;
      }
      bool prepared = false;
      bool grasp_requested = false;
      {
        std::lock_guard<std::mutex> lock(state_mutex_);
        prepared = prepared_;
        grasp_requested = grasp_requested_;
      }
      if (prepared && grasp_requested && !cancel_requested_) {
        if (frozen_resume) {ResumeFrozenAndGrasp();}
        else if (p4_gripper_test_only_) {P4GripperOnlyTest();} else {PointGraspAndLift();}
      }
      std::lock_guard<std::mutex> lock(state_mutex_);
      worker_active_ = false;
    });
  }

  void PrepareScene()
  {
    PublishSceneReady(false);
    PublishState("OPENING_GRIPPER");
    if (!MoveGripper(open_target_) || cancel_requested_) {
      Fail("OPEN_GRIPPER_FAILED");
      return;
    }
    if (!WaitForCup()) {
      Fail("CUP_SCENE_OBJECT_MISSING");
      return;
    }

    const auto objects = planning_scene_->getObjects({cup_name_});
    const auto found = objects.find(cup_name_);
    if (found == objects.end() || found->second.primitive_poses.empty()) {
      Fail("CUP_GEOMETRY_OR_POSE_MISSING");
      return;
    }
    cached_cup_ = found->second;
    auto remove_cup = cached_cup_;
    remove_cup.operation = moveit_msgs::msg::CollisionObject::REMOVE;
    if (!planning_scene_->applyCollisionObject(remove_cup)) {
      Fail("CUP_COLLISION_REMOVE_FAILED");
      return;
    }

    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      prepared_ = true;
    }
    PublishSceneReady(true);
    PublishState("PREPARED");
    RCLCPP_INFO(
      get_logger(),
      "Gripper is open and the cup collision object is cached for direct point grasp.");
  }

  void PointGraspAndLift()
  {
    if (p4_open_loop_enabled_) {
      P4OpenLoopGraspAndLift();
      return;
    }
    if (geometric_center_grasp_enabled_ &&
      (!CenterReferenceReady() || !target_directed_grasp_enabled_ || !top_down_grasp_enabled_ ||
      candidate_grasp_enabled_ || depth_only_target_enabled_ || !static_target_lock_ ||
      !near_depth_rgb_tracking_enabled_ || !automatic_rgb_approach_enabled_ ||
      !fresh_jaw_capture_required_ || !CenterReferenceFrameSupported() || visual_microsteps_enabled_))
    {
      Fail("AUTO1_CENTER_REFERENCE_OR_ROUTE_UNACCEPTED_NO_OUTPUT"); return;
    }
    if (geometric_center_grasp_enabled_) {
      const auto anchor = ApproachAnchor();
      RCLCPP_WARN(get_logger(),
        "AUTO1_CENTER_REFERENCE mode=%s id=%s calibrated=%d c_G_tool_m=(%.9f,%.9f,%.9f) "
        "TARGET_IS_CUBE_CENTER_NO_SURFACE_INSERTION",
        grasp_capture_reference_mode_.c_str(), grasp_capture_reference_id_.c_str(),
        grasp_capture_reference_approved_, anchor[0], anchor[1], anchor[2]);
    }
    locked_center_valid_ = false;
    approach_locked_ = false;
    target_model_locked_ = false;
    near_seed_ = {};
    near_rgb_association_bad_frames_seen_ = 0;
    near_last_bad_association_stamp_ns_ = 0;
    near_seed_stamp_ns_ = near_last_image_stamp_ns_ = 0;
    near_seed_image_stamp_ns_ = 0;  // Diagnostic provenance only, never an age gate.
    near_last_command_image_stamp_ns_ = 0;
    matched_observation_waiting_ = false;
    real_trajectory_observation_active_ = false;
    real_trajectory_paused_for_observation_ = false;
    near_observation_timing_unavailable_ = false;
    near_last_full_rgb_view_ = {};
    near_last_visible_rgb_box_ = {};
    near_view_recovery_ = false;
    near_camera_travel_m_ = 0;
    near_path_allowance_ready_ = false;
    frozen_travel_review_requested_ = false;
    frozen_travel_reservation_refused_ = false;
    frozen_travel_review_only_ = false;
    near_last_mode_predicted_ = false;
    near_depth_tracking_active_ = false;
    coarse_depth_tracking_ = false;
    coarse_motion_in_progress_ = false;
    terminal_target_frozen_ = false;
    checkpoint_model_committed_=false;
    checkpoint_final_center_ready_=false;
    guidance_near_models_.clear();guidance_last_center_attempt_stamp_=0;
    checkpoint_original_retreat_ready_=false;
    checkpoint_original_retreat_={};
    reliable_depth_models_.clear();
    coarse_handoff_evidence_.Reset();
    coarse_history_repair_waiting_ = false;
    terminal_freeze_rejection_reason_.clear();
    near_observation_rejection_reason_.clear();
    // Rough localisation authorizes only the existing bounded depth stage,
    // never a terminal pose or a close without the measured centre.
    coarse_localization_active_ = geometric_center_grasp_enabled_ &&
      automatic_rgb_approach_enabled_ && quality_driven_depth_stage_enabled_ &&
      terminal_depth_stage_enabled_ && !simulation_only_;
    struct CoarseLocalizationScope
    {
      bool & active;
      ~CoarseLocalizationScope() {active = false;}
    } coarse_localization_scope{coarse_localization_active_};
    coarse_depth_quality_declined_ = false;
    struct TrackingScope
    {
      bool & active;
      ~TrackingScope() {active = false;}
    } tracking_scope{near_depth_tracking_active_};
    if (!StopServo(!simulation_only_ && automatic_rgb_approach_enabled_ && !p4_open_loop_enabled_)) {
      // The stop callback owns cancellation/ESTOP reporting. Do not append an
      // unrelated service fault that would veto an otherwise reviewed CAN recovery.
      if (!cancel_requested_ && rclcpp::ok()) {Fail("SERVO_STOP_FAILED");}
      return;
    }
    // Hold after ALIGN until a fresh observation has its exact sampled TF.
    // Do not turn normal TF publication latency into a terminal fault, or
    // open the gripper before the static base-frame target has been locked.
    if (static_target_lock_ && !WaitForTargetModel()) {
      return;
    }
    if (near_depth_rgb_tracking_enabled_ && !simulation_only_) {
      geometry_msgs::msg::PointStamped observed;
      LockedRgbView seed_view;
      // Capture the same-image shape/depth seed BEFORE gripper/pregrasp output.
      // Boundedly tolerate normal callback/TF ordering, never substitute latest TF.
      if (!WaitCoarseDepthView(observed, seed_view) || !near_seed_.valid) {
        Fail("NEAR_RGB_RELIABLE_SEED_UNAVAILABLE"); return;
      }
      near_depth_tracking_active_ = true;
    }
    if (!simulation_only_) {
      const double gripper_before_open = LatestGripperPosition();
      if (!CommandRealGripper(true) || cancel_requested_) {
        Fail("OPEN_GRIPPER_FAILED");
        return;
      }
      std::this_thread::sleep_for(std::chrono::duration<double>(gripper_settle_s_));
      if (!WaitForGripperCommand(
          gripper_before_open, gripper_open_value_, false, "GRIPPER_OPEN") &&
        !allow_open_feedback_unconfirmed_for_approach_)
      {
        Fail("OPEN_GRIPPER_FEEDBACK_UNCONFIRMED");
        return;
      }
      if (allow_open_feedback_unconfirmed_for_approach_ &&
        std::abs(LatestGripperPosition() - static_cast<double>(gripper_open_value_) / 1000000.0) >
        gripper_position_tolerance_m_)
      {
        PublishDiagnostic("OPEN_GRIPPER_FEEDBACK_UNCONFIRMED_PROCEED_TO_APPROACH");
      }
    }
    if (!static_target_lock_) {
      if (!TargetStillAligned()) {
        RequestVisualReacquire("GRASP_TARGET_SHIFT_BEFORE_PREGRASP");
        return;
      }
      if (!CaptureTargetModel()) {
        RequestVisualReacquire("GRASP_TARGET_MODEL_UNAVAILABLE");
        return;
      }
    }
    if (candidate_grasp_enabled_) {
      CandidatePointGraspAndLift();
      return;
    }
    if (top_down_grasp_enabled_) {
      TopDownPointGraspAndLift();
      return;
    }
    if (diagonal_side_grasp_enabled_) {
      DiagonalSidePointGraspAndLift();
      return;
    }
    PublishState("ALIGNED_PREGRASP_PLANNING");
    geometry_msgs::msg::PoseStamped pregrasp_target;
    if (!BuildAlignedPointGrasp(pregrasp_standoff_m_, pregrasp_target)) {
      RequestVisualReacquire("ALIGNED_PREGRASP_TARGET_UNAVAILABLE");
      return;
    }
    bool pregrasp_reached = false;
    // Once the base-frame model is locked, a failed execution must not clear
    // that model and re-enter wrist-camera ALIGN: camera parallax can produce
    // a different Z estimate and an IK failure. Retry the same fixed target
    // from the latest measured state once, then fail safely if it still does
    // not converge.
    for (int attempt = 1; attempt <= 2 && !cancel_requested_; ++attempt) {
      if (MoveArmToPose(pregrasp_target, "ALIGNED_PREGRASP")) {
        pregrasp_reached = true;
        break;
      }
      if (attempt < 2) {
        RCLCPP_WARN(
          get_logger(), "ALIGNED_PREGRASP execution did not converge; retrying locked target.");
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
      }
    }
    if (!pregrasp_reached || cancel_requested_) {
      if (!cancel_requested_) {
        Fail("ALIGNED_PREGRASP_EXECUTION_FAILED_LOCKED_TARGET");
      }
      return;
    }
    PublishState("ALIGNED_PREGRASP_REACHED");
    approach_locked_ = true;

    if (!static_target_lock_ && !TargetStillAligned()) {
      RequestVisualReacquire("GRASP_TARGET_SHIFT_AFTER_PREGRASP");
      return;
    }

    if (!ClosedLoopMicroApproach()) {
      return;
    }
    FinishGraspAndLift();
  }

  void P4OpenLoopGraspAndLift()
  {
    near_depth_tracking_active_ = false;
    // The selected target is immutable in base_link. No ALIGN, depth handoff,
    // RGB recovery, or post-motion detector update is part of this baseline.
    PublishState("P4_FROZEN_TARGET_PLANNING");
    const bool center_target = p4_target_kind_ == "cube_center";
    const auto & target = center_target ? p4_center_base_m_ : p4_surface_base_m_;
    RCLCPP_INFO(get_logger(),
      "P4_FROZEN_BOARD_RGB target_kind=%s point=(%.9f,%.9f,%.9f) edge=%.6f plan_only=%d source=%s "
      "NOMINAL_HEIGHT_AND_TCP_NOT_EXTERNAL_METROLOGY",
      p4_target_kind_.c_str(), target[0], target[1], target[2],
      p4_cube_edge_m_, p4_plan_only_, p4_target_provenance_.c_str());
    if (!p4_plan_only_) {
      if (!StopServo()) {Fail("P4_SERVO_STOP_FAILED"); return;}
      const double before = LatestGripperPosition();
      PublishState("P4_OPENING_GRIPPER");
      if (cancel_requested_ || !CommandRealGripper(true)) {Fail("P4_OPEN_FAILED"); return;}
      std::this_thread::sleep_for(std::chrono::duration<double>(gripper_settle_s_));
      if (!WaitForGripperCommand(before, gripper_open_value_, false, "P4_OPEN")) {
        Fail("P4_OPEN_FEEDBACK_UNCONFIRMED"); return;
      }
    }
    const auto state = FreshMeasuredState("P4_START");
    const auto start = CurrentPoseInFrame(lift_reference_frame_);
    if (!state || start.header.frame_id.empty()) {Fail("P4_START_UNAVAILABLE"); return;}
    std::vector<geometry_msgs::msg::Pose> pre, descent;
    try {
      const grasp_geometry::Point start_origin{
        start.pose.position.x, start.pose.position.y, start.pose.position.z};
      const grasp_geometry::Quaternion start_q{start.pose.orientation.x, start.pose.orientation.y,
        start.pose.orientation.z, start.pose.orientation.w};
      const auto path = center_target ? grasp_geometry::CenterDirectedApproach(
        start_origin, start_q, {target[0], target[1], target[2]},
        {p4_grasp_center_tool_m_[0], p4_grasp_center_tool_m_[1], p4_grasp_center_tool_m_[2]},
        top_down_pregrasp_clearance_m_, cartesian_eef_step_m_, target_directed_downward_fraction_) :
        grasp_geometry::TargetDirectedApproach(
        {start.pose.position.x, start.pose.position.y, start.pose.position.z},
        {start.pose.orientation.x, start.pose.orientation.y, start.pose.orientation.z,
          start.pose.orientation.w},
        {p4_surface_base_m_[0], p4_surface_base_m_[1], p4_surface_base_m_[2]},
        gripper_tip_offset_m_, top_down_pregrasp_clearance_m_ + grasp_height_offset_m_,
        grasp_geometry::SurfaceInsertion(p4_cube_edge_m_, surface_insertion_fraction_,
          surface_insertion_max_m_) - grasp_height_offset_m_,
        cartesian_eef_step_m_, target_directed_downward_fraction_, true);
      const auto convert = [](const auto & source, auto & destination) {
          for (const auto & p : source) {
            geometry_msgs::msg::Pose pose;
            pose.position.x = p.origin[0]; pose.position.y = p.origin[1]; pose.position.z = p.origin[2];
            pose.orientation.x = p.orientation[0]; pose.orientation.y = p.orientation[1];
            pose.orientation.z = p.orientation[2]; pose.orientation.w = p.orientation[3];
            destination.push_back(pose);
          }
        };
      convert(path.pregrasp, pre); convert(path.descent, descent);
    } catch (const std::invalid_argument & error) {
      RCLCPP_ERROR(get_logger(), "P4 geometry: %s", error.what());
      Fail("P4_GEOMETRY_INVALID"); return;
    }
    moveit_msgs::msg::RobotTrajectory pre_plan, descent_plan;
    if (!PlanArmCartesianWaypointsFromState(pre, lift_reference_frame_, "P4_PREGRASP", state,
        pre_plan) || !PlanArmCartesianWaypointsFromState(descent, lift_reference_frame_,
        "P4_DESCENT", StateAtTrajectoryEnd(pre_plan.joint_trajectory, "P4_DESCENT_START"),
        descent_plan)) {Fail("P4_FULL_PATH_PLAN_FAILED"); return;}
    std::string reason;
    if (!RealTrajectoryWithinLimits(pre_plan.joint_trajectory, reason) ||
      !RealTrajectoryWithinLimits(descent_plan.joint_trajectory, reason)) {
      PublishDiagnostic("P4_REAL_LIMIT_REJECTED:" + reason);
      Fail("P4_REAL_LIMIT_REJECTED"); return;
    }
    geometry_msgs::msg::PoseStamped landing;
    landing.header.frame_id = lift_reference_frame_; landing.header.stamp = now();
    landing.pose = descent.back();
    target_pose_publisher_->publish(landing);
    if (p4_plan_only_) {
      PublishState("P4_PLAN_READY_NO_EXECUTION");
      return;  // No gripper, arm trajectory, Servo, or adapter output in this branch.
    }
    PublishState("P4_PREGRASP_EXECUTING");
    if (cancel_requested_ || !ExecuteArmTrajectory(pre_plan.joint_trajectory)) {
      Fail("P4_PREGRASP_EXECUTION_FAILED"); return;
    }
    PublishState("P4_DESCENT_EXECUTING");
    if (cancel_requested_ || !ExecuteArmTrajectory(descent_plan.joint_trajectory) ||
      !EnsureRealTopDownLanding(landing, descent_plan.joint_trajectory)) {
      Fail("P4_LANDING_UNCONFIRMED_NO_CLOSE"); return;
    }
    PublishDiagnostic("P4_OPEN_LOOP_LANDING_CONFIRMED_NOT_RGB_JAW_VERIFICATION");
    auto retreat = landing; retreat.pose = pre.back();
    FinishGraspAndLift(retreat);
  }

  void CandidatePointGraspAndLift()
  {
    for (const auto & candidate : candidate_grasp_order_) {
      if (!TargetStillAligned()) {
        RequestVisualReacquire("GRASP_TARGET_SHIFT_DURING_CANDIDATE_SELECTION");
        return;
      }

      bool accepted = false;
      if (candidate == "TOP_DOWN") {
        accepted = TryTopDownCandidate();
      } else if (candidate == "DIAGONAL_LEFT") {
        accepted = TryDiagonalCandidate(candidate, diagonal_lateral_offset_m_);
      } else if (candidate == "DIAGONAL_RIGHT") {
        accepted = TryDiagonalCandidate(candidate, -diagonal_lateral_offset_m_);
      } else {
        PublishDiagnostic("CANDIDATE_REJECTED_UNKNOWN_" + candidate);
      }

      if (cancel_requested_) {
        return;
      }
      if (accepted) {
        PublishDiagnostic("CANDIDATE_SELECTED_" + candidate);
        FinishGraspAndLift();
        return;
      }
    }
    PublishState("ALL_GRASP_CANDIDATES_FAILED");
    PublishDiagnostic("ALL_GRASP_CANDIDATES_FAILED");
  }

  bool TryTopDownCandidate()
  {
    const std::string name = "TOP_DOWN";
    for (const double yaw : top_down_yaw_candidates_) {
      selected_top_down_yaw_ = yaw;
      selected_top_down_yaw_valid_ = true;
      PublishDiagnostic("CANDIDATE_TOP_DOWN_YAW_" + std::to_string(yaw));
      PublishState("CANDIDATE_" + name + "_PREGRASP_PLANNING");
      geometry_msgs::msg::PoseStamped pregrasp_target;
      if (!BuildTopDownPointGrasp(top_down_pregrasp_clearance_m_, pregrasp_target)) {
        PublishDiagnostic("CANDIDATE_REJECTED_" + name + "_TARGET_UNAVAILABLE");
        break;
      }
      if (!MoveArmToPose(pregrasp_target, "CANDIDATE_" + name + "_PREGRASP")) {
        PublishDiagnostic("CANDIDATE_REJECTED_" + name + "_PREGRASP_PLAN_FAILED");
        continue;
      }
      PublishState("CANDIDATE_" + name + "_PREGRASP_REACHED");
      if (!TargetStillAligned()) {
        RequestVisualReacquire("GRASP_TARGET_SHIFT_AFTER_" + name + "_PREGRASP");
        return false;
      }
      PublishState("CANDIDATE_" + name + "_APPROACH_PLANNING");
      geometry_msgs::msg::PoseStamped grasp_target;
      if (!BuildTopDownPointGrasp(top_down_grasp_clearance_m_, grasp_target, true)) {
        PublishDiagnostic("CANDIDATE_REJECTED_" + name + "_APPROACH_TARGET_UNAVAILABLE");
        break;
      }
      if (!MoveArmCartesianToPose(grasp_target, "CANDIDATE_" + name + "_APPROACH")) {
        PublishDiagnostic("CANDIDATE_REJECTED_" + name + "_APPROACH_FAILED");
        continue;
      }
      return true;
    }
    selected_top_down_yaw_valid_ = false;
    return false;
  }

  bool TryDiagonalCandidate(const std::string & name, double pregrasp_lateral_offset_m)
  {
    PublishState("CANDIDATE_" + name + "_PREGRASP_PLANNING");
    geometry_msgs::msg::PoseStamped pregrasp_target;
    if (!BuildDiagonalSidePointGrasp(
        diagonal_pregrasp_standoff_m_, diagonal_pregrasp_lift_m_,
        pregrasp_lateral_offset_m, pregrasp_target))
    {
      PublishDiagnostic("CANDIDATE_REJECTED_" + name + "_TARGET_UNAVAILABLE");
      return false;
    }
    if (!MoveArmToPose(pregrasp_target, "CANDIDATE_" + name + "_PREGRASP")) {
      PublishDiagnostic("CANDIDATE_REJECTED_" + name + "_PREGRASP_PLAN_FAILED");
      return false;
    }
    PublishState("CANDIDATE_" + name + "_PREGRASP_REACHED");
    if (!TargetStillAligned()) {
      RequestVisualReacquire("GRASP_TARGET_SHIFT_AFTER_" + name + "_PREGRASP");
      return false;
    }
    PublishState("CANDIDATE_" + name + "_APPROACH_PLANNING");
    geometry_msgs::msg::PoseStamped grasp_target;
    if (!BuildDiagonalSidePointGrasp(
        diagonal_grasp_standoff_m_, diagonal_grasp_lift_m_, 0.0, grasp_target))
    {
      PublishDiagnostic("CANDIDATE_REJECTED_" + name + "_APPROACH_TARGET_UNAVAILABLE");
      return false;
    }
    if (!MoveArmCartesianToPose(grasp_target, "CANDIDATE_" + name + "_APPROACH")) {
      PublishDiagnostic("CANDIDATE_REJECTED_" + name + "_APPROACH_FAILED");
      return false;
    }
    return true;
  }

  bool ClosedLoopMicroApproach()
  {
    double standoff_m = pregrasp_standoff_m_;
    for (int step = 1; step <= approach_max_steps_; ++step) {
      if (!static_target_lock_ && !TargetStillAligned()) {
        RequestVisualReacquire("MICRO_APPROACH_TARGET_SHIFT_BEFORE_STEP");
        return false;
      }
      const double next_standoff_m = std::max(
        grasp_depth_m_, standoff_m - approach_microstep_m_);
      PublishState("MICRO_APPROACH_STEP_" + std::to_string(step));
      geometry_msgs::msg::PoseStamped desired_target;
      if (!BuildAlignedPointGrasp(next_standoff_m, desired_target)) {
        RequestVisualReacquire("MICRO_APPROACH_TARGET_UNAVAILABLE");
        return false;
      }
      geometry_msgs::msg::PoseStamped bounded_target;
      if (!BuildBoundedMicrostep(desired_target, bounded_target)) {
        RequestVisualReacquire("MICRO_APPROACH_STEP_TARGET_UNAVAILABLE");
        return false;
      }
      if (!MoveArmCartesianToPose(
          bounded_target, "MICRO_APPROACH_STEP_" + std::to_string(step)) ||
        cancel_requested_)
      {
        if (!cancel_requested_) {
          RequestVisualReacquire("MICRO_APPROACH_STEP_PLAN_OR_FEEDBACK_FAILED");
        }
        return false;
      }
      if (!static_target_lock_ && !TargetStillAligned()) {
        RequestVisualReacquire("MICRO_APPROACH_TARGET_SHIFT_AFTER_STEP");
        return false;
      }
      if (next_standoff_m <= grasp_depth_m_) {
        PublishState("MICRO_APPROACH_COMPLETE");
        return true;
      }
      standoff_m = next_standoff_m;
    }
    RequestVisualReacquire("MICRO_APPROACH_STEP_LIMIT_REACHED");
    return false;
  }

  bool BuildBoundedMicrostep(
    const geometry_msgs::msg::PoseStamped & desired_target,
    geometry_msgs::msg::PoseStamped & bounded_target)
  {
    const auto current = CurrentPoseInFrame(desired_target.header.frame_id);
    if (current.header.frame_id.empty()) {
      return false;
    }
    const double dx = desired_target.pose.position.x - current.pose.position.x;
    const double dy = desired_target.pose.position.y - current.pose.position.y;
    const double dz = desired_target.pose.position.z - current.pose.position.z;
    const double distance_m = std::sqrt(dx * dx + dy * dy + dz * dz);
    if (!std::isfinite(distance_m)) {
      return false;
    }
    bounded_target = desired_target;
    if (distance_m <= approach_microstep_m_) {
      return true;
    }
    const double scale = approach_microstep_m_ / distance_m;
    bounded_target.pose.position.x = current.pose.position.x + dx * scale;
    bounded_target.pose.position.y = current.pose.position.y + dy * scale;
    bounded_target.pose.position.z = current.pose.position.z + dz * scale;
    bounded_target.pose.orientation = current.pose.orientation;
    target_pose_publisher_->publish(bounded_target);
    PublishDiagnostic("MICRO_APPROACH_STEP_CLAMPED_TO_" +
      std::to_string(approach_microstep_m_) + "M");
    return true;
  }

  void DiagonalSidePointGraspAndLift()
  {
    PublishState("DIAGONAL_SIDE_PREGRASP_PLANNING");
    geometry_msgs::msg::PoseStamped pregrasp_target;
    MoveGroupInterface::Plan pregrasp_plan;
    moveit_msgs::msg::RobotTrajectory approach_plan;
    bool plan_found = false;
    std::vector<double> lateral_offsets{0.0};
    const std::vector<double> side_tilts{0.35, 0.75, 0.95, 1.10};
    const std::vector<double> side_yaws{0.0, 0.78539816339, -0.78539816339, 1.57079632679, -1.57079632679, 3.14159265359};
    if (diagonal_lateral_offset_m_ > 0.0) {
      lateral_offsets.push_back(diagonal_lateral_offset_m_);
      lateral_offsets.push_back(-diagonal_lateral_offset_m_);
    }
    for (const double lateral_offset : lateral_offsets) {
      for (const double side_tilt : side_tilts) {
        for (const double side_yaw : side_yaws) {
      geometry_msgs::msg::PoseStamped candidate_pregrasp;
      const auto candidate_orientation = TopDownOrientation(side_yaw, side_tilt);
      if (!BuildDiagonalSidePointGrasp(
          diagonal_pregrasp_standoff_m_, diagonal_pregrasp_lift_m_,
          lateral_offset, candidate_pregrasp, &candidate_orientation))
      {
        continue;
      }
      MoveGroupInterface::Plan candidate_pregrasp_plan;
      const std::string candidate_stage =
        "DIAGONAL_SIDE_PREGRASP_LATERAL_" + std::to_string(lateral_offset) +
        "_TILT_" + std::to_string(side_tilt) + "_YAW_" + std::to_string(side_yaw);
      if (!PlanArmToPose(candidate_pregrasp, candidate_stage, candidate_pregrasp_plan)) {
        PublishDiagnostic(candidate_stage + ":PREGRASP_PLAN_RETURNED_FALSE");
        continue;
      }
      std::string rejection;
      if (!simulation_only_ && !RealTrajectoryWithinLimits(
          candidate_pregrasp_plan.trajectory_.joint_trajectory, rejection))
      {
        PublishDiagnostic(candidate_stage + ":REAL_LIMIT_REJECTED:" + rejection);
        RCLCPP_WARN(
          get_logger(), "%s rejected before adapter output: %s.",
          candidate_stage.c_str(), rejection.c_str());
        continue;
      }
      geometry_msgs::msg::PoseStamped candidate_grasp;
      if (!BuildDiagonalSidePointGrasp(
          diagonal_grasp_standoff_m_, diagonal_grasp_lift_m_, 0.0, candidate_grasp,
          &candidate_orientation))
      {
        continue;
      }
      auto predicted_pregrasp_state = StateAtTrajectoryEnd(
        candidate_pregrasp_plan.trajectory_.joint_trajectory,
        candidate_stage + "_APPROACH_START");
      if (!predicted_pregrasp_state) {
        continue;
      }
      moveit_msgs::msg::RobotTrajectory candidate_approach_plan;
      const std::string approach_stage = candidate_stage + "_APPROACH";
      if (!PlanArmCartesianFromState(
          candidate_grasp, approach_stage, predicted_pregrasp_state,
          candidate_approach_plan))
      {
        continue;
      }
      if (!simulation_only_ && !RealTrajectoryWithinLimits(
          candidate_approach_plan.joint_trajectory, rejection))
      {
        PublishDiagnostic(approach_stage + ":REAL_LIMIT_REJECTED:" + rejection);
        RCLCPP_WARN(
          get_logger(), "%s rejected before adapter output: %s.",
          approach_stage.c_str(), rejection.c_str());
        continue;
      }
      pregrasp_target = candidate_pregrasp;
      pregrasp_plan = std::move(candidate_pregrasp_plan);
      approach_plan = std::move(candidate_approach_plan);
      plan_found = true;
      break;
        }
      }
    }
    if (!plan_found || cancel_requested_) {
      Fail("DIAGONAL_SIDE_PREGRASP_PLAN_FAILED");
      return;
    }
    const bool pregrasp_executed = simulation_only_ ?
      static_cast<bool>(arm_->execute(pregrasp_plan)) :
      ExecuteArmTrajectory(pregrasp_plan.trajectory_.joint_trajectory);
    if (!pregrasp_executed || cancel_requested_) {
      Fail("DIAGONAL_SIDE_PREGRASP_EXECUTION_FAILED");
      return;
    }
    PublishDiagnostic("DIAGONAL_SIDE_PREGRASP_TRAJECTORY_ACCEPTED");
    PublishState("DIAGONAL_SIDE_PREGRASP_REACHED");

    PublishState("DIAGONAL_SIDE_APPROACH_EXECUTING");
    const bool approach_executed = simulation_only_ ?
      static_cast<bool>(arm_->execute(approach_plan)) :
      ExecuteArmTrajectory(approach_plan.joint_trajectory);
    if (!approach_executed || cancel_requested_) {
      Fail("DIAGONAL_SIDE_APPROACH_FAILED");
      return;
    }
    PublishDiagnostic("DIAGONAL_SIDE_APPROACH_TRAJECTORY_ACCEPTED");
    FinishGraspAndLift(pregrasp_target);
  }

  bool BuildDiagonalSidePointGrasp(
    double camera_standoff_m, double vertical_clearance_m,
    double lateral_offset_m, geometry_msgs::msg::PoseStamped & grasp_target,
    const geometry_msgs::msg::Quaternion * requested_orientation = nullptr)
  {
    geometry_msgs::msg::PointStamped object_world;
    if (!PredictedTargetInReference(object_world)) {
      RCLCPP_ERROR(get_logger(), "Locked base-frame target is unavailable for side grasp.");
      return false;
    }
    double object_size_m = 0.0;
    {
      std::lock_guard<std::mutex> lock(target_mutex_);
      if (adaptive_size_enabled_ && target_model_locked_) {
        object_size_m = locked_object_size_m_;
      } else if (adaptive_size_enabled_) {
        const double size_age_s = std::chrono::duration<double>(
          std::chrono::steady_clock::now() - target_size_received_time_).count();
        const double width_m = std::max(target_size_.vector.x, target_size_.vector.y);
        if (target_size_received_time_ == std::chrono::steady_clock::time_point{} ||
          size_age_s > target_timeout_s_ || !std::isfinite(width_m) ||
          width_m < min_object_size_m_ || width_m > max_object_size_m_)
        {
          RCLCPP_ERROR(
            get_logger(),
            "Adaptive cube size is missing, stale, or outside the safe range "
            "[%.3f, %.3f] m.", min_object_size_m_, max_object_size_m_);
          return false;
        }
        object_size_m = width_m;
      }
    }

    const double size_margin = adaptive_size_enabled_ ? object_size_m * 0.5 : 0.0;
    const double effective_standoff = camera_standoff_m + size_margin;
    const double effective_clearance = vertical_clearance_m + size_margin;

    try {
      const auto world_from_camera = tf_buffer_->lookupTransform(
        lift_reference_frame_, camera_optical_frame_, tf2::TimePointZero);
      tf2::Quaternion camera_orientation;
      tf2::fromMsg(world_from_camera.transform.rotation, camera_orientation);
      tf2::Vector3 camera_forward = tf2::quatRotate(
        camera_orientation, tf2::Vector3(0.0, 0.0, 1.0));
      if (camera_forward.length2() < 1e-4) {
        RCLCPP_ERROR(get_logger(), "Camera optical axis is invalid for a diagonal side grasp.");
        return false;
      }
      camera_forward.normalize();
      tf2::Vector3 camera_left = tf2::quatRotate(
        camera_orientation, tf2::Vector3(-1.0, 0.0, 0.0));
      if (camera_left.length2() < 1e-4) {
        RCLCPP_ERROR(get_logger(), "Camera lateral axis is invalid for a diagonal side grasp.");
        return false;
      }
      camera_left.normalize();

      // The wrist camera and jaws share a forward direction.  Retreating along
      // -forward and adding world-Z clearance gives a reachable, slanted approach.
      tf2::Vector3 desired_camera_position(
        object_world.point.x - camera_forward.x() * effective_standoff,
        object_world.point.y - camera_forward.y() * effective_standoff,
        object_world.point.z - camera_forward.z() * effective_standoff +
        grasp_height_offset_m_ + effective_clearance);
      desired_camera_position += camera_left * lateral_offset_m;
      const auto current_gripper = CurrentPoseInFrame(lift_reference_frame_);
      const tf2::Vector3 current_gripper_position(
        current_gripper.pose.position.x, current_gripper.pose.position.y,
        current_gripper.pose.position.z);
      tf2::Quaternion current_gripper_orientation;
      tf2::fromMsg(current_gripper.pose.orientation, current_gripper_orientation);
      const tf2::Vector3 current_camera_position(
        world_from_camera.transform.translation.x,
        world_from_camera.transform.translation.y,
        world_from_camera.transform.translation.z);
      const tf2::Vector3 camera_offset_gripper = tf2::quatRotate(
        current_gripper_orientation.inverse(), current_camera_position - current_gripper_position);
      const auto target_orientation = requested_orientation ?
        *requested_orientation : current_gripper.pose.orientation;
      tf2::Quaternion target_orientation_tf;
      tf2::fromMsg(target_orientation, target_orientation_tf);
      const tf2::Vector3 target_camera_offset_world = tf2::quatRotate(
        target_orientation_tf, camera_offset_gripper);
      const tf2::Vector3 desired_gripper_position =
        desired_camera_position - target_camera_offset_world;

      grasp_target.header.frame_id = lift_reference_frame_;
      grasp_target.header.stamp = now();
      grasp_target.pose.position.x = desired_gripper_position.x();
      grasp_target.pose.position.y = desired_gripper_position.y();
      grasp_target.pose.position.z = desired_gripper_position.z();
      grasp_target.pose.orientation = target_orientation;
      target_pose_publisher_->publish(grasp_target);
      RCLCPP_INFO(
        get_logger(),
        "Diagonal side grasp target: object=(%.3f, %.3f, %.3f), stand-off=%.3f m, "
        "vertical-clearance=%.3f m, lateral-offset=%.3f m; gripper_base=(%.3f, %.3f, %.3f).",
        object_world.point.x, object_world.point.y, object_world.point.z,
        effective_standoff, effective_clearance, lateral_offset_m,
        grasp_target.pose.position.x, grasp_target.pose.position.y, grasp_target.pose.position.z);
      return true;
    } catch (const tf2::TransformException & exception) {
      RCLCPP_ERROR(get_logger(), "Cannot construct diagonal side grasp target: %s", exception.what());
      return false;
    }
  }

  struct LockedRgbView
  {
    bool valid{false}, recovering{false};
    bool known_target_contour{false};
    bool measured_rgbd{false};
    double measured_color_range_m{0}, measured_size_m{0}, measured_min_size_m{0};
    visual_grasp::Box box{};
    near_depth::Calibration calibration{};
    int width{}, height{};
    std::int64_t stamp_ns{};
    Eigen::Vector3d target_reference{Eigen::Vector3d::Zero()};
    Eigen::Vector3d correction{Eigen::Vector3d::Zero()};
    Eigen::Vector3d camera_origin_reference{Eigen::Vector3d::Zero()};
    bool geometric_center_valid{false};
    center_observation::Snapshot geometric_center;
  };

  struct ReliableDepthModel
  {
    geometry_msgs::msg::PointStamped reference;
    LockedRgbView view;
    rgbd_observation::Snapshot quality;
  };

  // A rejected history-repair observation must not advance the live motion
  // model. Reuse the SAME observation checks against these worker-local copies,
  // rather than rolling back shared state or copying the observation algorithm.
  struct CoarseObservationDraft
  {
    geometry_msgs::msg::PointStamped locked_target_reference_;
    near_depth::Seed near_seed_;
    int near_rgb_association_bad_frames_seen_{};
    int64_t near_last_bad_association_stamp_ns_{}, near_seed_stamp_ns_{}, near_seed_image_stamp_ns_{};
    int64_t near_last_image_stamp_ns_{};
    tf2::Vector3 near_last_camera_origin_;
    double near_camera_travel_m_{};
    bool near_last_mode_predicted_{}, near_view_recovery_{};
    bool near_observation_timing_unavailable_{}, near_observation_feedback_unavailable_{};
    visual_grasp::Box near_last_visible_rgb_box_;
    LockedRgbView near_last_full_rgb_view_;
    std::vector<ReliableDepthModel> reliable_depth_models_;
  };

  CoarseObservationDraft DraftCoarseObservation()
  {
    CoarseObservationDraft draft;
    std::lock_guard<std::mutex> lock(target_mutex_);
    draft.locked_target_reference_ = locked_target_reference_;
    draft.near_seed_ = near_seed_;
    draft.near_rgb_association_bad_frames_seen_ = near_rgb_association_bad_frames_seen_;
    draft.near_last_bad_association_stamp_ns_ = near_last_bad_association_stamp_ns_;
    draft.near_seed_stamp_ns_ = near_seed_stamp_ns_;
    draft.near_seed_image_stamp_ns_ = near_seed_image_stamp_ns_;
    draft.near_last_image_stamp_ns_ = near_last_image_stamp_ns_;
    draft.near_last_camera_origin_ = near_last_camera_origin_;
    draft.near_camera_travel_m_ = near_camera_travel_m_;
    draft.near_last_mode_predicted_ = near_last_mode_predicted_;
    draft.near_view_recovery_ = near_view_recovery_;
    draft.near_last_visible_rgb_box_ = near_last_visible_rgb_box_;
    draft.near_last_full_rgb_view_ = near_last_full_rgb_view_;
    draft.reliable_depth_models_ = reliable_depth_models_;
    return draft;
  }

  bool ReliableDepthCentersConsistent() const
  {
    if (reliable_depth_models_.size() != 3) {return false;}
    std::array<geometry_msgs::msg::Point, 3> centers;
    std::int64_t previous = 0;
    for (std::size_t i = 0; i < centers.size(); ++i) {
      const auto & model = reliable_depth_models_[i];
      if (!model.quality.qualified || model.reference.header.frame_id != lift_reference_frame_ ||
        model.view.stamp_ns <= previous ||
        (geometric_center_grasp_enabled_ && (!model.view.geometric_center_valid ||
        model.view.geometric_center.source.header.frame_id != lift_reference_frame_ ||
        rclcpp::Time(model.view.geometric_center.source.header.stamp).nanoseconds() != model.view.stamp_ns)))
      {return false;}
      previous = model.view.stamp_ns;
      centers[i] = geometric_center_grasp_enabled_ ? model.view.geometric_center.center : model.reference.point;
    }
    return rgbd_observation::ConsistentCenters(centers, grasp_landing_tolerance_m_);
  }

  struct PendingFrozenReply {
    rclcpp::Service<std_srvs::srv::Trigger>::SharedPtr service;
    std::shared_ptr<rmw_request_id_t> header;
    std_srvs::srv::Trigger::Response::SharedPtr response;
    startup::DeferredStartReply reply;
    PendingFrozenReply(const rclcpp::Service<std_srvs::srv::Trigger>::SharedPtr & s,
      const std::shared_ptr<rmw_request_id_t> & h,const std_srvs::srv::Trigger::Response::SharedPtr & r,
      std::chrono::steady_clock::time_point deadline):service(s),header(h),response(r),reply(r->success,deadline) {}
  };

  bool FreshFrozenResumeFeedback()
  {
    std::lock_guard<std::mutex> lock(feedback_mutex_);
    const auto current=std::chrono::steady_clock::now();
    const auto fresh=[&](const sensor_msgs::msg::JointState & q,const auto & received) {
        const double age=(now()-rclcpp::Time(q.header.stamp,get_clock()->get_clock_type())).seconds();
        return received!=std::chrono::steady_clock::time_point{} && age>=0 && age<=target_timeout_s_ &&
          std::chrono::duration<double>(current-received).count()<=target_timeout_s_;};
    if (!fresh(latest_joint_state_,joint_state_received_time_) ||
      !fresh(latest_gripper_feedback_,gripper_feedback_received_time_)) {return false;}
    for (int i=1;i<=6;++i) {
      if (!std::isfinite(JointPosition(latest_joint_state_,"joint"+std::to_string(i)))) {return false;}
    }
    const double opening=JointPosition(latest_gripper_feedback_,"gripper");
    return near_depth::PlausibleOpening(opening) &&
      std::abs(opening-double(gripper_open_value_)/1000000.0)<=gripper_position_tolerance_m_;
  }

  bool FrozenResumePermitValid()
  {
    return frozen_checkpoint::Permit(checkpoint_permit_,checkpoint_session_,checkpoint_input_,checkpoint_veto_,
      std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
  }

  bool FrozenResumeRequestReady(bool pending=false)
  {
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      if (worker_active_ || cancel_requested_ || (!pending && checkpoint_resume_consumed_) ||
        (!last_visual_state_.empty() && last_visual_state_!="IDLE")) {return false;}
    }
    if (!configuration_ok_ || !real_grasp_enabled_ || simulation_only_ || p4_open_loop_enabled_ ||
      checkpoint_output_.empty() || !target_directed_grasp_enabled_ || !top_down_grasp_enabled_ ||
      candidate_grasp_enabled_ || depth_only_target_enabled_ || visual_microsteps_enabled_ ||
      !fresh_jaw_capture_required_ || !CenterReferenceFrameSupported() ||
      !geometric_center_grasp_enabled_ || !automatic_rgb_approach_enabled_ || !CenterReferenceReady() ||
      !arm_ || !planning_scene_ || !FrozenResumePermitValid() || !FreshFrozenResumeFeedback()) {return false;}
    frozen_checkpoint::Model model;
    return frozen_checkpoint::Load(checkpoint_input_,checkpoint_session_,checkpoint_geometry_,model) &&
      FrozenModelMatchesConfiguration(model,checkpoint_session_,checkpoint_geometry_);
  }

  startup::ReplyStatus SendFrozenResumeReply(
    const rclcpp::Service<std_srvs::srv::Trigger>::SharedPtr & service,
    const std::shared_ptr<rmw_request_id_t> & header,
    const std_srvs::srv::Trigger::Response::SharedPtr & response)
  {
    rcl_ret_t code=RCL_RET_OK;const char * detail="";
    const auto result=startup::SendCheckedStartResponse(service->get_service_handle().get(),*header,response.get(),code,detail);
    if (result!=startup::ReplyStatus::SENT) {
      RCLCPP_WARN(get_logger(),"FROZEN_RESUME_REPLY_NOT_SENT code=%d detail=%s",int(code),detail);rcl_reset_error();
    }
    return result;
  }

  void PollFrozenResumeReply()
  {
    const auto pending=pending_frozen_reply_;if (!pending) {return;}
    const auto state=pending->reply.Poll([](){return std::chrono::steady_clock::now();},
      [this](){return FrozenResumeRequestReady(true);},
      [&](){return SendFrozenResumeReply(pending->service,pending->header,pending->response);},
      [this]() {
        {std::lock_guard<std::mutex> lock(state_mutex_);
          checkpoint_resume_requested_=true;grasp_requested_=true;prepared_=true;}
        StartWorker();
      },
      [this](){cancel_requested_=true;PublishDiagnostic("FROZEN_RESUME_ACK_FAILED_NO_WORKER");
        PublishState("FAULT_FROZEN_RESUME_ACK_FAILED");});
    if (state!=startup::ReplyProgress::PENDING) {pending_frozen_reply_.reset();}
  }

  void ResumeFrozenAndGrasp()
  {
    PublishState("FROZEN_MODEL_RESUME_CHECKING");
    frozen_checkpoint::Model model;
    if (cancel_requested_ || !FrozenResumePermitValid() || !FreshFrozenResumeFeedback() ||
      !frozen_checkpoint::Load(checkpoint_input_,checkpoint_session_,checkpoint_geometry_,model) ||
      (model.final_center_ready && !model.reviewed_allowance_ready) || !FreshMeasuredState("FROZEN_RESUME_START") ||
      !InstallFrozenModel(model,checkpoint_session_,checkpoint_geometry_))
    {Fail("FROZEN_RESUME_MODEL_OR_FEEDBACK_REJECTED");return;}
    checkpoint_resume_active_=model.reviewed_allowance_ready;
    checkpoint_resume_max_travel_m_=model.reviewed_max_travel_m;
    struct Scope {bool & flag;~Scope(){flag=false;}} scope{checkpoint_resume_active_};
    geometry_msgs::msg::PointStamped reference;rclcpp::Time stamp(0,0,get_clock()->get_clock_type());
    bool predicted=false;
    bool observed=false;
    {
      // Current RGB/TF can be checked before the remaining travel is reviewed.
      // This scope cannot publish arm output or authorize a jaw check.
      struct ReviewScope {bool & flag;~ReviewScope(){flag=false;}} review{frozen_travel_review_only_};
      frozen_travel_review_only_=true;
      observed=ObserveLockedTarget(reference,stamp,predicted,nullptr,nullptr,nullptr,nullptr,true);
    }
    if (!observed ||
      cancel_requested_ || !FreshFrozenResumeFeedback() || !StopServo())
    {Fail("FROZEN_RESUME_CURRENT_RGB_TF_REJECTED");return;}
    PublishDiagnostic("FROZEN_WORLD_CENTER_RESTORED_ORIGINAL_STAMP_NO_NEW_DEPTH_NO_OLD_TRAJECTORY");
    if (checkpoint_final_center_ready_ && FreshFaceInsideJaws()) {
      geometry_msgs::msg::PoseStamped retreat;
      if (!FrozenOriginalRetreat(retreat))
      {Fail("FROZEN_RESUME_ORIGINAL_RETREAT_MISSING_NO_CLOSE");return;}
      if (!ReviewFrozenRetreatBeforeClose(retreat))
      {Fail("FROZEN_RESUME_RETREAT_REVIEW_FAILED_NO_CLOSE");return;}
      FinishGraspAndLift(retreat);return;
    }
    // The ordinary target-directed method retains all original full planning,
    // bounded RGB correction, capture, gentle-close, lift and release gates.
    TargetDirectedPointGraspAndLift();
  }

  bool ReviewFrozenRetreatBeforeClose(const geometry_msgs::msg::PoseStamped & retreat)
  {
    // A short remaining descent no longer contains the original 24mm retreat
    // as its pregrasp waypoint. Review that complete lift separately BEFORE
    // closing, from fresh actual joints, with the original scene and limits.
    const auto state=FreshMeasuredState("FROZEN_RESUME_RETREAT_REVIEW");
    if (!state || cancel_requested_ || retreat.header.frame_id!=lift_reference_frame_) {return false;}
    moveit_msgs::msg::RobotTrajectory reviewed;std::string rejection;
    return PlanArmCartesianWaypointsFromState({retreat.pose},lift_reference_frame_,
      "FROZEN_RESUME_RETREAT_REVIEW",state,reviewed) &&
      RealTrajectoryWithinLimits(reviewed.joint_trajectory,rejection);
  }

  bool RetainOriginalRetreat(const geometry_msgs::msg::PoseStamped & candidate)
  {
    // A resume's pregrasp can be only a remaining-tail midpoint. Never replace
    // the original full approach's exit intent with that midpoint or +24mm.
    if (checkpoint_resume_active_) {
      geometry_msgs::msg::PoseStamped retained;
      return FrozenOriginalRetreat(retained);
    }
    const auto & p=candidate.pose;
    if (cancel_requested_ || candidate.header.frame_id!=lift_reference_frame_ ||
      lift_reference_frame_!="base_link" || !frozen_checkpoint::ValidRetreat(
        {{p.position.x,p.position.y,p.position.z},
         {p.orientation.x,p.orientation.y,p.orientation.z,p.orientation.w}})) {return false;}
    checkpoint_original_retreat_=candidate;
    checkpoint_original_retreat_.header.stamp={}; // Intent, not a fresh measurement.
    checkpoint_original_retreat_ready_=true;return true;
  }

  bool FrozenOriginalRetreat(geometry_msgs::msg::PoseStamped & destination) const
  {
    if (cancel_requested_ || !checkpoint_original_retreat_ready_ ||
      checkpoint_original_retreat_.header.frame_id!=lift_reference_frame_) {return false;}
    const auto & p=checkpoint_original_retreat_.pose;
    if (!frozen_checkpoint::ValidRetreat({{p.position.x,p.position.y,p.position.z},
      {p.orientation.x,p.orientation.y,p.orientation.z,p.orientation.w}})) {return false;}
    destination=checkpoint_original_retreat_;return true;
  }

  // Staged data-transfer helpers only. A restored model is NOT permission to
  // start a worker or move. The resume caller must still gate journal, real
  // feedback, current exact-image RGB/TF, planning scene and original jaw checks.
  frozen_checkpoint::Model ExportFrozenModel(
    const std::string & session,const std::string & geometry_sha256)
  {
    if (!checkpoint_model_committed_ || !LockedRgbContinuationReady())
    {throw std::invalid_argument("No committed frozen center");}
    frozen_checkpoint::Model m;m.session=session;m.geometry_sha256=geometry_sha256;
    m.final_center_ready=checkpoint_final_center_ready_;
    {
      std::lock_guard<std::mutex> lock(target_mutex_);
      m.cube=locked_center_;m.object_size=locked_object_size_m_;m.object_min_size=locked_object_min_size_m_;
    }
    m.calibration=near_last_full_rgb_view_.calibration;
    m.width=near_last_full_rgb_view_.width;m.height=near_last_full_rgb_view_.height;
    m.seed_box=near_seed_.box;m.seed_color_z=near_seed_.color_z;
    m.last_box=near_last_visible_rgb_box_;m.last_rgb_stamp_ns=near_last_image_stamp_ns_;
    m.camera_travel=near_camera_travel_m_;
    m.seed_camera_origin=checkpoint_seed_camera_origin_;
    m.last_camera_origin={near_last_camera_origin_.x(),near_last_camera_origin_.y(),near_last_camera_origin_.z()};
    m.reviewed_allowance_ready=near_path_allowance_ready_;m.reviewed_max_age_s=near_path_max_age_s_;
    m.reviewed_max_travel_m=near_path_max_travel_m_;m.reviewed_camera_travel_m=near_reviewed_camera_travel_m_;
    m.checked_camera_offset=near_checked_camera_offset_;
    m.original_retreat_ready=checkpoint_original_retreat_ready_;
    if(m.original_retreat_ready) {
      const auto & p=checkpoint_original_retreat_.pose;
      if(checkpoint_original_retreat_.header.frame_id!="base_link")
      {throw std::invalid_argument("Original retreat reference changed");}
      m.original_retreat={{p.position.x,p.position.y,p.position.z},
        {p.orientation.x,p.orientation.y,p.orientation.z,p.orientation.w}};
    }
    if (!frozen_checkpoint::Valid(m)) {throw std::invalid_argument("Incomplete frozen checkpoint");}
    return m;
  }

  bool PersistFrozenModel()
  {
    if (checkpoint_session_.empty() && checkpoint_output_.empty()) {return true;}
    if (checkpoint_session_.empty() || checkpoint_output_.empty() || checkpoint_geometry_.empty())
    {return false;}
    try {
      const auto model=ExportFrozenModel(checkpoint_session_,checkpoint_geometry_);
      const auto bytes=frozen_checkpoint::Encode(model);
      struct stat saved{};
      if (checkpoint_last_saved_path_==checkpoint_output_ && bytes==checkpoint_last_saved_payload_ &&
        ::lstat(checkpoint_output_.c_str(),&saved)==0 && frozen_checkpoint::PrivateFile(saved) &&
        std::size_t(saved.st_size)==bytes.size()) {return true;}
      if (!frozen_checkpoint::Save(checkpoint_output_,model)) {return false;}
      checkpoint_last_saved_path_=checkpoint_output_;checkpoint_last_saved_payload_=bytes;return true;
    } catch (const std::exception & error) {
      RCLCPP_ERROR(get_logger(),"Frozen checkpoint not committed: %s",error.what());return false;
    }
  }

  bool FrozenModelMatchesConfiguration(const frozen_checkpoint::Model & m,
    const std::string & session,const std::string & geometry_sha256)
  {
    if (!frozen_checkpoint::Valid(m) || m.session!=session || m.geometry_sha256!=geometry_sha256 ||
      !geometric_center_grasp_enabled_ || !automatic_rgb_approach_enabled_ ||
      !static_target_lock_ || !near_depth_rgb_tracking_enabled_ || p4_open_loop_enabled_ ||
      cancel_requested_ || !CenterReferenceReady() || lift_reference_frame_!="base_link") {return false;}
    {
      std::lock_guard<std::mutex> lock(visual_mutex_);
      const auto & a=near_calibration_;const auto & b=m.calibration;
      if (!near_calibration_ready_ || a.width!=b.width || a.height!=b.height ||
        a.fx!=b.fx || a.fy!=b.fy || a.cx!=b.cx || a.cy!=b.cy || a.mirror!=b.mirror ||
        a.rotation!=b.rotation || a.translation!=b.translation || a.distortion!=b.distortion)
      {return false;}
    }
    return true;
  }

  bool InstallFrozenModel(const frozen_checkpoint::Model & m,
    const std::string & session,const std::string & geometry_sha256)
  {
    if (!FrozenModelMatchesConfiguration(m,session,geometry_sha256)) {return false;}
    checkpoint_final_center_ready_=m.final_center_ready;
    guidance_near_models_.clear();guidance_last_center_attempt_stamp_=0;
    {
      std::lock_guard<std::mutex> lock(target_mutex_);
      locked_center_=m.cube;locked_center_valid_=true;
      locked_target_reference_.header=m.cube.source.header;
      locked_target_reference_.point=m.cube.source.point;
      locked_object_size_m_=m.object_size;locked_object_min_size_m_=m.object_min_size;
    }
    near_seed_={m.seed_box,m.seed_color_z,true};
    near_seed_stamp_ns_=near_seed_image_stamp_ns_=frozen_checkpoint::Stamp(m.cube.source.header.stamp);
    near_last_image_stamp_ns_=near_last_command_image_stamp_ns_=m.last_rgb_stamp_ns;
    near_last_visible_rgb_box_=m.last_box;
    near_last_camera_origin_=tf2::Vector3(m.last_camera_origin[0],m.last_camera_origin[1],m.last_camera_origin[2]);
    checkpoint_seed_camera_origin_=m.seed_camera_origin;near_camera_travel_m_=m.camera_travel;
    checkpoint_original_retreat_ready_=m.original_retreat_ready;
    checkpoint_original_retreat_={};
    if(m.original_retreat_ready) {
      checkpoint_original_retreat_.header.frame_id="base_link";
      auto & p=checkpoint_original_retreat_.pose;
      p.position.x=m.original_retreat.origin[0];p.position.y=m.original_retreat.origin[1];
      p.position.z=m.original_retreat.origin[2];
      p.orientation.x=m.original_retreat.orientation[0];p.orientation.y=m.original_retreat.orientation[1];
      p.orientation.z=m.original_retreat.orientation[2];p.orientation.w=m.original_retreat.orientation[3];
    }
    near_path_allowance_ready_=m.reviewed_allowance_ready;near_path_max_age_s_=m.reviewed_max_age_s;
    near_path_max_travel_m_=m.reviewed_max_travel_m;near_reviewed_camera_travel_m_=m.reviewed_camera_travel_m;
    near_checked_camera_offset_=m.checked_camera_offset;
    near_last_full_rgb_view_={};near_last_full_rgb_view_.valid=true;
    near_last_full_rgb_view_.known_target_contour=true;near_last_full_rgb_view_.box=m.last_box;
    near_last_full_rgb_view_.calibration=m.calibration;
    near_last_full_rgb_view_.width=m.width;near_last_full_rgb_view_.height=m.height;
    near_last_full_rgb_view_.stamp_ns=m.last_rgb_stamp_ns;
    near_last_full_rgb_view_.geometric_center=m.cube;near_last_full_rgb_view_.geometric_center_valid=true;
    near_last_full_rgb_view_.target_reference=Eigen::Vector3d(m.cube.source.point.x,m.cube.source.point.y,m.cube.source.point.z);
    near_last_full_rgb_view_.camera_origin_reference=Eigen::Vector3d(m.last_camera_origin[0],m.last_camera_origin[1],m.last_camera_origin[2]);
    checkpoint_model_committed_=true;
    target_model_locked_=true;terminal_target_frozen_=true;coarse_depth_tracking_=false;
    coarse_motion_in_progress_=false;coarse_localization_active_=false;near_depth_tracking_active_=true;
    return true;
  }

  bool LockedRgbContinuationReady() const
  {
    // Initial recognition/coarse depth still require their original shape gate.
    // After the deliberate world-model freeze this is the SAME known cube;
    // perspective changing its silhouette must not force re-identification.
    return geometric_center_grasp_enabled_ && automatic_rgb_approach_enabled_ &&
      near_depth_rgb_tracking_enabled_ && static_target_lock_ &&
      !p4_open_loop_enabled_ && target_model_locked_ && terminal_target_frozen_ &&
      !coarse_depth_tracking_ && locked_center_valid_ && near_seed_.valid &&
      near_last_full_rgb_view_.valid;
  }

  matched_observation::Sample ObservationWaitFeedbackStatus(
    std::vector<double> * actual = nullptr, int64_t * source_stamp_ns = nullptr)
  {
    std::lock_guard<std::mutex> lock(feedback_mutex_);
    const auto & q = latest_joint_state_;
    const auto stamp_ns = rclcpp::Time(q.header.stamp, get_clock()->get_clock_type()).nanoseconds();
    const double age = (now().nanoseconds()-stamp_ns)*1e-9;
    const bool received = joint_state_received_time_ != std::chrono::steady_clock::time_point{};
    const double receipt_age = std::chrono::duration<double>(
      std::chrono::steady_clock::now()-joint_state_received_time_).count();
    std::vector<double> positions;
    bool complete = stamp_ns > 0;
    for (int axis=1; axis<=6; ++axis) {
      positions.push_back(JointPosition(q, "joint"+std::to_string(axis)));
      complete = complete && std::isfinite(positions.back());
    }
    const auto status = matched_observation::FeedbackSample(
      received, age, receipt_age, complete, target_timeout_s_);
    if (status != matched_observation::Sample::READY) {
      RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 2000,
        "RGB_TF_WAIT_FEEDBACK_UNAVAILABLE stamp_ns=%ld source_age_s=%.6f receipt_age_s=%.6f "
        "fresh_limit_s=%.6f received=%d trajectory_active=%d pause_ack=%d NO_AGE_EXTENSION",
        stamp_ns, age, receipt_age, target_timeout_s_, received,
        real_trajectory_observation_active_, real_trajectory_paused_for_observation_);
      return status;
    }
    if (actual) {*actual=positions;}
    if (source_stamp_ns) {*source_stamp_ns=stamp_ns;}
    return status;
  }

  bool BeginMatchedObservationWait(bool wait_through_feedback_gaps = false)
  {
    const auto pause_started = std::chrono::steady_clock::now();
    const auto pause_rejected = [this, pause_started](const char * reason) {
        RCLCPP_ERROR(get_logger(), "RGB_TF_PAUSE_FAILED reason=%s elapsed_ms=%.3f",
          reason, std::chrono::duration<double, std::milli>(
            std::chrono::steady_clock::now()-pause_started).count());
        PublishDiagnostic(std::string("RGB_TF_PAUSE_FAILED:")+reason);
        return false;
      };
    // Also cancel the adapter's preceding completed/holding path before a
    // preflight wait. Merely not publishing a new plan does not stop its output.
    if (!real_trajectory_paused_for_observation_) {
      if (!adapter_observation_pause_client_->service_is_ready())
      {return pause_rejected("SERVICE_UNAVAILABLE");}
      const auto reply_deadline = pause_started +
        std::chrono::duration<double>(trajectory_feedback_timeout_s_);
      RCLCPP_INFO(get_logger(), "RGB_TF_PAUSE_REQUEST response_wait_budget_s=%.3f "
        "NO_NEW_TRAJECTORY_UNTIL_ACK", trajectory_feedback_timeout_s_);
      auto future = adapter_observation_pause_client_->async_send_request(
        std::make_shared<std_srvs::srv::Trigger::Request>());
      const auto reply_wait = matched_observation::AwaitPauseReply(
        [this]() {return rclcpp::ok() && !cancel_requested_;},
        [&future]() {return future.wait_for(std::chrono::milliseconds(20)) == std::future_status::ready;},
        [&]() {return !wait_through_feedback_gaps &&
          std::chrono::steady_clock::now() >= reply_deadline;},
        [this, pause_started]() {
          if (std::chrono::steady_clock::now()-pause_started >= std::chrono::milliseconds(600)) {
            RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 2000,
              "RGB_TF_PAUSE_AWAITING_ACK NO_NEW_TRAJECTORY NO_ASSUMED_HOLD NO_AGE_EXTENSION");
          }
        });
      if (reply_wait != matched_observation::ReplyWait::READY) {
        adapter_observation_pause_client_->remove_pending_request(future);
        if (reply_wait == matched_observation::ReplyWait::CANCELLED)
        {return pause_rejected("CANCELLED_OR_SHUTDOWN");}
        return pause_rejected("RESPONSE_WAIT_BUDGET_EXPIRED");
      }
      const auto response = future.get();
      if (!response || !response->success) {return pause_rejected("RESPONSE_REJECTED");}
      if (!matched_observation::ParsePauseTarget(response->message, observation_pause_target_))
      {return pause_rejected("INVALID_LAST_COMMAND_RECEIPT");}
      if (cancel_requested_ || !rclcpp::ok()) {return pause_rejected("CANCELLED_OR_SHUTDOWN");}
      RCLCPP_INFO(get_logger(), "RGB_TF_PAUSE_ACK elapsed_ms=%.3f message=%s",
        std::chrono::duration<double, std::milli>(
          std::chrono::steady_clock::now()-pause_started).count(), response->message.c_str());
      real_trajectory_paused_for_observation_ = true;
    }
    // Ack discards the old path. A timing gap can now wait WITHOUT output;
    // invalid feedback/cancellation still fail, and freshness is not relaxed.
    auto deadline = std::chrono::steady_clock::now() +
      std::chrono::duration<double>(trajectory_feedback_timeout_s_);
    auto previous_feedback_check = std::chrono::steady_clock::now();
    matched_observation::StationaryWindow stability;
    while (rclcpp::ok() && !cancel_requested_ &&
      (wait_through_feedback_gaps || std::chrono::steady_clock::now() < deadline)) {
      std::vector<double> actual;
      int64_t stamp_ns=0;
      const auto feedback = ObservationWaitFeedbackStatus(&actual, &stamp_ns);
      if (feedback == matched_observation::Sample::REJECTED)
      {return pause_rejected("INVALID_ACTUAL_FEEDBACK");}
      const auto feedback_checked = std::chrono::steady_clock::now();
      // This opt-in is used only after a settle-feedback gap. Keep the old
      // physical settling budget, but do not spend it while feedback is absent.
      // A pending pause request is NOT resent; source/receipt ages stay intact.
      if (wait_through_feedback_gaps &&
        feedback == matched_observation::Sample::FEEDBACK_UNAVAILABLE) {
        deadline += feedback_checked - previous_feedback_check;
        RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 2000,
          "SETTLE_WAIT_FRESH_FEEDBACK PAUSE_ACKNOWLEDGED NO_OUTPUT KEEP_TARGET_NO_AGE_EXTENSION");
      }
      previous_feedback_check = feedback_checked;
      if (wait_through_feedback_gaps &&
        feedback != matched_observation::Sample::FEEDBACK_UNAVAILABLE &&
        feedback_checked >= deadline) {break;}
      // Cancellation is not exact endpoint arrival. Keep command/actual
      // compatibility at the ORIGINAL trajectory landing tolerance, separately
      // from StationaryWindow's unchanged 0.002 rad / 0.5 s measured stability.
      // The cancelled path still cannot be replayed; recovery replans from
      // fresh actual state under the original path/collision/limit checks.
      if (feedback == matched_observation::Sample::FEEDBACK_UNAVAILABLE ||
        !matched_observation::PauseTargetReached(actual, observation_pause_target_,
          trajectory_feedback_tolerance_rad_))
      {stability.Reset();}
      else if (stability.Observe(actual, stamp_ns, std::chrono::duration<double>(
          std::chrono::steady_clock::now().time_since_epoch()).count()))
      {break;}
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (cancel_requested_ || !rclcpp::ok()) {return pause_rejected("CANCELLED_OR_SHUTDOWN");}
    if (std::chrono::steady_clock::now() >= deadline) {return pause_rejected("SETTLE_TIMEOUT");}
    RCLCPP_INFO(get_logger(), "RGB_TF_PAUSE_SETTLED original_landing_tolerance_rad=%.6f "
      "measured_stationary_tolerance_rad=0.002 measured_stationary_span_s=0.5 "
      "REPLAN_FROM_ACTUAL_NOT_OLD_ENDPOINT", trajectory_feedback_tolerance_rad_);
    PublishDiagnostic("RGB_TF_OLD_TRAJECTORY_CANCELLED_ACK_AND_SETTLED_NO_REPLAY");
    if (!matched_observation_waiting_) {
      {
        std::lock_guard<std::mutex> lock(published_state_mutex_);
        matched_observation_resume_state_ = last_published_state_;
      }
      matched_observation_waiting_ = true;
      PublishState("WAITING_FOR_MATCHED_RGB_TF");
      RCLCPP_INFO(get_logger(), "RGB_TF_WAIT_HOLD KEEP_TARGET_AND_STAGE NO_NEW_MOTION_OUTPUT");
    }
    return true;
  }

  bool ObserveLockedTarget(
    geometry_msgs::msg::PointStamped & reference, rclcpp::Time & image_time,
    bool & predicted, geometry_msgs::msg::PolygonStamped * observed_box = nullptr,
    sensor_msgs::msg::CameraInfo * observed_info = nullptr,
    near_depth::Calibration * observed_calibration = nullptr,
    LockedRgbView * observed_view = nullptr, bool allow_bounded_compensation = false,
    bool wait_for_matching = true)
  {
    const auto attempt = [&]() {
      const bool repair_history = geometric_center_grasp_enabled_ &&
        automatic_rgb_approach_enabled_ && quality_driven_depth_stage_enabled_ &&
        coarse_depth_tracking_ && !coarse_motion_in_progress_ && !terminal_target_frozen_ &&
        !simulation_only_ && !p4_open_loop_enabled_ &&
        reliable_depth_models_.size() == 3 && !ReliableDepthCentersConsistent();
      if (repair_history) {
        coarse_history_repair_waiting_ = true;
        coarse_handoff_evidence_.Reset();  // An inconsistent group cannot vote to freeze.
        const auto previous_source = reliable_depth_models_.back().view.stamp_ns;
        auto draft = DraftCoarseObservation();
        LockedRgbView candidate;
        const bool evaluated = ObserveLockedTargetOnce(reference, image_time, predicted,
          observed_box, observed_info, observed_calibration, &candidate,
          allow_bounded_compensation, &draft);
        near_observation_timing_unavailable_ = draft.near_observation_timing_unavailable_;
        near_observation_feedback_unavailable_ = draft.near_observation_feedback_unavailable_;
        const double age = (now()-image_time).seconds();
        if (evaluated && !cancel_requested_ && rclcpp::ok() && candidate.valid &&
          candidate.measured_rgbd && !candidate.recovering && candidate.geometric_center_valid &&
          !predicted && candidate.stamp_ns > previous_source && age >= 0 && age <= target_timeout_s_ &&
          ObservationWaitFeedbackStatus() == matched_observation::Sample::READY &&
          draft.reliable_depth_models_.size() == 3 &&
          draft.reliable_depth_models_.back().view.stamp_ns == candidate.stamp_ns)
        {
          // The complete original checks succeeded. Adopt ONLY the candidate
          // history, not this draft's reference/seed/travel or a motion plan.
          reliable_depth_models_ = std::move(draft.reliable_depth_models_);
          RCLCPP_INFO(get_logger(), "COARSE_CENTER_HISTORY_REPAIR stamp=%ld consistent=%d "
            "NEW_FULLY_CHECKED_CENTER_ONLY NO_LIVE_MOTION_MODEL_COMMIT",
            candidate.stamp_ns, ReliableDepthCentersConsistent());
        }
        return false;  // Re-enter the normal original path with a fresh observation.
      }
      const bool observed = ObserveLockedTargetOnce(reference, image_time, predicted, observed_box,
        observed_info, observed_calibration, observed_view, allow_bounded_compensation);
      if (observed) {coarse_history_repair_waiting_ = false;}
      return observed;
    };
    if (!wait_for_matching || !automatic_rgb_approach_enabled_ || simulation_only_ || p4_open_loop_enabled_ ||
      !near_depth_tracking_active_ || !allow_bounded_compensation) {return attempt();}
    return matched_observation::Wait(
      [this]() {return rclcpp::ok() && !cancel_requested_;},
      [&]() {
        const auto before = ObservationWaitFeedbackStatus();
        if (before != matched_observation::Sample::READY) {return before;}
        const bool observed = attempt();
        const auto after = ObservationWaitFeedbackStatus();
        if (after != matched_observation::Sample::READY) {return after;}
        if (observed) {return matched_observation::Sample::READY;}
        if (near_observation_feedback_unavailable_)
        {return matched_observation::Sample::FEEDBACK_UNAVAILABLE;}
        return near_observation_timing_unavailable_ ?
          matched_observation::Sample::TIMING_UNAVAILABLE : matched_observation::Sample::REJECTED;
      },
      [this]() {return BeginMatchedObservationWait();},
      [this]() {
        RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 2000,
          "RGB_TF_WAIT_NEXT_FRESH_PAIR SAME_TARGET_NO_AGE_EXTENSION_NO_MOTION");
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      },
      [this](bool waited) {
        if (waited || matched_observation_waiting_) {
          ++matched_observation_generation_;
          matched_observation_waiting_ = false;
          PublishState(matched_observation_resume_state_);
          RCLCPP_INFO(get_logger(),
            "RGB_TF_WAIT_RECOVERED generation=%zu FRESH_PAIR_REPLAN_FROM_ACTUAL_NO_OLD_PATH",
            matched_observation_generation_);
        }
      });
  }

  bool ObserveLockedTargetOnce(
    geometry_msgs::msg::PointStamped & reference, rclcpp::Time & image_time,
    bool & predicted,
    geometry_msgs::msg::PolygonStamped * observed_box = nullptr,
    sensor_msgs::msg::CameraInfo * observed_info = nullptr,
    near_depth::Calibration * observed_calibration = nullptr,
    LockedRgbView * observed_view = nullptr, bool allow_bounded_compensation = false,
    CoarseObservationDraft * draft = nullptr)
  {
    auto & locked_target_reference_ = draft ? draft->locked_target_reference_ : this->locked_target_reference_;
    auto & near_seed_ = draft ? draft->near_seed_ : this->near_seed_;
    auto & near_rgb_association_bad_frames_seen_ = draft ? draft->near_rgb_association_bad_frames_seen_ : this->near_rgb_association_bad_frames_seen_;
    auto & near_last_bad_association_stamp_ns_ = draft ? draft->near_last_bad_association_stamp_ns_ : this->near_last_bad_association_stamp_ns_;
    auto & near_seed_stamp_ns_ = draft ? draft->near_seed_stamp_ns_ : this->near_seed_stamp_ns_;
    auto & near_seed_image_stamp_ns_ = draft ? draft->near_seed_image_stamp_ns_ : this->near_seed_image_stamp_ns_;
    auto & near_last_image_stamp_ns_ = draft ? draft->near_last_image_stamp_ns_ : this->near_last_image_stamp_ns_;
    auto & near_last_camera_origin_ = draft ? draft->near_last_camera_origin_ : this->near_last_camera_origin_;
    auto & near_camera_travel_m_ = draft ? draft->near_camera_travel_m_ : this->near_camera_travel_m_;
    auto & near_last_mode_predicted_ = draft ? draft->near_last_mode_predicted_ : this->near_last_mode_predicted_;
    auto & near_view_recovery_ = draft ? draft->near_view_recovery_ : this->near_view_recovery_;
    auto & near_last_visible_rgb_box_ = draft ? draft->near_last_visible_rgb_box_ : this->near_last_visible_rgb_box_;
    auto & near_last_full_rgb_view_ = draft ? draft->near_last_full_rgb_view_ : this->near_last_full_rgb_view_;
    auto & reliable_depth_models_ = draft ? draft->reliable_depth_models_ : this->reliable_depth_models_;
    auto & near_observation_timing_unavailable_ = draft ? draft->near_observation_timing_unavailable_ : this->near_observation_timing_unavailable_;
    auto & near_observation_feedback_unavailable_ = draft ? draft->near_observation_feedback_unavailable_ : this->near_observation_feedback_unavailable_;
    near_observation_timing_unavailable_ = false;
    near_observation_feedback_unavailable_ = false;
    predicted = false;
    if (!near_depth_rgb_tracking_enabled_ || !static_target_lock_ ||
      !target_model_locked_ || depth_only_target_enabled_) {return false;}
    geometry_msgs::msg::PolygonStamped message;
    sensor_msgs::msg::CameraInfo info;
    near_depth::Calibration calibration;
    bool recovering = false;
    bool known_target_contour = false;
    std::chrono::steady_clock::time_point received;
    {
      std::lock_guard<std::mutex> lock(visual_mutex_);
      if (!near_calibration_ready_) {
        RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 2000,
          "NEAR_RGB_REJECTED:DETECTOR_CALIBRATION_NOT_READY");return false;
      }
      message = qualified_box_message_; info = raw_image_info_;
      received = qualified_box_received_; calibration = near_calibration_;
      if (LockedRgbContinuationReady() && raw_box_valid_ &&
        (message.polygon.points.empty() ||
        rclcpp::Time(message.header.stamp).nanoseconds() != raw_box_stamp_ns_))
      {
        message.header = info.header;
        message.header.stamp = rclcpp::Time(raw_box_stamp_ns_);
        message.polygon.points.clear();
        for (const auto & xy : {std::pair<double, double>{raw_box_.left, raw_box_.top},
          {raw_box_.right, raw_box_.top}, {raw_box_.right, raw_box_.bottom},
          {raw_box_.left, raw_box_.bottom}})
        {
          geometry_msgs::msg::Point32 point;
          point.x = xy.first; point.y = xy.second; message.polygon.points.push_back(point);
        }
        received = raw_box_received_;
        known_target_contour = true;
        recovering = near_depth::Cropped(raw_box_, info.width, info.height);
      }
      // A clipped raw contour may recover an ALREADY qualified identity. Never
      // bootstrap from it or use its truncated centre as depth. Closure still
      // needs the same-image capture reference and the original 3-D jaw check.
      if (!known_target_contour && message.polygon.points.empty() && near_seed_.valid &&
        near_last_full_rgb_view_.valid && raw_box_valid_ &&
        near_depth::Cropped(raw_box_, info.width, info.height) &&
        visual_grasp::Associated(near_last_visible_rgb_box_, raw_box_))
      {
        message.header = info.header;
        message.header.stamp = rclcpp::Time(raw_box_stamp_ns_);
        for (const auto & xy : {std::pair<double, double>{raw_box_.left, raw_box_.top},
          {raw_box_.right, raw_box_.top}, {raw_box_.right, raw_box_.bottom},
          {raw_box_.left, raw_box_.bottom}})
        {
          geometry_msgs::msg::Point32 point;
          point.x = xy.first; point.y = xy.second; message.polygon.points.push_back(point);
        }
        received = raw_box_received_; recovering = true;
      }
      if (observed_box) {*observed_box = message;}
      if (observed_info) {*observed_info = info;}
      if (observed_calibration) {*observed_calibration = calibration;}
    }
    auto steady = std::chrono::steady_clock::now();
    const auto reject = [&](const char * reason) {
        near_observation_rejection_reason_ = reason;
        near_observation_feedback_unavailable_ = std::strcmp(reason,"STALE_ACTUAL_FEEDBACK") == 0;
        near_observation_timing_unavailable_ = std::strcmp(reason,"STALE_RGB") == 0 ||
          std::strcmp(reason,"EXACT_IMAGE_TF_UNAVAILABLE") == 0;
        RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 2000, "NEAR_RGB_REJECTED:%s", reason);
        return false;
      };
    if (message.polygon.points.size() != 4 || received == std::chrono::steady_clock::time_point{} ||
      info.width <= 1 || info.height <= 1 || info.header.frame_id != message.header.frame_id)
    {return reject("COLOR_SHAPE_UNAVAILABLE");}
    image_time = rclcpp::Time(message.header.stamp, get_clock()->get_clock_type());
    double image_age = (now() - image_time).seconds();
    double receipt_age = std::chrono::duration<double>(steady - received).count();
    if (image_time.nanoseconds() <= 0 || image_age < 0 || image_age > target_timeout_s_ ||
      receipt_age > target_timeout_s_) {
      // Evidence on failure, not a freshness extension or a synthesized box.
      int64_t raw_stamp = 0, qualified_stamp = 0, info_stamp = 0;
      bool raw_valid = false;
      std::size_t qualified_points = 0;
      {
        std::lock_guard<std::mutex> lock(visual_mutex_);
        raw_stamp = raw_box_stamp_ns_; raw_valid = raw_box_valid_;
        qualified_stamp = rclcpp::Time(qualified_box_message_.header.stamp).nanoseconds();
        qualified_points = qualified_box_message_.polygon.points.size();
        info_stamp = rclcpp::Time(raw_image_info_.header.stamp).nanoseconds();
      }
      RCLCPP_WARN(get_logger(),
        "RGB_FRESHNESS_REJECT selected_stamp=%ld image_age_s=%.6f receipt_age_s=%.6f "
        "raw_stamp=%ld raw_valid=%d qualified_stamp=%ld qualified_points=%zu info_stamp=%ld",
        image_time.nanoseconds(), image_age, receipt_age, raw_stamp, raw_valid,
        qualified_stamp, qualified_points, info_stamp);
      return reject("STALE_RGB");
    }
    if (image_time.nanoseconds() < near_last_image_stamp_ns_) {
      return reject("OUT_OF_ORDER_RGB");
    }
    const auto & p = message.polygon.points;
    const visual_grasp::Box box{p[0].x, p[0].y, p[2].x, p[2].y};
    if (!visual_grasp::Valid(box)) {return reject("COLOR_SHAPE_UNAVAILABLE");}
    const bool identity_continuous = !near_seed_.valid ||
      visual_grasp::Associated(near_last_visible_rgb_box_, box, .12 + 1e-6);
    if (allow_bounded_compensation && !identity_continuous) {
      return reject("LOCKED_RGB_IDENTITY_JUMP");
    }
    // /joint_states contains physical feedback, not the planned endpoint.
    const auto feedback_fresh = [&]() {
      std::lock_guard<std::mutex> lock(feedback_mutex_);
      const auto & q = latest_joint_state_;
      const auto current = std::chrono::steady_clock::now();
      const double q_age = (now() - rclcpp::Time(q.header.stamp, get_clock()->get_clock_type())).seconds();
      if (joint_state_received_time_ == std::chrono::steady_clock::time_point{} ||
        std::chrono::duration<double>(current - joint_state_received_time_).count() > target_timeout_s_ ||
        q_age < 0 || q_age > target_timeout_s_) {return reject("STALE_ACTUAL_FEEDBACK");}
      for (int axis = 1; axis <= 6; ++axis) {
        if (!std::isfinite(JointPosition(q, "joint" + std::to_string(axis)))) {
          return reject("INCOMPLETE_ACTUAL_FEEDBACK");
        }
      }
      return true;
    };
    if (!feedback_fresh()) {return false;}
    // Planning/output monitoring of an accepted coarse microstep uses THAT
    // step's fixed model. Only the next settled step consumes new RGB-D/centre.
    // Live RGB identity, exact image-time TF, feedback and prediction bounds
    // below still apply; this cannot bootstrap a missing measured seed.
    const bool monitor_coarse_step_model = geometric_center_grasp_enabled_ &&
      automatic_rgb_approach_enabled_ && quality_driven_depth_stage_enabled_ &&
      coarse_depth_tracking_ && coarse_motion_in_progress_;
    if (monitor_coarse_step_model && (cancel_requested_ || !rclcpp::ok())) {return false;}
    const auto coarse_quality_declined = [&](const rgbd_observation::Snapshot & quality) {
        if (!coarse_depth_tracking_ || coarse_motion_in_progress_ ||
          !quality_driven_depth_stage_enabled_) {return false;}
        std::vector<rgbd_observation::Snapshot> history;
        for (const auto & model : reliable_depth_models_) {history.push_back(model.quality);}
        return rgbd_observation::Declined(quality, history);
      };
    if (!monitor_coarse_step_model &&
      geometric_center_grasp_enabled_ && automatic_rgb_approach_enabled_ &&
      quality_driven_depth_stage_enabled_ && !terminal_target_frozen_ && !recovering &&
      allow_bounded_compensation)
    {
      // Pin THIS RGB stamp across asynchronous RGB-D/centre callbacks. Never
      // select a newer box, donate an adjacent centre, or refresh its age here.
      const auto started = std::chrono::steady_clock::now();
      bool waited = false;
      for (;;) {
        const auto current = std::chrono::steady_clock::now();
        const double age = (now()-image_time).seconds();
        const double receipt_age_now = std::chrono::duration<double>(current-received).count();
        std::string missing;
        bool optional_center_unavailable = false;
        {
          std::lock_guard<std::mutex> lock(target_mutex_);
          const auto rgbd = rgbd_observations_.find(image_time.nanoseconds());
          if (rgbd == rgbd_observations_.end()) {missing = "RGBD_CACHE_MISSING";}
          else if (rgbd->second.first.qualified && (!coarse_quality_declined(rgbd->second.first) || draft) &&
            center_observations_.find(image_time.nanoseconds()) == center_observations_.end())
          {
            // The fitted center arrives after RGB-D. Rough localisation used
            // to skip this wait and repeatedly miss otherwise valid centers,
            // leaving no reliable world model when close-range depth declined.
            // Final/collecting stages remain strict. A rough-only fallback is
            // still allowed within the original, UNEXTENDED source-age budget.
            if (draft || !coarse_localization_active_ || collecting_terminal_center_ ||
              center_observation::OptionalPairWindowOpen(age, receipt_age_now, target_timeout_s_))
            {missing = "CENTER_CACHE_MISSING";}
            else {optional_center_unavailable = true;}
          }
          // A declined (even generically qualified) observation must reach
          // the original model handoff below, not wait for an unproducible
          // centre. Waiting cannot repair its measured support.
        }
        if (cancel_requested_ || !rclcpp::ok() || age < 0 || age > target_timeout_s_ ||
          receipt_age_now > target_timeout_s_ ||
          std::chrono::duration<double>(current-started).count() > target_timeout_s_)
        {
          RCLCPP_WARN(get_logger(),
            "AUTO1_CENTER_PAIR_REJECT image_stamp=%ld reason=%s pending=%s "
            "image_age_s=%.6f receipt_age_s=%.6f waited_s=%.6f",
            image_time.nanoseconds(), cancel_requested_ || !rclcpp::ok() ? "CANCELLED" :
            "PAIR_FRESHNESS_EXPIRED", missing.c_str(), age, receipt_age_now,
            std::chrono::duration<double>(current-started).count());
          return false;
        }
        if (!feedback_fresh()) {
          RCLCPP_WARN(get_logger(),
            "AUTO1_CENTER_PAIR_REJECT image_stamp=%ld reason=ACTUAL_FEEDBACK_UNAVAILABLE",
            image_time.nanoseconds());
          return false;
        }
        if (missing.empty()) {
          if (optional_center_unavailable) {
            RCLCPP_INFO(get_logger(),
              "AUTO1_COARSE_RGBD_ONLY_CENTER_NOT_READY image_stamp=%ld "
              "image_age_s=%.6f NO_FINAL_CENTER_NO_CLOSE", image_time.nanoseconds(), age);
          } else if (waited) {
            RCLCPP_INFO(get_logger(),
              "AUTO1_CENTER_PAIR_READY image_stamp=%ld waited_s=%.6f SAME_PINNED_IMAGE",
              image_time.nanoseconds(), std::chrono::duration<double>(current-started).count());
          }
          break;
        }
        if (!waited) {
          RCLCPP_INFO(get_logger(),
            "AUTO1_CENTER_PAIR_WAIT image_stamp=%ld reason=%s image_age_s=%.6f "
            "EXISTING_FRESHNESS_BUDGET_NO_OUTPUT",
            image_time.nanoseconds(), missing.c_str(), age);
          waited = true;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
    }
    // Waiting never renews a source/receipt stamp. Recompute elapsed ages for
    // the original downstream evidence checks, rather than using pre-wait ages.
    steady = std::chrono::steady_clock::now();
    image_age = (now()-image_time).seconds();
    receipt_age = std::chrono::duration<double>(steady-received).count();
    geometry_msgs::msg::PointStamped measured;
    geometry_msgs::msg::Vector3Stamped measured_size;
    rgbd_observation::Snapshot quality;
    bool quality_matched = false;
    bool measured_same_image = false;
    bool center_model_committed = false;
    {
      std::lock_guard<std::mutex> lock(target_mutex_);
      reference = locked_target_reference_;  // Immutable after the deliberate terminal commit.
      center_model_committed = locked_center_valid_;
      measured = target_point_camera_;
      measured_size = target_size_;
      const auto fresh = [&](const auto & t) {
          return t != std::chrono::steady_clock::time_point{} &&
                 std::chrono::duration<double>(steady - t).count() <= target_timeout_s_;
        };
      measured_same_image = !terminal_target_frozen_ && !recovering && target_valid_ && depth_valid_ && fresh(target_point_received_time_) &&
        fresh(target_valid_received_time_) && fresh(depth_valid_received_time_) &&
        fresh(target_size_received_time_) && measured.header.stamp == message.header.stamp &&
        target_size_.header.stamp == message.header.stamp;
      if (automatic_rgb_approach_enabled_ && quality_driven_depth_stage_enabled_ &&
        !terminal_target_frozen_) {
        // Never combine this frame's raw point with an adjacent frame's Bool.
        measured_same_image = false;
        const auto found = rgbd_observations_.find(image_time.nanoseconds());
        if (found != rgbd_observations_.end() && fresh(found->second.second)) {
          quality = found->second.first; quality_matched = true;
          measured_same_image = quality.qualified && !recovering;
          measured.header = quality.header; measured.point = quality.point;
          measured_size.header = quality.header; measured_size.vector = quality.size;
        }
      }
    }
    if (monitor_coarse_step_model) {measured_same_image = false;}
    if (!draft && quality_matched && coarse_depth_tracking_ && !coarse_motion_in_progress_ &&
      quality_driven_depth_stage_enabled_) {
      const bool declined = coarse_quality_declined(quality);
      const bool confirmed = coarse_handoff_evidence_.Observe(quality, declined,
        ReliableDepthCentersConsistent(), target_timeout_s_);
      if (declined) {
        if (!confirmed) {
          RCLCPP_INFO(get_logger(), "COARSE_RGBD_HANDOFF_PENDING stamp=%ld qualified=%d "
            "samples=%.0f coverage=%.6f span=%.6f centers_consistent=%d "
            "WAIT_NEW_QUALIFIED_FRAME_NO_FREEZE_NO_MOTION",
            image_time.nanoseconds(), quality.qualified, quality.samples, quality.coverage,
            quality.span, ReliableDepthCentersConsistent());
          return reject("COARSE_DEPTH_HANDOFF_UNCONFIRMED_WAIT_NEW_FRAME");
        }
        coarse_depth_quality_declined_ = true;
        RCLCPP_INFO(get_logger(), "COARSE_RGBD_QUALITY_HANDOFF stamp=%ld qualified=%d "
          "samples=%.0f coverage=%.6f span=%.6f KEEP_LAST_RELIABLE_WORLD_MODEL",
          image_time.nanoseconds(), quality.qualified, quality.samples, quality.coverage, quality.span);
        return reject("COARSE_DEPTH_QUALITY_DECLINED_USE_RELIABLE_MODEL");
      }
    }
    if (coarse_depth_tracking_ && !coarse_motion_in_progress_ &&
      (!measured_same_image || !identity_continuous)) {
      return reject("COARSE_APPROACH_WAITING_FOR_SAME_IMAGE_DEPTH");
    }
    try {
      // Exact image-time TF comes from actual feedback. Allow normal TF delivery
      // latency; do not use latest or the trajectory's planned terminal joints.
      const auto exact_transform = [&](const std::string & target, const std::string & source) {
          const auto started = std::chrono::steady_clock::now();
          const bool retry_allowed = automatic_rgb_approach_enabled_ && allow_bounded_compensation;
          for (unsigned attempt = 1; ; ++attempt) {
            try {
              auto transform = tf_buffer_->lookupTransform(target, source, image_time,
                rclcpp::Duration::from_seconds(attempt == 1 ? .3 : 0.0));
              if (attempt > 1) {
                RCLCPP_INFO(get_logger(),
                  "NEAR_RGB_EXACT_TF_RECOVERED target=%s source=%s image_stamp=%ld "
                  "attempt=%u elapsed_s=%.6f",
                  target.c_str(), source.c_str(), image_time.nanoseconds(), attempt,
                  std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count());
              }
              return transform;
            } catch (const tf2::TransformException & error) {
              RCLCPP_WARN(get_logger(),
                "NEAR_RGB_EXACT_TF_WAIT target=%s source=%s image_stamp=%ld "
                "attempt=%u image_age_s=%.6f elapsed_s=%.6f error=%s",
                target.c_str(), source.c_str(), image_time.nanoseconds(), attempt,
                (now()-image_time).seconds(),
                std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count(),
                error.what());
              const double age = (now()-image_time).seconds();
              const double received_age = std::chrono::duration<double>(
                std::chrono::steady_clock::now()-received).count();
              if (!retry_allowed || attempt >= 3 || age < 0 || age > target_timeout_s_ ||
                received_age > target_timeout_s_ || !feedback_fresh()) {throw;}
              PublishDiagnostic("NEAR_RGB_EXACT_TF_WAIT_RETRY_SAME_IMAGE");
              // Preserve this exact RGB/box/measurement snapshot. Two explicit
              // 50ms waits supplement the original 300ms lookup, never latest TF.
              std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
          }
        };
      const auto camera_from_reference = exact_transform(camera_optical_frame_, lift_reference_frame_);
      if ((now()-image_time).seconds() < 0 || (now()-image_time).seconds() > target_timeout_s_ ||
        std::chrono::duration<double>(std::chrono::steady_clock::now()-received).count() >
        target_timeout_s_) {return reject("STALE_RGB");}
      if (!feedback_fresh()) {return false;}
      center_observation::Snapshot measured_center;
      const bool need_measured_center = geometric_center_grasp_enabled_ &&
        measured_same_image && !terminal_target_frozen_;
      if (need_measured_center) {
        geometry_msgs::msg::PointStamped source_reference;
        const auto transform = exact_transform(lift_reference_frame_, measured.header.frame_id);
        tf2::doTransform(measured, source_reference, transform);
        std::lock_guard<std::mutex> lock(target_mutex_);
        std::string reason;
        if (!CenterForSurfaceLocked(source_reference, measured_center, &reason) &&
          !coarse_localization_active_) {
          RCLCPP_WARN(get_logger(),
            "AUTO1_CENTER_CHECK_REJECT image_stamp=%ld surface_stamp=%ld reason=%s "
            "surface_frame=%s measured_frame=%s image_age_s=%.6f",
            image_time.nanoseconds(), rclcpp::Time(source_reference.header.stamp).nanoseconds(),
            reason.c_str(), source_reference.header.frame_id.c_str(),
            measured.header.frame_id.c_str(), (now()-image_time).seconds());
          return reject("SAME_IMAGE_GEOMETRIC_CENTER_UNAVAILABLE");
        }
      }  // Resolve centre BEFORE any coarse lock/seed/history mutation.
      if (coarse_depth_tracking_ && !coarse_motion_in_progress_) {
        const double width = std::max(measured_size.vector.x, measured_size.vector.y);
        const double edge = std::min(measured_size.vector.x, measured_size.vector.y);
        if (!std::isfinite(width) || !std::isfinite(edge) || width < min_object_size_m_ ||
          width > max_object_size_m_ || edge < min_object_size_m_ ||
          width < locked_object_size_m_ * .5 || width > locked_object_size_m_ * 1.5) {
          return reject("COARSE_APPROACH_CUBE_SIZE_CHANGED");
        }
        const auto reference_from_measurement = exact_transform(lift_reference_frame_,
          measured.header.frame_id.empty() ? camera_optical_frame_ : measured.header.frame_id);
        tf2::doTransform(measured, reference, reference_from_measurement);
        if (!std::isfinite(reference.point.x) || !std::isfinite(reference.point.y) ||
          !std::isfinite(reference.point.z)) {return reject("INVALID_COARSE_RGBD_POINT");}
        // Only the depth-guided first stage refreshes the SAME continuous RGB identity.
        // The terminal commit below freezes one new target for all subsequent motion.
        std::lock_guard<std::mutex> lock(target_mutex_);
        locked_target_reference_ = reference;
      }
      geometry_msgs::msg::PointStamped camera;
      tf2::doTransform(reference, camera, camera_from_reference);
      near_depth::Projection projection;
      if (!near_depth::Project(calibration, {camera.point.x, camera.point.y, camera.point.z},
          info.width, info.height, projection, false)) {return reject("LOCKED_TARGET_OUT_OF_VIEW");}
      tf2::Transform camera_transform;
      tf2::fromMsg(camera_from_reference.transform, camera_transform);
      const auto camera_origin = camera_transform.inverse().getOrigin();
      std::array<double, 3> rgb_delta{};
      if (recovering) {
        // Propagate the last COMPLETE colour ray with exact ego-motion TF.
        // Its range remains a model estimate. Do not use the clipped centroid.
        const auto & cached = near_last_full_rgb_view_;
        const auto ray = camera_transform * tf2::Vector3(cached.target_reference.x(),
          cached.target_reference.y(), cached.target_reference.z());
        near_depth::Projection expected;
        if (!near_depth::Project(calibration, {ray.x(), ray.y(), ray.z()},
            info.width, info.height, expected, false)) {return reject("COLOR_SHAPE_UNAVAILABLE");}
        const double growth = near_seed_.color_z / expected.z;
        const double half_w = (near_seed_.box.right - near_seed_.box.left)*growth/2;
        const double half_h = (near_seed_.box.bottom - near_seed_.box.top)*growth/2;
        if (box.right < expected.x - half_w || box.left > expected.x + half_w ||
          box.bottom < expected.y - half_h || box.top > expected.y + half_h)
        {return reject("CLIPPED_RGB_IDENTITY_MISMATCH");}
        rgb_delta = {ray.x()-camera.point.x, ray.y()-camera.point.y, ray.z()-camera.point.z};
      } else if (automatic_rgb_approach_enabled_ && geometric_center_grasp_enabled_ &&
        terminal_target_frozen_ && center_model_committed &&
        !coarse_depth_tracking_ && !p4_open_loop_enabled_) {
        // Compare the same frozen cuboid's current-view RGB footprint, not
        // the historical measured surface ray with a changing silhouette.
        center_observation::Snapshot frozen;
        bool matching_model = false;
        {
          std::lock_guard<std::mutex> lock(target_mutex_);
          matching_model = locked_center_valid_ &&
            SameCenterSurface(reference, locked_center_.source);
          if (matching_model) {frozen = locked_center_;}
        }
        if (!matching_model) {return reject("FROZEN_RGB_CENTER_MODEL_MISMATCH");}
        const auto local = TransformCenter(frozen, camera_from_reference);
        std::array<std::array<double, 3>, 8> corners;
        for (std::size_t i = 0; i < corners.size(); ++i) {
          corners[i] = {local.corners[i].x, local.corners[i].y, local.corners[i].z};
        }
        near_depth::Projection expected;
        if (!near_depth::FrozenCuboidRgbResidual(calibration,
            {local.center.x, local.center.y, local.center.z}, corners, box,
            info.width, info.height, rgb_delta, &expected)) {
          return reject("FROZEN_RGB_CUBOID_PROJECTION_UNAVAILABLE");
        }
        RCLCPP_INFO(get_logger(), "FROZEN_RGB_CUBOID_REFERENCE image_stamp=%ld "
          "measurement_stamp=%ld model_uv=(%.9f,%.9f) observed_uv=(%.9f,%.9f) "
          "SAME_FROZEN_CENTER_AND_CORNERS_NOT_NEW_DEPTH",
          image_time.nanoseconds(), rclcpp::Time(frozen.source.header.stamp).nanoseconds(),
          expected.x, expected.y, (box.left+box.right)/2, (box.top+box.bottom)/2);
      } else if (!near_depth::RgbResidual(calibration,
          {camera.point.x, camera.point.y, camera.point.z}, box, info.width, info.height, rgb_delta))
      {return reject("INVALID_RGB_CORRECTION");}
      const auto delta = camera_transform.getBasis().transpose() *
        tf2::Vector3(rgb_delta[0], rgb_delta[1], rgb_delta[2]);
      const Eigen::Vector3d correction(delta.x(), delta.y(), delta.z());
      if (!allow_bounded_compensation && correction.norm() > visual_target_association_m_)
      {return reject("LOCKED_TARGET_RGB_MISMATCH");}
      if (measured_same_image) {
        geometry_msgs::msg::PointStamped observed_reference;
        const std::string frame = measured.header.frame_id.empty() ?
          camera_optical_frame_ : measured.header.frame_id;
        const auto reference_from_measurement = exact_transform(lift_reference_frame_, frame);
        if ((now()-image_time).seconds() < 0 || (now()-image_time).seconds() > target_timeout_s_ ||
          std::chrono::duration<double>(std::chrono::steady_clock::now()-received).count() >
          target_timeout_s_) {return reject("STALE_RGB");}
        if (!feedback_fresh()) {return false;}
        tf2::doTransform(measured, observed_reference, reference_from_measurement);
        const double association_distance = std::hypot(
          std::hypot(observed_reference.point.x - reference.point.x,
            observed_reference.point.y - reference.point.y),
          observed_reference.point.z - reference.point.z);
        if (association_distance > visual_target_association_m_) {
          if (allow_bounded_compensation && near_seed_.valid) {
            // A recovered near-range sample is not allowed to replace the
            // frozen object. Keep the same RGB identity and original model.
            measured_same_image = false;
            PublishDiagnostic("RECOVERED_DEPTH_OUTLIER_IGNORED_STATIC_RGB_LOCK_RETAINED");
          } else {
            if (image_time.nanoseconds() != near_last_bad_association_stamp_ns_) {
              ++near_rgb_association_bad_frames_seen_;
              near_last_bad_association_stamp_ns_ = image_time.nanoseconds();
            }
            RCLCPP_WARN(
              get_logger(),
              "NEAR_RGB_TARGET_ASSOCIATION distance=%.4f threshold=%.4f "
              "locked=(%.4f,%.4f,%.4f) measured=(%.4f,%.4f,%.4f) image_stamp=%.9f",
              association_distance, visual_target_association_m_,
              reference.point.x, reference.point.y, reference.point.z,
              observed_reference.point.x, observed_reference.point.y, observed_reference.point.z,
              image_time.seconds());
            if (near_rgb_association_bad_frames_seen_ < near_rgb_association_bad_frames_) {
              PublishDiagnostic(
                "NEAR_RGB_ASSOCIATION_TRANSIENT_TOLERATED count=" +
                std::to_string(near_rgb_association_bad_frames_seen_));
              return true;
            }
            return reject("MEASURED_TARGET_CHANGED");
          }
        }
        if (measured_same_image) {
          near_rgb_association_bad_frames_seen_ = 0;
          near_last_bad_association_stamp_ns_ = 0;
          geometry_msgs::msg::PointStamped measured_camera;
          tf2::doTransform(observed_reference, measured_camera, camera_from_reference);
          near_depth::Projection measured_projection;
          if (!near_depth::Project(calibration,
              {measured_camera.point.x, measured_camera.point.y, measured_camera.point.z},
              info.width, info.height, measured_projection))
          {return reject("INVALID_MEASURED_RGBD_SEED");}
          if (!near_seed_.valid || (coarse_depth_tracking_ && !coarse_motion_in_progress_)) {
            // Each depth-guided step starts from its fresh measured seed. Once
            // terminal-frozen, recovery only verifies the immutable seed and
            // never replenishes its age/travel allowance.
            near_seed_ = {box, projection.z, true};
            near_seed_image_stamp_ns_ = image_time.nanoseconds();
            near_seed_stamp_ns_ = rclcpp::Time(reference.header.stamp).nanoseconds();
            RCLCPP_INFO(get_logger(),
              "NEAR_RGB_SCALE_SEED image_stamp=%ld lock_stamp=%ld "
              "box=(%.12f,%.12f,%.12f,%.12f) color_z=%.12f",
              near_seed_image_stamp_ns_, near_seed_stamp_ns_, box.left, box.top,
              box.right, box.bottom, projection.z);
            near_last_camera_origin_ = camera_origin;
            near_last_image_stamp_ns_ = image_time.nanoseconds();
            near_camera_travel_m_ = 0;
          }
        }
      }
      if (!measured_same_image) {
        if (!near_seed_.valid) {return reject("NO_RELIABLE_RGBD_LOCK");}
        const double increment = image_time.nanoseconds() > near_last_image_stamp_ns_ ?
          (camera_origin - near_last_camera_origin_).length() : 0;
        near_depth::Evidence evidence{true, true, true, image_age, receipt_age,
          (now().nanoseconds() - near_seed_stamp_ns_) * 1e-9, near_camera_travel_m_ + increment};
        if (const auto reason = near_depth::PredictionRejection(near_seed_, evidence, box, projection,
            target_timeout_s_,
            near_path_allowance_ready_ ? near_path_max_age_s_ : near_depth_prediction_max_age_s_,
            frozen_travel_review_only_ && checkpoint_resume_active_ && terminal_target_frozen_ &&
              checkpoint_model_committed_ && !coarse_depth_tracking_ ?
              std::max(near_path_max_travel_m_,evidence.camera_travel_m) :
              (near_path_allowance_ready_ ? near_path_max_travel_m_ : near_depth_prediction_max_travel_m_),
            correction.norm(), visual_target_association_m_, recovering, info.width, info.height,
            allow_bounded_compensation, identity_continuous))
        {
          const bool scale_mismatch = std::string(reason) == "LOCKED_TARGET_SCALE_MISMATCH";
          const bool scale_advisory = scale_mismatch && automatic_rgb_approach_enabled_ &&
            allow_bounded_compensation && identity_continuous;
          if (scale_mismatch && (!scale_advisory ||
              image_time.nanoseconds() > near_last_image_stamp_ns_)) {
            // Keep the original scale evidence. During automatic approach a
            // continuous live RGB identity can still supply visual correction;
            // model scale alone must not abort it. Final capture stays strict.
            const double growth = near_seed_.color_z / projection.z;
            const double wr = (box.right-box.left) /
              (near_seed_.box.right-near_seed_.box.left) / growth;
            const double hr = (box.bottom-box.top) /
              (near_seed_.box.bottom-near_seed_.box.top) / growth;
            const bool wc = recovering &&
              (box.left <= 1./info.width || box.right >= 1-1./info.width);
            const bool hc = recovering &&
              (box.top <= 1./info.height || box.bottom >= 1-1./info.height);
            RCLCPP_WARN(get_logger(),
              "NEAR_RGB_SCALE_DETAIL image_stamp=%ld seed_image_stamp=%ld lock_stamp=%ld "
              "seed_box=(%.12f,%.12f,%.12f,%.12f) seed_color_z=%.12f "
              "box=(%.12f,%.12f,%.12f,%.12f) model_color_z=%.12f growth=%.12f "
              "width_ratio=%.12f height_ratio=%.12f width_clipped=%d height_clipped=%d "
              "recovery=%d image_size=(%u,%u) original_bounds=(0.65,1.5)",
              image_time.nanoseconds(), near_seed_image_stamp_ns_, near_seed_stamp_ns_,
              near_seed_.box.left, near_seed_.box.top, near_seed_.box.right,
              near_seed_.box.bottom, near_seed_.color_z, box.left, box.top, box.right,
              box.bottom, projection.z, growth, wr, hr, wc, hc, recovering,
              info.width, info.height);
            const auto & t = camera_from_reference.transform;
            RCLCPP_WARN(get_logger(),
              "NEAR_RGB_SCALE_GEOMETRY image_stamp=%ld tf_stamp=%ld tf_parent=%s "
              "tf_child=%s tf_xyz=(%.12f,%.12f,%.12f) tf_q=(%.12f,%.12f,%.12f,%.12f) "
              "locked_base=(%.12f,%.12f,%.12f) model_depth=(%.12f,%.12f,%.12f) "
              "raw_point_stamp=%ld raw_point_frame=%s raw_point=(%.12f,%.12f,%.12f) "
              "depth_used=%d raw_same_stamp=%d",
              image_time.nanoseconds(), rclcpp::Time(camera_from_reference.header.stamp).nanoseconds(),
              camera_from_reference.header.frame_id.c_str(), camera_from_reference.child_frame_id.c_str(),
              t.translation.x, t.translation.y, t.translation.z, t.rotation.x, t.rotation.y,
              t.rotation.z, t.rotation.w, reference.point.x, reference.point.y, reference.point.z,
              camera.point.x, camera.point.y, camera.point.z,
              rclcpp::Time(measured.header.stamp).nanoseconds(), measured.header.frame_id.c_str(),
              measured.point.x, measured.point.y, measured.point.z, measured_same_image,
              measured.header.stamp == message.header.stamp);
            {
              std::lock_guard<std::mutex> lock(feedback_mutex_);
              const auto & q = latest_joint_state_;
              RCLCPP_WARN(get_logger(),
                "NEAR_RGB_SCALE_LATEST_FEEDBACK_NOT_IMAGE_TIME_Q stamp=%ld "
                "q=(%.12f,%.12f,%.12f,%.12f,%.12f,%.12f)",
                rclcpp::Time(q.header.stamp).nanoseconds(), JointPosition(q, "joint1"),
                JointPosition(q, "joint2"), JointPosition(q, "joint3"),
                JointPosition(q, "joint4"), JointPosition(q, "joint5"), JointPosition(q, "joint6"));
            }
          }
          if (scale_advisory) {
            if (image_time.nanoseconds() > near_last_image_stamp_ns_) {
              PublishDiagnostic("NEAR_RGB_SCALE_ADVISORY_CONTINUE_VISUAL_CORRECTION");
              RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 2000,
                "NEAR_RGB_SCALE_ADVISORY_CONTINUE_VISUAL_CORRECTION: "
                "same live RGB identity retained; frozen target and final jaw check unchanged.");
            }
          } else {
            if (checkpoint_resume_active_ && !frozen_travel_review_only_ &&
              !real_trajectory_observation_active_ && terminal_target_frozen_ &&
              std::string(reason)=="PREDICTION_RANGE_EXHAUSTED" &&
              evidence.seed_age_s<=near_path_max_age_s_ &&
              evidence.camera_travel_m>near_path_max_travel_m_) {
              frozen_travel_review_requested_=true;
              PublishDiagnostic("FROZEN_OBSERVED_TRAVEL_REVIEW_REQUIRED_NO_OUTPUT");
            }
            return reject(reason);
          }
        }
        predicted = true;  // depth_valid is still false; old measurement stamp is retained.
      }
      // Account actual motion on distinct RGB frames in both modes. New
      // measured depth must not reset a frozen target's path consumption.
      if (image_time.nanoseconds() > near_last_image_stamp_ns_) {
        near_camera_travel_m_ += (camera_origin - near_last_camera_origin_).length();
        near_last_camera_origin_ = camera_origin;
        near_last_image_stamp_ns_ = image_time.nanoseconds();
      }
      if (predicted != near_last_mode_predicted_) {
        PublishDiagnostic(predicted ? "NEAR_RGB_LOCKED_3D_PREDICTION_NOT_MEASURED_DEPTH" :
          "NEAR_RGB_MEASURED_DEPTH_RESTORED_STATIC_TARGET_UNCHANGED");
        near_last_mode_predicted_ = predicted;
      }
      LockedRgbView view;
      view.valid = true; view.recovering = recovering; view.box = box;
      view.known_target_contour = known_target_contour;
      view.measured_rgbd = measured_same_image;
      if (need_measured_center && measured_center.source.header.stamp == measured.header.stamp &&
        !measured_center.source.header.frame_id.empty()) {
        view.geometric_center = measured_center;
        view.geometric_center_valid = true;
      }
      if (measured_same_image) {
        geometry_msgs::msg::PointStamped measured_camera;
        const auto reference_from_measurement = exact_transform(lift_reference_frame_,
          measured.header.frame_id.empty() ? camera_optical_frame_ : measured.header.frame_id);
        geometry_msgs::msg::PointStamped measured_reference;
        tf2::doTransform(measured, measured_reference, reference_from_measurement);
        tf2::doTransform(measured_reference, measured_camera, camera_from_reference);
        near_depth::Projection raw_projection;
        if (!near_depth::Project(calibration,
            {measured_camera.point.x, measured_camera.point.y, measured_camera.point.z},
            info.width, info.height, raw_projection, false)) {return reject("INVALID_MEASURED_RANGE");}
        view.measured_color_range_m = raw_projection.z;
        view.measured_size_m = std::max(measured_size.vector.x, measured_size.vector.y);
        view.measured_min_size_m = std::min(measured_size.vector.x, measured_size.vector.y);
      }
      view.calibration = calibration; view.width = info.width; view.height = info.height;
      view.stamp_ns = image_time.nanoseconds(); view.correction = correction;
      view.camera_origin_reference = Eigen::Vector3d(camera_origin.x(), camera_origin.y(), camera_origin.z());
      view.target_reference = Eigen::Vector3d(reference.point.x, reference.point.y,
        reference.point.z) + correction;
      near_view_recovery_ = recovering;
      near_last_visible_rgb_box_ = box;
      if (!recovering) {near_last_full_rgb_view_ = view;}
      if (coarse_depth_tracking_ && !coarse_motion_in_progress_ &&
        quality_driven_depth_stage_enabled_ && quality_matched && quality.qualified &&
        (!geometric_center_grasp_enabled_ || view.geometric_center_valid) &&
        view.measured_rgbd && (reliable_depth_models_.empty() ||
        view.stamp_ns > reliable_depth_models_.back().view.stamp_ns)) {
        reliable_depth_models_.push_back({reference, view, quality});
        if (reliable_depth_models_.size() > 3) {reliable_depth_models_.erase(reliable_depth_models_.begin());}
      }
      if (observed_view) {*observed_view = view;}
      if (!frozen_travel_review_only_ && checkpoint_model_committed_ && terminal_target_frozen_ && !coarse_depth_tracking_ && !PersistFrozenModel())
      {return reject("FROZEN_CHECKPOINT_NOT_COMMITTED");}
      return true;
    } catch (const tf2::TransformException & error) {
      RCLCPP_WARN(get_logger(), "NEAR_RGB_EXACT_TF_FAILED image_stamp=%ld error=%s",
        image_time.nanoseconds(), error.what());
      return reject("EXACT_IMAGE_TF_UNAVAILABLE");
    }
  }

  bool ReadVisualBox(visual_grasp::Box & box, bool full = false)
  {
    std::lock_guard<std::mutex> lock(visual_mutex_);
    const double age = std::chrono::duration<double>(
      std::chrono::steady_clock::now() - raw_box_received_).count();
    const double image_age = (now().nanoseconds() - raw_box_stamp_ns_) * 1e-9;
    if (!raw_box_valid_ || age > target_timeout_s_ || image_age < -.1 ||
      image_age > target_timeout_s_ || (full && raw_full_frames_ < 3)) {return false;}
    box = raw_box_;
    if (visual_locked_box_valid_ && !visual_grasp::Associated(visual_locked_box_, box)) {
      return false;
    }
    visual_locked_box_ = box;
    visual_locked_box_valid_ = true;
    return true;
  }

  bool WaitFullVisualBox()
  {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500);
    while (rclcpp::ok() && !cancel_requested_ && std::chrono::steady_clock::now() < deadline) {
      visual_grasp::Box box{};
      if (ReadVisualBox(box, true)) {return true;}
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
  }

  bool WaitApproachVisualBox()
  {
    const auto frame_ready = [this]() {
        visual_grasp::Box box{};
        if (!ReadVisualBox(box, false)) {return false;}
        std::lock_guard<std::mutex> lock(visual_mutex_);
        const bool qualified_same_frame = qualified_box_message_.polygon.points.size() == 4 &&
          rclcpp::Time(qualified_box_message_.header.stamp).nanoseconds() == raw_box_stamp_ns_;
        const bool clipped_known_frame = qualified_box_message_.polygon.points.empty() &&
          near_last_full_rgb_view_.valid && near_depth::Cropped(raw_box_,
          raw_image_info_.width, raw_image_info_.height);
        return raw_box_stamp_ns_ > near_last_command_image_stamp_ns_ &&
          (qualified_same_frame || clipped_known_frame || LockedRgbContinuationReady());
      };
    const auto deadline = std::chrono::steady_clock::now() +
      std::chrono::duration<double>(target_timeout_s_);
    while (rclcpp::ok() && !cancel_requested_ && std::chrono::steady_clock::now() < deadline) {
      if (frame_ready()) {return true;}
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    // The unchanged per-frame freshness limit is not an overall acquisition
    // deadline. Only the original real AUTO1 near-approach may retain its task
    // and wait; other modes keep the previous bounded behavior.
    if (!rclcpp::ok() || cancel_requested_ || !automatic_rgb_approach_enabled_ ||
      simulation_only_ || p4_open_loop_enabled_ || !near_depth_tracking_active_) {return false;}
    return matched_observation::Wait(
      [this]() {return rclcpp::ok() && !cancel_requested_;},
      [&]() {
        const auto before = ObservationWaitFeedbackStatus();
        if (before != matched_observation::Sample::READY) {return before;}
        const bool observed = frame_ready();
        const auto after = ObservationWaitFeedbackStatus();
        if (after != matched_observation::Sample::READY) {return after;}
        return observed ? matched_observation::Sample::READY :
          matched_observation::Sample::TIMING_UNAVAILABLE;
      },
      [this]() {return BeginMatchedObservationWait();},
      [this]() {
        RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 2000,
          "RGB_APPROACH_WAIT_NEXT_FRESH_BOX SAME_TARGET_AND_STAGE NO_AGE_EXTENSION_NO_MOTION");
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
      },
      [this](bool waited) {
        if (waited || matched_observation_waiting_) {
          ++matched_observation_generation_;
          matched_observation_waiting_ = false;
          PublishState(matched_observation_resume_state_);
          RCLCPP_INFO(get_logger(),
            "RGB_APPROACH_WAIT_RECOVERED generation=%zu RECHECK_ACTUAL_RGB_TF_NO_OLD_PATH",
            matched_observation_generation_);
        }
      });
  }

  bool VisualFaceInReference(geometry_msgs::msg::PointStamped & result)
  {
    geometry_msgs::msg::PointStamped face, locked;
    const auto steady = std::chrono::steady_clock::now();
    {
      std::lock_guard<std::mutex> lock(target_mutex_);
      const auto fresh = [&](const auto & stamp) {
          return stamp != std::chrono::steady_clock::time_point{} &&
                 std::chrono::duration<double>(steady - stamp).count() <= target_timeout_s_;
        };
      if (!target_valid_ || !depth_valid_ || !fresh(target_point_received_time_) ||
        !fresh(target_valid_received_time_) || !fresh(depth_valid_received_time_) ||
        !fresh(target_size_received_time_)) {return false;}
      const double size = std::max(target_size_.vector.x, target_size_.vector.y);
      if (!std::isfinite(size) || size < min_object_size_m_ || size > max_object_size_m_ ||
        size < locked_object_size_m_ * .5 || size > locked_object_size_m_ * 1.5) {return false;}
      face = target_point_camera_; locked = locked_target_reference_;
    }
    if (rclcpp::Time(face.header.stamp).nanoseconds() <= 0) {return false;}
    {
      std::lock_guard<std::mutex> lock(visual_mutex_);
      const auto stamp = rclcpp::Time(face.header.stamp).nanoseconds();
      const auto & p = raw_target_projection_.point;
      if (!raw_box_valid_ || raw_box_stamp_ns_ != stamp ||
        rclcpp::Time(raw_target_projection_.header.stamp).nanoseconds() != stamp ||
        !std::isfinite(p.x) || !std::isfinite(p.y) || p.x < raw_box_.left - .01 ||
        p.x > raw_box_.right + .01 || p.y < raw_box_.top - .01 || p.y > raw_box_.bottom + .01)
      {return false;}
    }
    try {
      const auto transform = tf_buffer_->lookupTransform(lift_reference_frame_,
        face.header.frame_id.empty() ? camera_optical_frame_ : face.header.frame_id,
        rclcpp::Time(face.header.stamp));  // Same image time, not latest TF.
      tf2::doTransform(face, result, transform);
      const double distance = std::hypot(std::hypot(result.point.x - locked.point.x,
        result.point.y - locked.point.y), result.point.z - locked.point.z);
      return std::isfinite(distance) && distance <= visual_target_association_m_;
    } catch (const tf2::TransformException &) {return false;}
  }

  static geometry_msgs::msg::PoseStamped ReducedVisualOrientationAtSameTip(
    const geometry_msgs::msg::PoseStamped & target, const Eigen::Isometry3d & current,
    double tip_offset, double fraction, const grasp_geometry::Point * capture_reference = nullptr)
  {
    const Eigen::Quaterniond desired(target.pose.orientation.w, target.pose.orientation.x,
      target.pose.orientation.y, target.pose.orientation.z);
    const Eigen::Vector3d origin(target.pose.position.x, target.pose.position.y, target.pose.position.z);
    if (!std::isfinite(fraction) || fraction == 0 || fraction < -1 || fraction >= 1 ||
      !std::isfinite(tip_offset) || tip_offset <= 0 || !origin.allFinite() ||
      !desired.coeffs().allFinite() || desired.norm() < 1e-12 || !current.matrix().allFinite())
    {throw std::invalid_argument("Invalid reduced visual attitude");}
    const auto local = capture_reference ? *capture_reference : grasp_geometry::Point{0, 0, tip_offset};
    const Eigen::Vector3d local_tip(local[0], local[1], local[2]);
    if (!local_tip.allFinite()) {throw std::invalid_argument("Invalid capture reference");}
    const Eigen::Vector3d fixed_tip = origin + desired.normalized() * local_tip;
    const auto orientation = Eigen::Quaterniond(current.rotation()).slerp(
      fraction, desired.normalized()).normalized();
    const Eigen::Vector3d reduced_origin = fixed_tip - orientation * local_tip;
    auto result = target;
    result.pose.position.x = reduced_origin.x(); result.pose.position.y = reduced_origin.y();
    result.pose.position.z = reduced_origin.z();
    result.pose.orientation.x = orientation.x(); result.pose.orientation.y = orientation.y();
    result.pose.orientation.z = orientation.z(); result.pose.orientation.w = orientation.w();
    return result;
  }

  static geometry_msgs::msg::PoseStamped LocalVisualAttitudeAtSameTip(
    const geometry_msgs::msg::PoseStamped & target, double tip_offset,
    const Eigen::Vector3d & local_axis, double angle,
    const grasp_geometry::Point * capture_reference = nullptr)
  {
    const Eigen::Quaterniond desired(target.pose.orientation.w, target.pose.orientation.x,
      target.pose.orientation.y, target.pose.orientation.z);
    const Eigen::Vector3d origin(target.pose.position.x, target.pose.position.y, target.pose.position.z);
    if (!std::isfinite(angle) || !std::isfinite(tip_offset) || tip_offset <= 0 ||
      !local_axis.allFinite() || local_axis.norm() < 1e-12 || !origin.allFinite() ||
      !desired.coeffs().allFinite() || desired.norm() < 1e-12)
    {throw std::invalid_argument("Invalid local visual attitude");}
    const auto local = capture_reference ? *capture_reference : grasp_geometry::Point{0, 0, tip_offset};
    const Eigen::Vector3d local_tip(local[0], local[1], local[2]);
    if (!local_tip.allFinite()) {throw std::invalid_argument("Invalid capture reference");}
    const Eigen::Vector3d fixed_tip = origin + desired.normalized() * local_tip;
    const Eigen::Quaterniond orientation = (desired.normalized() *
      Eigen::Quaterniond(Eigen::AngleAxisd(angle, local_axis.normalized()))).normalized();
    const Eigen::Vector3d shifted_origin = fixed_tip - orientation * local_tip;
    auto result = target;
    result.pose.position.x = shifted_origin.x(); result.pose.position.y = shifted_origin.y();
    result.pose.position.z = shifted_origin.z();
    result.pose.orientation.x = orientation.x(); result.pose.orientation.y = orientation.y();
    result.pose.orientation.z = orientation.z(); result.pose.orientation.w = orientation.w();
    return result;
  }

  bool CanRetryVisualOrientation(const std::string & stage, bool automatic_segment) const
  {
    return automatic_rgb_approach_enabled_ && automatic_segment &&
           stage.rfind("AUTOMATIC_RGB_STEP_", 0) == 0;
  }

  bool LevelTopDownActive() const
  {
    return !simulation_only_ && geometric_center_grasp_enabled_ &&
           automatic_rgb_approach_enabled_ && terminal_target_frozen_ && !coarse_depth_tracking_;
  }

  static geometry_msgs::msg::PoseStamped VisualTranslationPrefix(
    const geometry_msgs::msg::PoseStamped & target, const Eigen::Isometry3d & current,
    double tip_offset, double fraction, const grasp_geometry::Point * capture_reference = nullptr)
  {
    const Eigen::Quaterniond desired(target.pose.orientation.w, target.pose.orientation.x,
      target.pose.orientation.y, target.pose.orientation.z);
    const Eigen::Vector3d origin(target.pose.position.x, target.pose.position.y, target.pose.position.z);
    if (!std::isfinite(fraction) || fraction <= 0 || fraction >= 1 ||
      !std::isfinite(tip_offset) || tip_offset <= 0 || !origin.allFinite() ||
      !desired.coeffs().allFinite() || desired.norm() < 1e-12 || !current.matrix().allFinite())
    {throw std::invalid_argument("Invalid visual translation prefix");}
    const auto local = capture_reference ? *capture_reference : grasp_geometry::Point{0, 0, tip_offset};
    const Eigen::Vector3d local_tip(local[0], local[1], local[2]);
    if (!local_tip.allFinite()) {throw std::invalid_argument("Invalid capture reference");}
    const Eigen::Vector3d start_tip = current * local_tip;
    const Eigen::Vector3d wanted_tip = origin + desired.normalized() * local_tip;
    const Eigen::Vector3d prefix_origin = start_tip + fraction * (wanted_tip - start_tip) -
      desired.normalized() * local_tip;
    auto result = target;  // Keep the original bounded turn, frame and stamp.
    result.pose.position.x = prefix_origin.x(); result.pose.position.y = prefix_origin.y();
    result.pose.position.z = prefix_origin.z();
    return result;
  }

  bool CanRetryVisualTranslation(const std::string & stage, bool automatic_segment) const
  {
    return CanRetryVisualOrientation(stage, automatic_segment) && terminal_target_frozen_ &&
      near_depth_tracking_active_ && !coarse_depth_tracking_;
  }

  bool CanRetryVisualLocalOrientation(const std::string & stage, bool automatic_segment) const
  {
    // Reuse the same-tip local axes before centre freeze as well. Scaling the
    // original turn cannot produce an alternative when coarse motion is straight.
    // This does not enable fine-only translation shortening or travel allowances.
    return CanRetryVisualTranslation(stage, automatic_segment) ||
      (CanRetryVisualOrientation(stage, automatic_segment) && coarse_depth_tracking_ &&
      coarse_motion_in_progress_ && !terminal_target_frozen_ &&
      stage.rfind("AUTOMATIC_RGB_STEP_COARSE_", 0) == 0);
  }

  bool ClipCheckedJointPrefix(trajectory_msgs::msg::JointTrajectory & trajectory,
    std::size_t accepted_points, const std::string & stage, bool automatic_segment)
  {
    if (!CanRetryVisualOrientation(stage, automatic_segment) || accepted_points < 2 ||
      accepted_points >= trajectory.points.size()) {return false;}
    trajectory.points.resize(accepted_points);
    PublishDiagnostic(stage + "_CHECKED_JOINT_PREFIX_CLIPPED_REPLAN_NEXT_FRAME");
    return true;
  }

  bool ReserveReviewedVisualCameraTravel(const std::string & stage, bool automatic_segment,
    const std::vector<grasp_geometry::Point> & camera_path)
  {
    if (!CanRetryVisualTranslation(stage, automatic_segment) || !near_path_allowance_ready_) {
      return true;  // Preview, coarse approach and final capture keep their original contract.
    }
    try {
      const double arc = near_depth::ReviewedCameraArc(camera_path);
      if (checkpoint_resume_active_ &&
        (!std::isfinite(near_camera_travel_m_) || near_camera_travel_m_ < 0 ||
        !std::isfinite(checkpoint_resume_max_travel_m_) || checkpoint_resume_max_travel_m_ <= 0)) {
        throw std::invalid_argument("Invalid resumed measured travel or absolute cap");
      }
      const double charged = checkpoint_resume_active_ ?
        std::max(near_reviewed_camera_travel_m_, near_camera_travel_m_) : near_reviewed_camera_travel_m_;
      const auto budget = near_depth::ReserveReviewedTravel(charged,
        near_path_max_travel_m_, arc, near_depth_prediction_max_travel_m_);
      // A microsegment alone cannot extend a resumed allowance. Request a full
      // remaining-path review BEFORE output; do not charge this unissued plan.
      if (checkpoint_resume_active_ && budget.first>checkpoint_resume_max_travel_m_+1e-12) {
        frozen_travel_review_requested_=true;
        frozen_travel_reservation_refused_=true;
        PublishDiagnostic(stage+"_FROZEN_REMAINING_TRAVEL_REVIEW_REQUIRED_NO_OUTPUT");return false;
      }
      frozen_travel_reservation_refused_=false;
      near_reviewed_camera_travel_m_ = budget.first;
      near_path_max_travel_m_ = checkpoint_resume_active_ ?
        std::min(budget.second, checkpoint_resume_max_travel_m_) : budget.second;
      RCLCPP_INFO(get_logger(), "%s REVIEWED_CAMERA_TRAVEL segment_arc=%.9f "
        "reviewed_total=%.9f measured_total=%.9f allowance=%.9f "
        "ORIGINAL_EPISODE_SLACK_NOT_NEW_DEPTH", stage.c_str(), arc,
        near_reviewed_camera_travel_m_, near_camera_travel_m_, near_path_max_travel_m_);
      return true;
    } catch (const std::invalid_argument & error) {
      RCLCPP_ERROR(get_logger(), "%s camera review failed: %s", stage.c_str(), error.what());
      PublishDiagnostic(stage + "_REVIEWED_CAMERA_PATH_INVALID"); return false;
    }
  }

  bool ReleaseUnissuedReviewedVisualCameraTravel(const std::string & stage,
    bool automatic_segment, double previous_reviewed, double previous_limit)
  {
    if (!CanRetryVisualTranslation(stage, automatic_segment) || !near_path_allowance_ready_) {
      return true;
    }
    // Called ONLY on ExecuteArmTrajectory's explicit pre-publication flag.
    // Never refund emitted, interrupted or unknown-result trajectories.
    for (double value : {previous_reviewed, previous_limit, near_camera_travel_m_}) {
      if (!std::isfinite(value) || value < 0) {return false;}
    }
    const double charged = std::max(previous_reviewed, near_camera_travel_m_);
    const double limit = std::max(previous_limit, charged);
    if (previous_limit <= 0 || (checkpoint_resume_active_ &&
      (!std::isfinite(checkpoint_resume_max_travel_m_) || checkpoint_resume_max_travel_m_ <= 0 ||
      limit > checkpoint_resume_max_travel_m_+1e-12))) {return false;}
    near_reviewed_camera_travel_m_ = charged;
    near_path_max_travel_m_ = limit;
    if (!PersistFrozenModel()) {
      PublishDiagnostic(stage+"_UNISSUED_TRAVEL_CHECKPOINT_FAILED");return false;
    }
    PublishDiagnostic(stage+"_UNISSUED_TRAVEL_RELEASED_MEASURED_AND_PRIOR_ISSUED_RETAINED");
    return true;
  }

  bool SearchCoarseLocalAttitude(
    const geometry_msgs::msg::PoseStamped & target,
    const std::shared_ptr<moveit::core::RobotState> & state,const std::string & stage,
    double tip_limit,double angle_limit,trajectory_msgs::msg::JointTrajectory * completed,
    geometry_msgs::msg::PoseStamped * selected_goal,bool * reachable_attitude_selected,
    bool coarse_nullspace_escape,bool require_forward_progress,bool * planning_blocked,
    bool * pre_output_replan = nullptr, bool * observation_replan = nullptr)
  {
    if (cancel_requested_) {return false;}
    if (!completed || coarse_nullspace_escape || !coarse_depth_tracking_ ||
      !coarse_motion_in_progress_ || terminal_target_frozen_ ||
      stage.rfind("AUTOMATIC_RGB_STEP_COARSE_",0)!=0) {
      if (planning_blocked) {*planning_blocked=true;}
      return false;
    }
    const auto anchor=ApproachAnchor();
    for (const double degrees : {-2.,2.,-5.,5.}) {
      for (const int axis : {0,1}) {
        const Eigen::Vector3d local_axis=axis==0 ?
          Eigen::Vector3d::UnitX().eval() : Eigen::Vector3d::UnitY().eval();
        const auto candidate=LocalVisualAttitudeAtSameTip(target,
          gripper_tip_offset_m_,local_axis,degrees*std::acos(-1.)/180.,&anchor);
        const auto label=stage+"_NULLSPACE_ESCAPE_"+(axis==0 ? "X_" : "Y_")+
          std::to_string(static_cast<int>(degrees));
        bool candidate_blocked=false;
        if (ExecuteVisualPose(candidate,state,label,tip_limit,angle_limit,
          completed,selected_goal,reachable_attitude_selected,true,
          require_forward_progress,&candidate_blocked,pre_output_replan,
          observation_replan)) {return true;}
        // Never search another motion after output or a feedback failure.
        if (cancel_requested_ || !candidate_blocked) {return false;}
      }
    }
    PublishDiagnostic(stage+"_NO_OBSERVABLE_LOCAL_ESCAPE_HOLD");
    if (planning_blocked) {*planning_blocked=true;}
    return false;
  }

  bool ExecuteVisualPose(
    const geometry_msgs::msg::PoseStamped & target,
    const std::shared_ptr<moveit::core::RobotState> & state, const std::string & stage,
    double tip_limit = .005, double angle_limit = .017453293,
    trajectory_msgs::msg::JointTrajectory * completed = nullptr,
    geometry_msgs::msg::PoseStamped * selected_goal = nullptr,
    bool * reachable_attitude_selected = nullptr,
    bool coarse_nullspace_escape = false, bool require_forward_progress = false,
    bool * planning_blocked = nullptr, bool * pre_output_replan = nullptr,
    bool * observation_replan = nullptr)
  {
    if (planning_blocked) {*planning_blocked=false;}
    if (pre_output_replan) {*pre_output_replan=false;}
    if (observation_replan) {*observation_replan=false;}
    if (frozen_travel_review_only_) {return false;}
    moveit_msgs::msg::RobotTrajectory plan;
    // Analysis topic only: expose the EXACT requested pose before planning.
    // It is not an adapter command and cannot execute a failed path.
    target_pose_publisher_->publish(target);
    RCLCPP_INFO(get_logger(),
      "%s POSE_REQUEST frame=%s xyz=(%.12f,%.12f,%.12f) q=(%.12f,%.12f,%.12f,%.12f)",
      stage.c_str(), target.header.frame_id.c_str(), target.pose.position.x,
      target.pose.position.y, target.pose.position.z, target.pose.orientation.x,
      target.pose.orientation.y, target.pose.orientation.z, target.pose.orientation.w);
    auto planned_goal = target;
    const auto anchor = ApproachAnchor();
    bool used_reachable_attitude = false;
    if (reachable_attitude_selected) {*reachable_attitude_selected = false;}
    bool planned = PlanArmCartesianFromState(target, stage, state, plan);
    // Only the feedback-anchored automatic visual path may start just outside
    // the task envelope. Never clamp/fabricate the measured planning state.
    std::array<double, 6> actual_start{};
    for (std::size_t i = 0; i < actual_start.size(); ++i) {
      actual_start[i] = state->getVariablePosition("joint" + std::to_string(i + 1));
    }
    const auto * inward_start = CanRetryVisualOrientation(stage, completed != nullptr) ?
      &actual_start : nullptr;
    std::string rejection;
    if (planned && !RealTrajectoryWithinLimits(plan.joint_trajectory, rejection, inward_start)) {
      PublishDiagnostic(stage + ":" + rejection); planned = false;
    }
    if (!planned && !coarse_nullspace_escape && !LevelTopDownActive() &&
      CanRetryVisualOrientation(stage, completed != nullptr)) {
      const Eigen::Isometry3d current = state->getGlobalLinkTransform(target.header.frame_id).inverse() *
        state->getGlobalLinkTransform(end_effector_link_);
      // Try smaller toward-target turns first, then bounded reverse turns.
      // All candidates preserve the requested capture tip; no joint edits.
      for (const double fraction : {.75, .50, .25, -.25, -.50, -.75, -1.0}) {
        const auto candidate = ReducedVisualOrientationAtSameTip(
          target, current, gripper_tip_offset_m_, fraction, &anchor);
        const auto candidate_stage = stage + "_ORIENTATION_" +
          std::to_string(static_cast<int>(fraction * 100));
        target_pose_publisher_->publish(candidate);
        RCLCPP_INFO(get_logger(),
          "%s POSE_REQUEST frame=%s xyz=(%.12f,%.12f,%.12f) "
          "q=(%.12f,%.12f,%.12f,%.12f) SAME_TIP_REPLAN_NO_PARTIAL_EXECUTION",
          candidate_stage.c_str(), candidate.header.frame_id.c_str(), candidate.pose.position.x,
          candidate.pose.position.y, candidate.pose.position.z, candidate.pose.orientation.x,
          candidate.pose.orientation.y, candidate.pose.orientation.z, candidate.pose.orientation.w);
        moveit_msgs::msg::RobotTrajectory candidate_plan;
        if (!PlanArmCartesianFromState(candidate, candidate_stage, state, candidate_plan)) {continue;}
        if (!RealTrajectoryWithinLimits(candidate_plan.joint_trajectory, rejection, inward_start)) {
          PublishDiagnostic(candidate_stage + ":" + rejection); continue;
        }
        plan = std::move(candidate_plan); planned_goal = candidate; planned = true;
        used_reachable_attitude = true;
        RCLCPP_INFO(get_logger(), "%s REACHABLE_VISUAL_ATTITUDE fraction=%.2f "
          "SAME_TIP_FULL_PATH_ORIGINAL_LIMITS", stage.c_str(), fraction);
        break;
      }
    }
    // Independent local axes also let a straight coarse step redistribute
    // joint motion. Preserve the requested capture point, then retain every
    // existing full-plan, collision, position and executed-prefix step check.
    if (!planned && !coarse_nullspace_escape && !LevelTopDownActive() &&
      CanRetryVisualLocalOrientation(stage, completed != nullptr)) {
      for (const double degrees : {-2., 2., -5., 5.}) {
        for (const int axis : {0, 1}) {
          const Eigen::Vector3d local_axis = axis == 0 ?
            Eigen::Vector3d::UnitX().eval() : Eigen::Vector3d::UnitY().eval();
          const auto candidate = LocalVisualAttitudeAtSameTip(
            target, gripper_tip_offset_m_, local_axis, degrees * std::acos(-1.) / 180., &anchor);
          const auto candidate_stage = stage + "_LOCAL_" + (axis == 0 ? "X_" : "Y_") +
            std::to_string(static_cast<int>(degrees));
          target_pose_publisher_->publish(candidate);
          RCLCPP_INFO(get_logger(),
            "%s POSE_REQUEST frame=%s xyz=(%.12f,%.12f,%.12f) "
            "q=(%.12f,%.12f,%.12f,%.12f) SAME_TIP_LOCAL_AXIS_FULL_PLAN",
            candidate_stage.c_str(), candidate.header.frame_id.c_str(), candidate.pose.position.x,
            candidate.pose.position.y, candidate.pose.position.z, candidate.pose.orientation.x,
            candidate.pose.orientation.y, candidate.pose.orientation.z, candidate.pose.orientation.w);
          moveit_msgs::msg::RobotTrajectory candidate_plan;
          if (!PlanArmCartesianFromState(candidate, candidate_stage, state, candidate_plan)) {continue;}
          if (!RealTrajectoryWithinLimits(candidate_plan.joint_trajectory, rejection, inward_start)) {
            PublishDiagnostic(candidate_stage + ":" + rejection); continue;
          }
          plan = std::move(candidate_plan); planned_goal = candidate; planned = true;
          used_reachable_attitude = true;
          RCLCPP_INFO(get_logger(), "%s REACHABLE_VISUAL_LOCAL_ATTITUDE axis=%s degrees=%.1f "
            "SAME_TIP_FULL_PATH_ORIGINAL_LIMITS", stage.c_str(), axis == 0 ? "X" : "Y", degrees);
          break;
        }
        if (planned) {break;}
      }
    }
    if (!planned && CanRetryVisualTranslation(stage, completed != nullptr)) {
      const Eigen::Isometry3d current = state->getGlobalLinkTransform(target.header.frame_id).inverse() *
        state->getGlobalLinkTransform(end_effector_link_);
      for (const double fraction : {.50, .25}) {
        const auto candidate = VisualTranslationPrefix(target, current, gripper_tip_offset_m_, fraction, &anchor);
        const auto candidate_stage = stage + "_TRANSLATION_" +
          std::to_string(static_cast<int>(fraction * 100));
        target_pose_publisher_->publish(candidate);
        RCLCPP_INFO(get_logger(), "%s POSE_REQUEST frame=%s xyz=(%.12f,%.12f,%.12f) "
          "q=(%.12f,%.12f,%.12f,%.12f) ORIGINAL_TURN_FULL_PREFIX_PLAN",
          candidate_stage.c_str(), candidate.header.frame_id.c_str(), candidate.pose.position.x,
          candidate.pose.position.y, candidate.pose.position.z, candidate.pose.orientation.x,
          candidate.pose.orientation.y, candidate.pose.orientation.z, candidate.pose.orientation.w);
        moveit_msgs::msg::RobotTrajectory candidate_plan;
        if (!PlanArmCartesianFromState(candidate, candidate_stage, state, candidate_plan)) {continue;}
        if (!RealTrajectoryWithinLimits(candidate_plan.joint_trajectory, rejection, inward_start)) {
          PublishDiagnostic(candidate_stage + ":" + rejection); continue;
        }
        plan = std::move(candidate_plan); planned_goal = candidate; planned = true;
        // No attitude substitution: continue toward the original nominal pose
        // from fresh RGB/feedback after this completely checked shorter move.
        RCLCPP_INFO(get_logger(), "%s REACHABLE_VISUAL_TRANSLATION fraction=%.2f "
          "ORIGINAL_TURN_FULL_PATH_ORIGINAL_LIMITS", stage.c_str(), fraction);
        break;
      }
    }
    if (!planned) {
      if (planning_blocked) {*planning_blocked=true;}
      return false;
    }
    const auto start_pose = state->getGlobalLinkTransform(end_effector_link_);
    const Eigen::Vector3d local_tip(0, 0, gripper_tip_offset_m_);
    const Eigen::Vector3d local_capture(anchor[0], anchor[1], anchor[2]);
    const Eigen::Vector3d camera_offset(near_checked_camera_offset_[0],
      near_checked_camera_offset_[1], near_checked_camera_offset_[2]);
    const auto start_camera = start_pose * camera_offset;
    std::vector<grasp_geometry::Point> reviewed_camera_path{
      {start_camera.x(), start_camera.y(), start_camera.z()}};
    std::size_t accepted_points = 0;
    for (const auto & point : plan.joint_trajectory.points) {
      moveit::core::RobotState planned(*state);
      bool joint_travel_rejected = false;
      for (std::size_t i = 0; i < plan.joint_trajectory.joint_names.size(); ++i) {
        if (std::abs(point.positions[i] - state->getVariablePosition(
            plan.joint_trajectory.joint_names[i])) > .08) {
          joint_travel_rejected = true; break;
        }
        planned.setVariablePosition(plan.joint_trajectory.joint_names[i], point.positions[i]);
      }
      if (joint_travel_rejected) {
        // The full Cartesian path and all retained earlier points passed the
        // original checks. Replan after that bounded prefix from measured state.
        if (ClipCheckedJointPrefix(plan.joint_trajectory, accepted_points, stage, completed != nullptr)) {
          break;
        }
        PublishDiagnostic(stage + "_JOINT_TRAVEL_LIMIT");
        return SearchCoarseLocalAttitude(target,state,stage,tip_limit,angle_limit,
          completed,selected_goal,reachable_attitude_selected,coarse_nullspace_escape,
          require_forward_progress,planning_blocked,pre_output_replan,observation_replan);
      }
      planned.update();
      const auto & pose = planned.getGlobalLinkTransform(end_effector_link_);
      const double wrist_limit = completed ?
        tip_limit + 2 * gripper_tip_offset_m_ * std::sin(angle_limit / 2) : .005;
      if (!visual_grasp::DistanceStepWithin(
          (pose.translation() - start_pose.translation()).norm(), wrist_limit, completed != nullptr) ||
        !visual_grasp::DistanceStepWithin(
          (pose * local_tip - start_pose * local_tip).norm(), tip_limit, completed != nullptr) ||
        !visual_grasp::DistanceStepWithin(
          (pose * local_capture - start_pose * local_capture).norm(), tip_limit, completed != nullptr) ||
        Eigen::Quaterniond(start_pose.rotation()).angularDistance(
          Eigen::Quaterniond(pose.rotation())) > angle_limit + (completed ? 1e-6 : 0.0)) {
        RCLCPP_WARN(get_logger(),
          "%s bounds: wrist=%.9f/%.9f tip=%.9f/%.9f angle=%.9f/%.9f",
          stage.c_str(), (pose.translation() - start_pose.translation()).norm(), wrist_limit,
          (pose * local_tip - start_pose * local_tip).norm(), tip_limit,
          Eigen::Quaterniond(start_pose.rotation()).angularDistance(
            Eigen::Quaterniond(pose.rotation())), angle_limit);
        if (completed && accepted_points >= 2) {
          // Execute only the already collision-checked prefix, then replan
          // from actual feedback/new RGB. Never publish the oversized suffix.
          plan.joint_trajectory.points.resize(accepted_points);
          PublishDiagnostic(stage + "_CHECKED_PREFIX_CLIPPED_REPLAN_NEXT_FRAME");
          break;
        }
        PublishDiagnostic(stage + "_POSE_STEP_BOUND_REJECTED");
        return SearchCoarseLocalAttitude(target,state,stage,tip_limit,angle_limit,
          completed,selected_goal,reachable_attitude_selected,coarse_nullspace_escape,
          require_forward_progress,planning_blocked,pre_output_replan,observation_replan);
      }
      const auto checked_camera = pose * camera_offset;
      reviewed_camera_path.push_back({checked_camera.x(), checked_camera.y(), checked_camera.z()});
      ++accepted_points;
    }
    // A clipped prefix must also finish inside: never clip away the inward
    // recovery and publish an out-of-bounds endpoint as a new destination.
    if (inward_start && !RealTrajectoryWithinLimits(plan.joint_trajectory, rejection, inward_start)) {
      PublishDiagnostic(stage + ":" + rejection); return false;
    }
    if (completed && coarse_depth_tracking_ && coarse_motion_in_progress_ &&
      !terminal_target_frozen_ && stage.rfind("AUTOMATIC_RGB_STEP_COARSE_", 0) == 0) {
      moveit::core::RobotState endpoint(*state);
      const auto & end = plan.joint_trajectory.points.back();
      for (std::size_t i=0; i<plan.joint_trajectory.joint_names.size(); ++i) {
        endpoint.setVariablePosition(plan.joint_trajectory.joint_names[i],end.positions[i]);
      }
      endpoint.update();
      const auto & finish=endpoint.getGlobalLinkTransform(end_effector_link_);
      const Eigen::Vector3d start_capture=start_pose*local_capture;
      const Eigen::Vector3d finish_capture=finish*local_capture;
      const double turn=Eigen::Quaterniond(start_pose.rotation()).angularDistance(
        Eigen::Quaterniond(finish.rotation()));
      const auto & frame=state->getGlobalLinkTransform(target.header.frame_id);
      const Eigen::Quaterniond wanted_q(target.pose.orientation.w,target.pose.orientation.x,
        target.pose.orientation.y,target.pose.orientation.z);
      const Eigen::Vector3d wanted_capture=frame*(Eigen::Vector3d(target.pose.position.x,
        target.pose.position.y,target.pose.position.z)+wanted_q.normalized()*local_capture);
      const bool forward_ok=!require_forward_progress || visual_grasp::CoarseForwardProgress(
        {start_capture.x(),start_capture.y(),start_capture.z()},
        {finish_capture.x(),finish_capture.y(),finish_capture.z()},
        {wanted_capture.x(),wanted_capture.y(),wanted_capture.z()});
      if (!visual_grasp::ObservableCoarseStep(
        {start_capture.x(),start_capture.y(),start_capture.z()},
        {finish_capture.x(),finish_capture.y(),finish_capture.z()},turn) || !forward_ok) {
        PublishDiagnostic(stage+"_NULLSPACE_PREFIX_NO_OUTPUT");
        return SearchCoarseLocalAttitude(target,state,stage,tip_limit,angle_limit,
          completed,selected_goal,reachable_attitude_selected,coarse_nullspace_escape,
          require_forward_progress,planning_blocked,pre_output_replan,observation_replan);
      }
      RCLCPP_INFO(get_logger(),"%s COARSE_CHECKED_PREFIX capture_displacement=%.9f tool_turn=%.9f",
        stage.c_str(),(finish_capture-start_capture).norm(),turn);
    }
    const auto before_output = FreshMeasuredState(stage + "_BEFORE_OUTPUT");
    if (!before_output) {
      if (pre_output_replan && !cancel_requested_ && rclcpp::ok()) {*pre_output_replan=true;}
      return false;
    }
    for (const auto & name : plan.joint_trajectory.joint_names) {
      if (std::abs(before_output->getVariablePosition(name) -
          state->getVariablePosition(name)) > (completed ? trajectory_feedback_tolerance_rad_ : .002)) {
        RCLCPP_WARN(get_logger(), "%s start changed: %s planned=%.9f measured=%.9f",
          stage.c_str(), name.c_str(), state->getVariablePosition(name),
          before_output->getVariablePosition(name));
        PublishDiagnostic(stage + "_START_FEEDBACK_CHANGED");
        if (pre_output_replan && !cancel_requested_ && rclcpp::ok()) {*pre_output_replan=true;}
        return false;
      }
    }
    // Only after full planning, original limits/step checks, suffix clipping
    // and fresh start feedback. Nothing reserves a failed or unexecuted suffix.
    const double previous_reviewed_travel = near_reviewed_camera_travel_m_;
    const double previous_travel_limit = near_path_max_travel_m_;
    if (!ReserveReviewedVisualCameraTravel(stage, completed != nullptr, reviewed_camera_path)) {
      return false;
    }
    bool observation_unavailable_before_output=false, observation_interrupted=false;
    if (!ExecuteArmTrajectory(plan.joint_trajectory,&observation_unavailable_before_output,
        &observation_interrupted)) {
      if (observation_unavailable_before_output &&
        !ReleaseUnissuedReviewedVisualCameraTravel(stage, completed != nullptr,
          previous_reviewed_travel, previous_travel_limit)) {return false;}
      if (observation_replan && observation_interrupted && !cancel_requested_ && rclcpp::ok())
      {*observation_replan=true;}
      if (pre_output_replan && observation_unavailable_before_output &&
        !cancel_requested_ && rclcpp::ok()) {*pre_output_replan=true;}
      return false;
    }
    const auto & end = plan.joint_trajectory.points.back();
    const auto deadline = std::chrono::steady_clock::now() +
      std::chrono::duration<double>(trajectory_feedback_timeout_s_);
    auto settled = std::chrono::steady_clock::time_point{};
    const double endpoint_tolerance = completed ? trajectory_feedback_tolerance_rad_ : .002;
    std::vector<double> settled_positions;
    while (rclcpp::ok() && !cancel_requested_ && std::chrono::steady_clock::now() < deadline) {
      const auto measured = FreshMeasuredState(stage + "_SETTLE");
      if (!measured) {
        // The path has been emitted: never treat a feedback gap as permission
        // to try another pose immediately. Cancel that adapter path, confirm
        // fresh actual stability, then let the existing caller replan once.
        // Structural/model errors and all non-AUTO1 paths keep their rejection.
        if (observation_replan && automatic_rgb_approach_enabled_ &&
          near_depth_tracking_active_ && !simulation_only_ && !p4_open_loop_enabled_ &&
          rclcpp::ok() && !cancel_requested_ && arm_ && arm_->getRobotModel() &&
          ObservationWaitFeedbackStatus() != matched_observation::Sample::REJECTED) {
          PublishDiagnostic(stage + "_WAIT_FEEDBACK_CANCEL_OLD_PATH_KEEP_TARGET");
          if (BeginMatchedObservationWait(true)) {
            *observation_replan = true;
            PublishDiagnostic(stage + "_FEEDBACK_RECOVERED_REPLAN_FROM_ACTUAL_NO_REPLAY");
          }
        }
        return false;
      }
      bool reached = true;
      for (std::size_t i = 0; i < plan.joint_trajectory.joint_names.size(); ++i) {
        reached = reached && std::abs(measured->getVariablePosition(
          plan.joint_trajectory.joint_names[i]) - end.positions[i]) <= endpoint_tolerance;
        if (completed && settled != std::chrono::steady_clock::time_point{} &&
          std::abs(measured->getVariablePosition(plan.joint_trajectory.joint_names[i]) -
          settled_positions[i]) > .002) {settled = {};}
      }
      if (!reached) {settled = {};}
      else if (settled == std::chrono::steady_clock::time_point{}) {
        settled = std::chrono::steady_clock::now();
        settled_positions.clear();
        for (const auto & name : plan.joint_trajectory.joint_names) {
          settled_positions.push_back(measured->getVariablePosition(name));
        }
      } else if (std::chrono::duration<double>(
          std::chrono::steady_clock::now() - settled).count() >= .5)
      {
        std::lock_guard<std::mutex> lock(visual_mutex_);
        if (!completed) {
          raw_full_frames_ = 0;  // Independent preview still requires three post-settle frames.
          raw_box_stamp_ns_ = std::max(raw_box_stamp_ns_, now().nanoseconds());
        }
        if (completed) {*completed = plan.joint_trajectory;}
        if (selected_goal) {
          // The retained endpoint, not an unexecuted suffix of a clipped plan.
          moveit::core::RobotState endpoint(*state);
          for (std::size_t i = 0; i < plan.joint_trajectory.joint_names.size(); ++i) {
            endpoint.setVariablePosition(plan.joint_trajectory.joint_names[i], end.positions[i]);
          }
          endpoint.update();
          const Eigen::Isometry3d actual_goal = endpoint.getGlobalLinkTransform(planned_goal.header.frame_id).inverse() *
            endpoint.getGlobalLinkTransform(end_effector_link_);
          *selected_goal = planned_goal;
          const Eigen::Quaterniond endpoint_q(actual_goal.rotation());
          selected_goal->pose.position.x = actual_goal.translation().x();
          selected_goal->pose.position.y = actual_goal.translation().y();
          selected_goal->pose.position.z = actual_goal.translation().z();
          selected_goal->pose.orientation.x = endpoint_q.x();
          selected_goal->pose.orientation.y = endpoint_q.y();
          selected_goal->pose.orientation.z = endpoint_q.z();
          selected_goal->pose.orientation.w = endpoint_q.w();
        }
        if (reachable_attitude_selected) {*reachable_attitude_selected = used_reachable_attitude;}
        PublishDiagnostic(stage + "_MEASURED_SETTLING_CONFIRMED");
        return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    PublishDiagnostic(stage + "_MEASURED_SETTLING_TIMEOUT");
    return false;
  }

  // Offline/opt-in limited preview only. Default real YAML explicitly disables
  // this branch. Four steps and 20 mm total tool-origin travel, including recovery;
  // enabling any physical preview needs its own explicitly bounded authorization.
  void VisualMicrostepPreview()
  {
    namespace gg = grasp_geometry;
    {
      std::lock_guard<std::mutex> lock(visual_mutex_);
      visual_locked_box_valid_ = false;
    }
    gg::Point start_origin{};
    double total_travel = 0;
    int recoveries = 0;
    for (int step = 0; step < visual_microstep_max_steps_ && !cancel_requested_; ++step) {
      const bool full = WaitFullVisualBox();
      const auto state = FreshMeasuredState("VISUAL_MICROSTEP");
      if (!state || state->getRobotModel()->getModelFrame() != lift_reference_frame_) {
        Fail("VISUAL_MEASURED_STATE_UNAVAILABLE"); return;
      }
      const auto & fk = state->getGlobalLinkTransform(end_effector_link_);
      const Eigen::Quaterniond q(fk.rotation());
      const gg::DirectedPose current{{fk.translation().x(), fk.translation().y(), fk.translation().z()},
        {q.x(), q.y(), q.z(), q.w()}};
      if (step == 0) {start_origin = current.origin;}
      gg::DirectedPose next = current;
      visual_grasp::Box box{};
      if (!ReadVisualBox(box)) {Fail("VISUAL_SAME_COLOUR_UNAVAILABLE_NO_CLOSE"); return;}
      if (!full) {
        if (recoveries >= visual_view_recovery_steps_ || box.bottom < .98 ||
          box.top <= .02 || box.left <= .02 || box.right >= .98) {
          Fail("VISUAL_FULL_VIEW_UNCONFIRMED_NO_CLOSE"); return;
        }
        const auto * joint = state->getRobotModel()->getJointModel("joint5");
        if (!joint || joint->getType() != moveit::core::JointModel::REVOLUTE) {
          Fail("VISUAL_VIEW_AXIS_UNAVAILABLE"); return;
        }
        const auto * revolute = static_cast<const moveit::core::RevoluteJointModel *>(joint);
        const auto & pivot = state->getGlobalLinkTransform(joint->getChildLinkModel());
        const Eigen::Vector3d axis = pivot.rotation() * revolute->getAxis();
        const Eigen::Vector3d position = pivot.translation() +
          Eigen::AngleAxisd(visual_view_recovery_angle_rad_, axis.normalized()) *
          (fk.translation() - pivot.translation());
        next.origin = {position.x(), position.y(), position.z()};
        next.orientation = gg::RotateOrientationAboutAxis(current.orientation,
          {axis.x(), axis.y(), axis.z()}, visual_view_recovery_angle_rad_);
        ++recoveries;
        PublishState("VISUAL_VIEW_RECOVERY");
      } else {
        geometry_msgs::msg::PointStamped face;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500);
        while (!VisualFaceInReference(face) && rclcpp::ok() && !cancel_requested_ &&
          std::chrono::steady_clock::now() < deadline) {
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        if (cancel_requested_ || !VisualFaceInReference(face) || !ReadVisualBox(box, true)) {
          Fail("VISUAL_ASSOCIATED_RGBD_UNAVAILABLE_NO_CLOSE"); return;
        }
        const double insertion = gg::SurfaceInsertion(
          locked_object_min_size_m_, surface_insertion_fraction_, surface_insertion_max_m_);
        const auto axis = gg::Rotate(current.orientation, {0, 0, 1});
        const auto tip = gg::Tip(current.origin, axis, gripper_tip_offset_m_);
        const double gap = std::hypot(std::hypot(face.point.x + axis[0] * insertion - tip[0],
          face.point.y + axis[1] * insertion - tip[1]), face.point.z + axis[2] * insertion - tip[2]);
        RCLCPP_INFO(get_logger(), "VISUAL_STEP=%d gap=%.4f raw_bbox=(%.3f,%.3f,%.3f,%.3f)",
          step, gap, box.left, box.top, box.right, box.bottom);
        if (gap <= .002) {
          // Surface + insertion is a model hypothesis, not the physical pad
          // volume. Even perfect model convergence can NEVER close in preview.
          PublishDiagnostic("VISUAL_PREVIEW_MODEL_CONTACT_NOT_ENTITY_CAPTURE_NO_CLOSE");
          PublishState("VISUAL_PREVIEW_HOLD_NO_CLOSE"); return;
        }
        try {
          next = visual_grasp::TipMicrostep(current, {face.point.x, face.point.y, face.point.z},
            gripper_tip_offset_m_, insertion, visual_microstep_m_, visual_microstep_angle_rad_);
        } catch (const std::invalid_argument &) {Fail("VISUAL_STEP_GEOMETRY_INVALID"); return;}
        PublishState("VISUAL_GRASP_MICROSTEP");
      }
      const double travel = std::hypot(std::hypot(next.origin[0] - current.origin[0],
        next.origin[1] - current.origin[1]), next.origin[2] - current.origin[2]);
      const double from_start = std::hypot(std::hypot(next.origin[0] - start_origin[0],
        next.origin[1] - start_origin[1]), next.origin[2] - start_origin[2]);
      const auto old_tip = gg::Tip(current.origin, gg::Rotate(current.orientation, {0, 0, 1}),
        gripper_tip_offset_m_);
      const auto new_tip = gg::Tip(next.origin, gg::Rotate(next.orientation, {0, 0, 1}),
        gripper_tip_offset_m_);
      const double tip_travel = std::hypot(std::hypot(new_tip[0] - old_tip[0],
        new_tip[1] - old_tip[1]), new_tip[2] - old_tip[2]);
      if (!std::isfinite(travel) || travel > .005 || tip_travel > .005 + 1e-9 ||
        gg::QuaternionDistance(current.orientation, next.orientation) > .017453293 ||
        total_travel + travel > .020 || from_start > .020) {
        Fail("VISUAL_PREVIEW_20MM_BUDGET_EXHAUSTED_NO_CLOSE"); return;
      }
      geometry_msgs::msg::PoseStamped target;
      target.header.frame_id = lift_reference_frame_; target.header.stamp = now();
      target.pose.position.x = next.origin[0]; target.pose.position.y = next.origin[1];
      target.pose.position.z = next.origin[2]; target.pose.orientation.x = next.orientation[0];
      target.pose.orientation.y = next.orientation[1]; target.pose.orientation.z = next.orientation[2];
      target.pose.orientation.w = next.orientation[3];
      if (!ExecuteVisualPose(target, state, "VISUAL_STEP_" + std::to_string(step))) {
        Fail("VISUAL_MICROSTEP_EXECUTION_FAILED"); return;
      }
      total_travel += travel;
    }
    Fail("VISUAL_PREVIEW_STEP_BUDGET_EXHAUSTED_NO_CLOSE");
  }

  bool LockedRgbCorrection(Eigen::Vector3d & correction, LockedRgbView * view = nullptr)
  {
    geometry_msgs::msg::PointStamped locked;
    rclcpp::Time image_time(0, 0, get_clock()->get_clock_type());
    bool predicted = false;
    near_depth::Calibration c;
    geometry_msgs::msg::PolygonStamped box;
    sensor_msgs::msg::CameraInfo info;
    LockedRgbView snapshot;
    if (!ObserveLockedTarget(locked, image_time, predicted, &box, &info, &c, &snapshot,
        automatic_rgb_approach_enabled_)) {return false;}
    if (near_rgb_association_bad_frames_seen_ != 0) {
      // Preserve the existing bounded outlier tolerance while advancing the
      // original lock. Suspect depth must never generate an RGB correction.
      correction.setZero(); if (view) {*view = {};}
      return true;
    }
    if (box.polygon.points.size() != 4 ||
      rclcpp::Time(box.header.stamp) != image_time) {
      PublishDiagnostic("LOCKED_RGB_SNAPSHOT_INVALID"); return false;
    }
    correction = snapshot.correction;
    if (view) {*view = snapshot;}
    return snapshot.valid && correction.allFinite() &&
           (automatic_rgb_approach_enabled_ || correction.norm() <= visual_target_association_m_);
  }

  bool GuardApproachView(grasp_geometry::DirectedPose & nominal,
    const Eigen::Isometry3d & tool_to_depth, const LockedRgbView & view,
    const std::array<double, 2> & desired = {.5, .5})
  {
    if (!view.valid) {return false;}  // Existing transient-depth tolerance: no new correction.
    const auto & c = view.calibration;
    Eigen::Matrix3d r;
    r << c.rotation[0], c.rotation[1], c.rotation[2], c.rotation[3], c.rotation[4],
      c.rotation[5], c.rotation[6], c.rotation[7], c.rotation[8];
    Eigen::Isometry3d depth_to_color = Eigen::Isometry3d::Identity();
    depth_to_color.linear() = r.inverse();
    depth_to_color.translation() = -r.inverse()*Eigen::Vector3d(
      c.translation[0], c.translation[1], c.translation[2]);
    const Eigen::Isometry3d tool_to_color = tool_to_depth * depth_to_color;
    const Eigen::Quaterniond q_camera(tool_to_color.linear());
    const grasp_geometry::DirectedPose camera_pose{{tool_to_color.translation().x(),
      tool_to_color.translation().y(), tool_to_color.translation().z()},
      {q_camera.x(), q_camera.y(), q_camera.z(), q_camera.w()}};
    Eigen::Isometry3d candidate = Eigen::Isometry3d::Identity();
    candidate.linear() = Eigen::Quaterniond(nominal.orientation[3], nominal.orientation[0],
      nominal.orientation[1], nominal.orientation[2]).normalized().toRotationMatrix();
    candidate.translation() = Eigen::Vector3d(nominal.origin[0], nominal.origin[1], nominal.origin[2]);
    Eigen::Vector3d gaze_target = view.target_reference;
    if (geometric_center_grasp_enabled_ && terminal_target_frozen_ && !coarse_depth_tracking_) {
      std::lock_guard<std::mutex> lock(target_mutex_);
      if (!locked_center_valid_ || !SameCenterSurface(locked_target_reference_, locked_center_.source)) {
        return false;
      }
      gaze_target = {locked_center_.center.x, locked_center_.center.y, locked_center_.center.z};
    }
    const auto color = (candidate * tool_to_color).inverse() * gaze_target;
    if (color.z() <= .001) {return false;}
    // The guard sees the same RAW color image as association and closure.
    double xd, yd;
    if (!color_lens::Distort(color.x()/color.z(), color.y()/color.z(),
        c.distortion, xd, yd)) {return false;}
    double u = c.fx*xd + c.cx;
    const double v = c.fy*yd + c.cy;
    if (c.mirror) {u = c.width - 1 - u;}
    const double x = u/(c.width-1)*(view.width-1)/view.width;
    const double y = v/(c.height-1)*(view.height-1)/view.height;
    // Same original RGB grid as ALIGN and final capture, with a path-progress
    // reference supplied by the approach. Coarse/ALIGN keep the centre default.
    const double desired_x = desired[0], desired_y = desired[1];
    const bool terminal_rgb = automatic_rgb_approach_enabled_ && terminal_target_frozen_ &&
      !coarse_depth_tracking_;
    if (std::max(std::abs(x-desired_x), std::abs(y-desired_y)) <= grasp_alignment_error_ratio_ &&
      (terminal_rgb || (!view.recovering && visual_grasp::FullView(view.box)))) {return false;}
    double ray_u = desired_x*view.width*(c.width-1)/(view.width-1);
    const double ray_v = desired_y*view.height*(c.height-1)/(view.height-1);
    if (c.mirror) {ray_u = c.width - 1 - ray_u;}
    double ray_x, ray_y;
    if (!color_lens::Undistort((ray_u-c.cx)/c.fx, (ray_v-c.cy)/c.fy,
        c.distortion, ray_x, ray_y)) {return false;}
    if (geometric_center_grasp_enabled_) {
      // View-only turns preserve c_G; never translate away from C merely to
      // centre the image or restore full view. Original identity checks stay.
      return visual_grasp::AimCameraAtFixedTip(nominal, camera_pose,
        {gaze_target.x(), gaze_target.y(), gaze_target.z()},
        {ray_x, ray_y, 1}, ApproachAnchor());
    }
    bool translated = false;
    const bool aimed = visual_grasp::AimCameraWithTranslation(nominal, camera_pose,
      {view.target_reference.x(), view.target_reference.y(), view.target_reference.z()},
      {ray_x, ray_y, 1}, gripper_tip_offset_m_,
      .01745329252, near_depth_prediction_max_travel_m_, translated);
    PublishDiagnostic(aimed ? (translated ? "RGB_CENTER_JOINT_POSITION_ATTITUDE_RECOVERY" :
      "RGB_CENTER_TIP_PATH_PRESERVED") : "RGB_CENTER_RECOVERY_NO_FEASIBLE_GEOMETRY");
    return aimed;
  }

  static bool RgbWaypointReached(
    const grasp_geometry::DirectedPose & current,
    const grasp_geometry::DirectedPose & nominal, const grasp_geometry::Point & anchor,
    double position_tolerance, double angle_tolerance,
    const grasp_geometry::DirectedPose * completed_reachable = nullptr)
  {
    namespace gg = grasp_geometry;
    const auto current_tip = gg::ReferencePoint(current, anchor);
    const auto nominal_tip = gg::ReferencePoint(nominal, anchor);
    double gap_squared = 0;
    for (int i = 0; i < 3; ++i) {gap_squared += std::pow(nominal_tip[i] - current_tip[i], 2);}
    return std::sqrt(gap_squared) <= position_tolerance &&
      gg::QuaternionDistance(current.orientation,
      completed_reachable ? completed_reachable->orientation : nominal.orientation) <= angle_tolerance;
  }

  static bool RgbWaypointReached(
    const grasp_geometry::DirectedPose & current, const grasp_geometry::DirectedPose & nominal,
    double tip, double position, double angle,
    const grasp_geometry::DirectedPose * completed = nullptr)
  {
    return RgbWaypointReached(current, nominal, grasp_geometry::Point{0, 0, tip},
      position, angle, completed);
  }

  static bool RgbCaptureWaypointReached(
    const grasp_geometry::DirectedPose & current,
    const grasp_geometry::DirectedPose & nominal, const grasp_geometry::Point & anchor,
    double position_tolerance, double angle_tolerance, double depth_tolerance,
    const grasp_geometry::DirectedPose * completed_reachable = nullptr)
  {
    namespace gg = grasp_geometry;
    if (!std::isfinite(depth_tolerance) || depth_tolerance <= 0. ||
      depth_tolerance > position_tolerance ||
      !RgbWaypointReached(current, nominal, anchor, position_tolerance,
        angle_tolerance, completed_reachable)) {return false;}
    const auto a = gg::ReferencePoint(current, anchor);
    const auto b = gg::ReferencePoint(nominal, anchor);
    const gg::Point remaining{b[0]-a[0], b[1]-a[1], b[2]-a[2]};
    const auto axis = gg::Rotate(current.orientation, {0, 0, 1});
    return std::abs(gg::Dot(remaining, axis)) <= depth_tolerance;
  }

  bool MeasuredToolPoseInReference(const moveit::core::RobotState & state,
    Eigen::Isometry3d & pose) const
  {
    const auto & model = state.getRobotModel();
    if (!model->hasLinkModel(lift_reference_frame_) || !model->hasLinkModel(end_effector_link_))
    {return false;}
    // getGlobalLinkTransform is in the model root, NOT automatically in the
    // target's base_link frame. An external base mount makes these differ.
    pose = state.getGlobalLinkTransform(lift_reference_frame_).inverse() *
      state.getGlobalLinkTransform(end_effector_link_);
    return pose.matrix().allFinite();
  }

  void AutomaticRgbApproach(
    const std::vector<geometry_msgs::msg::Pose> & pre_waypoints,
    const std::vector<geometry_msgs::msg::Pose> & descent_waypoints,
    const moveit_msgs::msg::RobotTrajectory & pre_plan,
    const moveit_msgs::msg::RobotTrajectory & descent_plan,
    const std::shared_ptr<moveit::core::RobotState> & start)
  {
    namespace gg = grasp_geometry;
    if (!near_seed_.valid || !near_depth_tracking_active_ ||
      pre_waypoints.empty() || descent_waypoints.empty()) {
      Fail("AUTOMATIC_RGB_INITIAL_LOCK_UNAVAILABLE"); return;
    }
    std::vector<geometry_msgs::msg::Pose> waypoints = pre_waypoints;
    waypoints.insert(waypoints.end(), descent_waypoints.begin(), descent_waypoints.end());
    const auto original_waypoints=waypoints;  // Never accumulate candidate pitch.
    const double angle_limit = .01745329252;
    double camera_arc = 0, tip_arc = 0, angle_arc = 0, planned_seconds = 0;
    Eigen::Isometry3d tool_to_camera = Eigen::Isometry3d::Identity();
    try {
      // Only derive an allowance from the two already limit/collision-checked
      // plans. Fixed 30mm remains the finite extra correction allowance.
      const auto camera_from_tool = tf_buffer_->lookupTransform(
        end_effector_link_, camera_optical_frame_, tf2::TimePointZero);
      tf2::Transform camera_tf;
      tf2::fromMsg(camera_from_tool.transform, camera_tf);
      for (int row = 0; row < 3; ++row) {
        for (int col = 0; col < 3; ++col) {
          tool_to_camera.linear()(row, col) = camera_tf.getBasis()[row][col];
        }
        tool_to_camera.translation()[row] = camera_tf.getOrigin()[row];
      }
      moveit::core::RobotState state(*start);
      const auto anchor = ApproachAnchor();
      const Eigen::Vector3d local_tip(anchor[0], anchor[1], anchor[2]);
      auto previous = state.getGlobalLinkTransform(end_effector_link_);
      for (const auto * plan : {&pre_plan, &descent_plan}) {
        const auto & jt = plan->joint_trajectory;
        if (jt.points.empty()) {throw std::invalid_argument("Empty checked plan");}
        for (const auto & point : jt.points) {
          for (std::size_t i = 0; i < jt.joint_names.size(); ++i) {
            state.setVariablePosition(jt.joint_names[i], point.positions.at(i));
          }
          state.update();
          const Eigen::Isometry3d current = state.getGlobalLinkTransform(end_effector_link_);
          camera_arc += ((current * tool_to_camera).translation() -
            (previous * tool_to_camera).translation()).norm();
          tip_arc += (current * local_tip - previous * local_tip).norm();
          angle_arc += Eigen::Quaterniond(previous.rotation()).angularDistance(
            Eigen::Quaterniond(current.rotation()));
          previous = current;
        }
        const auto & duration = jt.points.back().time_from_start;
        planned_seconds += duration.sec + duration.nanosec * 1e-9;
      }
    } catch (const std::exception & error) {
      RCLCPP_ERROR(get_logger(), "Cannot review automatic RGB path: %s", error.what());
      Fail("AUTOMATIC_RGB_PATH_REVIEW_FAILED"); return;
    }
    const double extra = near_depth_prediction_max_travel_m_;
    const double iterations = waypoints.size() + std::ceil((tip_arc + extra) /
      approach_microstep_m_) + std::ceil(angle_arc / angle_limit) + 2;
    const double age = planned_seconds + iterations *
      (planning_time_s_ + trajectory_feedback_timeout_s_ + target_timeout_s_ + .5);
    if (!std::isfinite(iterations) || !std::isfinite(age) || !std::isfinite(camera_arc) ||
      iterations < 1 || camera_arc < 0 || age <= 0) {
      Fail("AUTOMATIC_RGB_PATH_BUDGET_INVALID"); return;
    }
    // Reservation can precede measured motion. After a restart conservatively
    // charge both, including an interrupted segment, instead of refunding it.
    const double consumed_travel=checkpoint_resume_active_ ?
      std::max(near_camera_travel_m_,near_reviewed_camera_travel_m_) : near_camera_travel_m_;
    double new_max_travel=consumed_travel+camera_arc+extra;
    double new_max_age=std::max(near_depth_prediction_max_age_s_,age+
      (now().nanoseconds()-near_seed_stamp_ns_)*1e-9);
    if (checkpoint_resume_active_ && !frozen_checkpoint::ReconcileReviewedRemainingBudget(near_path_allowance_ready_,
      near_path_max_age_s_,near_path_max_travel_m_,(now().nanoseconds()-near_seed_stamp_ns_)*1e-9,
      consumed_travel,planned_seconds,camera_arc,new_max_age,new_max_travel))
    {Fail("FROZEN_RESUME_REMAINING_BUDGET_REJECTED");return;}
    near_path_max_travel_m_ = new_max_travel;
    if (checkpoint_resume_active_) {checkpoint_resume_max_travel_m_=new_max_travel;}
    near_reviewed_camera_travel_m_ = consumed_travel;
    near_checked_camera_offset_ = {tool_to_camera.translation().x(),
      tool_to_camera.translation().y(), tool_to_camera.translation().z()};
    near_path_max_age_s_ = new_max_age;
    near_path_allowance_ready_ = true;
    geometry_msgs::msg::PoseStamped original_retreat;
    original_retreat.header.frame_id=lift_reference_frame_;
    original_retreat.pose=pre_waypoints.back();
    if(!RetainOriginalRetreat(original_retreat))
    {Fail("FROZEN_RESUME_ORIGINAL_RETREAT_MISSING_NO_CLOSE");return;}
    if (!PersistFrozenModel()) {Fail("FROZEN_CHECKPOINT_NOT_COMMITTED");return;}
    RCLCPP_INFO(get_logger(),
      "AUTOMATIC_RGB_CHECKED_PATH camera_arc=%.4f tip_arc=%.4f extra=%.4f max_steps=%.0f",
      camera_arc, tip_arc, extra, iterations);
    std::size_t cursor = 0;
    std::size_t motion_steps = 0;
    const auto motion_limit = static_cast<std::size_t>(iterations);
    const auto cycle_limit = near_depth::FiniteRgbCycleLimit(motion_limit, waypoints.size());
    const bool center_capture = geometric_center_grasp_enabled_ && !p4_open_loop_enabled_;
    std::array<double, 2> capture_reference{
      final_capture_reference_uv_[0], final_capture_reference_uv_[1]};
    bool capture_reference_ready = !center_capture;
    const bool continue_capture = center_capture || final_capture_reference_uv_[0] != .5 ||
      final_capture_reference_uv_[1] != .5;
    trajectory_msgs::msg::JointTrajectory last_trajectory;
    geometry_msgs::msg::PoseStamped last_goal;
    bool capture_confirmed = false;
    gg::DirectedPose completed_reachable;
    std::size_t completed_reachable_cursor = waypoints.size() + 1;
    for (std::size_t step = 0; rclcpp::ok() && !cancel_requested_ &&
      visual_grasp::ApproachCycleActive(cursor, waypoints.size(), continue_capture,
      step, cycle_limit);)
    {
      if (!WaitApproachVisualBox()) {Fail("AUTOMATIC_RGB_FRESH_TARGET_UNAVAILABLE"); return;}
      Eigen::Vector3d correction;
      LockedRgbView view;
      if (!LockedRgbCorrection(correction, &view)) {
        if (frozen_travel_review_requested_ && !cancel_requested_ && rclcpp::ok()) {
          if (!ReviewFrozenRemainingTravel(waypoints,cursor,pre_waypoints.size(),tool_to_camera)) {
            if (!cancel_requested_ && rclcpp::ok()) {Fail("FROZEN_REMAINING_TRAVEL_REVIEW_INVALID");}
            return;
          }
          completed_reachable_cursor=waypoints.size()+1;
          continue;
        }
        Fail("AUTOMATIC_RGB_LOCKED_OBSERVATION_UNAVAILABLE"); return;
      }
      const auto state = FreshMeasuredState("AUTOMATIC_RGB_APPROACH");
      if (!state) {Fail("AUTOMATIC_RGB_LOCKED_OBSERVATION_UNAVAILABLE"); return;}
      Eigen::Isometry3d fk;
      if (!MeasuredToolPoseInReference(*state, fk)) {
        Fail("AUTOMATIC_RGB_REFERENCE_FRAME_UNAVAILABLE"); return;
      }
      const Eigen::Quaterniond q(fk.rotation());
      const gg::DirectedPose current{{fk.translation().x(), fk.translation().y(), fk.translation().z()},
        {q.x(), q.y(), q.z(), q.w()}};
      const bool capture_phase = cursor == waypoints.size();
      if (!checkpoint_final_center_ready_) {
        const int promoted=TryFinalizeGuidanceCenter(view.stamp_ns);
        if(promoted<0) {Fail("GUIDANCE_FINAL_CENTER_COMMIT_FAILED_NO_CLOSE");return;}
        if(promoted>0) {TargetDirectedPointGraspAndLift();return;}
        // The already checked high path is steering only. Never execute its
        // old-model descent, even if that model's internal jaw check passes.
        if(cursor>=pre_waypoints.size()) {
          if(!WaitFinalizeGuidanceCenter())
          {if(!cancel_requested_)Fail("GUIDANCE_NEAR_CENTER_UNAVAILABLE_NO_CLOSE");return;}
          TargetDirectedPointGraspAndLift();return;
        }
      }
      // Stop approaching as soon as the original capture checks pass, even
      // before the last waypoint or with a partially clipped, associated cube.
      // A nonempty executed trajectory retains the original landing review.
      if (checkpoint_final_center_ready_ && view.valid && !last_trajectory.points.empty() && FreshFaceInsideJaws()) {
        capture_confirmed = true;
        RCLCPP_INFO(get_logger(), "AUTOMATIC_RGB_EARLY_CAPTURE_CONFIRMED waypoint=%zu/%zu "
          "ORIGINAL_JAW_CHECKS_NO_FULL_VIEW_REQUIREMENT", cursor, waypoints.size());
        break;
      }
      if (center_capture && view.valid) {
        if (!ProjectedCaptureReference(view, capture_reference)) {
          Fail("AUTOMATIC_RGB_CAPTURE_PROJECTION_UNAVAILABLE"); return;
        }
        capture_reference_ready = true;
      }
      if (!capture_reference_ready) {Fail("AUTOMATIC_RGB_CAPTURE_PROJECTION_UNAVAILABLE"); return;}
      const auto desired = visual_grasp::ApproachReference(capture_reference, cursor, waypoints.size());
      const auto & pose = waypoints[std::min(cursor, waypoints.size() - 1)];
      gg::DirectedPose nominal{{pose.position.x, pose.position.y, pose.position.z},
        {pose.orientation.x, pose.orientation.y, pose.orientation.z, pose.orientation.w}};
      // Do not let image-position residuals move the lift/attitude-establishment
      // stages downward or sideways. The checked high path comes first.
      if (LevelTopDownActive() && cursor < pre_waypoints.size()) {correction.setZero();}
      const double scale = correction.norm() > extra ? extra / correction.norm() : 1.;
      if (scale < 1) {
        RCLCPP_INFO(get_logger(), "RGB_CORRECTION_CLAMPED estimate=%.6f applied=%.6f "
          "REPLAN_FROM_ACTUAL_NEXT_FRAME", correction.norm(), extra);
      }
      const bool partial_view = view.valid &&
        (view.recovering || !visual_grasp::FullView(view.box));
      // LockedRgbCorrection has already checked live identity, exact image TF,
      // actual feedback and the existing prediction budget. A clipped centroid
      // is not used as new depth; keep the checked path and bounded correction
      // instead of replacing forward motion with full-view restoration.
      for (int i = 0; i < 3; ++i) {nominal.origin[i] += correction[i]*scale;}
      // The checked high-level orientation belongs to the grasp, not the
      // camera. RGB still corrects translation using the frozen 3-D model.
      const bool gaze = !LevelTopDownActive() &&
        GuardApproachView(nominal, tool_to_camera, view, desired);
      gg::DirectedPose goal;
      try {
        goal = visual_grasp::CorrectedPoseStep(current, nominal,
          {0, 0, 0}, ApproachAnchor(),
          approach_microstep_m_, angle_limit, extra);
      } catch (const std::invalid_argument &) {
        Fail("AUTOMATIC_RGB_CORRECTION_INVALID"); return;
      }
      const auto * selected = completed_reachable_cursor == cursor ? &completed_reachable : nullptr;
      // A view correction is an active pose command, not a path waypoint that
      // may be skipped under the original 10mm/0.12rad landing tolerance.
      const bool view_motion = capture_phase && gaze && !RgbWaypointReached(current, goal,
        ApproachAnchor(), 1e-6, 1e-6);
      // A final corrected goal still several mm away is not reached merely
      // because it fits the 10mm intermediate-waypoint sphere. Use the existing
      // capture depth tolerance at the terminal goal, without changing the
      // earlier route, step bounds, collision checks or finite motion budget.
      const double waypoint_angle_tolerance = LevelTopDownActive() ? angle_limit :
        grasp_landing_orientation_tolerance_rad_;
      const bool waypoint_reached = center_capture && capture_phase ?
        RgbCaptureWaypointReached(current, nominal, ApproachAnchor(), grasp_landing_tolerance_m_,
          waypoint_angle_tolerance, center_capture_depth_tolerance_m_, selected) :
        RgbWaypointReached(current, nominal, ApproachAnchor(), grasp_landing_tolerance_m_,
          waypoint_angle_tolerance, selected);
      if (!view_motion && waypoint_reached) {
        if (capture_phase) {
          // No unverified forward distance is invented. Wait for another
          // fresh image within the SAME finite cycle/motion/travel budgets.
          PublishDiagnostic("AUTOMATIC_RGB_CAPTURE_REFERENCE_WAITING_FOR_NEXT_FRAME");
          near_last_command_image_stamp_ns_ = view.stamp_ns;
        } else {
          RCLCPP_INFO(get_logger(), "AUTOMATIC_RGB_WAYPOINT_REACHED waypoint=%zu/%zu "
            "orientation=%s FRESH_FEEDBACK_ORIGINAL_TIP_TOLERANCE", cursor, waypoints.size(),
            selected ? "COMPLETED_REACHABLE" : "NOMINAL");
          ++cursor; completed_reachable_cursor = waypoints.size() + 1;
        }
        ++step;continue;
      }
      if (motion_steps >= motion_limit) {
        Fail("AUTOMATIC_RGB_CHECKED_MOTION_BUDGET_EXHAUSTED_NO_CLOSE"); return;
      }
      last_goal.header.frame_id = lift_reference_frame_; last_goal.header.stamp = now();
      last_goal.pose.position.x = goal.origin[0]; last_goal.pose.position.y = goal.origin[1];
      last_goal.pose.position.z = goal.origin[2]; last_goal.pose.orientation.x = goal.orientation[0];
      last_goal.pose.orientation.y = goal.orientation[1]; last_goal.pose.orientation.z = goal.orientation[2];
      last_goal.pose.orientation.w = goal.orientation[3];
      PublishState(capture_phase ? "AUTOMATIC_RGB_CAPTURE_CORRECTION" :
        (cursor < pre_waypoints.size() ? "AUTOMATIC_RGB_PREGRASP" : "AUTOMATIC_RGB_DESCENT"));
      RCLCPP_INFO(get_logger(), "RGB_APPROACH_REFERENCE uv=(%.6f,%.6f) capture_phase=%s",
        desired[0], desired[1], capture_phase ? "true" : "false");
      RCLCPP_INFO(get_logger(), "AUTOMATIC_RGB_STEP=%zu waypoint=%zu/%zu correction=%.4f "
        "LOCKED_RANGE_ESTIMATE_NOT_NEW_DEPTH", step, cursor, waypoints.size(), correction.norm());
      RCLCPP_INFO(get_logger(), "RGB_VIEW image_stamp=%ld box=(%.3f,%.3f,%.3f,%.3f) "
        "gaze=%s partial_view=%s", view.stamp_ns, view.box.left, view.box.top,
        view.box.right, view.box.bottom, gaze ? "true" : "false", partial_view ? "true" : "false");
      near_last_command_image_stamp_ns_ = view.valid ? view.stamp_ns : near_last_image_stamp_ns_;
      bool selected_reachable = false;
      ++motion_steps;
      RCLCPP_INFO(get_logger(), "AUTOMATIC_RGB_MOTION_BUDGET commands=%zu/%zu cycle=%zu/%zu "
        "WAYPOINT_CHECKS_NOT_MOTION", motion_steps, motion_limit, step, cycle_limit);
      bool pre_output_replan=false, observation_replan=false, planning_blocked=false;
      const auto generation_before_plan = matched_observation_generation_;
      frozen_travel_reservation_refused_=false;
      if (!ExecuteVisualPose(last_goal, state, "AUTOMATIC_RGB_STEP_" + std::to_string(step),
        approach_microstep_m_, angle_limit, &last_trajectory, &last_goal, &selected_reachable,
        false, false, &planning_blocked, &pre_output_replan, &observation_replan)) {
        if (planning_blocked && LevelTopDownActive() && checkpoint_final_center_ready_ &&
          !cancel_requested_ && rclcpp::ok()) {
          --motion_steps;  // Explicit planning rejection: no arm output occurred.
          const bool adopted=TryLevelAttitudeReplan(original_waypoints,waypoints,cursor,
            pre_waypoints.size(),goal,correction,view.stamp_ns,tool_to_camera,state);
          completed_reachable_cursor=waypoints.size()+1;
          if (!adopted) {
            PublishDiagnostic("FROZEN_LEVEL_ATTITUDE_WAIT_VALID_PATH_NO_OUTPUT");
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
          }
          // Both outcomes reacquire the original RGB/TF/feedback admission.
          // A planning-only review consumes no motion or observation quota.
          continue;
        }
        if (frozen_travel_reservation_refused_ && !cancel_requested_ && rclcpp::ok()) {
          --motion_steps;  // Reservation refused BEFORE ExecuteArmTrajectory.
          if (!ReviewFrozenRemainingTravel(waypoints,cursor,pre_waypoints.size(),tool_to_camera)) {
            if (!cancel_requested_ && rclcpp::ok()) {Fail("FROZEN_REMAINING_TRAVEL_REVIEW_INVALID");}
            return;
          }
          completed_reachable_cursor=waypoints.size()+1;
          // Discard this microplan. Next iteration gets new RGB, TF and actual
          // state; a no-output budget review consumes no motion/cycle quota.
          continue;
        }
        if ((observation_replan || (pre_output_replan &&
            matched_observation_generation_ != generation_before_plan)) &&
          !cancel_requested_ && rclcpp::ok()) {
          completed_reachable_cursor = waypoints.size()+1;
          PublishDiagnostic("RGB_TF_DISCARD_PLAN_REACQUIRE_REPLAN_SAME_WAYPOINT_NO_REPLAY");
          ++step;continue;
        }
        Fail("AUTOMATIC_RGB_STEP_EXECUTION_FAILED"); return;
      }
      ++step;
      completed_reachable_cursor = waypoints.size() + 1;
      if (selected_reachable) {
        const auto & p = last_goal.pose;
        completed_reachable = {{p.position.x, p.position.y, p.position.z},
          {p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w}};
        completed_reachable_cursor = cursor;
      }
    }
    if (cancel_requested_) {return;}
    if (!checkpoint_final_center_ready_ || !capture_confirmed || last_trajectory.points.empty() ||
      !WaitApproachVisualBox() || !FreshFaceInsideJaws() ||
      !EnsureRealTopDownLanding(last_goal, last_trajectory)) {
      Fail("AUTOMATIC_RGB_CAPTURE_UNCONFIRMED_NO_CLOSE"); return;
    }
    geometry_msgs::msg::PoseStamped retreat;
    retreat.header = last_goal.header; retreat.pose = pre_waypoints.back();
    if (checkpoint_resume_active_) {
      if (!FrozenOriginalRetreat(retreat))
      {Fail("FROZEN_RESUME_ORIGINAL_RETREAT_MISSING_NO_CLOSE");return;}
      if (!ReviewFrozenRetreatBeforeClose(retreat))
      {Fail("FROZEN_RESUME_RETREAT_REVIEW_FAILED_NO_CLOSE");return;}
    }
    PublishDiagnostic("AUTOMATIC_RGB_MODEL_CAPTURE_CONFIRMED");
    FinishGraspAndLift(retreat);
  }

  // Called only between completed arm segments or while holding. A worker-local
  // observation draft reuses every original same-frame/TF/feedback/identity
  // check without replacing the steering model while near samples accumulate.
  int TryFinalizeGuidanceCenter(int64_t live_stamp)
  {
    if(checkpoint_final_center_ready_) {return 1;}
    if(cancel_requested_ || !rclcpp::ok() || !terminal_target_frozen_ ||
      !checkpoint_model_committed_ || live_stamp<=guidance_last_center_attempt_stamp_) {return 0;}
    {
      std::lock_guard<std::mutex> lock(target_mutex_);
      const auto c=center_observations_.find(live_stamp);
      const auto d=rgbd_observations_.find(live_stamp);
      if(c==center_observations_.end() || d==rgbd_observations_.end() ||
        !d->second.first.qualified || d->second.first.coverage<.5 || d->second.first.samples<100)
      {return 0;}
    }
    auto draft=DraftCoarseObservation();
    draft.reliable_depth_models_=guidance_near_models_;
    struct Flags {
      GraspLiftExecutor & n;bool frozen,coarse,moving,local;
      explicit Flags(GraspLiftExecutor & value):n(value),frozen(n.terminal_target_frozen_),
        coarse(n.coarse_depth_tracking_),moving(n.coarse_motion_in_progress_),local(n.coarse_localization_active_) {
        n.terminal_target_frozen_=false;n.coarse_depth_tracking_=true;
        n.coarse_motion_in_progress_=false;n.coarse_localization_active_=true;
      }
      ~Flags(){n.terminal_target_frozen_=frozen;n.coarse_depth_tracking_=coarse;
        n.coarse_motion_in_progress_=moving;n.coarse_localization_active_=local;}
    } flags(*this);
    geometry_msgs::msg::PointStamped point;
    rclcpp::Time stamp(0,0,get_clock()->get_clock_type());bool predicted=false;LockedRgbView candidate;
    if(!ObserveLockedTargetOnce(point,stamp,predicted,nullptr,nullptr,nullptr,&candidate,true,&draft) ||
      predicted || !candidate.valid || candidate.recovering || !candidate.measured_rgbd ||
      !candidate.geometric_center_valid ||
      candidate.measured_color_range_m>terminal_depth_lock_range_m_+grasp_landing_tolerance_m_)
    {return 0;}
    if(candidate.stamp_ns<=guidance_last_center_attempt_stamp_) {return 0;}
    guidance_last_center_attempt_stamp_=candidate.stamp_ns;
    guidance_near_models_=std::move(draft.reliable_depth_models_);
    auto previous=std::move(reliable_depth_models_);
    reliable_depth_models_=guidance_near_models_;
    const bool consistent=ReliableDepthCentersConsistent();
    if(!consistent) {
      reliable_depth_models_=std::move(previous);
      RCLCPP_INFO(get_logger(),"GUIDANCE_NEAR_CENTER_COLLECTED stamp=%ld history=%zu "
        "NO_STEERING_MODEL_MUTATION_NO_CLOSE",candidate.stamp_ns,guidance_near_models_.size());
      return 0;
    }
    const auto old_source=near_seed_stamp_ns_;
    // This is a NEW real near measurement, not renewal of the old model. Its
    // full original path and retreat will be planned before any next output.
    checkpoint_original_retreat_ready_=false;checkpoint_original_retreat_={};
    checkpoint_resume_active_=false;
    if(!FreezeReliableDepthModel("NEAR_CENTER_REFINED_AFTER_TEMPORARY_GUIDANCE")) {return -1;}
    if(!checkpoint_final_center_ready_) {return -1;}
    guidance_near_models_.clear();
    RCLCPP_INFO(get_logger(),"GUIDANCE_FINAL_CENTER_COMMITTED old_stamp=%ld new_stamp=%ld "
      "center_base=(%.9f,%.9f,%.9f) REPLAN_ORIGINAL_PATH_AND_RETREAT_NO_OLD_TRAJECTORY",
      old_source,near_seed_stamp_ns_,locked_center_.center.x,locked_center_.center.y,locked_center_.center.z);
    return 1;
  }

  bool WaitFinalizeGuidanceCenter()
  {
    PublishState("TERMINAL_CENTER_ACQUISITION_HOLDING");
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::duration<double>(scene_wait_s_);
    while(rclcpp::ok() && !cancel_requested_ && std::chrono::steady_clock::now()<deadline) {
      int64_t stamp=0;
      {std::lock_guard<std::mutex> lock(visual_mutex_);
        stamp=rclcpp::Time(qualified_box_message_.header.stamp).nanoseconds();}
      const int result=TryFinalizeGuidanceCenter(stamp);
      if(result!=0) {return result>0;}
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
  }

  // Only preview the SAME prefix bounds enforced again by ExecuteVisualPose.
  // A feasible full candidate is not enough if its first executable prefix is
  // rejected or consists solely of cancelling wrist-joint motion.
  bool LevelAttitudePrefixUsable(const trajectory_msgs::msg::JointTrajectory & trajectory,
    const moveit::core::RobotState & start) const
  {
    if (trajectory.points.empty()) {return false;}
    const auto anchor=ApproachAnchor();
    const Eigen::Vector3d capture(anchor[0],anchor[1],anchor[2]);
    const Eigen::Vector3d tip(0,0,gripper_tip_offset_m_);
    const auto initial=start.getGlobalLinkTransform(end_effector_link_);
    const double angle_limit=.01745329252;
    const double wrist_limit=approach_microstep_m_+2*gripper_tip_offset_m_*std::sin(angle_limit/2);
    std::size_t accepted=0;Eigen::Isometry3d last=initial;
    for (const auto & point:trajectory.points) {
      if (point.positions.size()!=trajectory.joint_names.size()) {return false;}
      moveit::core::RobotState sample(start);bool inside=true;
      for (std::size_t i=0;i<point.positions.size();++i) {
        if (!std::isfinite(point.positions[i]) || std::abs(point.positions[i]-
          start.getVariablePosition(trajectory.joint_names[i]))>.08) {inside=false;break;}
        sample.setVariablePosition(trajectory.joint_names[i],point.positions[i]);
      }
      if (!inside) {break;}
      sample.update();const auto pose=sample.getGlobalLinkTransform(end_effector_link_);
      if ((pose.translation()-initial.translation()).norm()>wrist_limit+1e-6 ||
        (pose*tip-initial*tip).norm()>approach_microstep_m_+1e-6 ||
        (pose*capture-initial*capture).norm()>approach_microstep_m_+1e-6 ||
        Eigen::Quaterniond(initial.rotation()).angularDistance(Eigen::Quaterniond(pose.rotation()))>
          angle_limit+1e-6) {break;}
      ++accepted;last=pose;
    }
    return accepted>=2 && ((last*capture-initial*capture).norm()>=.00025 ||
      Eigen::Quaterniond(initial.rotation()).angularDistance(Eigen::Quaterniond(last.rotation()))>=.002);
  }

  bool TryLevelAttitudeReplan(const std::vector<geometry_msgs::msg::Pose> & original,
    std::vector<geometry_msgs::msg::Pose> & waypoints,std::size_t cursor,std::size_t pre_count,
    const grasp_geometry::DirectedPose & failed_goal,const Eigen::Vector3d & correction,
    int64_t image_stamp,const Eigen::Isometry3d & tool_to_camera,
    const std::shared_ptr<moveit::core::RobotState> & start)
  {
    namespace gg=grasp_geometry;
    if (cancel_requested_ || !LevelTopDownActive() || !checkpoint_final_center_ready_ ||
      !checkpoint_model_committed_ || !locked_center_valid_ || !arm_ || !start ||
      real_trajectory_observation_active_ || original.size()!=waypoints.size() ||
      cursor>=original.size() || pre_count>original.size() || !correction.allFinite() ||
      !tool_to_camera.matrix().allFinite() || image_stamp<=0) {return false;}
    geometry_msgs::msg::PoseStamped retreat;
    if (!FrozenOriginalRetreat(retreat)) {return false;}
    const auto anchor=ApproachAnchor();const auto & base=original[cursor].orientation;
    const gg::Quaternion baseline{base.x,base.y,base.z,base.w};
    const double scale=correction.norm()>near_depth_prediction_max_travel_m_ ?
      near_depth_prediction_max_travel_m_/correction.norm():1.;
    for (double degrees:{-1.,1.,-2.,2.,-5.,5.}) {
      if (cancel_requested_ || !rclcpp::ok()) {return false;}
      auto candidate=waypoints;
      geometry_msgs::msg::PoseStamped next;next.header.frame_id=lift_reference_frame_;
      try {
        const auto to_message=[](const gg::DirectedPose & p) {
            geometry_msgs::msg::Pose result;
            result.position.x=p.origin[0];result.position.y=p.origin[1];result.position.z=p.origin[2];
            result.orientation.x=p.orientation[0];result.orientation.y=p.orientation[1];
            result.orientation.z=p.orientation[2];result.orientation.w=p.orientation[3];return result;
          };
        const double angle=degrees*std::acos(-1.)/180.;
        const auto adjusted=gg::LevelPitchAtSameReference(failed_goal,baseline,anchor,angle);
        if (gg::QuaternionDistance(adjusted.orientation,failed_goal.orientation)<1e-6) {continue;}
        next.pose=to_message(adjusted);
        for (std::size_t i=cursor;i<candidate.size();++i) {
          const auto & p=original[i];
          const gg::DirectedPose nominal{{p.position.x,p.position.y,p.position.z},
            {p.orientation.x,p.orientation.y,p.orientation.z,p.orientation.w}};
          // The adopted attitude carries through every remaining waypoint;
          // all physical reference positions, including height, are unchanged.
          candidate[i]=to_message(gg::LevelPitchAtSameReference(nominal,
            nominal.orientation,anchor,angle));
        }
      } catch (const std::invalid_argument &) {continue;}
      std::vector<geometry_msgs::msg::Pose> remaining(candidate.begin()+cursor,candidate.end());
      for (std::size_t i=0;i<remaining.size();++i) {
        if (cursor+i<pre_count) {continue;}
        remaining[i].position.x+=correction.x()*scale;
        remaining[i].position.y+=correction.y()*scale;
        remaining[i].position.z+=correction.z()*scale;
      }
      moveit_msgs::msg::RobotTrajectory entry,tail,withdrawal;std::string rejection;
      const std::string label="FROZEN_LEVEL_ATTITUDE_"+std::to_string(degrees);
      if (!PlanArmCartesianFromState(next,label,start,entry) ||
        !RealTrajectoryWithinLimits(entry.joint_trajectory,rejection) ||
        !LevelAttitudePrefixUsable(entry.joint_trajectory,*start)) {continue;}
      const auto entry_end=StateAtTrajectoryEnd(entry.joint_trajectory,label+"_ENTRY_END");
      if (!entry_end || !PlanArmCartesianWaypointsFromState(remaining,lift_reference_frame_,
          label+"_REMAINING",entry_end,tail) ||
        !RealTrajectoryWithinLimits(tail.joint_trajectory,rejection)) {continue;}
      const auto landing=StateAtTrajectoryEnd(tail.joint_trajectory,label+"_LANDING");
      if (!landing || !PlanArmCartesianFromState(retreat,label+"_ORIGINAL_RETREAT",landing,withdrawal) ||
        !RealTrajectoryWithinLimits(withdrawal.joint_trajectory,rejection)) {continue;}
      moveit::core::RobotState sampled(*start);std::vector<gg::Point> cameras;
      const auto camera=[&]() {const auto p=(sampled.getGlobalLinkTransform(end_effector_link_)*
          tool_to_camera).translation();cameras.push_back({p.x(),p.y(),p.z()});};
      camera();double seconds=0;
      for (const auto * plan:{&entry,&tail}) {
        for (const auto & point:plan->joint_trajectory.points) {
          for (std::size_t i=0;i<point.positions.size();++i) {
            sampled.setVariablePosition(plan->joint_trajectory.joint_names[i],point.positions[i]);
          }
          sampled.update();camera();
        }
        const auto & d=plan->joint_trajectory.points.back().time_from_start;
        seconds+=d.sec+d.nanosec*1e-9;
      }
      const auto after=FreshMeasuredState(label+"_COMMIT");bool unchanged=bool(after);
      for (const auto & name:entry.joint_trajectory.joint_names) {
        if (!after || std::abs(after->getVariablePosition(name)-start->getVariablePosition(name))>.002)
        {unchanged=false;break;}
      }
      const double image_age=(now().nanoseconds()-image_stamp)*1e-9;
      double age=near_path_max_age_s_,limit=near_path_max_travel_m_;
      const double charged=std::max(near_reviewed_camera_travel_m_,near_camera_travel_m_);
      if (!unchanged || cancel_requested_ || image_age<0 || image_age>target_timeout_s_ ||
        !frozen_checkpoint::ReconcileReviewedRemainingBudget(near_path_allowance_ready_,
          near_path_max_age_s_,near_path_max_travel_m_,(now().nanoseconds()-near_seed_stamp_ns_)*1e-9,
          charged,seconds,near_depth::ReviewedCameraArc(cameras),age,limit)) {continue;}
      const double old_limit=near_path_max_travel_m_,old_resume=checkpoint_resume_max_travel_m_;
      near_path_max_travel_m_=limit;checkpoint_resume_max_travel_m_=limit;
      if (!PersistFrozenModel()) {
        near_path_max_travel_m_=old_limit;checkpoint_resume_max_travel_m_=old_resume;return false;
      }
      waypoints.swap(candidate);
      RCLCPP_INFO(get_logger(),"%s ACCEPTED entry_points=%zu tail_points=%zu retreat_points=%zu "
        "SAME_FROZEN_CENTER_SAME_TIP_LEVEL_JAWS_ORIGINAL_LIMITS_REPLAN_BEFORE_OUTPUT",
        label.c_str(),entry.joint_trajectory.points.size(),tail.joint_trajectory.points.size(),
        withdrawal.joint_trajectory.points.size());
      PublishDiagnostic("FROZEN_LEVEL_ATTITUDE_PATH_REVIEW_ACCEPTED");return true;
    }
    return false;
  }

  bool ReviewFrozenRemainingTravel(const std::vector<geometry_msgs::msg::Pose> & waypoints,
    std::size_t cursor,std::size_t pre_count,const Eigen::Isometry3d & tool_to_camera)
  {
    if (!checkpoint_resume_active_ || !checkpoint_model_committed_ || !terminal_target_frozen_ ||
      coarse_depth_tracking_ || !locked_center_valid_ || waypoints.empty() ||
      cursor>waypoints.size() || pre_count>waypoints.size() || !arm_ ||
      !tool_to_camera.matrix().allFinite()) {return false;}
    const auto first_index=std::min(cursor,waypoints.size()-1);
    PublishState("FROZEN_TRAVEL_REVIEW_HOLDING");
    while (rclcpp::ok() && !cancel_requested_) {
      geometry_msgs::msg::PointStamped reference;
      rclcpp::Time stamp(0,0,get_clock()->get_clock_type());bool predicted=false,observed=false;
      LockedRgbView view;
      {
        struct ReviewScope {bool & flag;~ReviewScope(){flag=false;}} scope{frozen_travel_review_only_};
        frozen_travel_review_only_=true;
        observed=ObserveLockedTarget(reference,stamp,predicted,nullptr,nullptr,nullptr,&view,true,false);
      }
      observed=observed && view.valid && view.correction.allFinite() &&
        near_rgb_association_bad_frames_seen_==0;
      // Review the SAME bounded RGB translation used by AutomaticRgbApproach,
      // not an uncorrected nominal tail that cannot authorize its next step.
      std::vector<geometry_msgs::msg::Pose> remaining(waypoints.begin()+first_index,waypoints.end());
      const double scale=view.correction.norm()>near_depth_prediction_max_travel_m_ ?
        near_depth_prediction_max_travel_m_/view.correction.norm() : 1.;
      for (std::size_t i=0;i<remaining.size();++i) {
        if (LevelTopDownActive() && first_index+i<pre_count) {continue;}
        remaining[i].position.x+=view.correction.x()*scale;
        remaining[i].position.y+=view.correction.y()*scale;
        remaining[i].position.z+=view.correction.z()*scale;
      }
      const auto start=observed ? FreshMeasuredState("FROZEN_TRAVEL_REVIEW_START") : nullptr;
      moveit_msgs::msg::RobotTrajectory plan;std::string rejection;
      if (start && PlanArmCartesianWaypointsFromState(remaining,lift_reference_frame_,
          "FROZEN_TRAVEL_REVIEW_REMAINING",start,plan) &&
        RealTrajectoryWithinLimits(plan.joint_trajectory,rejection)) {
        moveit::core::RobotState sampled(*start);
        std::vector<grasp_geometry::Point> cameras;
        const auto append_camera=[&]() {
            const Eigen::Vector3d p=(sampled.getGlobalLinkTransform(end_effector_link_)*tool_to_camera).translation();
            cameras.push_back({p.x(),p.y(),p.z()});
          };
        append_camera();
        for (const auto & point:plan.joint_trajectory.points) {
          for (std::size_t i=0;i<plan.joint_trajectory.joint_names.size();++i) {
            sampled.setVariablePosition(plan.joint_trajectory.joint_names[i],point.positions.at(i));
          }
          sampled.update();append_camera();
        }
        const double arc=near_depth::ReviewedCameraArc(cameras);
        const auto after=FreshMeasuredState("FROZEN_TRAVEL_REVIEW_END");
        bool same_start=bool(after);
        for (const auto & name:plan.joint_trajectory.joint_names) {
          if (!after || std::abs(after->getVariablePosition(name)-start->getVariablePosition(name))>.002)
          {same_start=false;break;}
        }
        const auto & duration=plan.joint_trajectory.points.back().time_from_start;
        double age=near_path_max_age_s_,limit=near_path_max_travel_m_;
        const double charged=std::max(near_reviewed_camera_travel_m_,near_camera_travel_m_);
        if (same_start && frozen_checkpoint::ReconcileReviewedRemainingBudget(near_path_allowance_ready_,
          near_path_max_age_s_,near_path_max_travel_m_,(now().nanoseconds()-near_seed_stamp_ns_)*1e-9,
          charged,duration.sec+duration.nanosec*1e-9,arc,age,limit)) {
          const double old_limit=near_path_max_travel_m_;
          near_path_max_travel_m_=limit;checkpoint_resume_max_travel_m_=limit;
          if (!PersistFrozenModel()) {return false;}
          frozen_travel_review_requested_=false;
          RCLCPP_INFO(get_logger(),"FROZEN_REMAINING_TRAVEL_REVIEW_ACCEPTED old_limit=%.9f "
            "charged=%.9f measured=%.9f remaining_arc=%.9f new_limit=%.9f "
            "source_stamp=%ld NO_NEW_DEPTH_NO_ADDED_SLACK_NO_TRAJECTORY_REPLAY",old_limit,
            charged,near_camera_travel_m_,arc,limit,near_seed_stamp_ns_);
          PublishDiagnostic("FROZEN_REMAINING_TRAVEL_REVIEW_ACCEPTED_REPLAN_FROM_ACTUAL");
          return true;
        }
      }
      RCLCPP_WARN_THROTTLE(get_logger(),*get_clock(),2000,
        "FROZEN_REMAINING_TRAVEL_REVIEW_WAIT observed=%d reason=%s NO_MOTION_OUTPUT",
        observed,rejection.c_str());
      std::this_thread::sleep_for(std::chrono::milliseconds(250));
    }
    return false;
  }

  bool WaitCoarseDepthView(geometry_msgs::msg::PointStamped & reference, LockedRgbView & view,
    bool * frozen_handoff = nullptr)
  {
    if (frozen_handoff) {*frozen_handoff = false;}
    coarse_depth_quality_declined_ = false;
    const auto try_handoff = [&]() {
        if (!frozen_handoff || !geometric_center_grasp_enabled_ ||
          !quality_driven_depth_stage_enabled_ || !coarse_depth_tracking_ ||
          coarse_motion_in_progress_ || terminal_target_frozen_ ||
          !ReliableDepthCentersConsistent()) {return false;}
        // Consistency alone is not a close-range acquisition: three far
        // measurements can share the same bias. Reuse the successful route's
        // quality decline or measured pregrasp boundary, without a new range
        // threshold. At either handoff keep the existing model available even
        // when close-range depth can no longer produce a new center.
        if (!coarse_depth_quality_declined_ && !collecting_terminal_center_) {return false;}
        // An attempted freeze ends this acquisition even if rejected. Never
        // spend another rough step to work around a failed original gate.
        *frozen_handoff = FreezeReliableDepthModel(coarse_depth_quality_declined_ ?
          "DEPTH_QUALITY_DECLINED" : "PREGRASP_CENTER_READY");
        return true;
      };
    // A frame's unchanged freshness budget is not the whole acquisition
    // deadline. One image can expire while its exact TF/RGB-D arrives; hold
    // without output and try a NEW snapshot within the existing scene wait.
    // ObserveLockedTarget still pins/checks each individual image at 0.6 s.
    auto deadline = std::chrono::steady_clock::now() +
      std::chrono::duration<double>(scene_wait_s_);
    while (rclcpp::ok() && !cancel_requested_) {
      if (try_handoff()) {return false;}
      if (std::chrono::steady_clock::now() >= deadline) {
        if (frozen_handoff || !coarse_history_repair_waiting_) {break;}
        // A single acquisition window is not a failed task. Before retaining
        // this repair wait, use the original cancel ACK and measured settling
        // protocol; the existing parent already recognizes its waiting state.
        if (!BeginMatchedObservationWait()) {return false;}
        PublishDiagnostic("COARSE_HISTORY_REPAIR_KEEP_TASK_WAIT_NEW_INPUT_NO_OUTPUT");
        deadline = std::chrono::steady_clock::now() + std::chrono::duration<double>(scene_wait_s_);
      }
      bool feedback_valid=false;
      double feedback_age=0,feedback_receipt_age=-1;
      {
        std::lock_guard<std::mutex> lock(feedback_mutex_);
        feedback_age = (now()-rclcpp::Time(latest_joint_state_.header.stamp,
          get_clock()->get_clock_type())).seconds();
        if (joint_state_received_time_ != std::chrono::steady_clock::time_point{}) {
          feedback_receipt_age=std::chrono::duration<double>(std::chrono::steady_clock::now()-
            joint_state_received_time_).count();
        }
        feedback_valid=feedback_age>=0 && feedback_age<=target_timeout_s_ &&
          feedback_receipt_age>=0 && feedback_receipt_age<=target_timeout_s_;
        for (int axis=1; axis<=6; ++axis) {
          if (!std::isfinite(JointPosition(latest_joint_state_,
            "joint"+std::to_string(axis)))) {feedback_valid=false;}
        }
      }
      if (!feedback_valid) {
        RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 1000,
          "COARSE_ACQUISITION_WAIT_FRESH_FEEDBACK source_age_s=%.6f receipt_age_s=%.6f "
          "fresh_limit_s=%.6f NO_MOTION_OUTPUT", feedback_age,feedback_receipt_age,target_timeout_s_);
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
        continue;  // Bounded no-output acquisition, never stale-feedback motion.
      }
      bool predicted = false;
      rclcpp::Time stamp(0, 0, get_clock()->get_clock_type());
      const bool observed = ObserveLockedTarget(reference, stamp, predicted, nullptr, nullptr,
        nullptr, &view, true, frozen_handoff == nullptr);
      if (try_handoff()) {return false;}
      if (observed &&
        view.measured_rgbd && !predicted && !view.recovering &&
        view.stamp_ns > near_last_command_image_stamp_ns_) {
        // Give a newly forming exact-frame group the unused original image
        // pairing margin before moving out of this view. This is opportunistic,
        // NOT a new prerequisite for a rough step: once that margin or the
        // acquisition window is nearly spent, return the admitted rough view.
        // No adjacent-frame donation, age renewal or extra task timeout.
        const double center_group_image_age = (now().nanoseconds()-view.stamp_ns)*1e-9;
        if (geometric_center_grasp_enabled_ && quality_driven_depth_stage_enabled_ &&
          coarse_depth_tracking_ && !coarse_motion_in_progress_ && !terminal_target_frozen_ &&
          view.geometric_center_valid && !reliable_depth_models_.empty() &&
          reliable_depth_models_.size() < 3 && center_group_image_age >= 0 &&
          center_group_image_age < .75*target_timeout_s_ &&
          std::chrono::steady_clock::now()+std::chrono::milliseconds(20) < deadline) {
          RCLCPP_INFO_THROTTLE(get_logger(), *get_clock(), 1000,
            "COARSE_CENTER_GROUP_OPPORTUNITY history=%zu/3 ORIGINAL_PAIR_MARGIN_NO_OUTPUT",
            reliable_depth_models_.size());
          std::this_thread::sleep_for(std::chrono::milliseconds(20));
          continue;
        }
        return rclcpp::ok() && !cancel_requested_;
      }
      if (coarse_depth_quality_declined_) {return false;}
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    RCLCPP_WARN(get_logger(),"COARSE_ACQUISITION_ENDED reason=%s NO_MOTION_OUTPUT",
      !rclcpp::ok() || cancel_requested_ ? "CANCELLED" : "SCENE_WAIT_EXPIRED");
    if (frozen_handoff) {
      PublishDiagnostic("COARSE_FREEZE_UNAVAILABLE_NO_NEW_CENTER_NO_MOTION");
      RCLCPP_WARN(get_logger(), "COARSE_FREEZE_UNAVAILABLE history=%zu consistent=%d "
        "last_observation_rejection=%s NO_INFINITE_CENTER_WAIT_NO_ROUGH_ADVANCE",
        reliable_depth_models_.size(), ReliableDepthCentersConsistent(),
        near_observation_rejection_reason_.c_str());
    }
    return false;
  }

  bool RejectTerminalFreeze(const std::string & reason)
  {
    terminal_freeze_rejection_reason_ = reason;
    PublishDiagnostic("TERMINAL_FREEZE_REJECTED:"+reason);
    RCLCPP_WARN(get_logger(), "TERMINAL_FREEZE_REJECTED reason=%s NO_SAFETY_BYPASS_NO_ROUGH_ADVANCE",
      reason.c_str());
    return false;
  }

  bool CommitTerminalDepthLock(const geometry_msgs::msg::PointStamped & reference,
    const LockedRgbView & view, bool quality_handoff = false)
  {
    if (!automatic_rgb_approach_enabled_ || !coarse_depth_tracking_ || terminal_target_frozen_)
    {return RejectTerminalFreeze("COMMIT_STAGE_NOT_COARSE_OR_ALREADY_FROZEN");}
    if (!view.valid || !view.measured_rgbd || view.recovering)
    {return RejectTerminalFreeze("COMMIT_VIEW_NOT_COMPLETE_MEASURED_RGBD");}
    if (!visual_grasp::FullView(view.box)) {return RejectTerminalFreeze("COMMIT_RGB_NOT_FULL_VIEW");}
    if (reference.header.frame_id != lift_reference_frame_)
    {return RejectTerminalFreeze("COMMIT_REFERENCE_FRAME_MISMATCH");}
    if (!std::isfinite(reference.point.x) || !std::isfinite(reference.point.y) ||
      !std::isfinite(reference.point.z)) {return RejectTerminalFreeze("COMMIT_NONFINITE_REFERENCE");}
    if (view.stamp_ns <= 0 || !std::isfinite(view.measured_color_range_m) ||
      view.measured_color_range_m <= .001) {return RejectTerminalFreeze("COMMIT_INVALID_STAMP_OR_RANGE");}
    if (!quality_handoff &&
      view.measured_color_range_m > terminal_depth_lock_range_m_ + grasp_landing_tolerance_m_)
    {return RejectTerminalFreeze("COMMIT_LEGACY_RANGE_NOT_REACHED");}
    if (quality_handoff && (!quality_driven_depth_stage_enabled_ || reliable_depth_models_.size() < 3))
    {return RejectTerminalFreeze("COMMIT_RELIABLE_HISTORY_UNAVAILABLE");}
    if (quality_handoff && (reference != reliable_depth_models_.back().reference ||
      view.stamp_ns != reliable_depth_models_.back().view.stamp_ns))
    {return RejectTerminalFreeze("COMMIT_HISTORY_SOURCE_MISMATCH");}
    if (!std::isfinite(view.measured_size_m) || !std::isfinite(view.measured_min_size_m) ||
      view.measured_size_m < min_object_size_m_ || view.measured_size_m > max_object_size_m_ ||
      view.measured_min_size_m < min_object_size_m_) {return RejectTerminalFreeze("COMMIT_OBJECT_SIZE_REJECTED");}
    {
      std::lock_guard<std::mutex> lock(target_mutex_);
      if (geometric_center_grasp_enabled_) {
        if (!CenterReferenceReady()) {return RejectTerminalFreeze("COMMIT_CAPTURE_REFERENCE_NOT_READY");}
        if (!view.geometric_center_valid ||
          view.geometric_center.source.header.frame_id != lift_reference_frame_ ||
          rclcpp::Time(view.geometric_center.source.header.stamp).nanoseconds() != view.stamp_ns ||
          !SameCenterSurface(reference, view.geometric_center.source))
        {return RejectTerminalFreeze("COMMIT_GEOMETRIC_CENTER_PROVENANCE_MISMATCH");}
        locked_center_ = view.geometric_center;
        locked_center_valid_ = true;
      }
      locked_target_reference_ = reference;
      locked_target_reference_.header.stamp = rclcpp::Time(view.stamp_ns);
      locked_object_size_m_ = view.measured_size_m;
      locked_object_min_size_m_ = view.measured_min_size_m;
    }
    // Exactly one deliberate late-stage refresh. Later measurements cannot
    // replenish this seed or replace the target, even when depth is available.
    near_seed_ = {view.box, view.measured_color_range_m, true};
    near_seed_stamp_ns_ = near_seed_image_stamp_ns_ = view.stamp_ns;
    near_last_image_stamp_ns_ = near_last_command_image_stamp_ns_ = view.stamp_ns;
    near_last_camera_origin_ = tf2::Vector3(view.camera_origin_reference.x(),
      view.camera_origin_reference.y(), view.camera_origin_reference.z());
    checkpoint_seed_camera_origin_={view.camera_origin_reference.x(),view.camera_origin_reference.y(),view.camera_origin_reference.z()};
    near_camera_travel_m_ = 0;
    near_path_allowance_ready_ = false;
    near_rgb_association_bad_frames_seen_ = 0;
    near_last_bad_association_stamp_ns_ = 0;
    coarse_depth_tracking_ = false;
    terminal_target_frozen_ = true;
    coarse_localization_active_ = false;
    checkpoint_model_committed_=true;
    checkpoint_final_center_ready_=!quality_driven_depth_stage_enabled_ ||
      view.measured_color_range_m<=terminal_depth_lock_range_m_+grasp_landing_tolerance_m_;
    RCLCPP_INFO(get_logger(),"CENTER_MODEL_PURPOSE final_center_ready=%d range=%.6f "
      "existing_near_range=%.6f TEMPORARY_GUIDANCE_NEVER_AUTHORIZES_CLOSE",
      checkpoint_final_center_ready_,view.measured_color_range_m,
      terminal_depth_lock_range_m_+grasp_landing_tolerance_m_);
    PublishDiagnostic("TERMINAL_RGBD_TARGET_FROZEN_RGB_CORRECTION_ONLY");
    RCLCPP_INFO(get_logger(),
      "TERMINAL_RGBD_TARGET_FROZEN image_stamp=%ld range=%.6f "
      "base=(%.9f,%.9f,%.9f) size=%.6f NO_LATER_DEPTH_RELOCK",
      view.stamp_ns, view.measured_color_range_m, reference.point.x, reference.point.y,
      reference.point.z, view.measured_size_m);
    if (!PersistFrozenModel()) {return RejectTerminalFreeze("COMMIT_CHECKPOINT_PERSIST_FAILED");}
    return true;
  }

  bool FreezeReliableDepthModel(const std::string & reason)
  {
    terminal_freeze_rejection_reason_.clear();
    if (!quality_driven_depth_stage_enabled_ || reliable_depth_models_.size() < 3 ||
      !ReliableDepthCentersConsistent() ||
      !coarse_depth_tracking_ || terminal_target_frozen_)
    {return RejectTerminalFreeze("STAGE_OR_RELIABLE_CENTER_GROUP_NOT_READY");}
    if (cancel_requested_ || !rclcpp::ok()) {return RejectTerminalFreeze("CANCELLED_OR_SHUTDOWN");}
    const auto model = reliable_depth_models_.back();  // No invented fresh measurement or timestamp.
    // The last accepted step has settled. Validate TODAY's RGB identity and
    // exact image-time ego-motion/fresh physical feedback before any next output.
    coarse_depth_tracking_ = false; terminal_target_frozen_ = true;
    geometry_msgs::msg::PointStamped visible;
    rclcpp::Time stamp(0, 0, get_clock()->get_clock_type());
    bool predicted = false; LockedRgbView live;
    near_observation_rejection_reason_.clear();
    const bool observed = ObserveLockedTarget(visible, stamp, predicted, nullptr, nullptr,
      nullptr, &live, true, false);
    coarse_depth_tracking_ = true; terminal_target_frozen_ = false;
    if (!observed) {return RejectTerminalFreeze("LIVE_OBSERVATION:"+
        (near_observation_rejection_reason_.empty() ? std::string("UNAVAILABLE") : near_observation_rejection_reason_));}
    if (!live.valid || live.recovering || !visual_grasp::FullView(live.box))
    {return RejectTerminalFreeze("LIVE_RGB_NOT_FULL_VIEW");}
    if (!visual_grasp::Associated(model.view.box, live.box, .12+1e-6))
    {return RejectTerminalFreeze("LIVE_RGB_HISTORY_ASSOCIATION_MISMATCH");}
    if (!CommitTerminalDepthLock(model.reference, model.view, true)) {return false;}
    PublishDiagnostic("QUALITY_DRIVEN_TERMINAL_MODEL_FROZEN:"+reason);
    RCLCPP_INFO(get_logger(), "QUALITY_DRIVEN_TERMINAL_MODEL_FROZEN reason=%s "
      "measurement_stamp=%ld current_rgb_stamp=%ld measurement_age_s=%.6f "
      "range_at_measurement=%.6f NOT_NEW_DEPTH_NO_FIXED_SWITCH_RANGE",
      reason.c_str(), model.view.stamp_ns, stamp.nanoseconds(),
      (now().nanoseconds()-model.view.stamp_ns)*1e-9, model.view.measured_color_range_m);
    if (!p4_open_loop_enabled_ && target_directed_grasp_enabled_ &&
      !visual_microsteps_enabled_ && LevelTopDownActive())
    {
      // This handoff authorizes PLANNING ONLY. The original AUTO1 caller first
      // checks both complete paths; AutomaticRgbApproach then derives their
      // finite allowance and rechecks live RGB/TF/feedback before any output.
      // Charge the same genuine measurement-to-live displacement here, rather
      // than rejecting it against the pre-plan 30mm extra-correction budget.
      // Only the observed camera/RGB bookkeeping advances, NEVER the depth
      // seed, frozen target, measurement age or reviewed-allowance-ready flag.
      if (live.stamp_ns < model.view.stamp_ns ||
        !live.camera_origin_reference.allFinite() ||
        !model.view.camera_origin_reference.allFinite())
      {return RejectTerminalFreeze("HANDOFF_CAMERA_OR_STAMP_INVALID");}
      near_camera_travel_m_ =
        (live.camera_origin_reference-model.view.camera_origin_reference).norm();
      near_last_camera_origin_ = tf2::Vector3(live.camera_origin_reference.x(),
        live.camera_origin_reference.y(), live.camera_origin_reference.z());
      near_last_image_stamp_ns_ = live.stamp_ns;
      if (!PersistFrozenModel()) {return RejectTerminalFreeze("HANDOFF_CHECKPOINT_PERSIST_FAILED");}
      PublishDiagnostic("FROZEN_HANDOFF_PLANNING_ONLY_LIVE_CHECK_AFTER_FULL_PATH_REVIEW");
      RCLCPP_INFO(get_logger(), "FROZEN_HANDOFF_PLANNING_ONLY measurement_stamp=%ld "
        "live_rgb_stamp=%ld consumed_camera_travel_m=%.9f NO_OUTPUT_NO_ALLOWANCE_REFRESH",
        model.view.stamp_ns, live.stamp_ns, near_camera_travel_m_);
      return true;
    }
    // Other modes retain the original immediate prediction admission.
    if (!ObserveLockedTarget(visible, stamp, predicted, nullptr, nullptr, nullptr, nullptr, true, false))
    {return RejectTerminalFreeze("POST_COMMIT_OBSERVATION:"+near_observation_rejection_reason_);}
    return true;
  }

  bool RemeasureTerminalTarget()
  {
    PublishState("TERMINAL_DEPTH_REMEASURE_HOLDING");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500);
    std::vector<geometry_msgs::msg::PointStamped> points;
    std::vector<LockedRgbView> views;
    std::shared_ptr<moveit::core::RobotState> previous_state;
    auto after_stamp = now().nanoseconds();  // Only post-hold observations.
    while (rclcpp::ok() && !cancel_requested_ && std::chrono::steady_clock::now() < deadline) {
      geometry_msgs::msg::PointStamped point;
      LockedRgbView view;
      if (!WaitCoarseDepthView(point, view)) {continue;}
      if (view.stamp_ns <= after_stamp ||
        view.measured_color_range_m > terminal_depth_lock_range_m_ + grasp_landing_tolerance_m_)
      {continue;}
      after_stamp = view.stamp_ns;
      const auto measured = FreshMeasuredState("TERMINAL_DEPTH_REMEASURE");
      if (!measured) {return false;}
      bool stationary = true;
      if (previous_state) {
        for (int axis = 1; axis <= 6; ++axis) {
          const auto name = "joint" + std::to_string(axis);
          stationary &= std::abs(measured->getVariablePosition(name) -
            previous_state->getVariablePosition(name)) <= .002;
        }
      }
      previous_state = measured;
      if (!points.empty()) {
        stationary &= std::hypot(std::hypot(point.point.x-points.back().point.x,
          point.point.y-points.back().point.y), point.point.z-points.back().point.z) <=
          visual_target_association_m_;
      }
      if (!stationary) {points.clear(); views.clear();}
      points.push_back(point); views.push_back(view);
      if (points.size() < 3) {continue;}
      const auto median = [](double a, double b, double c) {
          std::array<double, 3> values{a, b, c}; std::sort(values.begin(), values.end());
          return values[1];
        };
      auto reference = points.back();
      if (!geometric_center_grasp_enabled_) {
        reference.point.x = median(points[0].point.x, points[1].point.x, points[2].point.x);
        reference.point.y = median(points[0].point.y, points[1].point.y, points[2].point.y);
        reference.point.z = median(points[0].point.z, points[1].point.z, points[2].point.z);
      }  // Centre route freezes one actual snapshot, never a median labelled as the last frame.
      view.measured_color_range_m = median(views[0].measured_color_range_m,
        views[1].measured_color_range_m, views[2].measured_color_range_m);
      view.measured_size_m = median(views[0].measured_size_m,
        views[1].measured_size_m, views[2].measured_size_m);
      view.measured_min_size_m = median(views[0].measured_min_size_m,
        views[1].measured_min_size_m, views[2].measured_min_size_m);
      return CommitTerminalDepthLock(reference, view);
    }
    PublishDiagnostic("TERMINAL_DEPTH_REMEASURE_UNAVAILABLE_NO_CLOSE");
    return false;
  }

  bool CollectTerminalCenterWhileHolding()
  {
    PublishState("TERMINAL_CENTER_ACQUISITION_HOLDING");
    PublishDiagnostic("COARSE_PREGRASP_BOUNDARY_REACHED_NO_MORE_ROUGH_ADVANCE");
    collecting_terminal_center_ = true;
    struct Scope {bool & active; ~Scope() {active = false;}} scope{collecting_terminal_center_};
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2500);
    while (rclcpp::ok() && !cancel_requested_ && std::chrono::steady_clock::now() < deadline) {
      geometry_msgs::msg::PointStamped reference; LockedRgbView view;
      bool frozen = false;
      if (!WaitCoarseDepthView(reference, view, &frozen)) {return frozen;}
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    PublishDiagnostic("TERMINAL_CENTER_UNAVAILABLE_HOLD_NO_FINE_APPROACH_NO_CLOSE");
    return false;
  }

  bool DepthApproachAndFreezeTerminal()
  {
    if ((!quality_driven_depth_stage_enabled_ && (!std::isfinite(terminal_depth_lock_range_m_) ||
      terminal_depth_lock_range_m_ <= .15)) ||
      !near_depth_tracking_active_ || !near_seed_.valid) {return false;}
    coarse_depth_tracking_ = true;
    struct CoarseScope {bool & active; ~CoarseScope() {active = false;}} scope{coarse_depth_tracking_};
    PublishState("DEPTH_GUIDED_COARSE_APPROACH");
    geometry_msgs::msg::PointStamped reference;
    LockedRgbView view;
    bool frozen = false;
    if (!WaitCoarseDepthView(reference, view, &frozen)) {return frozen;}
    const double initial_gap = std::max(0.0, view.measured_color_range_m-terminal_depth_lock_range_m_);
    const auto max_steps = static_cast<std::size_t>(32 + 8*std::ceil(initial_gap/approach_microstep_m_));
    const auto mount = tf_buffer_->lookupTransform(end_effector_link_, camera_optical_frame_, tf2::TimePointZero);
    tf2::Transform mount_tf; tf2::fromMsg(mount.transform, mount_tf);
    Eigen::Isometry3d tool_to_camera = Eigen::Isometry3d::Identity();
    for (int row = 0; row < 3; ++row) {
      for (int col = 0; col < 3; ++col) {tool_to_camera.linear()(row, col) = mount_tf.getBasis()[row][col];}
      tool_to_camera.translation()[row] = mount_tf.getOrigin()[row];
    }
    std::size_t no_forward_steps = 0;
    bool require_forward_progress=false;
    for (std::size_t step = 0; rclcpp::ok() && !cancel_requested_ && step < max_steps;) {
      // Also reacquire for a rejected first step: its step index stays zero,
      // but the previous observation/plan must never be reused on retry.
      if (!WaitCoarseDepthView(reference, view, &frozen)) {
        if (frozen) {return true;}
        if (!terminal_freeze_rejection_reason_.empty()) {return false;}
        if (coarse_depth_quality_declined_) {
          return FreezeReliableDepthModel("DEPTH_QUALITY_DECLINED");
        }
        PublishDiagnostic("COARSE_ACQUISITION_UNAVAILABLE_NO_TERMINAL_FREEZE");
        return false;
      }
      RCLCPP_INFO(get_logger(), "COARSE_DEPTH_STEP=%zu measured_color_range=%.6f target_range=%.3f",
        step, view.measured_color_range_m, terminal_depth_lock_range_m_);
      if (!quality_driven_depth_stage_enabled_ &&
        view.measured_color_range_m <= terminal_depth_lock_range_m_ + grasp_landing_tolerance_m_) {
        return RemeasureTerminalTarget();
      }
      const auto state = FreshMeasuredState("COARSE_DEPTH_APPROACH");
      if (!state) {return false;}
      Eigen::Isometry3d fk;
      if (!MeasuredToolPoseInReference(*state, fk)) {
        PublishDiagnostic("COARSE_DEPTH_REFERENCE_FRAME_UNAVAILABLE"); return false;
      }
      const auto target_point = geometric_center_grasp_enabled_ && !coarse_localization_active_ ?
        view.geometric_center.center : reference.point;
      if (geometric_center_grasp_enabled_ && !coarse_localization_active_ &&
        !view.geometric_center_valid) {return false;}
      const double wrist_gap = (Eigen::Vector3d(target_point.x, target_point.y,
        target_point.z)-fk.translation()).norm();
      if (quality_driven_depth_stage_enabled_ &&
        (coarse_localization_active_ || reliable_depth_models_.size() >= 3) &&
        wrist_gap <= std::sqrt(grasp_geometry::Dot(ApproachAnchor(), ApproachAnchor())) +
        top_down_pregrasp_clearance_m_ +
        grasp_height_offset_m_ + 2*approach_microstep_m_) {
        if (coarse_localization_active_) {return CollectTerminalCenterWhileHolding();}
        return FreezeReliableDepthModel("MEASURED_PREGRASP_GEOMETRY_REACHED");
      }
      const Eigen::Quaterniond q(fk.rotation());
      const grasp_geometry::DirectedPose current{{fk.translation().x(), fk.translation().y(), fk.translation().z()},
        {q.x(), q.y(), q.z(), q.w()}};
      auto nominal = current;
      const Eigen::Vector3d ray = Eigen::Vector3d(target_point.x, target_point.y, target_point.z) -
        (fk * tool_to_camera).translation();
      if (!ray.allFinite() || ray.norm() <= .001) {return false;}
      // Move along the measured ray, not a long-range guessed grasp landing.
      const Eigen::Vector3d shift = ray.normalized() * (quality_driven_depth_stage_enabled_ ?
        approach_microstep_m_ : std::max(0.0, ray.norm()-terminal_depth_lock_range_m_));
      for (int i = 0; i < 3; ++i) {nominal.origin[i] += shift[i];}
      GuardApproachView(nominal, tool_to_camera, view);
      const auto step_pose = visual_grasp::CorrectedPoseStep(current, nominal, {0, 0, 0},
        ApproachAnchor(), approach_microstep_m_, .01745329252, near_depth_prediction_max_travel_m_);
      geometry_msgs::msg::PoseStamped target;
      target.header.frame_id = lift_reference_frame_; target.header.stamp = now();
      target.pose.position.x = step_pose.origin[0]; target.pose.position.y = step_pose.origin[1];
      target.pose.position.z = step_pose.origin[2];
      target.pose.orientation.x = step_pose.orientation[0]; target.pose.orientation.y = step_pose.orientation[1];
      target.pose.orientation.z = step_pose.orientation[2]; target.pose.orientation.w = step_pose.orientation[3];
      trajectory_msgs::msg::JointTrajectory completed;
      near_last_command_image_stamp_ns_ = view.stamp_ns;
      // Freeze this step's measured point during planning/output monitoring.
      // RGB and depth callbacks are asynchronous; depth is required for the
      // NEXT step, not for every tick of a trajectory already being executed.
      coarse_motion_in_progress_ = true;
      struct MotionScope {bool & active; ~MotionScope() {active = false;}}
        motion_scope{coarse_motion_in_progress_};
      bool planning_blocked=false,pre_output_replan=false,observation_replan=false;
      if (!ExecuteVisualPose(target, state, "AUTOMATIC_RGB_STEP_COARSE_"+std::to_string(step),
          approach_microstep_m_, .01745329252, &completed,nullptr,nullptr,false,
          require_forward_progress,&planning_blocked,&pre_output_replan,&observation_replan)) {
        if (observation_replan && !cancel_requested_ && rclcpp::ok()) {
          // Charge the interrupted prefix; never replay/refund its old path.
          ++step;
          PublishDiagnostic("RGB_TF_COARSE_INTERRUPTED_PREFIX_CHARGED_REPLAN_NO_REPLAY");
          continue;
        }
        if (!cancel_requested_ && pre_output_replan && rclcpp::ok()) {
          // No trajectory was published. Discard this plan and leave the
          // completed-step budget untouched. The next iteration reacquires
          // a new same-image depth/TF/feedback snapshot and replans from it.
          PublishState("DEPTH_GUIDED_COARSE_APPROACH");
          PublishDiagnostic("COARSE_PREFLIGHT_WAIT_FRESH_OBSERVATION_DISCARD_PLAN_NO_OUTPUT");
          std::this_thread::sleep_for(std::chrono::milliseconds(250));
          continue;
        }
        if (cancel_requested_ || !planning_blocked ||
          !FreshMeasuredState("COARSE_ATTITUDE_SEARCH_HOLD")) {return false;}
        require_forward_progress=true;
        PublishState("COARSE_ATTITUDE_SEARCH_HOLDING");
        PublishDiagnostic("COARSE_CONTINUE_MODEL_ATTITUDE_SEARCH_NO_JOINT_OUTPUT");
        // Model-only searching consumes no executed-step budget. Re-read RGB/depth and
        // feedback next iteration; cancel/fault gates remain authoritative.
        std::this_thread::sleep_for(std::chrono::milliseconds(250));
        continue;
      }
      PublishState("DEPTH_GUIDED_COARSE_APPROACH");
      // ExecuteVisualPose has already confirmed this segment settled. Wait
      // here without issuing/replaying motion or reacquiring the target model.
      const auto measured=WaitForCoarseProgressFeedback();
      Eigen::Isometry3d finish;
      if (!measured || !MeasuredToolPoseInReference(*measured,finish)) {return false;}
      const auto capture=ApproachAnchor();
      const Eigen::Vector3d local_capture(capture[0],capture[1],capture[2]);
      const Eigen::Vector3d advance=finish*local_capture-fk*local_capture;
      const double forward=advance.dot(ray.normalized());
      no_forward_steps=forward>=.00025 ? 0 : no_forward_steps+1;
      RCLCPP_INFO(get_logger(),"COARSE_MEASURED_FORWARD_PROGRESS step=%zu forward=%.9f no_forward_steps=%zu",
        step,forward,no_forward_steps);
      if (no_forward_steps>=4) {
        require_forward_progress=true;
        PublishState("COARSE_ATTITUDE_SEARCH_HOLDING");
        PublishDiagnostic("COARSE_NO_FORWARD_PROGRESS_SEARCH_IN_MODEL_NOT_EXIT");
      }
      ++step;
    }
    return false;
  }

  [[gnu::noinline]] bool PlanLevelCenterApproach(
    const geometry_msgs::msg::PoseStamped & start,
    const std::shared_ptr<moveit::core::RobotState> & state,
    std::vector<geometry_msgs::msg::Pose> & pre,
    std::vector<geometry_msgs::msg::Pose> & descent,
    moveit_msgs::msg::RobotTrajectory & pre_plan,
    moveit_msgs::msg::RobotTrajectory & descent_plan)
  {
    if (!locked_center_valid_ || !CenterReferenceReady()) {return false;}
    const auto convert=[](const auto& source) {
        std::vector<geometry_msgs::msg::Pose> result;
        for (const auto& p:source) {
          geometry_msgs::msg::Pose pose;
          pose.position.x=p.origin[0]; pose.position.y=p.origin[1]; pose.position.z=p.origin[2];
          pose.orientation.x=p.orientation[0]; pose.orientation.y=p.orientation[1];
          pose.orientation.z=p.orientation[2]; pose.orientation.w=p.orientation[3];
          result.push_back(pose);
        }
        return result;
      };
    if (checkpoint_resume_active_) {
      grasp_geometry::DirectedApproach tail;
      if (frozen_checkpoint::LevelRemainingTail(
        {{start.pose.position.x,start.pose.position.y,start.pose.position.z},
          {start.pose.orientation.x,start.pose.orientation.y,start.pose.orientation.z,start.pose.orientation.w}},
        {locked_center_.center.x,locked_center_.center.y,locked_center_.center.z},ApproachAnchor(),
        top_down_pregrasp_clearance_m_,grasp_landing_tolerance_m_,grasp_landing_orientation_tolerance_rad_,tail))
      {
        auto a=convert(tail.pregrasp),b=convert(tail.descent);
        moveit_msgs::msg::RobotTrajectory pa,pb;std::string rejection;
        if (PlanArmCartesianWaypointsFromState(a,lift_reference_frame_,"FROZEN_REMAINING_PRE",state,pa) &&
          RealTrajectoryWithinLimits(pa.joint_trajectory,rejection))
        {
          const auto after=StateAtTrajectoryEnd(pa.joint_trajectory,"FROZEN_REMAINING_DESCENT_START");
          if (after && PlanArmCartesianWaypointsFromState(b,lift_reference_frame_,"FROZEN_REMAINING_DESCENT",after,pb) &&
            RealTrajectoryWithinLimits(pb.joint_trajectory,rejection))
          {
            pre=std::move(a);descent=std::move(b);pre_plan=std::move(pa);descent_plan=std::move(pb);
            PublishDiagnostic("FROZEN_RESUME_CONSTANT_ATTITUDE_REMAINING_TAIL_FULLY_REVIEWED");return true;
          }
        }
      }
    }
    // Bounded, smallest-pitch-first search. Never change a joint limit, the
    // measured center, the original 24mm clearance, or a failed partial path.
    for (const double pitch_degrees:{0.,5.,10.,15.}) {
      for (const double yaw_degrees:{0.,45.,-45.}) {
        if (cancel_requested_ || !rclcpp::ok()) {return false;}
        const double radians=std::acos(-1.)/180.;
        const auto geometry=grasp_geometry::LevelNearDownApproach(
          {start.pose.position.x,start.pose.position.y,start.pose.position.z},
          {start.pose.orientation.x,start.pose.orientation.y,start.pose.orientation.z,start.pose.orientation.w},
          {locked_center_.center.x,locked_center_.center.y,locked_center_.center.z},
          ApproachAnchor(),top_down_pregrasp_clearance_m_+grasp_height_offset_m_,
          cartesian_eef_step_m_,pitch_degrees*radians,yaw_degrees*radians);
        auto candidate_pre=convert(geometry.pregrasp),candidate_descent=convert(geometry.descent);
        const auto stage="LEVEL_CENTER_P"+std::to_string(int(pitch_degrees))+"_Y"+
          std::to_string(int(yaw_degrees));
        moveit_msgs::msg::RobotTrajectory candidate_pre_plan,candidate_descent_plan;
        std::string rejection;
        if (!PlanArmCartesianWaypointsFromState(candidate_pre,lift_reference_frame_,stage,
            state,candidate_pre_plan) ||
          !RealTrajectoryWithinLimits(candidate_pre_plan.joint_trajectory,rejection)) {continue;}
        const auto predicted=StateAtTrajectoryEnd(candidate_pre_plan.joint_trajectory,stage+"_DESCENT_START");
        if (!predicted || !PlanArmCartesianWaypointsFromState(candidate_descent,
            lift_reference_frame_,stage+"_DESCENT",predicted,candidate_descent_plan) ||
          !RealTrajectoryWithinLimits(candidate_descent_plan.joint_trajectory,rejection)) {continue;}
        pre=std::move(candidate_pre);descent=std::move(candidate_descent);
        pre_plan=std::move(candidate_pre_plan);descent_plan=std::move(candidate_descent_plan);
        RCLCPP_INFO(get_logger(),"LEVEL_CENTER_SELECTED pitch_deg=%.1f bearing_yaw_deg=%.1f "
          "C=(%.9f,%.9f,%.9f) LEVEL_JAWS_FIXED_ATTITUDE_VERTICAL_DESCENT_BOTH_FULL_PLANS",
          pitch_degrees,yaw_degrees,locked_center_.center.x,locked_center_.center.y,locked_center_.center.z);
        return true;
      }
    }
    return false;
  }

  void TargetDirectedPointGraspAndLift()
  {
    if (!simulation_only_ && automatic_rgb_approach_enabled_ && terminal_depth_stage_enabled_ &&
      !terminal_target_frozen_) {
      bool frozen = false;
      try {frozen = DepthApproachAndFreezeTerminal();}
      catch (const std::exception & error) {
        RCLCPP_ERROR(get_logger(), "Terminal depth stage failed: %s", error.what());
      }
      if (!frozen) {Fail("TERMINAL_DEPTH_STAGE_FAILED"); return;}
    }
    PublishState("TARGET_DIRECTED_PREGRASP_PLANNING");
    if (!static_target_lock_ || !target_model_locked_) {
      Fail("TARGET_DIRECTED_STATIC_MODEL_UNAVAILABLE");
      return;
    }
    geometry_msgs::msg::PointStamped surface;
    const auto state = FreshMeasuredState("TARGET_DIRECTED_START");
    if (!state || !PredictedTargetInReference(surface)) {
      Fail("TARGET_DIRECTED_START_UNAVAILABLE");
      return;
    }
    const auto start = CurrentPoseInFrame(lift_reference_frame_);
    if (start.header.frame_id.empty()) {
      Fail("TARGET_DIRECTED_START_POSE_UNAVAILABLE");
      return;
    }
    std::vector<geometry_msgs::msg::Pose> pre_waypoints;
    std::vector<geometry_msgs::msg::Pose> descent_waypoints;
    if (LevelTopDownActive()) {
      moveit_msgs::msg::RobotTrajectory pre_plan,descent_plan;
      try {
        if (!PlanLevelCenterApproach(start,state,pre_waypoints,descent_waypoints,pre_plan,descent_plan)) {
          Fail("LEVEL_CENTER_FULL_PATH_UNAVAILABLE_NO_SLANTED_FALLBACK");return;
        }
      } catch (const std::invalid_argument& error) {
        RCLCPP_ERROR(get_logger(),"Level-center geometry rejected: %s",error.what());
        Fail("LEVEL_CENTER_GEOMETRY_INVALID");return;
      }
      if (visual_microsteps_enabled_) {VisualMicrostepPreview();return;}
      AutomaticRgbApproach(pre_waypoints,descent_waypoints,pre_plan,descent_plan,state);
      return;
    }
    try {
      const bool synchronized_turn = !simulation_only_ && automatic_rgb_approach_enabled_ &&
        terminal_target_frozen_;
      grasp_geometry::DirectedApproach path;
      if (geometric_center_grasp_enabled_) {
        if (!locked_center_valid_ || !CenterReferenceReady()) {
          Fail("AUTO1_FROZEN_GEOMETRIC_CENTER_UNAVAILABLE_NO_SURFACE_FALLBACK"); return;
        }
        path = grasp_geometry::CenterDirectedApproach(
          {start.pose.position.x, start.pose.position.y, start.pose.position.z},
          {start.pose.orientation.x, start.pose.orientation.y, start.pose.orientation.z,
            start.pose.orientation.w},
          {locked_center_.center.x, locked_center_.center.y, locked_center_.center.z},
          ApproachAnchor(), top_down_pregrasp_clearance_m_ + grasp_height_offset_m_,
          cartesian_eef_step_m_, target_directed_downward_fraction_);
        PublishDiagnostic("AUTO1_GEOMETRIC_CENTER_PLAN_NO_INSERTION");
      } else {
        const double insertion = grasp_geometry::SurfaceInsertion(
          locked_object_min_size_m_, surface_insertion_fraction_, surface_insertion_max_m_);
        path = grasp_geometry::TargetDirectedApproach(
        {start.pose.position.x, start.pose.position.y, start.pose.position.z},
        {start.pose.orientation.x, start.pose.orientation.y, start.pose.orientation.z,
          start.pose.orientation.w},
        {surface.point.x, surface.point.y, surface.point.z}, gripper_tip_offset_m_,
        top_down_pregrasp_clearance_m_ + grasp_height_offset_m_,
        insertion - grasp_height_offset_m_, cartesian_eef_step_m_,
        target_directed_downward_fraction_, synchronized_turn);
      }
      const auto convert = [](const auto & poses, auto & waypoints) {
          for (const auto & p : poses) {
            geometry_msgs::msg::Pose pose;
            pose.position.x = p.origin[0];
            pose.position.y = p.origin[1];
            pose.position.z = p.origin[2];
            pose.orientation.x = p.orientation[0];
            pose.orientation.y = p.orientation[1];
            pose.orientation.z = p.orientation[2];
            pose.orientation.w = p.orientation[3];
            waypoints.push_back(pose);
          }
        };
      convert(path.pregrasp, pre_waypoints);
      convert(path.descent, descent_waypoints);
      RCLCPP_INFO(get_logger(),
        "TARGET_DIRECTED_VARIABLE_ATTITUDE identity_surface=(%.4f,%.4f,%.4f) center_mode=%d "
        "pre_waypoints=%zu descent_waypoints=%zu downward_fraction=%.3f synchronized_turn=%d "
        "NO_JOINT_TRAJECTORY_EDIT",
        surface.point.x, surface.point.y, surface.point.z, geometric_center_grasp_enabled_,
        pre_waypoints.size(), descent_waypoints.size(), target_directed_downward_fraction_,
        synchronized_turn);
    } catch (const std::invalid_argument & error) {
      RCLCPP_ERROR(get_logger(), "Target-directed geometry rejected: %s", error.what());
      Fail("TARGET_DIRECTED_GEOMETRY_UNAVAILABLE");
      return;
    }
    moveit_msgs::msg::RobotTrajectory pre_plan;
    moveit_msgs::msg::RobotTrajectory descent_plan;
    bool paired_descent_ready = false;
    bool pre_planned = PlanArmCartesianWaypointsFromState(
        pre_waypoints, lift_reference_frame_, "TARGET_DIRECTED_PREGRASP", state, pre_plan);
    if (!pre_planned && !LevelTopDownActive() && !simulation_only_ && automatic_rgb_approach_enabled_ &&
      terminal_target_frozen_ && !pre_waypoints.empty() && !descent_waypoints.empty())
    {
      namespace gg = grasp_geometry;
      gg::DirectedApproach nominal;
      const auto save = [](const auto & source, auto & destination) {
          for (const auto & p : source) {
            destination.push_back({{p.position.x, p.position.y, p.position.z},
              {p.orientation.x, p.orientation.y, p.orientation.z, p.orientation.w}});
          }
        };
      save(pre_waypoints, nominal.pregrasp); save(descent_waypoints, nominal.descent);
      const auto convert = [](const auto & source) {
          std::vector<geometry_msgs::msg::Pose> result;
          for (const auto & p : source) {
            geometry_msgs::msg::Pose pose;
            pose.position.x = p.origin[0]; pose.position.y = p.origin[1]; pose.position.z = p.origin[2];
            pose.orientation.x = p.orientation[0]; pose.orientation.y = p.orientation[1];
            pose.orientation.z = p.orientation[2]; pose.orientation.w = p.orientation[3];
            result.push_back(pose);
          }
          return result;
        };
      for (const double degrees : {-2., 2., -5., 5.}) {
        if (cancel_requested_ || !rclcpp::ok()) {break;}
        const auto geometry = gg::TipAnchoredApproachCandidate(
          nominal, ApproachAnchor(), degrees * std::acos(-1.) / 180.);
        auto candidate_pre = convert(geometry.pregrasp);
        auto candidate_descent = convert(geometry.descent);
        const auto stage = "TARGET_DIRECTED_PREGRASP_ATTITUDE_" +
          std::to_string(static_cast<int>(degrees));
        RCLCPP_INFO(get_logger(), "%s TRY local_y_deg=%.1f SAME_TIPS_PAIRED_PLANNING_ONLY",
          stage.c_str(), degrees);
        moveit_msgs::msg::RobotTrajectory candidate_pre_plan, candidate_descent_plan;
        std::string candidate_rejection;
        if (!PlanArmCartesianWaypointsFromState(candidate_pre, lift_reference_frame_, stage,
          state, candidate_pre_plan) ||
          !RealTrajectoryWithinLimits(candidate_pre_plan.joint_trajectory, candidate_rejection)) {continue;}
        const auto candidate_start = StateAtTrajectoryEnd(candidate_pre_plan.joint_trajectory,
          stage + "_DESCENT_START");
        if (!candidate_start || !PlanArmCartesianWaypointsFromState(candidate_descent,
          lift_reference_frame_, stage + "_DESCENT", candidate_start, candidate_descent_plan) ||
          !RealTrajectoryWithinLimits(candidate_descent_plan.joint_trajectory, candidate_rejection)) {continue;}
        // Never combine a candidate plan with the old unreachable geometry.
        pre_waypoints = std::move(candidate_pre); descent_waypoints = std::move(candidate_descent);
        pre_plan = std::move(candidate_pre_plan); descent_plan = std::move(candidate_descent_plan);
        pre_planned = paired_descent_ready = true;
        RCLCPP_INFO(get_logger(), "%s SELECTED local_y_deg=%.1f "
          "SAME_PRE_AND_CAPTURE_TIPS_BOTH_FULL_PATHS_ORIGINAL_LIMITS", stage.c_str(), degrees);
        break;
      }
    }
    if (!pre_planned)
    {
      Fail("TARGET_DIRECTED_PREGRASP_PLAN_FAILED");
      return;
    }
    const auto predicted_pre = StateAtTrajectoryEnd(
      pre_plan.joint_trajectory, "TARGET_DIRECTED_DESCENT_START");
    bool descent_planned = paired_descent_ready || PlanArmCartesianWaypointsFromState(
        descent_waypoints, lift_reference_frame_, "TARGET_DIRECTED_DESCENT",
        predicted_pre, descent_plan);
    if (!descent_planned && !LevelTopDownActive() && !simulation_only_ && automatic_rgb_approach_enabled_ &&
      terminal_target_frozen_ && predicted_pre && !descent_waypoints.empty())
    {
      namespace gg = grasp_geometry;
      const Eigen::Isometry3d pre_pose =
        predicted_pre->getGlobalLinkTransform(lift_reference_frame_).inverse() *
        predicted_pre->getGlobalLinkTransform(end_effector_link_);
      const Eigen::Quaterniond pre_q(pre_pose.rotation());
      const gg::DirectedPose pre{{pre_pose.translation().x(), pre_pose.translation().y(),
          pre_pose.translation().z()}, {pre_q.x(), pre_q.y(), pre_q.z(), pre_q.w()}};
      const auto & nominal = descent_waypoints.back();
      const gg::DirectedPose nominal_end{{nominal.position.x, nominal.position.y, nominal.position.z},
        {nominal.orientation.x, nominal.orientation.y, nominal.orientation.z, nominal.orientation.w}};
      // Planning-only search, smallest changes first. Never execute a partial
      // candidate or hand-edit joint points to get around an original bound.
      for (const double degrees : {-2., 2., -5., 5.}) {
        if (cancel_requested_ || !rclcpp::ok()) {break;}
        std::vector<geometry_msgs::msg::Pose> candidate_waypoints;
        try {
          for (const auto & p : gg::TipAnchoredDescentCandidate(pre, nominal_end,
            ApproachAnchor(), degrees*std::acos(-1.)/180., cartesian_eef_step_m_))
          {
            geometry_msgs::msg::Pose pose;
            pose.position.x = p.origin[0]; pose.position.y = p.origin[1];
            pose.position.z = p.origin[2]; pose.orientation.x = p.orientation[0];
            pose.orientation.y = p.orientation[1]; pose.orientation.z = p.orientation[2];
            pose.orientation.w = p.orientation[3]; candidate_waypoints.push_back(pose);
          }
        } catch (const std::invalid_argument & error) {
          RCLCPP_ERROR(get_logger(), "Descent attitude candidate rejected: %s", error.what());
          break;
        }
        const auto stage = "TARGET_DIRECTED_DESCENT_ATTITUDE_" +
          std::to_string(static_cast<int>(degrees));
        RCLCPP_INFO(get_logger(), "%s TRY local_y_deg=%.1f waypoints=%zu "
          "SAME_CAPTURE_TIP_PLANNING_ONLY", stage.c_str(), degrees, candidate_waypoints.size());
        moveit_msgs::msg::RobotTrajectory candidate_plan;
        if (!PlanArmCartesianWaypointsFromState(candidate_waypoints, lift_reference_frame_,
          stage, predicted_pre, candidate_plan)) {continue;}
        std::string candidate_rejection;
        if (!RealTrajectoryWithinLimits(candidate_plan.joint_trajectory, candidate_rejection)) {
          PublishDiagnostic(stage + ":" + candidate_rejection); continue;
        }
        // The selected geometry and its checked plan must travel together into
        // AutomaticRgbApproach, rather than chasing the old unreachable attitude.
        descent_waypoints = std::move(candidate_waypoints);
        descent_plan = std::move(candidate_plan);
        descent_planned = true;
        RCLCPP_INFO(get_logger(), "%s SELECTED local_y_deg=%.1f "
          "SAME_CAPTURE_TIP_FULL_PATH_ORIGINAL_LIMITS", stage.c_str(), degrees);
        break;
      }
    }
    if (!descent_planned)
    {
      Fail("TARGET_DIRECTED_DESCENT_PLAN_FAILED");
      return;
    }
    std::string rejection;
    if (!simulation_only_ &&
      (!RealTrajectoryWithinLimits(pre_plan.joint_trajectory, rejection) ||
      !RealTrajectoryWithinLimits(descent_plan.joint_trajectory, rejection)))
    {
      PublishDiagnostic("TARGET_DIRECTED_REAL_LIMIT_REJECTED:" + rejection);
      Fail("TARGET_DIRECTED_REAL_LIMIT_REJECTED");
      return;
    }
    // Keep the original full-path preflight. Approved visual execution uses new
    // measured states and short Cartesian pose goals, never edits those joint points.
    if (!simulation_only_ && visual_microsteps_enabled_) {
      VisualMicrostepPreview();
      return;
    }
    if (!simulation_only_ && automatic_rgb_approach_enabled_) {
      AutomaticRgbApproach(pre_waypoints, descent_waypoints, pre_plan, descent_plan, state);
      return;
    }
    // Both changing-attitude segments must be planned before any adapter output.
    const auto execute = [this](const auto & plan) {
        return simulation_only_ ? static_cast<bool>(arm_->execute(plan)) :
               ExecuteArmTrajectory(plan.joint_trajectory);
      };
    if (!execute(pre_plan) || cancel_requested_) {
      Fail("TARGET_DIRECTED_PREGRASP_EXECUTION_FAILED");
      return;
    }
    PublishState("TOP_DOWN_PREGRASP_REACHED");
    PublishState("TOP_DOWN_DESCENT_EXECUTING");
    if (!execute(descent_plan) || cancel_requested_) {
      Fail("TARGET_DIRECTED_DESCENT_EXECUTION_FAILED");
      return;
    }
    geometry_msgs::msg::PoseStamped final_target;
    final_target.header.frame_id = lift_reference_frame_;
    final_target.header.stamp = now();
    final_target.pose = descent_waypoints.back();
    target_pose_publisher_->publish(final_target);
    if (!simulation_only_ && !EnsureRealTopDownLanding(
        final_target, descent_plan.joint_trajectory)) {
      Fail("GRASP_LANDING_UNCONFIRMED_NO_CLOSE");
      return;
    }
    geometry_msgs::msg::PoseStamped retreat;
    retreat.header = final_target.header;
    retreat.pose = pre_waypoints.back();
    FinishGraspAndLift(retreat);
  }

  void TopDownPointGraspAndLift()
  {
    selected_top_down_yaw_valid_ = false;
    locked_approach_orientation_valid_ = false;
    if (target_directed_grasp_enabled_) {
      TargetDirectedPointGraspAndLift();
      return;
    }
    if (preserve_aligned_grasp_orientation_) {
      if (!static_target_lock_ || !target_model_locked_ ||
        !WaitForFreshJointState("ALIGNED_ORIENTATION_LOCK"))
      {
        Fail("ALIGNED_ORIENTATION_LOCK_UNAVAILABLE");
        return;
      }
      const auto measured_pose = CurrentPoseInFrame(lift_reference_frame_);
      tf2::Quaternion orientation;
      tf2::fromMsg(measured_pose.pose.orientation, orientation);
      if (measured_pose.header.frame_id.empty() || !std::isfinite(orientation.length2()) ||
        orientation.length2() < 1e-8)
      {
        Fail("ALIGNED_ORIENTATION_LOCK_INVALID");
        return;
      }
      orientation.normalize();
      if (aligned_grasp_pitch_down_rad_ > 0.0) {
        // Use the real model's positive J5 axis, not a guessed world pitch or
        // a change to trajectory joint5 values. MoveIt coordinates all axes.
        const auto state = FreshMeasuredState("ALIGNED_PITCH_DOWN");
        if (!state) {
          Fail("ALIGNED_ORIENTATION_LOCK_UNAVAILABLE");
          return;
        }
        const auto * joint = state->getRobotModel()->getJointModel("joint5");
        if (!joint || joint->getType() != moveit::core::JointModel::REVOLUTE) {
          Fail("ALIGNED_ORIENTATION_LOCK_INVALID");
          return;
        }
        const auto * revolute = static_cast<const moveit::core::RevoluteJointModel *>(joint);
        const Eigen::Vector3d model_axis =
          state->getGlobalLinkTransform(joint->getChildLinkModel()).rotation() *
          revolute->getAxis();
        tf2::Vector3 axis(model_axis.x(), model_axis.y(), model_axis.z());
        if (state->getRobotModel()->getModelFrame() != lift_reference_frame_) {
          try {
            const auto transform = tf_buffer_->lookupTransform(
              lift_reference_frame_, state->getRobotModel()->getModelFrame(), tf2::TimePointZero);
            tf2::Quaternion rotation;
            tf2::fromMsg(transform.transform.rotation, rotation);
            axis = tf2::quatRotate(rotation, axis);
          } catch (const tf2::TransformException & error) {
            RCLCPP_ERROR(get_logger(), "Pitch-down axis frame conversion failed: %s", error.what());
            Fail("ALIGNED_ORIENTATION_LOCK_UNAVAILABLE");
            return;
          }
        }
        const auto adjusted = grasp_geometry::RotateOrientationAboutAxis(
          {orientation.x(), orientation.y(), orientation.z(), orientation.w()},
          {axis.x(), axis.y(), axis.z()}, aligned_grasp_pitch_down_rad_);
        orientation = tf2::Quaternion(adjusted[0], adjusted[1], adjusted[2], adjusted[3]);
        RCLCPP_INFO(get_logger(),
          "ALIGNED_GRASP_PITCH_DOWN radians=%.6f positive_J5_axis=(%.6f,%.6f,%.6f) "
          "POSE_GOAL_ONLY_NO_JOINT_TRAJECTORY_EDIT",
          aligned_grasp_pitch_down_rad_, axis.x(), axis.y(), axis.z());
      }
      locked_approach_orientation_ = tf2::toMsg(orientation);
      locked_approach_orientation_valid_ = true;
      PublishDiagnostic("ALIGNED_ORIENTATION_LOCKED_FIXED_APPROACH");
      RCLCPP_INFO(get_logger(),
        "Aligned approach orientation locked q=(%.6f,%.6f,%.6f,%.6f); "
        "reuse pregrasp/descent planning, do not enumerate preset wrist angles.",
        orientation.x(), orientation.y(), orientation.z(), orientation.w());
    }
    PublishState("TOP_DOWN_PREGRASP_PLANNING");
    geometry_msgs::msg::PoseStamped pregrasp_target;
    MoveGroupInterface::Plan pregrasp_plan;
    moveit_msgs::msg::RobotTrajectory descent_plan;
    geometry_msgs::msg::PoseStamped final_grasp_target;
    bool pregrasp_plan_found = false;
    const auto tilts = locked_approach_orientation_valid_ ?
      std::vector<double>{0.0} : top_down_tilt_candidates_;
    const auto yaws = locked_approach_orientation_valid_ ?
      std::vector<double>{0.0} : top_down_yaw_candidates_;
    for (const double clearance : top_down_pregrasp_clearance_candidates_m_) {
      for (const double tilt : tilts) {
        for (const double yaw : yaws) {
        selected_top_down_tilt_ = tilt;
        selected_top_down_yaw_ = yaw;
        selected_top_down_yaw_valid_ = true;
        if (!BuildTopDownPointGrasp(clearance, pregrasp_target) ||
          !TopDownPoseHasIk(pregrasp_target))
        {
          continue;
        }
        MoveGroupInterface::Plan candidate_plan;
        const std::string candidate_stage =
          "TOP_DOWN_PREGRASP_CLEARANCE_" + std::to_string(clearance) +
          "_TILT_" + std::to_string(tilt) +
          "_YAW_" + std::to_string(yaw);
        if (!PlanArmToPose(pregrasp_target, candidate_stage, candidate_plan)) {
          continue;
        }
        std::string rejection;
        if (!simulation_only_ && !RealTrajectoryWithinLimits(
            candidate_plan.trajectory_.joint_trajectory, rejection))
        {
          PublishDiagnostic(candidate_stage + ":REAL_LIMIT_REJECTED:" + rejection);
          RCLCPP_WARN(
            get_logger(), "%s rejected before adapter output: %s.",
            candidate_stage.c_str(), rejection.c_str());
          continue;
        }
        geometry_msgs::msg::PoseStamped candidate_grasp_target;
        if (!BuildTopDownPointGrasp(top_down_grasp_clearance_m_, candidate_grasp_target, true)) {
          continue;
        }
        auto predicted_pregrasp_state = StateAtTrajectoryEnd(
          candidate_plan.trajectory_.joint_trajectory, candidate_stage + "_DESCENT_START");
        if (!predicted_pregrasp_state) {
          continue;
        }
        moveit_msgs::msg::RobotTrajectory candidate_descent_plan;
        const std::string descent_stage = candidate_stage + "_DESCENT";
        if (!PlanArmCartesianFromState(
            candidate_grasp_target, descent_stage, predicted_pregrasp_state,
            candidate_descent_plan))
        {
          continue;
        }
        if (!simulation_only_ && !RealTrajectoryWithinLimits(
            candidate_descent_plan.joint_trajectory, rejection))
        {
          PublishDiagnostic(descent_stage + ":REAL_LIMIT_REJECTED:" + rejection);
          RCLCPP_WARN(
            get_logger(), "%s rejected before adapter output: %s.",
            descent_stage.c_str(), rejection.c_str());
          continue;
        }
        pregrasp_plan = std::move(candidate_plan);
        descent_plan = std::move(candidate_descent_plan);
        final_grasp_target = candidate_grasp_target;
        pregrasp_plan_found = true;
        break;
      }
      if (pregrasp_plan_found) {
        break;
      }
    }
    if (pregrasp_plan_found) {
      break;
    }
  }
    if (!pregrasp_plan_found || cancel_requested_) {
      Fail("TOP_DOWN_PREGRASP_PLAN_FAILED");
      return;
    }
    const bool pregrasp_executed = simulation_only_ ?
      static_cast<bool>(arm_->execute(pregrasp_plan)) :
      ExecuteArmTrajectory(pregrasp_plan.trajectory_.joint_trajectory);
    if (!pregrasp_executed || cancel_requested_) {
      Fail("TOP_DOWN_PREGRASP_EXECUTION_FAILED");
      return;
    }
    PublishDiagnostic("TOP_DOWN_PREGRASP_TRAJECTORY_ACCEPTED");
    PublishState("TOP_DOWN_PREGRASP_REACHED");

    PublishState("TOP_DOWN_DESCENT_EXECUTING");
    const bool descent_executed = simulation_only_ ?
      static_cast<bool>(arm_->execute(descent_plan)) :
      ExecuteArmTrajectory(descent_plan.joint_trajectory);
    if (!descent_executed || cancel_requested_) {
      Fail("TOP_DOWN_DESCENT_FAILED");
      return;
    }
    PublishDiagnostic("TOP_DOWN_DESCENT_TRAJECTORY_ACCEPTED");
    // Joint endpoints are not proof that the fingertips reached the intended
    // grasp region. Check FK from fresh measured joints, with one bounded
    // fixed-pose Cartesian correction, before issuing any close command.
    if (!simulation_only_ && !EnsureRealTopDownLanding(
        final_grasp_target, descent_plan.joint_trajectory)) {
      Fail("GRASP_LANDING_UNCONFIRMED_NO_CLOSE");
      return;
    }
    FinishGraspAndLift(pregrasp_target);
  }

  bool WaitForStrictLandingFeedback(const trajectory_msgs::msg::JointTrajectory & trajectory)
  {
    if (trajectory.joint_names.empty() || trajectory.points.empty()) {
      PublishDiagnostic("GRASP_LANDING_STRICT_FEEDBACK_TRAJECTORY_INVALID");
      return false;
    }
    const auto & endpoint = trajectory.points.back();
    if (endpoint.positions.size() != trajectory.joint_names.size()) {
      PublishDiagnostic("GRASP_LANDING_STRICT_FEEDBACK_ENDPOINT_INVALID");
      return false;
    }
    const auto deadline = std::chrono::steady_clock::now() +
      std::chrono::duration_cast<std::chrono::steady_clock::duration>(
      std::chrono::duration<double>(grasp_landing_feedback_timeout_s_));
    while (rclcpp::ok() && !cancel_requested_ && std::chrono::steady_clock::now() < deadline) {
      const auto state = FreshMeasuredState("GRASP_LANDING_STRICT_FEEDBACK");
      bool reached = static_cast<bool>(state);
      if (reached) {
        for (std::size_t index = 0; index < trajectory.joint_names.size(); ++index) {
          const auto * joint = state->getRobotModel()->getJointModel(
            trajectory.joint_names[index]);
          if (!joint || !std::isfinite(endpoint.positions[index])) {
            reached = false;
            break;
          }
          reached = reached && std::abs(
            state->getVariablePosition(trajectory.joint_names[index]) - endpoint.positions[index]) <=
            grasp_landing_feedback_tolerance_rad_;
        }
      }
      if (reached) {
        PublishDiagnostic("GRASP_LANDING_STRICT_FEEDBACK_CONFIRMED");
        return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    PublishDiagnostic("GRASP_LANDING_STRICT_FEEDBACK_TIMEOUT");
    return false;
  }

  bool EnsureRealTopDownLanding(
    const geometry_msgs::msg::PoseStamped & expected,
    const trajectory_msgs::msg::JointTrajectory & descent_trajectory)
  {
    if (expected.header.frame_id.empty() || !arm_) {
      return false;
    }
    if (!WaitForStrictLandingFeedback(descent_trajectory)) {
      return false;
    }
    tf2::Transform expected_transform;
    tf2::fromMsg(expected.pose, expected_transform);
    const auto expected_axis = tf2::quatRotate(
      expected_transform.getRotation(), tf2::Vector3(0.0, 0.0, 1.0));
    const tf2::Vector3 landing_reference =
      p4_open_loop_enabled_ && p4_target_kind_ == "cube_center" ?
      tf2::Vector3(p4_grasp_center_tool_m_[0], p4_grasp_center_tool_m_[1],
        p4_grasp_center_tool_m_[2]) : tf2::Vector3(
        ApproachAnchor()[0], ApproachAnchor()[1], ApproachAnchor()[2]);
    const auto expected_tip = expected_transform * landing_reference;
    for (int attempt = 0; attempt < 2 && !cancel_requested_; ++attempt) {
      const auto state = FreshMeasuredState("GRASP_LANDING");
      if (!state) {
        PublishDiagnostic("GRASP_LANDING_MEASURED_STATE_UNAVAILABLE");
        return false;
      }
      const auto & fk = state->getGlobalLinkTransform(end_effector_link_);
      const Eigen::Quaterniond rotation(fk.rotation());
      geometry_msgs::msg::PoseStamped measured;
      measured.header.frame_id = arm_->getRobotModel()->getModelFrame();
      measured.header.stamp = now();
      measured.pose.position.x = fk.translation().x();
      measured.pose.position.y = fk.translation().y();
      measured.pose.position.z = fk.translation().z();
      measured.pose.orientation.x = rotation.x();
      measured.pose.orientation.y = rotation.y();
      measured.pose.orientation.z = rotation.z();
      measured.pose.orientation.w = rotation.w();
      if (measured.header.frame_id != expected.header.frame_id) {
        try {
          const auto transform = tf_buffer_->lookupTransform(
            expected.header.frame_id, measured.header.frame_id, tf2::TimePointZero);
          geometry_msgs::msg::PoseStamped transformed;
          tf2::doTransform(measured, transformed, transform);
          measured = transformed;
        } catch (const tf2::TransformException & error) {
          RCLCPP_ERROR(get_logger(), "Grasp landing frame conversion failed: %s", error.what());
          return false;
        }
      }
      tf2::Transform actual;
      tf2::fromMsg(measured.pose, actual);
      const auto actual_tip = actual * landing_reference;
      const auto error = grasp_geometry::CompareTips(
        {actual_tip.x(), actual_tip.y(), actual_tip.z()},
        {expected_tip.x(), expected_tip.y(), expected_tip.z()},
        {expected_axis.x(), expected_axis.y(), expected_axis.z()});
      const double angle = actual.getRotation().angleShortestPath(expected_transform.getRotation());
      RCLCPP_INFO(
        get_logger(),
        "GRASP_LANDING frame=%s expected_tip=(%.4f,%.4f,%.4f) actual_tip=(%.4f,%.4f,%.4f) "
        "distance=%.4f axial=%.4f lateral=%.4f angle=%.4f attempt=%d.",
        expected.header.frame_id.c_str(), expected_tip.x(), expected_tip.y(), expected_tip.z(),
        actual_tip.x(), actual_tip.y(), actual_tip.z(), error.distance_m, error.axial_m,
        error.lateral_m, angle, attempt);
      const auto decision = grasp_geometry::DecideLanding(
        error, angle,
        {grasp_landing_tolerance_m_, grasp_landing_orientation_tolerance_rad_,
          grasp_landing_max_correction_m_, orientation_tolerance_}, attempt != 0);
      if (decision == grasp_geometry::LandingDecision::ACCEPT) {
        PublishDiagnostic("GRASP_LANDING_FK_CONFIRMED_NOT_EXTERNAL_TCP_CALIBRATION");
        return true;
      }
      if (decision == grasp_geometry::LandingDecision::REJECT) {
        PublishDiagnostic("GRASP_LANDING_TOO_FAR_OR_UNCONFIRMED_NO_CLOSE");
        return false;
      }
      PublishState("GRASP_LANDING_SINGLE_CORRECTION");
      // Same base-frame model, same tilt/yaw: never re-enter pixel ALIGN here.
      if (!MoveArmCartesianToPose(expected, "GRASP_LANDING_CORRECTION")) {
        return false;
      }
    }
    return false;
  }

  void FinishGraspAndLift(
    const geometry_msgs::msg::PoseStamped & postgrasp_retreat = geometry_msgs::msg::PoseStamped())
  {
    if (!simulation_only_ && !p4_open_loop_enabled_ &&
      fresh_jaw_capture_required_ && !FreshFaceInsideJaws()) {
      Fail("FRESH_TARGET_OUTSIDE_JAWS_NO_CLOSE");
      return;
    }
    if (!simulation_only_ && !p4_open_loop_enabled_ && fresh_jaw_capture_required_) {
      PublishState("GRASP_READY");  // Final jaw gate passed, not initial visual alignment.
    }
    near_depth_tracking_active_ = false;  // Tabletop association ends before closing/lifting.
    geometry_msgs::msg::PoseStamped grasp_pose;
    grasp_pose = CurrentPoseInFrame(lift_reference_frame_);
    if (grasp_pose.header.frame_id.empty()) {
      Fail("GRASP_POSE_UNAVAILABLE");
      return;
    }
    const double gripper_before_close = LatestGripperPosition();
    PublishState("CLOSING_GRIPPER");
    PublishDiagnostic("GRIPPER_CLOSE_REQUESTED");
    if (gentle_gripper_enabled_ && !simulation_only_) {
      if (!GentleCloseGripper() || cancel_requested_) {
        Fail(p4_open_loop_enabled_ ? "P4_GENTLE_CLOSE_NO_CONFIRMED_CONTACT" :
          "GENTLE_CLOSE_NO_CONFIRMED_CONTACT"); return;
      }
    } else if (!CommandRealGripper(false) || cancel_requested_) {
      Fail("CLOSE_GRIPPER_FAILED");
      return;
    }
    if (!simulation_only_) {
      if (!gentle_gripper_enabled_) {
        std::this_thread::sleep_for(std::chrono::duration<double>(gripper_settle_s_));
      }
      if (!gentle_gripper_enabled_ && !WaitForGripperCommand(
          gripper_before_close, gripper_close_value_, true, "GRIPPER_CLOSE"))
      {
        Fail("GRIPPER_CLOSE_FEEDBACK_UNCONFIRMED");
        return;
      }
      // PiPER exposes position feedback, not a contact/force measurement. This
      // confirms jaw actuation before lifting; object retention remains an
      // entity-level result to validate on the real cube.
      PublishDiagnostic(p4_open_loop_enabled_ ?
        "P4_GRIPPER_CONTACT_CANDIDATE_NOT_OBJECT_RETENTION_PROOF" :
        (gentle_gripper_enabled_ ? "GENTLE_GRIPPER_CONTACT_CANDIDATE_NOT_OBJECT_RETENTION_PROOF" :
        "GRIPPER_CLOSE_FEEDBACK_CONFIRMED_NO_FORCE_SENSOR"));

      PublishState("LIFTING");
      auto lift_target = postgrasp_retreat;
      std::string lift_stage = "POSTGRASP_RETREAT";
      if (lift_target.header.frame_id.empty()) {
        lift_target = grasp_pose;
        lift_target.pose.position.z += lift_distance_m_;
        lift_stage = "LIFT";
      } else {
        PublishDiagnostic("LIFT_USING_REVERSE_APPROACH");
      }
      lift_target.header.stamp = now();
      if (!MoveArmCartesianToPose(lift_target, lift_stage) || cancel_requested_) {
        Fail("LIFT_FAILED_HOLDING_CUBE");
        return;
      }
      PublishState("HOLDING");
      if (!auto_release_after_lift_) {
        return;
      }
      if (hold_after_lift_s_ > 0.0) {
        std::this_thread::sleep_for(std::chrono::duration<double>(hold_after_lift_s_));
      }

      // Return along the already traversed post-grasp retreat path and release at the
      // measured grasp pose. This avoids inventing an uncalibrated transfer
      // location, then retreats to the collision-checked retreat pose.
      PublishState("RELEASE_LOWERING");
      grasp_pose.header.stamp = now();
      if (!MoveArmCartesianToPose(grasp_pose, "RELEASE_LOWER") || cancel_requested_) {
        Fail("RELEASE_LOWER_FAILED_HOLDING_CUBE");
        return;
      }
      const double gripper_before_open = LatestGripperPosition();
      PublishState("RELEASING");
      if (!CommandRealGripper(true) || cancel_requested_) {
        Fail("RELEASE_GRIPPER_OPEN_FAILED");
        return;
      }
      std::this_thread::sleep_for(std::chrono::duration<double>(gripper_settle_s_));
      if (!WaitForGripperCommand(
          gripper_before_open, gripper_open_value_, false, "GRIPPER_RELEASE_OPEN"))
      {
        Fail("RELEASE_GRIPPER_FEEDBACK_UNCONFIRMED");
        return;
      }
      PublishState("RELEASED");
      PublishState("RELEASE_RETREATING");
      lift_target.header.stamp = now();
      if (!MoveArmCartesianToPose(lift_target, "RELEASE_RETREAT") || cancel_requested_) {
        Fail("RELEASE_RETREAT_FAILED");
        return;
      }
      PublishState("RELEASE_COMPLETE_HOLDING_SAFE_RETREAT");
      return;
    }
    PublishState("VERIFYING_GRASP_CONTACT");
    if (!VerifyGraspContact()) {
      Fail("GRASP_MISSED");
      return;
    }
    if (!AttachCup()) {
      Fail("ATTACH_CUP_FAILED");
      return;
    }
    if (!SetCupFollowing(true)) {
      Fail("GAZEBO_CUP_FOLLOW_FAILED");
      return;
    }

    PublishState("LIFTING");
    auto lift_target = postgrasp_retreat;
    std::string lift_stage = "POSTGRASP_RETREAT";
    if (lift_target.header.frame_id.empty()) {
      lift_target = CurrentPoseInFrame(lift_reference_frame_);
      if (lift_target.header.frame_id.empty()) {
        Fail("CURRENT_POSE_UNAVAILABLE");
        return;
      }
      lift_target.pose.position.z += lift_distance_m_;
      lift_stage = "LIFT";
    } else {
      PublishDiagnostic("LIFT_USING_REVERSE_APPROACH");
    }
    lift_target.header.stamp = now();
    if (!MoveArmCartesianToPose(lift_target, lift_stage) || cancel_requested_) {
      Fail("LIFT_FAILED_HOLDING_CUP");
      return;
    }
    PublishState("HOLDING");
    if (!auto_release_after_lift_) {
      RCLCPP_INFO(get_logger(), "Cup post-grasp retreat completed and held.");
      return;
    }
    if (hold_after_lift_s_ > 0.0) {
      std::this_thread::sleep_for(std::chrono::duration<double>(hold_after_lift_s_));
    }

    PublishState("RELEASE_LOWERING");
    grasp_pose.header.stamp = now();
    if (!MoveArmCartesianToPose(grasp_pose, "RELEASE_LOWER") || cancel_requested_) {
      Fail("RELEASE_LOWER_FAILED_HOLDING_CUP");
      return;
    }
    PublishState("RELEASING");
    if (!SetCupFollowing(false)) {
      Fail("GAZEBO_CUP_UNFOLLOW_FAILED");
      return;
    }
    if (!MoveGripper(open_target_) || cancel_requested_) {
      Fail("RELEASE_GRIPPER_OPEN_FAILED");
      return;
    }
    PublishState("RELEASED");
    PublishState("RELEASE_RETREATING");
    lift_target.header.stamp = now();
    if (!MoveArmCartesianToPose(lift_target, "RELEASE_RETREAT") || cancel_requested_) {
      Fail("RELEASE_RETREAT_FAILED");
      return;
    }
    if (!DetachCupToWorld()) {
      Fail("DETACH_CUP_FAILED");
      return;
    }
    PublishSceneReady(false);
    PublishState("RELEASE_COMPLETE_HOLDING_SAFE_RETREAT");
    RCLCPP_INFO(get_logger(), "Cup release and safe retreat completed.");
  }

  bool VerifyGraspContact()
  {
    if (!grasp_contact_check_enabled_) {
      return true;
    }
    if (cached_cup_.primitive_poses.empty()) {
      PublishDiagnostic("GRASP_CONTACT_OBJECT_GEOMETRY_MISSING");
      return false;
    }
    const auto gripper_pose = CurrentPoseInFrame(lift_reference_frame_);
    if (gripper_pose.header.frame_id.empty()) {
      PublishDiagnostic("GRASP_CONTACT_GRIPPER_POSE_MISSING");
      return false;
    }
    try {
      geometry_msgs::msg::PoseStamped object_pose;
      object_pose.header = cached_cup_.header;
      object_pose.pose = cached_cup_.primitive_poses.front();
      if (cached_cup_.pose.position.x != 0.0 || cached_cup_.pose.position.y != 0.0 ||
        cached_cup_.pose.position.z != 0.0 || cached_cup_.pose.orientation.w != 1.0)
      {
        tf2::Transform object_transform;
        tf2::Transform primitive_transform;
        tf2::fromMsg(cached_cup_.pose, object_transform);
        tf2::fromMsg(cached_cup_.primitive_poses.front(), primitive_transform);
        const tf2::Transform combined_transform = object_transform * primitive_transform;
        const tf2::Vector3 origin = combined_transform.getOrigin();
        object_pose.pose.position.x = origin.x();
        object_pose.pose.position.y = origin.y();
        object_pose.pose.position.z = origin.z();
        const tf2::Quaternion rotation = combined_transform.getRotation();
        object_pose.pose.orientation.x = rotation.x();
        object_pose.pose.orientation.y = rotation.y();
        object_pose.pose.orientation.z = rotation.z();
        object_pose.pose.orientation.w = rotation.w();
      }
      if (object_pose.header.frame_id != lift_reference_frame_) {
        const auto transform = tf_buffer_->lookupTransform(
          lift_reference_frame_, object_pose.header.frame_id, tf2::TimePointZero);
        geometry_msgs::msg::PoseStamped transformed;
        tf2::doTransform(object_pose, transformed, transform);
        object_pose = transformed;
      }

      tf2::Transform gripper_transform;
      tf2::fromMsg(gripper_pose.pose, gripper_transform);
      const tf2::Vector3 grasp_center = gripper_transform *
        tf2::Vector3(0.0, 0.0, grasp_center_offset_m_);
      const tf2::Vector3 object_center(
        object_pose.pose.position.x, object_pose.pose.position.y, object_pose.pose.position.z);
      const double error_m = (object_center - grasp_center).length();
      current_pose_publisher_->publish(gripper_pose);
      PublishDiagnostic(
        "GRASP_CONTACT distance_m=" + std::to_string(error_m) +
        " tolerance_m=" + std::to_string(grasp_contact_tolerance_m_));
      if (error_m > grasp_contact_tolerance_m_) {
        RCLCPP_ERROR(
          get_logger(),
          "Grasp missed: object-to-jaw-center distance %.3f m exceeds %.3f m.",
          error_m, grasp_contact_tolerance_m_);
        return false;
      }
      RCLCPP_INFO(
        get_logger(), "Grasp contact accepted: object-to-jaw-center distance %.3f m.", error_m);
      return true;
    } catch (const tf2::TransformException & exception) {
      RCLCPP_ERROR(get_logger(), "Cannot verify grasp contact: %s", exception.what());
      PublishDiagnostic("GRASP_CONTACT_TF_FAILED");
      return false;
    }
  }

  bool BuildTopDownPointGrasp(
    double vertical_clearance_m, geometry_msgs::msg::PoseStamped & grasp_target,
    bool final_grasp = false)
  {
    geometry_msgs::msg::PointStamped object_world;
    if (!PredictedTargetInReference(object_world)) {
      RCLCPP_ERROR(get_logger(), "Locked top-down target is unavailable.");
      return false;
    }
    if (final_grasp && top_down_surface_grasp_enabled_) {
      try {
        vertical_clearance_m = -grasp_geometry::SurfaceInsertion(
          locked_object_min_size_m_, surface_insertion_fraction_, surface_insertion_max_m_);
      } catch (const std::invalid_argument & error) {
        RCLCPP_ERROR(get_logger(), "Surface grasp geometry unavailable: %s", error.what());
        return false;
      }
      RCLCPP_INFO(
        get_logger(), "SURFACE_GRASP edge=%.4f insertion=%.4f m (size-derived heuristic).",
        locked_object_min_size_m_, -vertical_clearance_m);
    }
    if (!selected_top_down_yaw_valid_) {
      for (const double tilt : top_down_tilt_candidates_) {
        for (const double yaw : top_down_yaw_candidates_) {
          PopulateTopDownPose(object_world, vertical_clearance_m, tilt, yaw, grasp_target);
          if (TopDownPoseHasIk(grasp_target)) {
            selected_top_down_yaw_ = yaw;
            selected_top_down_tilt_ = tilt;
            selected_top_down_yaw_valid_ = true;
            break;
          }
        }
        if (selected_top_down_yaw_valid_) {
          break;
        }
      }
      if (!selected_top_down_yaw_valid_) {
        RCLCPP_ERROR(get_logger(), "No top-down/tilted yaw candidate has an IK solution.");
        return false;
      }
    }
    PopulateTopDownPose(
      object_world, vertical_clearance_m, selected_top_down_tilt_,
      selected_top_down_yaw_, grasp_target);
    target_pose_publisher_->publish(grasp_target);
    RCLCPP_INFO(
      get_logger(),
      "Top-down grasp target: object=(%.3f, %.3f, %.3f), clearance=%.3f m, "
      "gripper_base=(%.3f, %.3f, %.3f).",
      object_world.point.x, object_world.point.y, object_world.point.z,
      vertical_clearance_m, grasp_target.pose.position.x, grasp_target.pose.position.y,
      grasp_target.pose.position.z);
    if (!locked_approach_orientation_valid_) {
      RCLCPP_INFO(
        get_logger(), "Top-down approach selected: tilt=%.3f yaw=%.3f rad.",
        selected_top_down_tilt_, selected_top_down_yaw_);
    }
    return true;
  }

  void PopulateTopDownPose(
    const geometry_msgs::msg::PointStamped & object_world, double vertical_clearance_m,
    double tilt, double yaw, geometry_msgs::msg::PoseStamped & grasp_target)
  {
    const auto orientation = locked_approach_orientation_valid_ ?
      locked_approach_orientation_ : TopDownOrientation(yaw, tilt);
    tf2::Quaternion rotation;
    tf2::fromMsg(orientation, rotation);
    tf2::Vector3 tool_axis = tf2::quatRotate(rotation, tf2::Vector3(0.0, 0.0, 1.0));
    tool_axis.normalize();
    const double tip_distance = gripper_tip_offset_m_ + grasp_height_offset_m_ +
      vertical_clearance_m;
    grasp_target.header.frame_id = lift_reference_frame_;
    grasp_target.header.stamp = now();
    const auto origin = grasp_geometry::ToolOrigin(
      {object_world.point.x, object_world.point.y, object_world.point.z},
      {tool_axis.x(), tool_axis.y(), tool_axis.z()}, gripper_tip_offset_m_,
      tip_distance - gripper_tip_offset_m_);
    grasp_target.pose.position.x = origin[0];
    grasp_target.pose.position.y = origin[1];
    grasp_target.pose.position.z = origin[2];
    grasp_target.pose.orientation = orientation;
  }

  geometry_msgs::msg::Quaternion TopDownOrientation(double yaw, double tilt) const
  {
    tf2::Quaternion orientation;
    orientation.setRPY(0.0, std::acos(-1.0) - tilt, yaw);
    orientation.normalize();
    return tf2::toMsg(orientation);
  }

  bool TopDownPoseHasIk(const geometry_msgs::msg::PoseStamped & target)
  {
    if (!compute_ik_client_->wait_for_service(std::chrono::seconds(2))) {
      return false;
    }
    if (!WaitForFreshJointState("TOP_DOWN_IK")) {
      return false;
    }
    const auto current_state = FreshMeasuredState("CURRENT_STATE_IK");
    if (!current_state) {
      return false;
    }
    auto request = std::make_shared<moveit_msgs::srv::GetPositionIK::Request>();
    request->ik_request.group_name = arm_group_;
    request->ik_request.ik_link_name = end_effector_link_;
    request->ik_request.pose_stamped = target;
    request->ik_request.avoid_collisions = false;
    request->ik_request.timeout.sec = 1;
    moveit::core::robotStateToRobotStateMsg(*current_state, request->ik_request.robot_state);
    auto future = compute_ik_client_->async_send_request(request);
    if (future.wait_for(std::chrono::seconds(2)) != std::future_status::ready) {
      RCLCPP_WARN(get_logger(), "Top-down IK request timed out for link %s.", end_effector_link_.c_str());
      return false;
    }
    const auto response = future.get();
    if (response->error_code.val != moveit_msgs::msg::MoveItErrorCodes::SUCCESS) {
      RCLCPP_WARN(
        get_logger(),
        "Top-down IK rejected link=%s frame=%s pose=(%.3f, %.3f, %.3f) code=%d.",
        end_effector_link_.c_str(), target.header.frame_id.c_str(),
        target.pose.position.x, target.pose.position.y, target.pose.position.z,
        response->error_code.val);
      return false;
    }
    return true;
  }

  bool BuildAlignedPointGrasp(
    double camera_standoff_m, geometry_msgs::msg::PoseStamped & grasp_target)
  {
    geometry_msgs::msg::PointStamped cup_world;
    if (!PredictedTargetInReference(cup_world)) {
      return false;
    }
    try {
      const auto world_from_camera_message = tf_buffer_->lookupTransform(
        lift_reference_frame_, camera_optical_frame_, tf2::TimePointZero);
      tf2::Quaternion current_camera_orientation;
      tf2::fromMsg(world_from_camera_message.transform.rotation, current_camera_orientation);
      tf2::Vector3 forward = tf2::quatRotate(
        current_camera_orientation, tf2::Vector3(0.0, 0.0, 1.0));
      forward.setZ(0.0);
      if (forward.length2() < 1e-4) {
        RCLCPP_ERROR(
          get_logger(), "Camera optical axis is not horizontal enough for a side grasp.");
        return false;
      }
      forward.normalize();
      const tf2::Vector3 desired_camera_position(
        cup_world.point.x - forward.x() * camera_standoff_m,
        cup_world.point.y - forward.y() * camera_standoff_m,
        cup_world.point.z + grasp_height_offset_m_);
      const auto current_gripper = CurrentPoseInFrame(lift_reference_frame_);
      const tf2::Vector3 current_camera_position(
        world_from_camera_message.transform.translation.x,
        world_from_camera_message.transform.translation.y,
        world_from_camera_message.transform.translation.z);

      grasp_target.header.frame_id = lift_reference_frame_;
      grasp_target.header.stamp = now();
      grasp_target.pose.position.x = current_gripper.pose.position.x +
        desired_camera_position.x() - current_camera_position.x();
      grasp_target.pose.position.y = current_gripper.pose.position.y +
        desired_camera_position.y() - current_camera_position.y();
      grasp_target.pose.position.z = current_gripper.pose.position.z +
        desired_camera_position.z() - current_camera_position.z();
      grasp_target.pose.orientation = current_gripper.pose.orientation;
      target_pose_publisher_->publish(grasp_target);
      RCLCPP_INFO(
        get_logger(),
        "Aligned grasp target: cup=(%.3f, %.3f, %.3f), stand-off=%.3f m, "
        "height-offset=%.3f m; preserving reached gripper orientation, "
        "gripper=(%.3f, %.3f, %.3f), quaternion=(%.3f, %.3f, %.3f, %.3f).",
        cup_world.point.x, cup_world.point.y, cup_world.point.z, camera_standoff_m,
        grasp_height_offset_m_,
        grasp_target.pose.position.x, grasp_target.pose.position.y, grasp_target.pose.position.z,
        grasp_target.pose.orientation.x, grasp_target.pose.orientation.y,
        grasp_target.pose.orientation.z, grasp_target.pose.orientation.w);
      return true;
    } catch (const tf2::TransformException & exception) {
      RCLCPP_ERROR(get_logger(), "Cannot construct horizontal grasp target: %s", exception.what());
      return false;
    }
  }

  bool PredictedTargetInReference(geometry_msgs::msg::PointStamped & predicted_target)
  {
    std::lock_guard<std::mutex> lock(target_mutex_);
    if (target_model_locked_) {
      predicted_target = locked_target_reference_;
      return true;
    }
    const auto now = std::chrono::steady_clock::now();
    const double age_s = std::chrono::duration<double>(now - target_reference_received_time_).count();
    if (target_reference_received_time_ == std::chrono::steady_clock::time_point{} ||
      age_s > target_timeout_s_)
    {
      RCLCPP_ERROR(get_logger(), "Reference-frame target is missing or stale (age %.3f s).", age_s);
      return false;
    }
    predicted_target = target_point_reference_;
    const double sample_dt_s = std::chrono::duration<double>(
      target_reference_received_time_ - previous_target_reference_received_time_).count();
    if (previous_target_reference_received_time_ == std::chrono::steady_clock::time_point{} ||
      sample_dt_s <= 0.001 || sample_dt_s > target_timeout_s_)
    {
      return true;
    }
    const double vx = (target_point_reference_.point.x - previous_target_point_reference_.point.x) /
      sample_dt_s;
    const double vy = (target_point_reference_.point.y - previous_target_point_reference_.point.y) /
      sample_dt_s;
    const double vz = (target_point_reference_.point.z - previous_target_point_reference_.point.z) /
      sample_dt_s;
    const double speed_m_s = std::sqrt(vx * vx + vy * vy + vz * vz);
    if (!std::isfinite(speed_m_s) || speed_m_s > approach_max_target_speed_m_s_) {
      PublishDiagnostic("MICRO_APPROACH_PREDICTION_SKIPPED_UNSTABLE_TARGET_VELOCITY");
      return true;
    }
    predicted_target.point.x += vx * approach_prediction_horizon_s_;
    predicted_target.point.y += vy * approach_prediction_horizon_s_;
    predicted_target.point.z += vz * approach_prediction_horizon_s_;
    PublishDiagnostic("MICRO_APPROACH_SHORT_HORIZON_TARGET_PREDICTION");
    return true;
  }

  bool WaitForCup()
  {
    const auto deadline = std::chrono::steady_clock::now() +
      std::chrono::duration_cast<std::chrono::steady_clock::duration>(
      std::chrono::duration<double>(scene_wait_s_));
    while (rclcpp::ok() && !cancel_requested_ && std::chrono::steady_clock::now() < deadline) {
      const auto names = planning_scene_->getKnownObjectNames();
      if (std::find(names.begin(), names.end(), cup_name_) != names.end()) {
        return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(200));
    }
    return false;
  }

  bool TargetStillAligned()
  {
    if (static_target_lock_ && target_model_locked_) {
      return true;
    }
    if (approach_locked_) {
      // Once the pregrasp is reached, the arm is moving relative to a static
      // base-frame target model. Do not let wrist-camera parallax or a transient
      // colour/depth drop restart visual ALIGN/SEARCH.
      return target_model_locked_;
    }
    std::lock_guard<std::mutex> lock(target_mutex_);
    const auto now = std::chrono::steady_clock::now();
    const auto target_age = std::chrono::duration<double>(now - target_point_received_time_).count();
    const auto error_age = std::chrono::duration<double>(now - target_error_received_time_).count();
    const auto valid_age = std::chrono::duration<double>(now - target_valid_received_time_).count();
    const auto depth_valid_age = std::chrono::duration<double>(now - depth_valid_received_time_).count();
    return target_point_received_time_ != std::chrono::steady_clock::time_point{} &&
           target_error_received_time_ != std::chrono::steady_clock::time_point{} &&
           target_valid_received_time_ != std::chrono::steady_clock::time_point{} &&
           depth_valid_received_time_ != std::chrono::steady_clock::time_point{} &&
           target_age <= target_timeout_s_ && error_age <= target_timeout_s_ &&
           valid_age <= target_timeout_s_ && depth_valid_age <= target_timeout_s_ &&
           target_valid_ && depth_valid_ &&
           target_error_ratio_ <= grasp_alignment_error_ratio_;
  }

  bool DepthStillTrusted()
  {
    std::lock_guard<std::mutex> lock(target_mutex_);
    const auto now = std::chrono::steady_clock::now();
    const auto age_s = std::chrono::duration<double>(now - depth_valid_received_time_).count();
    return depth_valid_received_time_ != std::chrono::steady_clock::time_point{} &&
      age_s <= target_timeout_s_ && depth_valid_;
  }

  void RetryFreshTargetTransform()
  {
    if (depth_only_target_enabled_) {
      return;
    }
    geometry_msgs::msg::PointStamped camera_point;
    std::chrono::steady_clock::time_point received;
    {
      std::lock_guard<std::mutex> lock(target_mutex_);
      camera_point = target_point_camera_;
      received = target_point_received_time_;
    }
    if (received == std::chrono::steady_clock::time_point{} ||
      std::chrono::duration<double>(std::chrono::steady_clock::now() - received).count() >
      target_timeout_s_ ||
      (camera_point.header.stamp.sec == 0 && camera_point.header.stamp.nanosec == 0))
    {
      return;
    }
    const std::string frame = camera_point.header.frame_id.empty() ?
      camera_optical_frame_ : camera_point.header.frame_id;
    const rclcpp::Time stamp(camera_point.header.stamp);
    try {
      const auto transform = tf_buffer_->lookupTransform(lift_reference_frame_, frame, stamp);
      geometry_msgs::msg::PointStamped reference_point;
      tf2::doTransform(camera_point, reference_point, transform);
      std::lock_guard<std::mutex> lock(target_mutex_);
      // A newer callback may have arrived during lookup: never replace it
      // with an older point, or rejuvenate the original receipt timestamp.
      if (received != target_point_received_time_ ||
        std::chrono::duration<double>(std::chrono::steady_clock::now() - received).count() >
        target_timeout_s_ || received <= target_reference_received_time_)
      {
        return;
      }
      previous_target_point_reference_ = target_point_reference_;
      previous_target_reference_received_time_ = target_reference_received_time_;
      target_point_reference_ = reference_point;
      target_reference_received_time_ = received;
      RCLCPP_INFO(
        get_logger(), "TARGET_TF_RETRY image_stamp=%.9f tf_stamp=%.9f age=%.3f "
        "reference=%s xyz=(%.4f,%.4f,%.4f)", stamp.seconds(),
        rclcpp::Time(transform.header.stamp).seconds(),
        std::chrono::duration<double>(std::chrono::steady_clock::now() - received).count(),
        lift_reference_frame_.c_str(), reference_point.point.x,
        reference_point.point.y, reference_point.point.z);
    } catch (const tf2::TransformException &) {
      // Leave callbacks free to supply TF/new observations; no latest fallback.
    }
  }

  bool WaitForTargetModel()
  {
    PublishState(coarse_localization_active_ ? "WAITING_FOR_COARSE_TARGET_TF" :
      "WAITING_FOR_FRESH_TARGET_TF");
    PublishDiagnostic("WAITING_FOR_FRESH_TARGET_TF_HOLDING");
    const auto deadline = std::chrono::steady_clock::now() +
      std::chrono::duration<double>(scene_wait_s_);
    const bool locked = WaitForFreshTargetModel(
      [this, deadline]() {return rclcpp::ok() && !cancel_requested_ &&
        (!coarse_localization_active_ || std::chrono::steady_clock::now() < deadline);},
      [this]() {
        RetryFreshTargetTransform();
        return CaptureTargetModel(false);
      },
      []() {std::this_thread::sleep_for(std::chrono::milliseconds(20));});
    if (!locked) {
      RCLCPP_INFO(get_logger(), "Target-model wait cancelled; no gripper/arm command issued.");
      if (coarse_localization_active_ && rclcpp::ok() && !cancel_requested_) {
        Fail("COARSE_TARGET_UNAVAILABLE_HOLD_NO_OUTPUT");
      }
    }
    return locked;
  }

  bool CaptureTargetModel(bool log_unavailable = true)
  {
    std::lock_guard<std::mutex> lock(target_mutex_);
    const auto now = std::chrono::steady_clock::now();
    const auto age_s = std::chrono::duration<double>(now - target_reference_received_time_).count();
    if (target_reference_received_time_ == std::chrono::steady_clock::time_point{} ||
      age_s > target_timeout_s_ || !target_valid_ || !depth_valid_ ||
      !std::isfinite(target_point_reference_.point.x) ||
      !std::isfinite(target_point_reference_.point.y) ||
      !std::isfinite(target_point_reference_.point.z))
    {
      if (log_unavailable) {
        RCLCPP_WARN(get_logger(), "Cannot lock base-frame target model (age %.3f s).", age_s);
      }
      return false;
    }
    if (adaptive_size_enabled_) {
      const double size_age_s = std::chrono::duration<double>(
        now - target_size_received_time_).count();
      const double width_m = std::max(target_size_.vector.x, target_size_.vector.y);
      const double face_edge_m = std::min(target_size_.vector.x, target_size_.vector.y);
      if (target_size_received_time_ == std::chrono::steady_clock::time_point{} ||
        size_age_s > target_timeout_s_ || !std::isfinite(width_m) ||
        width_m < min_object_size_m_ || width_m > max_object_size_m_ ||
        !std::isfinite(face_edge_m) || face_edge_m < min_object_size_m_)
      {
        if (log_unavailable) {
          RCLCPP_WARN(get_logger(), "Cannot lock cube size (age %.3f s).", size_age_s);
        }
        return false;
      }
      locked_object_size_m_ = width_m;
      locked_object_min_size_m_ = face_edge_m;
    }
    locked_target_reference_ = target_point_reference_;
    if (geometric_center_grasp_enabled_ && !coarse_localization_active_) {
      center_observation::Snapshot center;
      if (!CenterReferenceReady() || !CenterForSurfaceLocked(locked_target_reference_, center)) {
        return false;  // No gripper/pregrasp output and no nominal-TCP fallback.
      }
      locked_center_ = center; locked_center_valid_ = true;
    }
    target_model_locked_ = true;
    PublishDiagnostic(coarse_localization_active_ ? "COARSE_TARGET_LOCKED_NOT_FINAL_CENTER" :
      "GRASP_TARGET_MODEL_LOCKED_BASE_FRAME");
    RCLCPP_INFO(
      get_logger(), "Locked base-frame target model: (%.3f, %.3f, %.3f).",
      locked_target_reference_.point.x, locked_target_reference_.point.y,
      locked_target_reference_.point.z);
    return true;
  }

  void RequestVisualReacquire(const std::string & reason)
  {
    approach_locked_ = false;
    target_model_locked_ = false;
    locked_object_size_m_ = 0.0;
    locked_object_min_size_m_ = 0.0;
    cancel_requested_ = true;
    PublishDiagnostic(reason);
    std_msgs::msg::Bool message;
    message.data = true;
    reacquire_publisher_->publish(message);
    RCLCPP_WARN(get_logger(), "Returning to visual ALIGN: %s.", reason.c_str());
  }

  bool MoveGripper(const std::string & target_name)
  {
    gripper_->setStartStateToCurrentState();
    if (!gripper_->setNamedTarget(target_name)) {
      RCLCPP_ERROR(get_logger(), "Unknown gripper target '%s'.", target_name.c_str());
      return false;
    }
    MoveGroupInterface::Plan plan;
    return static_cast<bool>(gripper_->plan(plan)) && !cancel_requested_ &&
           static_cast<bool>(gripper_->execute(plan));
  }

  void CommandGripperOpening(double opening)
  {
    sensor_msgs::msg::JointState command;
    command.header.stamp = now();
    command.name = {"gripper"};
    command.position = {opening};
    gripper_command_publisher_->publish(command);
  }

  void P4GripperOnlyTest()
  {
    if (!p4_open_loop_enabled_ || !p4_gripper_test_only_ || p4_plan_only_ ||
      simulation_only_ || !StopServo())
    {
      Fail("P4_GRIPPER_TEST_NOT_READY"); return;
    }
    const double before = LatestGripperPosition();
    {
      std::lock_guard<std::mutex> lock(feedback_mutex_);
      const double age = (now()-rclcpp::Time(latest_gripper_feedback_.header.stamp)).seconds();
      if (!std::isfinite(before) || before < 0 || before > .103 || age < -.05 || age > .5 ||
        p4_gripper_status_ < 0 || (p4_gripper_status_ & 0x3F) || !(p4_gripper_status_ & 0x40))
      {
        Fail("P4_GRIPPER_TEST_FRESH_FEEDBACK_REQUIRED"); return;
      }
    }
    PublishState("P4_GRIPPER_TEST_OPENING");
    if (!CommandRealGripper(true) || cancel_requested_) {
      Fail("P4_GRIPPER_TEST_OPEN_UNCONFIRMED"); return;
    }
    // Same full-open settle used by the original real grasp path. Merely
    // entering the 3mm arrival tolerance must not immediately reverse opening.
    std::this_thread::sleep_for(std::chrono::duration<double>(gripper_settle_s_));
    if (cancel_requested_ ||
      !WaitForGripperCommand(before, gripper_open_value_, false, "P4_GRIPPER_TEST_OPEN"))
    {
      Fail("P4_GRIPPER_TEST_OPEN_UNCONFIRMED"); return;
    }
    PublishState("P4_GRIPPER_TEST_CLOSING");
    bool empty = false;
    const bool contact = GentleCloseGripper(&empty);
    if (cancel_requested_) {return;}
    if (!empty && !contact) {Fail("P4_GRIPPER_TEST_CLOSE_UNCONFIRMED"); return;}
    PublishState(contact ? "P4_GRIPPER_TEST_CONTACT_CANDIDATE_NO_LIFT" :
      "P4_GRIPPER_TEST_EMPTY_NO_LIFT");
  }

  bool GentleCloseGripper(bool * empty = nullptr)
  {
    if (empty) {*empty = false;}
    const double initial = LatestGripperPosition();
    if (!std::isfinite(initial) || initial < 0 || initial > .103) {
      RCLCPP_ERROR(get_logger(), "GENTLE_CLOSE_INITIAL_POSITION_REJECT opening_m=%.9f", initial);
      return false;
    }
    GentleGripper policy(p4_cube_edge_m_, initial);
    const auto deadline = std::chrono::steady_clock::now() +
      std::chrono::duration<double>(policy.Timeout(initial));
    double last_stamp = -1., last_opening = initial;
    bool contact = false;
    bool processed_fresh_feedback = false;
    while (rclcpp::ok() && !cancel_requested_ && std::chrono::steady_clock::now() < deadline) {
      sensor_msgs::msg::JointState feedback;
      double age;
      int status;
      {
        std::lock_guard<std::mutex> lock(feedback_mutex_);
        feedback = latest_gripper_feedback_;
        status = p4_gripper_status_;
        age = std::chrono::duration<double>(
          std::chrono::steady_clock::now()-gripper_feedback_received_time_).count();
      }
      const double stamp = rclcpp::Time(feedback.header.stamp).seconds();
      // This is the P4 driver topic emitted only on a real gripper CAN frame,
      // NOT a periodically re-stamped aggregate JointState cache.
      const double source_age = (now()-rclcpp::Time(feedback.header.stamp)).seconds();
      if (age > .5 || source_age < -.05 || source_age > .5 ||
        status < 0 || (status & 0x3F) || !(status & 0x40))
      {
        RCLCPP_ERROR(get_logger(), "GENTLE_CLOSE_FEEDBACK_REJECT "
          "receipt_age_s=%.9f source_age_s=%.9f source_stamp_s=%.9f "
          "status=%d last_accepted_stamp_s=%.9f last_opening_m=%.9f reference_m=%.9f "
          "UNCHANGED_HALF_SECOND_AND_STATUS_GATE",
          age, source_age, stamp, status, last_stamp, last_opening, policy.Reference());
        PublishDiagnostic("P4_GRIPPER_FEEDBACK_STALE_HOLD"); break;
      }
      if (stamp != last_stamp) {
        const double opening = JointPosition(feedback, "gripper");
        const auto it = std::find(feedback.name.begin(), feedback.name.end(), "gripper");
        const auto index = static_cast<std::size_t>(std::distance(feedback.name.begin(), it));
        const double effort = index < feedback.effort.size() ? feedback.effort[index] :
          std::numeric_limits<double>::quiet_NaN();
        const auto result = policy.Update(stamp, opening, effort);
        if (result == GentleGripper::Result::INVALID) {
          RCLCPP_ERROR(get_logger(), "GENTLE_CLOSE_POLICY_INPUT_REJECT "
            "source_stamp_s=%.9f last_accepted_stamp_s=%.9f opening_m=%.9f "
            "reference_m=%.9f receipt_age_s=%.9f source_age_s=%.9f status=%d",
            stamp, last_stamp, opening, policy.Reference(), age, source_age, status);
          break;
        }
        processed_fresh_feedback = true;
        last_stamp = stamp; last_opening = opening;
        CommandGripperOpening(policy.Reference());
        if (result == GentleGripper::Result::CONTACT_CANDIDATE) {contact = true; break;}
        if (result == GentleGripper::Result::EMPTY) {
          RCLCPP_WARN(get_logger(), "GENTLE_CLOSE_EMPTY_NO_LIFT "
            "opening_m=%.9f reference_m=%.9f source_stamp_s=%.9f",
            opening, policy.Reference(), stamp);
          if (empty) {*empty = true;}
          PublishDiagnostic("P4_GRIPPER_EMPTY_NO_LIFT"); break;
        }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    RCLCPP_INFO(get_logger(), "GENTLE_CLOSE_EXIT contact=%d cancelled=%d "
      "deadline_reached=%d processed_fresh_feedback=%d last_source_stamp_s=%.9f "
      "last_opening_m=%.9f reference_m=%.9f",
      contact, bool(cancel_requested_), std::chrono::steady_clock::now() >= deadline,
      processed_fresh_feedback, last_stamp, last_opening, policy.Reference());
    // A stopped publisher does not revoke the position latched by firmware.
    // Replace it with a near-measured hold, never a remote zero endpoint.
    if (!cancel_requested_ && processed_fresh_feedback && std::isfinite(last_opening)) {
      CommandGripperOpening(std::clamp(last_opening-(contact ? .0002 : 0.), 0., .100));
    }
    PublishDiagnostic(contact ? "P4_GENTLE_CONTACT_CANDIDATE" : "P4_GENTLE_CLOSE_UNCONFIRMED_NO_LIFT");
    return contact;
  }

  bool CommandRealGripper(bool open)
  {
    if (simulation_only_) {
      return MoveGripper(open ? open_target_ : close_target_);
    }
    sensor_msgs::msg::JointState command;
    command.header.stamp = now();
    command.name = {"gripper"};
    command.position = {static_cast<double>(
        open ? gripper_open_value_ : gripper_close_value_) / 1000000.0};
    RCLCPP_INFO(
      get_logger(), "Publishing real gripper %s command %.6f m to %zu subscriber(s).",
      open ? "open" : "close", command.position.front(),
      gripper_command_publisher_->get_subscription_count());
    gripper_command_publisher_->publish(command);
    PublishDiagnostic(std::string("GRIPPER_COMMAND_") + (open ? "OPEN_" : "CLOSE_") +
      std::to_string(open ? gripper_open_value_ : gripper_close_value_));
    return true;
  }

  bool ExecuteArmTrajectory(const trajectory_msgs::msg::JointTrajectory & trajectory,
    bool * observation_unavailable_before_output = nullptr,
    bool * observation_interrupted = nullptr)
  {
    if (observation_interrupted) {*observation_interrupted=false;}
    const auto generation = matched_observation_generation_;
    if (observation_unavailable_before_output) {*observation_unavailable_before_output=false;}
    if (simulation_only_ || cancel_requested_ || !rclcpp::ok()) {
      return false;
    }
    if (trajectory.joint_names.empty() || trajectory.points.empty()) {
      return false;
    }
    const auto observation_ok = [this]() {
        if (!near_depth_tracking_active_) {return true;}
        geometry_msgs::msg::PointStamped target;
        rclcpp::Time stamp(0, 0, get_clock()->get_clock_type());
        bool predicted = false;
        return ObserveLockedTarget(target, stamp, predicted, nullptr, nullptr, nullptr,
          nullptr, automatic_rgb_approach_enabled_);
      };
    const bool initial_observation_ok = observation_ok();
    if (!initial_observation_ok || matched_observation_generation_ != generation) {
      if (observation_unavailable_before_output && !cancel_requested_ && rclcpp::ok()) {
        *observation_unavailable_before_output=true;
      }
      PublishDiagnostic("LOCKED_RGB_OBSERVATION_UNAVAILABLE_BEFORE_ARM_OUTPUT"); return false;
    }
    const auto & final_point = trajectory.points.back();
    const double duration_s = static_cast<double>(final_point.time_from_start.sec) +
      static_cast<double>(final_point.time_from_start.nanosec) * 1e-9;
    std::ostringstream endpoint;
    endpoint << "duration_s=" << duration_s;
    for (std::size_t index = 0;
      index < trajectory.joint_names.size() && index < final_point.positions.size(); ++index)
    {
      endpoint << " " << trajectory.joint_names[index] << "=" << final_point.positions[index];
    }
    RCLCPP_INFO(
      get_logger(), "Real arm trajectory endpoint: %s.", endpoint.str().c_str());
    arm_trajectory_publisher_->publish(trajectory);
    real_trajectory_observation_active_ = true;
    real_trajectory_paused_for_observation_ = false;
    struct TrajectoryObservationScope {
      bool & active;
      ~TrajectoryObservationScope() {active=false;}
    } observation_scope{real_trajectory_observation_active_};
    PublishDiagnostic("REAL_ARM_TRAJECTORY_PUBLISHED");
    const auto earliest_feedback_time = std::chrono::steady_clock::now() +
      std::chrono::duration_cast<std::chrono::steady_clock::duration>(
      std::chrono::duration<double>(duration_s));
    const auto deadline = earliest_feedback_time +
      std::chrono::duration_cast<std::chrono::steady_clock::duration>(
      std::chrono::duration<double>(trajectory_feedback_timeout_s_));
    while (rclcpp::ok() && !cancel_requested_ && std::chrono::steady_clock::now() < deadline) {
      const bool current_observation_ok = observation_ok();
      if (current_observation_ok && real_trajectory_paused_for_observation_) {
        if (observation_interrupted) {*observation_interrupted=true;}
        PublishDiagnostic("RGB_TF_INTERRUPTED_TRAJECTORY_DISCARDED_REPLAN_REQUIRED");
        return false;
      }
      if (!current_observation_ok) {
        // Stop the ORIGINAL adapter's output and hold enabled. MoveGroup::stop()
        // alone cannot cancel a trajectory published to this separate adapter.
        std_msgs::msg::Bool stop;
        stop.data = true;
        software_stop_publisher_->publish(stop);  // Existing software stop, never DisableArm.
        bool stopped = false;
        if (adapter_disarm_client_->service_is_ready()) {
          auto future = adapter_disarm_client_->async_send_request(
            std::make_shared<std_srvs::srv::Trigger::Request>());
          if (future.wait_for(std::chrono::milliseconds(600)) == std::future_status::ready) {
            const auto response = future.get(); stopped = response && response->success;
          }
        }
        cancel_requested_ = true;
        PublishDiagnostic(stopped ? "LOCKED_RGB_LOST_ADAPTER_DISARM_CONFIRMED_HOLD_ENABLED" :
          "LOCKED_RGB_LOST_ADAPTER_DISARM_UNCONFIRMED");
        return false;
      }
      if (std::chrono::steady_clock::now() >= earliest_feedback_time &&
        TrajectoryFeedbackReached(trajectory.joint_names, final_point.positions))
      {
        PublishDiagnostic("REAL_ARM_TRAJECTORY_FEEDBACK_CONFIRMED");
        return true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (!cancel_requested_) {
      PublishDiagnostic("REAL_ARM_TRAJECTORY_FEEDBACK_TIMEOUT_OR_DEVIATION");
      sensor_msgs::msg::JointState joint_state;
      double feedback_age_s = std::numeric_limits<double>::infinity();
      {
        std::lock_guard<std::mutex> lock(feedback_mutex_);
        if (joint_state_received_time_ != std::chrono::steady_clock::time_point{}) {
          feedback_age_s = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - joint_state_received_time_).count();
        }
        joint_state = latest_joint_state_;
      }
      std::ostringstream deviations;
      deviations << "feedback_age_s=" << feedback_age_s;
      for (std::size_t target_index = 0;
        target_index < trajectory.joint_names.size() &&
        target_index < final_point.positions.size(); ++target_index)
      {
        const auto state_index = std::find(
          joint_state.name.begin(), joint_state.name.end(), trajectory.joint_names[target_index]);
        if (state_index == joint_state.name.end()) {
          deviations << " " << trajectory.joint_names[target_index] << "=MISSING";
          continue;
        }
        const std::size_t index = static_cast<std::size_t>(
          std::distance(joint_state.name.begin(), state_index));
        if (index >= joint_state.position.size()) {
          deviations << " " << trajectory.joint_names[target_index] << "=MISSING";
          continue;
        }
        const double measured = joint_state.position[index];
        const double target = final_point.positions[target_index];
        deviations << " " << trajectory.joint_names[target_index]
                   << "_measured=" << measured
                   << "_target=" << target
                   << "_error=" << std::abs(measured - target);
      }
      RCLCPP_ERROR(
        get_logger(), "Real arm trajectory feedback timeout: %s.",
        deviations.str().c_str());
    }
    return false;
  }

  bool TrajectoryFeedbackReached(
    const std::vector<std::string> & joint_names, const std::vector<double> & target_positions)
  {
    if (joint_names.size() != target_positions.size()) {
      return false;
    }
    sensor_msgs::msg::JointState joint_state;
    {
      std::lock_guard<std::mutex> lock(feedback_mutex_);
      const auto age_s = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - joint_state_received_time_).count();
      if (joint_state_received_time_ == std::chrono::steady_clock::time_point{} ||
        age_s > target_timeout_s_)
      {
        return false;
      }
      joint_state = latest_joint_state_;
    }
    for (std::size_t target_index = 0; target_index < joint_names.size(); ++target_index) {
      const auto state_index = std::find(
        joint_state.name.begin(), joint_state.name.end(), joint_names[target_index]);
      if (state_index == joint_state.name.end()) {
        return false;
      }
      const std::size_t index = static_cast<std::size_t>(
        std::distance(joint_state.name.begin(), state_index));
      if (index >= joint_state.position.size() ||
        std::abs(joint_state.position[index] - target_positions[target_index]) >
        trajectory_feedback_tolerance_rad_)
      {
        return false;
      }
    }
    return true;
  }

  double LatestGripperPosition()
  {
    std::lock_guard<std::mutex> lock(feedback_mutex_);
    return JointPosition(latest_gripper_feedback_, "gripper");
  }

  bool ProjectedCaptureReference(const LockedRgbView & view, std::array<double, 2> & uv)
  {
    if (!view.valid || view.stamp_ns <= 0 || !CenterReferenceReady()) {return false;}
    try {
      geometry_msgs::msg::PointStamped anchor, depth;
      anchor.header.frame_id = end_effector_link_;
      anchor.header.stamp = rclcpp::Time(view.stamp_ns, get_clock()->get_clock_type());
      const auto c = ApproachAnchor();
      anchor.point.x = c[0]; anchor.point.y = c[1]; anchor.point.z = c[2];
      const auto transform = tf_buffer_->lookupTransform(camera_optical_frame_,
        end_effector_link_, rclcpp::Time(view.stamp_ns, get_clock()->get_clock_type()));
      tf2::doTransform(anchor, depth, transform);
      near_depth::Projection projected;
      if (!near_depth::Project(view.calibration, {depth.point.x, depth.point.y, depth.point.z},
          view.width, view.height, projected)) {return false;}
      uv = {projected.x, projected.y}; return true;
    } catch (const tf2::TransformException &) {
      PublishDiagnostic("AUTO1_CAPTURE_REFERENCE_EXACT_TF_UNAVAILABLE_NO_CLOSE"); return false;
    }
  }

  bool FreshProjectedCaptureReferenceCovered(
    const LockedRgbView & view, const sensor_msgs::msg::CameraInfo & info)
  {
    std::array<double, 2> uv;
    if (!ProjectedCaptureReference(view, uv)) {
      PublishDiagnostic("AUTO1_CAPTURE_REFERENCE_PROJECTION_INVALID_NO_CLOSE"); return false;
    }
    const auto deadline = std::chrono::steady_clock::now() +
      std::chrono::duration<double>(target_timeout_s_);
    while (rclcpp::ok() && !cancel_requested_ && std::chrono::steady_clock::now() < deadline) {
      const double age = (now()-rclcpp::Time(view.stamp_ns, get_clock()->get_clock_type())).seconds();
      if (age < 0 || age > target_timeout_s_) {break;}
      sensor_msgs::msg::Image::SharedPtr mask;
      {
        std::lock_guard<std::mutex> lock(visual_mutex_);
        const auto & masks = view.known_target_contour ? raw_masks_ : qualified_masks_;
        const auto it = masks.find(view.stamp_ns);
        if (it != masks.end() && std::chrono::duration<double>(
            std::chrono::steady_clock::now()-it->second.second).count() <= target_timeout_s_) {
          mask = it->second.first;
        }
      }
      if (mask) {
        if (rclcpp::Time(mask->header.stamp).nanoseconds() != view.stamp_ns ||
          mask->header.frame_id != info.header.frame_id || mask->width != info.width ||
          int(mask->width) != view.width || int(mask->height) != view.height ||
          mask->height != info.height || mask->encoding != "mono8" ||
          mask->step < mask->width || mask->width <= 1 || mask->height <= 1 ||
          mask->data.size() != std::size_t(mask->step)*mask->height) {return false;}
        int left = mask->width, top = mask->height, right = -1, bottom = -1;
        for (unsigned y = 0; y < mask->height; ++y) {
          for (unsigned x = 0; x < mask->width; ++x) {
            if (!mask->data[y*mask->step+x]) {continue;}
            left = std::min(left, int(x)); top = std::min(top, int(y));
            right = std::max(right, int(x)); bottom = std::max(bottom, int(y));
          }
        }
        const auto & b = view.box;
        if (right < left || bottom < top ||
          std::abs(double(left)/mask->width-b.left) > 1e-6 ||
          std::abs(double(top)/mask->height-b.top) > 1e-6 ||
          std::abs(double(right+1)/mask->width-b.right) > 1e-6 ||
          std::abs(double(bottom+1)/mask->height-b.bottom) > 1e-6) {
          PublishDiagnostic("AUTO1_CAPTURE_MASK_IDENTITY_MISMATCH_NO_CLOSE"); return false;
        }
        const auto pixel = rgbd_observation::ColorReferencePixel(uv[0], uv[1], mask->width, mask->height);
        const bool covered = mask->data[pixel[1]*mask->step+pixel[0]] != 0;
        {
          std::lock_guard<std::mutex> lock(feedback_mutex_);
          const auto current = std::chrono::steady_clock::now();
          const double q_age = (now()-rclcpp::Time(
            latest_joint_state_.header.stamp, get_clock()->get_clock_type())).seconds();
          if (joint_state_received_time_ == std::chrono::steady_clock::time_point{} ||
            std::chrono::duration<double>(current-joint_state_received_time_).count() > target_timeout_s_ ||
            q_age < 0 || q_age > target_timeout_s_) {return false;}
          for (int axis = 1; axis <= 6; ++axis) {
            if (!std::isfinite(JointPosition(latest_joint_state_, "joint"+std::to_string(axis)))) {
              return false;
            }
          }
        }
        RCLCPP_INFO(get_logger(), "AUTO1_PROJECTED_CAPTURE image_stamp=%ld uv=(%.9f,%.9f) "
          "pixel=(%d,%d) covered=%d SAME_APPROACH_ANCHOR_NOT_LEGACY_PIXEL",
          view.stamp_ns, uv[0], uv[1], pixel[0], pixel[1], covered);
        PublishDiagnostic(covered ? "AUTO1_PROJECTED_CAPTURE_REFERENCE_COVERED" :
          "AUTO1_PROJECTED_CAPTURE_REFERENCE_OUTSIDE_NO_CLOSE");
        return covered;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    PublishDiagnostic("AUTO1_CAPTURE_SAME_FRAME_MASK_UNAVAILABLE_NO_CLOSE"); return false;
  }

  bool FreshColorCaptureReferenceCovered(const rclcpp::Time & image_stamp)
  {
    const auto deadline = std::chrono::steady_clock::now() +
      std::chrono::duration<double>(target_timeout_s_);
    while (rclcpp::ok() && !cancel_requested_ && std::chrono::steady_clock::now() < deadline) {
      const double image_age = (now() - image_stamp).seconds();
      if (image_stamp.nanoseconds() <= 0 || image_age < 0 || image_age > target_timeout_s_) {break;}
      {
        std::lock_guard<std::mutex> lock(target_mutex_);
        const auto found = rgbd_observations_.find(image_stamp.nanoseconds());
        if (found != rgbd_observations_.end() &&
          std::chrono::duration<double>(std::chrono::steady_clock::now()-found->second.second).count() <=
          target_timeout_s_) {
          const auto & evidence = found->second.first;
          const bool legacy_center = !evidence.capture_reference_present &&
            final_capture_reference_uv_[0] == .5 && final_capture_reference_uv_[1] == .5;
          const bool matched = evidence.capture_reference_present &&
            std::abs(evidence.capture_reference_u-final_capture_reference_uv_[0]) < 1e-9 &&
            std::abs(evidence.capture_reference_v-final_capture_reference_uv_[1]) < 1e-9;
          const bool covered = matched ? evidence.capture_reference_covered :
            legacy_center && evidence.color_center_covered;
          PublishDiagnostic(covered ? "JAW_CAPTURE_COLOR_REFERENCE_COVERED" :
            "JAW_CAPTURE_COLOR_REFERENCE_OUTSIDE_OR_MISMATCH_NO_CLOSE");
          return covered;
        }
      }
      // The contour and its final diagnostic travel on separate topics.
      // Wait only for THIS frame within the original freshness allowance.
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    PublishDiagnostic("JAW_CAPTURE_SAME_FRAME_REFERENCE_UNAVAILABLE_NO_CLOSE");
    return false;
  }

  bool CenterReferenceFrameSupported() const
  {
    // The original MoveIt arm chain ends at link6. In the loaded stock model,
    // gripper_base is its identity fixed child: same coordinates, no TF edit.
    return end_effector_link_ == "gripper_base" || end_effector_link_ == "link6";
  }

  bool CenterReferenceReady() const
  {
    if (grasp_capture_reference_mode_ == "model_fingertip_midpoint_experiment") {
      // Explicit user-selected reference, NOT an implicit calibration fallback.
      // Symmetric stock fingers: their distal-line midpoint is (0,0,tip),
      // independent of opening. Never substitute the inner-face centroid.
      return !grasp_capture_reference_approved_ &&
        grasp_capture_reference_id_ == "MODEL_FINGERTIP_MIDPOINT_NOT_CALIBRATED" &&
        grasp_capture_reference_tool_m_.empty() && CenterReferenceFrameSupported() &&
        std::isfinite(gripper_tip_offset_m_) && gripper_tip_offset_m_ > 0 &&
        std::isfinite(nominal_cube_edge_m_) && nominal_cube_edge_m_ >= .01 &&
        nominal_cube_edge_m_ <= .10;
    }
    if (grasp_capture_reference_mode_ != "calibrated") {return false;}
    return grasp_capture_reference_approved_ && !grasp_capture_reference_id_.empty() &&
      grasp_capture_reference_tool_m_.size() == 3 &&
      std::all_of(grasp_capture_reference_tool_m_.begin(), grasp_capture_reference_tool_m_.end(),
        [](double x) {return std::isfinite(x);}) &&
      std::hypot(std::hypot(grasp_capture_reference_tool_m_[0], grasp_capture_reference_tool_m_[1]),
        grasp_capture_reference_tool_m_[2]) > 1e-6 &&
      std::isfinite(nominal_cube_edge_m_) && nominal_cube_edge_m_ >= .01 && nominal_cube_edge_m_ <= .10;
  }

  static bool SameCenterSurface(const geometry_msgs::msg::PointStamped & surface,
    const rgbd_observation::Snapshot & source)
  {
    const double distance = std::hypot(std::hypot(surface.point.x-source.point.x,
      surface.point.y-source.point.y), surface.point.z-source.point.z);
    return surface.header == source.header && std::isfinite(distance) && distance <= 1e-6;
  }

  grasp_geometry::Point ApproachAnchor() const
  {
    if (!geometric_center_grasp_enabled_ || p4_open_loop_enabled_) {
      return {0, 0, gripper_tip_offset_m_};
    }
    if (!CenterReferenceReady()) {throw std::invalid_argument("Unaccepted capture reference; no implicit fallback");}
    if (grasp_capture_reference_mode_ == "model_fingertip_midpoint_experiment") {
      return {0, 0, gripper_tip_offset_m_};
    }
    return {grasp_capture_reference_tool_m_[0], grasp_capture_reference_tool_m_[1],
      grasp_capture_reference_tool_m_[2]};
  }

  static center_observation::Snapshot TransformCenter(
    const center_observation::Snapshot & source,
    const geometry_msgs::msg::TransformStamped & transform)
  {
    auto result = source;
    const auto point = [&](const geometry_msgs::msg::Point & input) {
        geometry_msgs::msg::PointStamped p, out;
        p.header = source.source.header; p.point = input;
        tf2::doTransform(p, out, transform); return out.point;
      };
    result.center = point(source.center);
    result.source.point = point(source.source.point);
    for (std::size_t i = 0; i < result.corners.size(); ++i) {
      result.corners[i] = point(source.corners[i]);
    }
    result.source.header.frame_id = transform.header.frame_id;
    // Keep original measurement stamp even when a later RGB TF projects this
    // frozen WORLD cube into the tool. No relabelled fresh depth.
    return result;
  }

  // Caller holds target_mutex_. Match the original visible point AND stamp;
  // an adjacent or different purple observation cannot donate its centre.
  bool CenterForSurfaceLocked(const geometry_msgs::msg::PointStamped & surface,
    center_observation::Snapshot & result, std::string * reason = nullptr)
  {
    const auto fail = [&](const std::string & why) {
        if (reason) {*reason = why;}
        return false;
      };
    if (reason) {reason->clear();}
    if (!CenterReferenceReady()) {return fail("CAPTURE_REFERENCE_NOT_READY");}
    if (surface.header.frame_id != lift_reference_frame_) {return fail("SURFACE_FRAME_MISMATCH");}
    const auto stamp = rclcpp::Time(surface.header.stamp);
    const auto found = center_observations_.find(stamp.nanoseconds());
    if (found == center_observations_.end()) {return fail("CENTER_CACHE_MISSING");}
    const auto & input = found->second.first;
    const double age = (now()-stamp).seconds();
    if (age < 0 || age > target_timeout_s_) {return fail("CENTER_SOURCE_AGE");}
    if (std::chrono::duration<double>(std::chrono::steady_clock::now()-found->second.second).count() >
      target_timeout_s_) {return fail("CENTER_RECEIPT_AGE");}
    if (std::abs(input.edge_m-nominal_cube_edge_m_) > 1e-9) {return fail("CENTER_EDGE_MISMATCH");}
    try {
      const auto transform = tf_buffer_->lookupTransform(lift_reference_frame_,
        input.source.header.frame_id, stamp);  // EXACT original image TF, never latest.
      auto candidate = TransformCenter(input, transform);
      const auto & p = candidate.source.point;
      if (std::hypot(std::hypot(p.x-surface.point.x, p.y-surface.point.y),
          p.z-surface.point.z) > 1e-6) {return fail("CENTER_SOURCE_POINT_MISMATCH");}
      result = candidate; return true;
    } catch (const tf2::TransformException & error) {
      return fail(std::string("CENTER_EXACT_TF_UNAVAILABLE: ")+error.what());
    }
  }

  bool FrozenCenterInsideJaws(const rclcpp::Time & image_stamp, double opening,
    const LockedRgbView * capture_view = nullptr)
  {
    center_observation::Snapshot frozen;
    {
      std::lock_guard<std::mutex> lock(target_mutex_);
      if (!CenterReferenceReady() || !locked_center_valid_ || !terminal_target_frozen_ ||
        !SameCenterSurface(locked_target_reference_, locked_center_.source)) {
        PublishDiagnostic("AUTO1_CENTER_LOCK_MISMATCH_NO_CLOSE"); return false;
      }
      frozen = locked_center_;
    }
    try {
      const auto transform = tf_buffer_->lookupTransform(end_effector_link_,
        frozen.source.header.frame_id, image_stamp);  // Current exact RGB-time physical pose.
      const auto local = TransformCenter(frozen, transform);
      const auto anchor = ApproachAnchor();
      const double depth_error = local.center.z-anchor[2];
      const bool inside = center_observation::InsideJawsAtCenterDepth(
        local, anchor, opening, grasp_landing_tolerance_m_, center_capture_depth_tolerance_m_);
      bool capture_inside = inside;
      if (automatic_rgb_approach_enabled_ && near_depth_rgb_tracking_enabled_ &&
        !p4_open_loop_enabled_ && !coarse_depth_tracking_)
      {
        if (!capture_view || !capture_view->valid ||
          capture_view->stamp_ns != image_stamp.nanoseconds() ||
          !capture_view->correction.allFinite() ||
          frozen.source.header.frame_id != lift_reference_frame_)
        {
          PublishDiagnostic("AUTO1_CENTER_CAPTURE_RGB_POSE_UNAVAILABLE_NO_CLOSE"); return false;
        }
        // correction is a vector in lift_reference_frame_, not a point: rotate
        // with the exact image-time tool TF, without adding TF translation.
        tf2::Transform tool_from_reference;
        tf2::fromMsg(transform.transform, tool_from_reference);
        const auto & delta = capture_view->correction;
        const auto correction_tool = tool_from_reference.getBasis() *
          tf2::Vector3(delta.x(), delta.y(), delta.z());
        capture_inside = center_observation::InsideJawsWithRgbPoseConsistency(
          local, anchor, opening, grasp_landing_tolerance_m_, center_capture_depth_tolerance_m_,
          {correction_tool.x(), correction_tool.y(), correction_tool.z()},
          near_depth_prediction_max_travel_m_);
        RCLCPP_INFO(get_logger(), "AUTO1_CENTER_CAPTURE_RGB_POSE image_stamp=%ld "
          "correction_tool=(%.9f,%.9f,%.9f) original_depth_error_m=%.9f "
          "rgb_depth_error_m=%.9f original_inside=%d rgb_pose_inside=%d "
          "FROZEN_MEASUREMENT_UNCHANGED",
          image_stamp.nanoseconds(), correction_tool.x(), correction_tool.y(), correction_tool.z(),
          depth_error, depth_error+correction_tool.z(), inside, capture_inside);
        if (!capture_inside) {
          PublishDiagnostic("AUTO1_CENTER_CAPTURE_RGB_POSE_INCONSISTENT_NO_CLOSE");
        }
      }
      RCLCPP_INFO(get_logger(), "AUTO1_CENTER_CAPTURE measurement_stamp=%ld image_stamp=%ld "
        "center_tool=(%.9f,%.9f,%.9f) c_G=(%.9f,%.9f,%.9f) inside=%d "
        "depth_error_m=%.9f depth_tolerance_m=%.9f "
        "SAME_FROZEN_CENTER_NOT_NEW_DEPTH mode=%s calibrated=%d",
        rclcpp::Time(frozen.source.header.stamp).nanoseconds(), image_stamp.nanoseconds(),
        local.center.x, local.center.y, local.center.z, ApproachAnchor()[0],
        ApproachAnchor()[1], ApproachAnchor()[2], inside,
        depth_error, center_capture_depth_tolerance_m_,
        grasp_capture_reference_mode_.c_str(), grasp_capture_reference_approved_);
      return capture_inside;
    } catch (const tf2::TransformException &) {
      PublishDiagnostic("AUTO1_CENTER_EXACT_IMAGE_TF_UNAVAILABLE_NO_CLOSE"); return false;
    }
  }

  bool FreshFaceInsideJaws()
  {
    geometry_msgs::msg::PointStamped face;
    double size = 0.0;
    const auto now_steady = std::chrono::steady_clock::now();
    bool fresh_rgbd = false;
    {
      std::lock_guard<std::mutex> lock(target_mutex_);
      const auto fresh = [&](const auto & received) {
          return received != std::chrono::steady_clock::time_point{} &&
                 std::chrono::duration<double>(now_steady - received).count() <= target_timeout_s_;
        };
      fresh_rgbd = target_valid_ && depth_valid_ && fresh(target_point_received_time_) &&
        fresh(target_valid_received_time_) && fresh(depth_valid_received_time_) &&
        fresh(target_size_received_time_);
      if (fresh_rgbd) {
        face = target_point_camera_;
        size = std::max(target_size_.vector.x, target_size_.vector.y);
      }
    }
    bool predicted = false;
    LockedRgbView capture_view;
    sensor_msgs::msg::CameraInfo capture_info;
    rclcpp::Time capture_stamp(0, 0, get_clock()->get_clock_type());
    if (near_depth_rgb_tracking_enabled_) {
      // Use one autonomous identity check for BOTH fresh-depth and RGB-only
      // modes. A newly detected purple point cannot replace the locked cube
      // at the final closure decision.
      const bool partial_approach_capture = automatic_rgb_approach_enabled_ &&
        terminal_target_frozen_ && !coarse_depth_tracking_;
      // The frozen automatic approach has already admitted bounded RGB
      // compensation of this continuous identity. Use that SAME association
      // policy here, not the preview's strict metric-residual threshold.
      // ObserveLockedTarget still returns the immutable world lock; neither
      // the RGB residual nor an outlier depth replaces the 3-D capture point.
      if (!ObserveLockedTarget(face, capture_stamp, predicted, nullptr, &capture_info, nullptr,
          &capture_view, partial_approach_capture) ||
        (near_view_recovery_ && !partial_approach_capture) ||
        near_rgb_association_bad_frames_seen_ != 0)
      {
        PublishDiagnostic("JAW_CAPTURE_LOCKED_OBJECT_UNCONFIRMED_NO_CLOSE");
        return false;
      }
      if (geometric_center_grasp_enabled_ && !p4_open_loop_enabled_) {
        if (!FreshProjectedCaptureReferenceCovered(capture_view, capture_info)) {return false;}
      } else if (!FreshColorCaptureReferenceCovered(capture_stamp)) {return false;}
      if (partial_approach_capture) {
        PublishDiagnostic("JAW_CAPTURE_AUTOMATIC_ASSOCIATION_CONFIRMED_LOCK_UNCHANGED");
      }
      std::lock_guard<std::mutex> lock(target_mutex_);
      size = locked_object_size_m_;
    } else if (!fresh_rgbd) {
      PublishDiagnostic("JAW_CAPTURE_FRESH_RGBD_AND_LOCKED_RGB_UNAVAILABLE_NO_CLOSE");
      return false;
    } else {
      capture_stamp = rclcpp::Time(face.header.stamp, get_clock()->get_clock_type());
    }
    double opening = 0.0;
    {
      std::lock_guard<std::mutex> lock(feedback_mutex_);
      if (gripper_feedback_received_time_ == std::chrono::steady_clock::time_point{} ||
        std::chrono::duration<double>(now_steady - gripper_feedback_received_time_).count() >
        target_timeout_s_)
      {
        return false;
      }
      opening = JointPosition(latest_gripper_feedback_, "gripper");
    }
    if (!near_depth::PlausibleOpening(opening)) {
      PublishDiagnostic("JAW_CAPTURE_OPENING_OUTSIDE_EXISTING_PIPER_RANGE_NO_CLOSE");
      return false;
    }
    if (!std::isfinite(size) || size < min_object_size_m_ || size > max_object_size_m_) {
      return false;
    }
    const auto & source_stamp_msg = face.header.stamp;
    const std::string source_frame = face.header.frame_id.empty() ?
      camera_optical_frame_ : face.header.frame_id;
    if (source_stamp_msg.sec == 0 && source_stamp_msg.nanosec == 0) {
      PublishDiagnostic("JAW_CAPTURE_TF_ZERO_STAMP_NO_CLOSE");
      RCLCPP_WARN_THROTTLE(
        get_logger(), *get_clock(), 2000,
        "Fresh jaw-capture check rejected: source=%s has zero stamp; latest-TF fallback disabled",
        source_frame.c_str());
      return false;
    }
    const rclcpp::Time source_stamp = capture_stamp;
    try {
      const auto transform = tf_buffer_->lookupTransform(
        "gripper_base", source_frame, source_stamp);
      geometry_msgs::msg::PointStamped local;
      tf2::doTransform(face, local, transform);
      const bool inside = grasp_geometry::FaceInsideJawCapture(
        {local.point.x, local.point.y, local.point.z}, gripper_tip_offset_m_, size, opening);
      RCLCPP_INFO(get_logger(),
        "JAW_CAPTURE mode=%s source=%s measurement_stamp=%.9f image_stamp=%.9f tf_stamp=%.9f "
        "face=(%.4f,%.4f,%.4f) tip_z=%.4f size=%.4f opening=%.4f inside=%s "
        "MODEL_MOUNT_NOT_EXTERNAL_CALIBRATION",
        predicted ? "LOCKED_3D_FRESH_RGB_PREDICTION" : "FRESH_RGBD",
        source_frame.c_str(), rclcpp::Time(face.header.stamp).seconds(), source_stamp.seconds(),
        rclcpp::Time(transform.header.stamp).seconds(),
        local.point.x, local.point.y, local.point.z, gripper_tip_offset_m_, size,
        opening, inside ? "true" : "false");
      // Model jaw geometry/opening checks are identical in both modes. A
      // prediction is not a fresh depth measurement or external calibration.
      return inside && (!geometric_center_grasp_enabled_ ||
        FrozenCenterInsideJaws(capture_stamp, opening, &capture_view));
    } catch (const tf2::TransformException & error) {
      RCLCPP_ERROR(get_logger(),
        "Fresh jaw-capture transform unavailable: gripper_base<- %s at image_stamp=%.9f; "
        "latest-TF fallback disabled: %s",
        source_frame.c_str(), source_stamp.seconds(), error.what());
      return false;
    }
  }

  bool WaitForGripperCommand(
    double before_command, int target_value, bool allow_contact_stop,
    const std::string & stage)
  {
    const double target_m = static_cast<double>(target_value) / 1000000.0;
    const auto deadline = std::chrono::steady_clock::now() +
      std::chrono::duration_cast<std::chrono::steady_clock::duration>(
      std::chrono::duration<double>(gripper_feedback_timeout_s_));
    while (rclcpp::ok() && !cancel_requested_ && std::chrono::steady_clock::now() < deadline) {
      {
        std::lock_guard<std::mutex> lock(feedback_mutex_);
        const auto age_s = std::chrono::duration<double>(
          std::chrono::steady_clock::now() - gripper_feedback_received_time_).count();
        const double current = JointPosition(latest_gripper_feedback_, "gripper");
        if (gripper_feedback_received_time_ != std::chrono::steady_clock::time_point{} &&
          age_s <= target_timeout_s_ && std::isfinite(before_command) && std::isfinite(current))
        {
          const bool target_reached =
            std::abs(current - target_m) <= gripper_position_tolerance_m_;
          const bool contact_motion_confirmed = allow_contact_stop &&
            std::abs(current - before_command) >= min_gripper_feedback_motion_rad_;
          if (target_reached || contact_motion_confirmed) {
            PublishDiagnostic(
              stage + "_FEEDBACK_CONFIRMED before_m=" + std::to_string(before_command) +
              " current_m=" + std::to_string(current) +
              " target_m=" + std::to_string(target_m));
            return true;
          }
        }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    const double current = LatestGripperPosition();
    RCLCPP_ERROR(
      get_logger(),
      "%s feedback unconfirmed: before=%.6f m current=%.6f m target=%.6f m "
      "tolerance=%.6f m minimum_motion=%.6f m contact_stop=%s.",
      stage.c_str(), before_command, current, target_m, gripper_position_tolerance_m_,
      min_gripper_feedback_motion_rad_, allow_contact_stop ? "true" : "false");
    return false;
  }

  static double JointPosition(const sensor_msgs::msg::JointState & state, const std::string & name)
  {
    const auto iterator = std::find(state.name.begin(), state.name.end(), name);
    if (iterator == state.name.end()) {
      return std::numeric_limits<double>::quiet_NaN();
    }
    const std::size_t index = static_cast<std::size_t>(
      std::distance(state.name.begin(), iterator));
    return index < state.position.size() ? state.position[index] :
      std::numeric_limits<double>::quiet_NaN();
  }

  bool AttachCup()
  {
    geometry_msgs::msg::PoseStamped gripper_pose = CurrentPoseInFrame(
      cached_cup_.header.frame_id.empty() ? lift_reference_frame_ : cached_cup_.header.frame_id);
    if (gripper_pose.header.frame_id.empty() || cached_cup_.primitive_poses.empty()) {
      return false;
    }

    tf2::Transform object_transform;
    tf2::Transform primitive_transform;
    tf2::Transform gripper_transform;
    tf2::fromMsg(cached_cup_.pose, object_transform);
    tf2::fromMsg(cached_cup_.primitive_poses.front(), primitive_transform);
    tf2::fromMsg(gripper_pose.pose, gripper_transform);
    const tf2::Transform cup_relative =
      gripper_transform.inverse() * object_transform * primitive_transform;

    moveit_msgs::msg::AttachedCollisionObject attached;
    attached.link_name = end_effector_link_;
    attached.touch_links = gripper_touch_links_;
    for (const auto & link_name : gripper_->getLinkNames()) {
      if (std::find(attached.touch_links.begin(), attached.touch_links.end(), link_name) ==
        attached.touch_links.end())
      {
        attached.touch_links.push_back(link_name);
      }
    }
    if (std::find(
        attached.touch_links.begin(), attached.touch_links.end(), end_effector_link_) ==
      attached.touch_links.end())
    {
      attached.touch_links.push_back(end_effector_link_);
    }
    attached.object = cached_cup_;
    attached.object.header.frame_id = end_effector_link_;
    attached.object.pose = geometry_msgs::msg::Pose();
    attached.object.pose.orientation.w = 1.0;
    tf2::toMsg(cup_relative, attached.object.primitive_poses.front());
    attached.object.operation = moveit_msgs::msg::CollisionObject::ADD;
    if (!planning_scene_->applyAttachedCollisionObject(attached)) {
      return false;
    }
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      attached_ = true;
    }
    return true;
  }

  bool DetachCupToWorld()
  {
    moveit_msgs::msg::AttachedCollisionObject detached;
    detached.link_name = end_effector_link_;
    detached.object.id = cached_cup_.id;
    detached.object.operation = moveit_msgs::msg::CollisionObject::REMOVE;
    if (!planning_scene_->applyAttachedCollisionObject(detached)) {
      return false;
    }
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      attached_ = false;
    }

    // The simulation release returns to the measured grasp pose, which is the
    // cached world-object pose. Restore it after retreat so MoveIt keeps the
    // released object in the world scene instead of losing it.
    auto released = cached_cup_;
    released.operation = moveit_msgs::msg::CollisionObject::ADD;
    if (!planning_scene_->applyCollisionObject(released)) {
      return false;
    }
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      prepared_ = false;
    }
    return true;
  }

  geometry_msgs::msg::PoseStamped CurrentPoseInFrame(const std::string & frame)
  {
    auto pose = arm_->getCurrentPose(end_effector_link_);
    if (pose.header.frame_id.empty() || frame.empty() || pose.header.frame_id == frame) {
      return pose;
    }
    try {
      const auto transform = tf_buffer_->lookupTransform(
        frame, pose.header.frame_id, tf2::TimePointZero);
      geometry_msgs::msg::PoseStamped transformed;
      tf2::doTransform(pose, transformed, transform);
      return transformed;
    } catch (const tf2::TransformException & exception) {
      RCLCPP_ERROR(get_logger(), "Pose transform failed: %s", exception.what());
      return geometry_msgs::msg::PoseStamped();
    }
  }

  bool MoveArmToPose(
    const geometry_msgs::msg::PoseStamped & target, const std::string & stage)
  {
    MoveGroupInterface::Plan plan;
    if (!PlanArmToPose(target, stage, plan)) {
      return false;
    }
    std::string rejection;
    if (!simulation_only_ && !RealTrajectoryWithinLimits(
        plan.trajectory_.joint_trajectory, rejection))
    {
      PublishDiagnostic(stage + ":REAL_LIMIT_REJECTED:" + rejection);
      RCLCPP_WARN(
        get_logger(), "%s rejected before adapter output: %s.",
        stage.c_str(), rejection.c_str());
      return false;
    }
    if (simulation_only_) {
      return static_cast<bool>(arm_->execute(plan));
    }
    return ExecuteArmTrajectory(plan.trajectory_.joint_trajectory);
  }

  bool PlanArmToPose(
    const geometry_msgs::msg::PoseStamped & target, const std::string & stage,
    MoveGroupInterface::Plan & plan)
  {
    if (!WaitForFreshJointState(stage)) {
      RCLCPP_WARN(get_logger(), "%s skipped: no fresh joint state for planning.", stage.c_str());
      return false;
    }
    // Capture the freshly observed state into the request.  Calling
    // setStartStateToCurrentState() makes MoveGroup query its monitor again
    // during planning; a USB/firmware feedback gap can then replace the valid
    // state with a stale/default zero state while RRT is sampling.
    const auto fresh_state = FreshMeasuredState(stage);
    if (!fresh_state) {
      RCLCPP_WARN(get_logger(), "%s skipped: MoveIt current state became stale before planning.", stage.c_str());
      return false;
    }
    arm_->setStartState(*fresh_state);
    if (!simulation_only_) {
      arm_->setPlanningPipelineId(real_pose_planning_pipeline_);
      arm_->setPlannerId(real_pose_planner_id_);
    }
    arm_->setPoseReferenceFrame(target.header.frame_id);
    if (!arm_->setPoseTarget(target, end_effector_link_)) {
      RCLCPP_ERROR(get_logger(), "%s rejected the requested end-effector pose.", stage.c_str());
      return false;
    }
    const bool planned = static_cast<bool>(arm_->plan(plan));
    arm_->clearPoseTargets();
    if (!planned || cancel_requested_) {
      const auto current = arm_->getCurrentPose(end_effector_link_);
      current_pose_publisher_->publish(current);
      if (!planned) {
        const auto diagnosis = DiagnoseIk(target);
        PublishDiagnostic(stage + ":" + diagnosis);
        RCLCPP_WARN(
          get_logger(), "%s planning diagnosis: %s", stage.c_str(), diagnosis.c_str());
      }
      RCLCPP_ERROR(
        get_logger(),
        "%s planning failed: current=(%.3f, %.3f, %.3f), target=(%.3f, %.3f, %.3f), "
        "target_quaternion=(%.3f, %.3f, %.3f, %.3f).",
        stage.c_str(), current.pose.position.x, current.pose.position.y, current.pose.position.z,
        target.pose.position.x, target.pose.position.y, target.pose.position.z,
        target.pose.orientation.x, target.pose.orientation.y,
        target.pose.orientation.z, target.pose.orientation.w);
      return false;
    }
    RCLCPP_INFO(
      get_logger(), "%s planned with %zu trajectory points.", stage.c_str(),
      plan.trajectory_.joint_trajectory.points.size());
    return true;
  }

  bool RealTrajectoryWithinLimits(
    const trajectory_msgs::msg::JointTrajectory & trajectory, std::string & reason,
    const std::array<double, 6> * actual_start = nullptr) const
  {
    static const std::vector<std::string> joint_names = {
      "joint1", "joint2", "joint3", "joint4", "joint5", "joint6"};
    if (trajectory.joint_names.empty() || trajectory.points.empty()) {
      reason = "empty trajectory";
      return false;
    }
    std::array<bool, 6> recovering{};
    std::array<double, 6> previous{};
    for (std::size_t point_index = 0; point_index < trajectory.points.size(); ++point_index) {
      const auto & point = trajectory.points[point_index];
      if (point.positions.size() != trajectory.joint_names.size()) {
        reason = "point " + std::to_string(point_index) + " position count mismatch";
        return false;
      }
      for (std::size_t trajectory_index = 0;
        trajectory_index < trajectory.joint_names.size(); ++trajectory_index)
      {
        const auto found = std::find(
          joint_names.begin(), joint_names.end(), trajectory.joint_names[trajectory_index]);
        if (found == joint_names.end()) {
          reason = "unknown joint " + trajectory.joint_names[trajectory_index];
          return false;
        }
        const auto joint_index = static_cast<std::size_t>(
          std::distance(joint_names.begin(), found));
        const double position = point.positions[trajectory_index];
        const double lower = real_trajectory_joint_min_[joint_index];
        const double upper = real_trajectory_joint_max_[joint_index];
        const auto violation = [lower, upper](double q) {
            return std::max({lower - q, q - upper, 0.});
          };
        bool inward = false;
        if (std::isfinite(position) && actual_start && trajectory.points.size() >= 2 &&
          point_index + 1 < trajectory.points.size()) {
          const double measured = (*actual_start)[joint_index];
          if (point_index == 0) {
            inward = std::isfinite(measured) && violation(measured) > 0 &&
              violation(measured) <= trajectory_feedback_tolerance_rad_ &&
              trajectory.points.front().time_from_start.sec == 0 &&
              trajectory.points.front().time_from_start.nanosec == 0 &&
              std::abs(position - measured) <= trajectory_feedback_tolerance_rad_ &&
              violation(position) <= violation(measured) + 1e-9 &&
              (position < lower) == (measured < lower);
          } else {
            inward = recovering[joint_index] &&
              violation(position) <= violation(previous[joint_index]) + 1e-9 &&
              (position < lower) == (previous[joint_index] < lower);
          }
        }
        if (!std::isfinite(position) || position < real_trajectory_joint_min_[joint_index] ||
          position > real_trajectory_joint_max_[joint_index])
        {
          if (inward) {
            recovering[joint_index] = true;
            previous[joint_index] = position;
            continue;
          }
          std::ostringstream stream;
          stream << "point " << point_index << " " << *found << "=" << position
                 << " outside [" << real_trajectory_joint_min_[joint_index] << ","
                 << real_trajectory_joint_max_[joint_index] << "]"
                 << " start=" << trajectory.points.front().positions[trajectory_index]
                 << " end=" << trajectory.points.back().positions[trajectory_index];
          reason = stream.str();
          return false;
        }
        recovering[joint_index] = false;
        previous[joint_index] = position;
      }
    }
    return true;
  }


  std::shared_ptr<moveit::core::RobotState> StateAtTrajectoryEnd(
    const trajectory_msgs::msg::JointTrajectory & trajectory, const std::string & stage)
  {
    static const std::vector<std::string> arm_joint_names = {
      "joint1", "joint2", "joint3", "joint4", "joint5", "joint6"};
    auto state = FreshMeasuredState(stage);
    if (!state || trajectory.joint_names.empty() || trajectory.points.empty()) {
      return nullptr;
    }
    const auto & final_point = trajectory.points.back();
    if (final_point.positions.size() != trajectory.joint_names.size()) {
      RCLCPP_WARN(get_logger(), "%s trajectory endpoint dimensions are invalid.", stage.c_str());
      return nullptr;
    }
    for (std::size_t index = 0; index < trajectory.joint_names.size(); ++index) {
      if (std::find(
          arm_joint_names.begin(), arm_joint_names.end(), trajectory.joint_names[index]) ==
        arm_joint_names.end() ||
        !std::isfinite(final_point.positions[index]))
      {
        RCLCPP_WARN(
          get_logger(), "%s trajectory endpoint contains invalid joint %s.",
          stage.c_str(), trajectory.joint_names[index].c_str());
        return nullptr;
      }
      state->setVariablePosition(trajectory.joint_names[index], final_point.positions[index]);
    }
    state->update();
    return state;
  }

  bool CartesianTrajectoryContinuous(
    const trajectory_msgs::msg::JointTrajectory & trajectory, const std::string & stage)
  {
    if (trajectory.joint_names.empty() || trajectory.points.empty()) {
      PublishDiagnostic(stage + ":CARTESIAN_TRAJECTORY_EMPTY");
      return false;
    }
    double max_delta_rad = 0.0;
    for (std::size_t point_index = 0; point_index < trajectory.points.size(); ++point_index) {
      const auto & point = trajectory.points[point_index];
      if (point.positions.size() != trajectory.joint_names.size()) {
        PublishDiagnostic(stage + ":CARTESIAN_TRAJECTORY_DIMENSION_MISMATCH");
        return false;
      }
      for (const double position : point.positions) {
        if (!std::isfinite(position)) {
          PublishDiagnostic(stage + ":CARTESIAN_TRAJECTORY_NONFINITE");
          return false;
        }
      }
      if (point_index == 0) {
        continue;
      }
      const auto & previous = trajectory.points[point_index - 1];
      for (std::size_t joint_index = 0; joint_index < point.positions.size(); ++joint_index) {
        max_delta_rad = std::max(
          max_delta_rad, std::abs(point.positions[joint_index] - previous.positions[joint_index]));
      }
    }
    RCLCPP_INFO(
      get_logger(), "%s Cartesian maximum adjacent joint step is %.6f rad.",
      stage.c_str(), max_delta_rad);
    if (max_delta_rad > cartesian_max_joint_step_rad_) {
      PublishDiagnostic(stage + ":CARTESIAN_JOINT_JUMP_REJECTED");
      RCLCPP_ERROR(
        get_logger(), "%s Cartesian path rejected: adjacent joint step %.6f rad exceeds %.6f rad.",
        stage.c_str(), max_delta_rad, cartesian_max_joint_step_rad_);
      return false;
    }
    return true;
  }

  bool MoveArmCartesianToPose(
    const geometry_msgs::msg::PoseStamped & target, const std::string & stage)
  {
    if (!WaitForFreshJointState(stage)) {
      RCLCPP_WARN(get_logger(), "%s skipped: no fresh joint state for Cartesian planning.", stage.c_str());
      return false;
    }
    const auto fresh_state = FreshMeasuredState(stage);
    if (!fresh_state) {
      RCLCPP_WARN(get_logger(), "%s skipped: MoveIt current state became stale before Cartesian planning.", stage.c_str());
      return false;
    }
    moveit_msgs::msg::RobotTrajectory trajectory;
    if (!PlanArmCartesianFromState(target, stage, fresh_state, trajectory)) {
      return false;
    }
    std::string rejection;
    if (!simulation_only_ && !RealTrajectoryWithinLimits(trajectory.joint_trajectory, rejection)) {
      PublishDiagnostic(stage + ":REAL_LIMIT_REJECTED:" + rejection);
      RCLCPP_WARN(
        get_logger(), "%s rejected before adapter output: %s.", stage.c_str(), rejection.c_str());
      return false;
    }
    if (simulation_only_) {
      return static_cast<bool>(arm_->execute(trajectory));
    }
    return ExecuteArmTrajectory(trajectory.joint_trajectory);
  }

  bool PlanArmCartesianFromState(
    const geometry_msgs::msg::PoseStamped & target, const std::string & stage,
    const std::shared_ptr<moveit::core::RobotState> & start_state,
    moveit_msgs::msg::RobotTrajectory & trajectory)
  {
    return PlanArmCartesianWaypointsFromState(
      {target.pose}, target.header.frame_id, stage, start_state, trajectory);
  }

  bool PlanArmCartesianWaypointsFromState(
    const std::vector<geometry_msgs::msg::Pose> & waypoints, const std::string & frame,
    const std::string & stage, const std::shared_ptr<moveit::core::RobotState> & start_state,
    moveit_msgs::msg::RobotTrajectory & trajectory)
  {
    if (!start_state || waypoints.empty()) {
      return false;
    }
    arm_->setStartState(*start_state);
    arm_->setPoseReferenceFrame(frame);
    const double previous_velocity_scaling = velocity_scaling_;
    arm_->setMaxVelocityScalingFactor(linear_approach_velocity_scaling_);
    moveit_msgs::msg::MoveItErrorCodes planning_error;
    const double fraction = arm_->computeCartesianPath(
      waypoints, cartesian_eef_step_m_, 0.0, trajectory, true, &planning_error);
    arm_->setMaxVelocityScalingFactor(previous_velocity_scaling);
    if (fraction < 0.995 || trajectory.joint_trajectory.points.empty() || cancel_requested_) {
      RCLCPP_ERROR(
        get_logger(), "%s Cartesian path incomplete (fraction=%.3f error_code=%d).",
        stage.c_str(), fraction, planning_error.val);
      const auto * group = start_state->getRobotModel()->getJointModelGroup(arm_group_);
      if (group) {
        for (const auto & name : group->getVariableNames()) {
          RCLCPP_ERROR(get_logger(), "%s PLAN_START %s=%.12f", stage.c_str(), name.c_str(),
            start_state->getVariablePosition(name));
        }
      }
      return false;
    }
    if (!CartesianTrajectoryContinuous(trajectory.joint_trajectory, stage)) {
      return false;
    }
    RCLCPP_INFO(
      get_logger(), "%s Cartesian path has %zu trajectory points.", stage.c_str(),
      trajectory.joint_trajectory.points.size());
    return true;
  }

  std::string DiagnoseIk(const geometry_msgs::msg::PoseStamped & target)
  {
    if (!compute_ik_client_->wait_for_service(std::chrono::seconds(2))) {
      return "IK_SERVICE_UNAVAILABLE";
    }
    if (!WaitForFreshJointState("IK_DIAGNOSTIC")) {
      return "IK_CURRENT_STATE_STALE";
    }
    const auto current_state = FreshMeasuredState("CURRENT_STATE_IK");
    if (!current_state) {
      return "IK_CURRENT_STATE_UNAVAILABLE";
    }
    auto request = std::make_shared<moveit_msgs::srv::GetPositionIK::Request>();
    request->ik_request.group_name = arm_group_;
    request->ik_request.ik_link_name = end_effector_link_;
    request->ik_request.pose_stamped = target;
    request->ik_request.avoid_collisions = false;
    request->ik_request.timeout.sec = 1;
    moveit::core::robotStateToRobotStateMsg(*current_state, request->ik_request.robot_state);
    auto future = compute_ik_client_->async_send_request(request);
    if (future.wait_for(std::chrono::seconds(2)) != std::future_status::ready) {
      return "IK_TIMEOUT";
    }
    const auto response = future.get();
    if (response->error_code.val == moveit_msgs::msg::MoveItErrorCodes::SUCCESS) {
      return "IK_OK_PLAN_FAILED";
    }
    return "IK_ERROR_CODE_" + std::to_string(response->error_code.val);
  }

  bool WaitForFreshJointState(const std::string & stage)
  {
    const auto deadline = std::chrono::steady_clock::now() +
      std::chrono::duration_cast<std::chrono::steady_clock::duration>(
      std::chrono::duration<double>(joint_state_wait_timeout_s_));
    while (rclcpp::ok() && !cancel_requested_ && std::chrono::steady_clock::now() < deadline) {
      {
        std::lock_guard<std::mutex> lock(feedback_mutex_);
        if (joint_state_received_time_ != std::chrono::steady_clock::time_point{}) {
          const double age_s = std::chrono::duration<double>(
            std::chrono::steady_clock::now() - joint_state_received_time_).count();
          if (age_s <= 1.0) {
            return true;
          }
        }
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    RCLCPP_WARN(
      get_logger(), "%s waiting for fresh joint feedback timed out after %.1f s.",
      stage.c_str(), joint_state_wait_timeout_s_);
    return false;
  }

  std::shared_ptr<moveit::core::RobotState> WaitForCoarseProgressFeedback()
  {
    const auto started = std::chrono::steady_clock::now();
    bool waited = false;
    while (rclcpp::ok() && !cancel_requested_) {
      bool fresh;
      double receipt_age_s;
      {
        std::lock_guard<std::mutex> lock(feedback_mutex_);
        receipt_age_s = std::chrono::duration<double>(
          std::chrono::steady_clock::now()-joint_state_received_time_).count();
        fresh = joint_state_received_time_ != std::chrono::steady_clock::time_point{} &&
          receipt_age_s <= 1.0;
      }
      if (fresh) {
        // Preserve the original measured-state conversion and its rejection
        // of missing joints/model. Only a temporarily missing receipt waits.
        const auto measured = FreshMeasuredState("COARSE_MEASURED_FORWARD_PROGRESS");
        if (cancel_requested_ || !rclcpp::ok()) {return nullptr;}
        if (!measured) {
          // Scheduling can cross the unchanged 1.0-second boundary between
          // the two reads. Retry only that timing case, not an invalid model.
          std::lock_guard<std::mutex> lock(feedback_mutex_);
          if (joint_state_received_time_ == std::chrono::steady_clock::time_point{} ||
            std::chrono::duration<double>(std::chrono::steady_clock::now()-
              joint_state_received_time_).count() > 1.0) {continue;}
          return nullptr;
        }
        if (waited && measured) {
          RCLCPP_INFO(get_logger(), "COARSE_PROGRESS_FEEDBACK_RECOVERED waited_s=%.6f "
            "SAME_TARGET_SAME_COMPLETED_SEGMENT_NO_REPLAY",
            std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count());
          PublishDiagnostic("COARSE_PROGRESS_FEEDBACK_RECOVERED_SAME_TARGET_NO_REPLAY");
        }
        return measured;
      }
      if (!waited) {
        waited = true;
        PublishDiagnostic("COARSE_PROGRESS_WAIT_FRESH_FEEDBACK_KEEP_TARGET_AND_STAGE_NO_OUTPUT");
      }
      RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 2000,
        "COARSE_PROGRESS_WAIT_FRESH_FEEDBACK receipt_age_s=%.6f "
        "UNCHANGED_ONE_SECOND_GATE KEEP_TARGET_AND_STAGE NO_OUTPUT", receipt_age_s);
      // Cancellation/CAN stop remains authoritative. No new motion, cached
      // endpoint substitution, target observation, or source restamping here.
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (waited) {PublishDiagnostic("COARSE_PROGRESS_FEEDBACK_WAIT_CANCELLED_NO_OUTPUT");}
    return nullptr;
  }

  std::shared_ptr<moveit::core::RobotState> FreshMeasuredState(const std::string & stage)
  {
    sensor_msgs::msg::JointState measured;
    {
      std::lock_guard<std::mutex> lock(feedback_mutex_);
      if (joint_state_received_time_ == std::chrono::steady_clock::time_point{}) {
        return nullptr;
      }
      const double age_s = std::chrono::duration<double>(
        std::chrono::steady_clock::now() - joint_state_received_time_).count();
      if (age_s > 1.0) {
        RCLCPP_WARN(get_logger(), "%s measured joint state is %.3f s old.", stage.c_str(), age_s);
        return nullptr;
      }
      measured = latest_joint_state_;
    }
    if (!arm_ || !arm_->getRobotModel()) {
      return nullptr;
    }
    auto state = std::make_shared<moveit::core::RobotState>(arm_->getRobotModel());
    state->setToDefaultValues();
    std::size_t found = 0;
    std::size_t fingers_found = 0;
    for (std::size_t i = 0; i < measured.name.size() && i < measured.position.size(); ++i) {
      if (measured.name[i] == "joint1" || measured.name[i] == "joint2" ||
        measured.name[i] == "joint3" || measured.name[i] == "joint4" ||
        measured.name[i] == "joint5" || measured.name[i] == "joint6")
      {
        state->setVariablePosition(measured.name[i], measured.position[i]);
        ++found;
      }
      if (p4_open_loop_enabled_ &&
        (measured.name[i] == "joint7" || measured.name[i] == "joint8") &&
        std::isfinite(measured.position[i]))
      {
        state->setVariablePosition(measured.name[i], measured.position[i]);
        ++fingers_found;
      }
    }
    if (found != 6) {
      RCLCPP_WARN(get_logger(), "%s measured state has only %zu/6 arm joints.", stage.c_str(), found);
      return nullptr;
    }
    if (p4_open_loop_enabled_ && fingers_found != 2) {
      RCLCPP_WARN(get_logger(), "%s P4 requires the actual two-finger model feedback.", stage.c_str());
      return nullptr;
    }
    state->update();
    return state;
  }

  bool SetCupFollowing(bool enabled)
  {
    if (!cup_follow_client_->wait_for_service(std::chrono::seconds(3))) {
      return false;
    }
    auto request = std::make_shared<std_srvs::srv::SetBool::Request>();
    request->data = enabled;
    auto future = cup_follow_client_->async_send_request(request);
    if (future.wait_for(std::chrono::seconds(3)) != std::future_status::ready) {
      return false;
    }
    return future.get()->success;
  }

  bool StopServo(bool wait_for_reply = false)
  {
    // Opt-in is ONLY the AUTO1 worker above, not a service/timer callback.
    // Keep those callers bounded: waiting in the client's own mutually
    // exclusive callback group would prevent its reply from being processed.
    if (wait_for_reply) {
      PublishDiagnostic("WAITING_FOR_SERVO_STOP_ACK_NO_OUTPUT");
      while (rclcpp::ok() && !cancel_requested_ &&
        !servo_stop_client_->wait_for_service(std::chrono::milliseconds(100)))
      {
        RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 5000,
          "WAITING_FOR_SERVO_STOP_SERVICE_NO_OUTPUT");
      }
      if (!rclcpp::ok() || cancel_requested_) {return false;}
    } else if (!servo_stop_client_->wait_for_service(std::chrono::seconds(3))) {
      return false;
    }
    auto future = servo_stop_client_->async_send_request(
      std::make_shared<std_srvs::srv::Trigger::Request>());
    if (wait_for_reply) {
      // One pending stop request, no retries, no assumed success on expiry.
      while (future.wait_for(std::chrono::milliseconds(50)) != std::future_status::ready) {
        if (!rclcpp::ok() || cancel_requested_) {
          servo_stop_client_->remove_pending_request(future);
          return false;
        }
        RCLCPP_WARN_THROTTLE(get_logger(), *get_clock(), 5000,
          "WAITING_FOR_SERVO_STOP_REPLY_NO_OUTPUT");
      }
      if (!rclcpp::ok() || cancel_requested_) {return false;}
    } else if (future.wait_for(std::chrono::seconds(3)) != std::future_status::ready) {
      servo_stop_client_->remove_pending_request(future);
      return false;
    }
    const auto response = future.get();
    if (!response->success) {
      RCLCPP_ERROR(
        get_logger(), "Servo stop request was rejected: %s", response->message.c_str());
      return false;
    }
    return true;
  }

  void RestoreUnattachedCup()
  {
    bool restore_cup = false;
    moveit_msgs::msg::CollisionObject cached;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      restore_cup = prepared_ && !attached_ && !worker_active_ && !cached_cup_.id.empty();
      if (restore_cup) {
        prepared_ = false;
        cached = cached_cup_;
      }
    }
    if (!restore_cup) {
      return;
    }
    cached.operation = moveit_msgs::msg::CollisionObject::ADD;
    if (!planning_scene_->applyCollisionObject(cached)) {
      RCLCPP_ERROR(get_logger(), "Failed to restore cup collision object after visual abort.");
    }
  }

  void Fail(const std::string & reason)
  {
    bool restore_cup = false;
    {
      std::lock_guard<std::mutex> lock(state_mutex_);
      restore_cup = prepared_ && !attached_ && !cached_cup_.id.empty();
      if (restore_cup) {
        prepared_ = false;
      }
    }
    if (restore_cup) {
      auto restored = cached_cup_;
      restored.operation = moveit_msgs::msg::CollisionObject::ADD;
      if (!planning_scene_->applyCollisionObject(restored)) {
        RCLCPP_ERROR(get_logger(), "Failed to restore the cup collision object after abort.");
      }
    }
    PublishSceneReady(false);
    PublishState("FAULT_" + reason);
    RCLCPP_ERROR(get_logger(), "Grasp sequence stopped: %s.", reason.c_str());
  }

  void PublishSceneReady(bool ready)
  {
    std_msgs::msg::Bool message;
    message.data = ready;
    scene_ready_publisher_->publish(message);
  }

  void RecordRecoveryEvent(const std::string & event)
  {
    std::lock_guard<std::mutex> lock(recovery_journal_mutex_);
    if (!AppendRuntimeRecoveryEvent(event)) {
      cancel_requested_ = true;
      throw std::runtime_error("Runtime recovery journal unavailable; refusing further actions");
    }
  }

  void PublishState(const std::string & state)
  {
    {
      std::lock_guard<std::mutex> lock(published_state_mutex_);
      last_published_state_ = state;
    }
    RecordRecoveryEvent("STATE\t" + state);
    std_msgs::msg::String message;
    message.data = state;
    state_publisher_->publish(message);
  }

  void PublishDiagnostic(const std::string & diagnostic)
  {
    std_msgs::msg::String message;
    message.data = diagnostic;
    diagnostic_publisher_->publish(message);
  }

  bool simulation_only_{true};
  bool p4_open_loop_enabled_{false};
  bool gentle_gripper_enabled_{false};
  std::atomic_bool p4_emergency_stop_latched_{false};
  bool p4_plan_only_{true};
  bool p4_gripper_test_only_{false};
  std::vector<double> p4_surface_base_m_;
  std::string p4_target_kind_{"surface"};
  std::vector<double> p4_center_base_m_, p4_grasp_center_tool_m_;
  double p4_cube_edge_m_{0.029};
  std::string p4_target_provenance_;
  bool real_grasp_enabled_{false};
  bool auto_execute_{true};
  bool prepare_on_grasp_ready_{false};
  bool candidate_grasp_enabled_{false};
  std::vector<std::string> candidate_grasp_order_;
  bool top_down_grasp_enabled_{false};
  bool diagonal_side_grasp_enabled_{false};
  bool grasp_contact_check_enabled_{false};
  bool configuration_ok_{false};
  std::string arm_group_;
  std::string gripper_group_;
  std::string end_effector_link_;
  std::vector<std::string> gripper_touch_links_;
  std::string cup_name_;
  std::string open_target_;
  std::string close_target_;
  std::string lift_reference_frame_;
  std::string camera_optical_frame_;
  std::string target_point_topic_;
  std::string target_size_topic_;
  bool depth_only_target_enabled_{false};
  std::string depth_only_valid_topic_;
  std::string depth_only_point_topic_;
  std::string depth_only_size_topic_;
  std::string depth_only_error_topic_;
  std::string depth_valid_topic_;
  bool adaptive_size_enabled_{false};
  double min_object_size_m_{0.01};
  double max_object_size_m_{0.25};
  double target_timeout_s_{0.60};
  bool static_target_lock_{false};
  double grasp_height_offset_m_{0.0};
  double gripper_tip_offset_m_{0.1358};
  std::vector<double> final_capture_reference_uv_{.5, .5};
  double grasp_center_offset_m_{0.1358};
  double grasp_contact_tolerance_m_{0.025};
  int gripper_open_value_{50000};
  bool allow_open_feedback_unconfirmed_for_approach_{false};
  int gripper_close_value_{40000};
  double gripper_settle_s_{2.0};
  bool fresh_jaw_capture_required_{false};
  bool near_depth_rgb_tracking_enabled_{false};
  bool automatic_rgb_approach_enabled_{false};
  bool terminal_depth_stage_enabled_{true};
  bool quality_driven_depth_stage_enabled_{true};
  bool coarse_depth_quality_declined_{false};
  rgbd_observation::ConfirmedDecline coarse_handoff_evidence_;
  bool coarse_history_repair_waiting_{false};
  std::string terminal_freeze_rejection_reason_, near_observation_rejection_reason_;
  std::vector<ReliableDepthModel> reliable_depth_models_;
  std::map<int64_t, std::pair<rgbd_observation::Snapshot, std::chrono::steady_clock::time_point>>
    rgbd_observations_;
  bool geometric_center_grasp_enabled_{false}, grasp_capture_reference_approved_{false};
  bool coarse_localization_active_{false}, collecting_terminal_center_{false};
  bool alignment_handoff_consumed_{false};
  std::string grasp_capture_reference_mode_{"calibrated"};
  std::string grasp_capture_reference_id_;
  std::vector<double> grasp_capture_reference_tool_m_;
  double nominal_cube_edge_m_{.029};
  std::map<int64_t, std::pair<center_observation::Snapshot, std::chrono::steady_clock::time_point>>
    center_observations_;
  center_observation::Snapshot locked_center_;
  bool locked_center_valid_{false};
  rclcpp::Subscription<diagnostic_msgs::msg::DiagnosticArray>::SharedPtr center_observation_subscription_;
  rclcpp::Subscription<diagnostic_msgs::msg::DiagnosticArray>::SharedPtr rgbd_observation_subscription_;
  double terminal_depth_lock_range_m_{.20};
  bool coarse_depth_tracking_{false}, coarse_motion_in_progress_{false};
  bool terminal_target_frozen_{false};
  bool near_path_allowance_ready_{false};
  double near_path_max_age_s_{0};
  double near_path_max_travel_m_{0};
  double near_reviewed_camera_travel_m_{0};
  grasp_geometry::Point near_checked_camera_offset_{};
  bool near_depth_tracking_active_{false};
  double near_depth_prediction_max_age_s_{30.0};
  double near_depth_prediction_max_travel_m_{.030};
  near_depth::Seed near_seed_{};
  std::array<double,3> checkpoint_seed_camera_origin_{};
  std::string checkpoint_session_,checkpoint_geometry_,checkpoint_output_;
  std::string checkpoint_input_,checkpoint_permit_,checkpoint_veto_;
  std::string checkpoint_last_saved_path_,checkpoint_last_saved_payload_;
  bool checkpoint_resume_consumed_{false},checkpoint_resume_active_{false};
  bool checkpoint_original_retreat_ready_{false};
  geometry_msgs::msg::PoseStamped checkpoint_original_retreat_;
  double checkpoint_resume_max_travel_m_{0};
  bool frozen_travel_review_requested_{false};
  bool frozen_travel_reservation_refused_{false};
  bool frozen_travel_review_only_{false};
  std::atomic_bool checkpoint_resume_requested_{false};
  std::shared_ptr<PendingFrozenReply> pending_frozen_reply_;
  rclcpp::TimerBase::SharedPtr frozen_reply_timer_;
  rclcpp::Service<std_srvs::srv::Trigger>::SharedPtr frozen_resume_service_;
  bool checkpoint_model_committed_{false};
  bool checkpoint_final_center_ready_{true};
  std::vector<ReliableDepthModel> guidance_near_models_;
  int64_t guidance_last_center_attempt_stamp_{0};
  bool near_observation_timing_unavailable_{false};
  bool near_observation_feedback_unavailable_{false};
  bool matched_observation_waiting_{false};
  bool real_trajectory_observation_active_{false};
  bool real_trajectory_paused_for_observation_{false};
  std::vector<double> observation_pause_target_;
  std::size_t matched_observation_generation_{0};
  std::mutex published_state_mutex_;
  std::string last_published_state_, matched_observation_resume_state_;
  LockedRgbView near_last_full_rgb_view_{};
  visual_grasp::Box near_last_visible_rgb_box_{};
  bool near_view_recovery_{false};
  int64_t near_last_command_image_stamp_ns_{0};
  int64_t near_seed_stamp_ns_{0};
  int64_t near_last_image_stamp_ns_{0};
  tf2::Vector3 near_last_camera_origin_{0, 0, 0};
  double near_camera_travel_m_{0};
  bool near_last_mode_predicted_{false};
  geometry_msgs::msg::PolygonStamped qualified_box_message_;
  sensor_msgs::msg::CameraInfo raw_image_info_;
  std::chrono::steady_clock::time_point qualified_box_received_{};
  near_depth::Calibration near_calibration_{};
  bool near_calibration_ready_{false};
  std::atomic_bool calibration_request_pending_{false};
  rclcpp::CallbackGroup::SharedPtr feedback_observation_group_;
  std::unique_ptr<rclcpp::executors::SingleThreadedExecutor> feedback_observation_executor_;
  std::thread feedback_observation_thread_;
  rclcpp::CallbackGroup::SharedPtr observation_pause_callback_group_;
  std::unique_ptr<rclcpp::executors::SingleThreadedExecutor> observation_pause_executor_;
  std::thread observation_pause_thread_;
  unsigned calibration_request_generation_{0}, calibration_request_count_{0};
  std::chrono::steady_clock::time_point calibration_request_started_{};
  rclcpp::CallbackGroup::SharedPtr calibration_callback_group_;
  std::shared_ptr<rclcpp::AsyncParametersClient> detector_parameters_;
  rclcpp::TimerBase::SharedPtr calibration_timer_;
  bool visual_microsteps_enabled_{false};
  double visual_microstep_m_{.005};
  double visual_microstep_angle_rad_{.01745329252};
  double visual_view_recovery_angle_rad_{.01745329252};
  int visual_view_recovery_steps_{3};
  int visual_microstep_max_steps_{4};
  double visual_target_association_m_{.04};
  int near_rgb_association_bad_frames_{5};
  int near_rgb_association_bad_frames_seen_{0};
  int64_t near_last_bad_association_stamp_ns_{0};
  int64_t near_seed_image_stamp_ns_{0};  // Metadata; terminal seed age is immutable.
  std::vector<double> visual_jaw_image_roi_;
  bool visual_jaw_image_roi_confirmed_{false};
  rclcpp::CallbackGroup::SharedPtr rgb_observation_group_;
  std::mutex visual_mutex_;
  visual_grasp::Box raw_box_{};
  geometry_msgs::msg::PointStamped raw_target_projection_;
  visual_grasp::Box visual_locked_box_{};
  bool raw_box_valid_{false};
  bool visual_locked_box_valid_{false};
  int raw_full_frames_{0};
  int64_t raw_box_stamp_ns_{0};
  std::chrono::steady_clock::time_point raw_box_received_{};
  std::string gripper_feedback_topic_;
  double gripper_feedback_timeout_s_{3.0};
  double min_gripper_feedback_motion_rad_{0.001};
  double gripper_position_tolerance_m_{0.003};
  bool auto_release_after_lift_{false};
  double hold_after_lift_s_{1.0};
  double top_down_pregrasp_clearance_m_{0.12};
  std::vector<double> top_down_pregrasp_clearance_candidates_m_;
  double top_down_grasp_clearance_m_{0.005};
  bool top_down_surface_grasp_enabled_{false};
  double surface_insertion_fraction_{0.4};
  double surface_insertion_max_m_{0.012};
  double grasp_landing_tolerance_m_{0.008};
  double center_capture_depth_tolerance_m_{0.002};
  double grasp_landing_orientation_tolerance_rad_{0.05};
  double grasp_landing_max_correction_m_{0.020};
  double grasp_landing_feedback_tolerance_rad_{0.010};
  double grasp_landing_feedback_timeout_s_{8.0};
  double top_down_grasp_yaw_{0.0};
  std::vector<double> top_down_yaw_candidates_;
  std::vector<double> top_down_tilt_candidates_;
  std::string real_pose_planning_pipeline_;
  std::string real_pose_planner_id_;
  double selected_top_down_yaw_{0.0};
  double selected_top_down_tilt_{0.0};
  bool selected_top_down_yaw_valid_{false};
  bool preserve_aligned_grasp_orientation_{false};
  double aligned_grasp_pitch_down_rad_{0.0};
  bool locked_approach_orientation_valid_{false};
  bool target_directed_grasp_enabled_{false};
  double target_directed_downward_fraction_{0.5};
  geometry_msgs::msg::Quaternion locked_approach_orientation_;
  double diagonal_pregrasp_standoff_m_{0.17};
  double diagonal_grasp_standoff_m_{0.045};
  double diagonal_pregrasp_lift_m_{0.10};
  double diagonal_grasp_lift_m_{0.04};
  double diagonal_lateral_offset_m_{0.06};
  double pregrasp_standoff_m_{0.16};
  double grasp_depth_m_{0.08};
  double approach_microstep_m_{0.008};
  int approach_max_steps_{20};
  double approach_prediction_horizon_s_{0.08};
  double approach_max_target_speed_m_s_{0.30};
  double cartesian_eef_step_m_{0.005};
  double cartesian_max_joint_step_rad_{0.35};
  double linear_approach_velocity_scaling_{0.025};
  double lift_distance_m_{0.10};
  double planning_time_s_{8.0};
  int planning_attempts_{10};
  double velocity_scaling_{0.05};
  double acceleration_scaling_{0.05};
  double position_tolerance_{0.01};
  double orientation_tolerance_{0.05};
  double scene_wait_s_{10.0};
  double trajectory_feedback_tolerance_rad_{0.04};
  double trajectory_feedback_timeout_s_{12.0};
  std::vector<double> real_trajectory_joint_min_;
  std::vector<double> real_trajectory_joint_max_;
  double real_trajectory_limit_margin_rad_{0.005};
  double joint_state_wait_timeout_s_{25.0};
  std::string visual_state_topic_;
  std::string scene_ready_topic_;
  std::string state_topic_;
  std::string emergency_stop_topic_;
  std::string grasp_reacquire_topic_;
  std::string cup_follow_service_;
  std::string servo_stop_service_;
  double grasp_alignment_error_ratio_{0.05};

  std::mutex state_mutex_;
  std::mutex target_mutex_;
  std::mutex feedback_mutex_;
  std::thread worker_;
  std::atomic_bool cancel_requested_{false};
  bool worker_active_{false};
  bool prepared_{false};
  bool grasp_requested_{false};
  bool attached_{false};
  moveit_msgs::msg::CollisionObject cached_cup_;
  geometry_msgs::msg::PointStamped target_point_camera_;
  geometry_msgs::msg::PointStamped target_point_reference_;
  geometry_msgs::msg::PointStamped previous_target_point_reference_;
  geometry_msgs::msg::PointStamped locked_target_reference_;
  geometry_msgs::msg::Vector3Stamped target_size_;
  std::chrono::steady_clock::time_point target_point_received_time_{};
  std::chrono::steady_clock::time_point target_size_received_time_{};
  std::chrono::steady_clock::time_point target_error_received_time_{};
  std::chrono::steady_clock::time_point target_valid_received_time_{};
  std::chrono::steady_clock::time_point depth_valid_received_time_{};
  std::chrono::steady_clock::time_point target_reference_received_time_{};
  std::chrono::steady_clock::time_point previous_target_reference_received_time_{};
  std::chrono::steady_clock::time_point joint_state_received_time_{};
  std::chrono::steady_clock::time_point gripper_feedback_received_time_{};
  double target_error_ratio_{1.0};
  double locked_object_size_m_{0.0};
  double locked_object_min_size_m_{0.0};
  bool target_valid_{false};
  bool depth_valid_{false};
  std::atomic_bool approach_locked_{false};
  std::atomic_bool target_model_locked_{false};
  sensor_msgs::msg::JointState latest_joint_state_;
  sensor_msgs::msg::JointState latest_gripper_feedback_;

  std::shared_ptr<MoveGroupInterface> arm_;
  std::shared_ptr<MoveGroupInterface> gripper_;
  std::shared_ptr<PlanningSceneInterface> planning_scene_;
  std::unique_ptr<tf2_ros::Buffer> tf_buffer_;
  std::shared_ptr<tf2_ros::TransformListener> tf_listener_;
  rclcpp::Publisher<std_msgs::msg::Bool>::SharedPtr scene_ready_publisher_;
  rclcpp::Publisher<std_msgs::msg::String>::SharedPtr state_publisher_;
  rclcpp::Publisher<geometry_msgs::msg::PoseStamped>::SharedPtr target_pose_publisher_;
  rclcpp::Publisher<geometry_msgs::msg::PoseStamped>::SharedPtr current_pose_publisher_;
  rclcpp::Publisher<std_msgs::msg::String>::SharedPtr diagnostic_publisher_;
  rclcpp::Publisher<trajectory_msgs::msg::JointTrajectory>::SharedPtr arm_trajectory_publisher_;
  rclcpp::Publisher<sensor_msgs::msg::JointState>::SharedPtr gripper_command_publisher_;
  rclcpp::Publisher<std_msgs::msg::Bool>::SharedPtr software_stop_publisher_;
  rclcpp::Publisher<std_msgs::msg::Bool>::SharedPtr reacquire_publisher_;
  rclcpp::Subscription<std_msgs::msg::String>::SharedPtr visual_state_subscription_;
  rclcpp::Subscription<geometry_msgs::msg::PolygonStamped>::SharedPtr raw_bbox_subscription_;
  rclcpp::Subscription<geometry_msgs::msg::PointStamped>::SharedPtr raw_projection_subscription_;
  rclcpp::Subscription<geometry_msgs::msg::PolygonStamped>::SharedPtr qualified_bbox_subscription_;
  rclcpp::Subscription<sensor_msgs::msg::CameraInfo>::SharedPtr raw_info_subscription_;
  rclcpp::Subscription<sensor_msgs::msg::Image>::SharedPtr qualified_mask_subscription_;
  rclcpp::Subscription<sensor_msgs::msg::Image>::SharedPtr raw_mask_subscription_;
  std::map<int64_t, std::pair<sensor_msgs::msg::Image::SharedPtr,
    std::chrono::steady_clock::time_point>> qualified_masks_;
  std::map<std::int64_t, std::pair<sensor_msgs::msg::Image::SharedPtr,
    std::chrono::steady_clock::time_point>> raw_masks_;
  rclcpp::Subscription<geometry_msgs::msg::PointStamped>::SharedPtr target_point_subscription_;
  rclcpp::Subscription<geometry_msgs::msg::Vector3Stamped>::SharedPtr target_size_subscription_;
  rclcpp::Subscription<geometry_msgs::msg::Vector3Stamped>::SharedPtr target_error_subscription_;
  rclcpp::Subscription<std_msgs::msg::Bool>::SharedPtr target_valid_subscription_;
  rclcpp::Subscription<std_msgs::msg::Bool>::SharedPtr depth_valid_subscription_;
  rclcpp::Subscription<geometry_msgs::msg::PointStamped>::SharedPtr depth_only_point_subscription_;
  rclcpp::Subscription<geometry_msgs::msg::Vector3Stamped>::SharedPtr depth_only_size_subscription_;
  rclcpp::Subscription<geometry_msgs::msg::Vector3Stamped>::SharedPtr depth_only_error_subscription_;
  rclcpp::Subscription<std_msgs::msg::Bool>::SharedPtr depth_only_valid_subscription_;
  rclcpp::Subscription<sensor_msgs::msg::JointState>::SharedPtr joint_state_subscription_;
  rclcpp::Subscription<sensor_msgs::msg::JointState>::SharedPtr gripper_feedback_subscription_;
  rclcpp::Subscription<std_msgs::msg::UInt8>::SharedPtr p4_gripper_status_subscription_;
  int p4_gripper_status_{-1};
  rclcpp::Subscription<std_msgs::msg::Bool>::SharedPtr emergency_stop_subscription_;
  rclcpp::Subscription<std_msgs::msg::Bool>::SharedPtr can_fault_stop_subscription_;
  std::mutex recovery_journal_mutex_;
  rclcpp::Client<std_srvs::srv::SetBool>::SharedPtr cup_follow_client_;
  rclcpp::Client<std_srvs::srv::Trigger>::SharedPtr servo_stop_client_;
  rclcpp::Client<std_srvs::srv::Trigger>::SharedPtr adapter_disarm_client_;
  rclcpp::Client<std_srvs::srv::Trigger>::SharedPtr adapter_observation_pause_client_;
  rclcpp::Client<moveit_msgs::srv::GetPositionIK>::SharedPtr compute_ik_client_;
  rclcpp::Service<std_srvs::srv::Trigger>::SharedPtr execute_service_;
  rclcpp::Service<std_srvs::srv::Trigger>::SharedPtr gripper_test_service_;
  std::string last_visual_state_;
};

}  // namespace brain_robot_pick_place

int main(int argc, char * argv[])
{
  rclcpp::init(argc, argv);
  const auto options = rclcpp::NodeOptions().automatically_declare_parameters_from_overrides(true);
  const auto node = std::make_shared<brain_robot_pick_place::GraspLiftExecutor>(options);

  std::shared_ptr<rclcpp::Node> gripper_interface_node;
  if (node->SimulationOnly()) {
    // The launch-level __node remap applies to every node created in this
    // process. Disable global arguments here so the auxiliary interface keeps
    // a distinct graph name instead of colliding with the executor node.
    auto gripper_options = rclcpp::NodeOptions()
      .automatically_declare_parameters_from_overrides(true)
      .use_global_arguments(false);
    gripper_interface_node = std::make_shared<rclcpp::Node>(
      "grasp_lift_executor_gripper_interface", gripper_options);
  }
  rclcpp::executors::MultiThreadedExecutor executor(rclcpp::ExecutorOptions(), 4);
  executor.add_node(node);
  if (gripper_interface_node) {
    executor.add_node(gripper_interface_node);
  }
  std::thread executor_thread([&executor]() {executor.spin();});

  try {
    // Spin before constructing MoveGroupInterface. Keep the simulation gripper
    // interface on its own node: two interfaces sharing one node can block the
    // second constructor while MoveIt action/parameter callbacks are pending.
    auto arm = std::make_shared<brain_robot_pick_place::MoveGroupInterface>(
      node, node->ArmGroup());
    std::shared_ptr<brain_robot_pick_place::MoveGroupInterface> gripper;
    if (node->SimulationOnly()) {
      gripper = std::make_shared<brain_robot_pick_place::MoveGroupInterface>(
        gripper_interface_node, node->GripperGroup());
    }
    auto planning_scene =
      std::make_shared<brain_robot_pick_place::PlanningSceneInterface>();
    node->SetMoveItInterfaces(arm, gripper, planning_scene);
    executor_thread.join();
  } catch (const std::exception & exception) {
    RCLCPP_FATAL(node->get_logger(), "Grasp executor failed: %s", exception.what());
    executor.cancel();
    if (executor_thread.joinable()) {
      executor_thread.join();
    }
  }
  rclcpp::shutdown();
  return 0;
}
