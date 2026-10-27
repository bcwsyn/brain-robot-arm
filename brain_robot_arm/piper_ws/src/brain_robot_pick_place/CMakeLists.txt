cmake_minimum_required(VERSION 3.8)
project(brain_robot_pick_place)

if(NOT CMAKE_CXX_STANDARD)
  set(CMAKE_CXX_STANDARD 17)
endif()

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

find_package(ament_cmake REQUIRED)
find_package(control_msgs REQUIRED)
find_package(cv_bridge REQUIRED)
find_package(diagnostic_msgs REQUIRED)
find_package(gazebo_dev REQUIRED)
find_package(gazebo_ros REQUIRED)
find_package(geometry_msgs REQUIRED)
find_package(message_filters REQUIRED)
find_package(moveit_core REQUIRED)
find_package(moveit_ros_planning_interface REQUIRED)
find_package(moveit_msgs REQUIRED)
find_package(rclcpp REQUIRED)
find_package(rmw_fastrtps_shared_cpp REQUIRED)
find_package(fastrtps REQUIRED)
find_package(sensor_msgs REQUIRED)
find_package(std_msgs REQUIRED)
find_package(std_srvs REQUIRED)
find_package(trajectory_msgs REQUIRED)
find_package(tf2 REQUIRED)
find_package(tf2_geometry_msgs REQUIRED)
find_package(tf2_ros REQUIRED)
find_package(visualization_msgs REQUIRED)
find_package(OpenCV REQUIRED)

add_executable(can_stop_observer src/can_stop_observer.cpp)
ament_target_dependencies(can_stop_observer rclcpp std_msgs)
install(TARGETS can_stop_observer DESTINATION lib/${PROJECT_NAME})

link_directories(${gazebo_dev_LIBRARY_DIRS})

add_library(cup_pose_plugin SHARED src/cup_pose_plugin.cpp)
ament_target_dependencies(cup_pose_plugin
  gazebo_dev
  gazebo_ros
  geometry_msgs
  rclcpp
)

add_executable(pick_place_node src/pick_place_node.cpp)
ament_target_dependencies(pick_place_node
  geometry_msgs
  moveit_core
  moveit_ros_planning_interface
  moveit_msgs
  rclcpp
  std_srvs
  tf2_geometry_msgs
  visualization_msgs
)

add_executable(cup_detector_node src/cup_detector_node.cpp)
target_include_directories(cup_detector_node PRIVATE include ${OpenCV_INCLUDE_DIRS})
ament_target_dependencies(cup_detector_node
  cv_bridge
  diagnostic_msgs
  geometry_msgs
  message_filters
  rclcpp
  sensor_msgs
  std_msgs
)
target_link_libraries(cup_detector_node ${OpenCV_LIBRARIES})

add_executable(visual_search_controller src/visual_search_controller.cpp)
target_include_directories(visual_search_controller PRIVATE include)
target_link_libraries(visual_search_controller fastrtps)
ament_target_dependencies(visual_search_controller
  control_msgs
  geometry_msgs
  moveit_core
  moveit_ros_planning_interface
  moveit_msgs
  rclcpp
  rmw_fastrtps_shared_cpp
  sensor_msgs
  std_msgs
  std_srvs
  trajectory_msgs
  tf2
  tf2_geometry_msgs
  tf2_ros
)

add_executable(grasp_lift_executor src/grasp_lift_executor.cpp)
target_link_libraries(grasp_lift_executor fastrtps)
target_include_directories(grasp_lift_executor PRIVATE include)
ament_target_dependencies(grasp_lift_executor
  diagnostic_msgs
  geometry_msgs
  moveit_core
  moveit_msgs
  moveit_ros_planning_interface
  rclcpp
  rmw_fastrtps_shared_cpp
  sensor_msgs
  std_msgs
  std_srvs
  trajectory_msgs
  tf2
  tf2_geometry_msgs
  tf2_ros
)

add_executable(active_scan_supervisor src/active_scan_supervisor.cpp)
ament_target_dependencies(active_scan_supervisor
  geometry_msgs
  moveit_msgs
  rclcpp
  sensor_msgs
  std_msgs
  tf2
  tf2_ros
)

add_executable(pointcloud_tf_gate src/pointcloud_tf_gate.cpp)
ament_target_dependencies(pointcloud_tf_gate
  rclcpp
  sensor_msgs
  std_msgs
  tf2
  tf2_ros
)

add_executable(measured_joint_state_relay src/measured_joint_state_relay.cpp)
target_include_directories(measured_joint_state_relay PRIVATE include)
ament_target_dependencies(measured_joint_state_relay rclcpp sensor_msgs)
install(TARGETS measured_joint_state_relay DESTINATION lib/${PROJECT_NAME})

install(TARGETS cup_pose_plugin
  ARCHIVE DESTINATION lib
  LIBRARY DESTINATION lib
  RUNTIME DESTINATION bin
)

install(TARGETS pick_place_node cup_detector_node visual_search_controller grasp_lift_executor active_scan_supervisor pointcloud_tf_gate
  DESTINATION lib/${PROJECT_NAME}
)

install(PROGRAMS
  scripts/cup_yolo_node.py
  scripts/apply_support_scene.py
  scripts/cube_center_node.py
  scripts/scene_manager_node.py
  scripts/cup_follow_node.py
  scripts/wrist_camera_viewer.py
  scripts/runtime_monitor.py
  scripts/piper_jog_adapter.py
  scripts/depth_cube_probe.py
  scripts/prepare_p4_board_target.py
  scripts/prepare_p4_center_target.py
  DESTINATION lib/${PROJECT_NAME}
)
install(FILES scripts/cube_center_geometry.py scripts/checked_path.py DESTINATION lib/${PROJECT_NAME})

install(DIRECTORY config launch models urdf
  DESTINATION share/${PROJECT_NAME}
)

ament_environment_hooks(
  "${CMAKE_CURRENT_SOURCE_DIR}/env-hooks/gazebo_plugin_path.dsv.in"
)

if(BUILD_TESTING)
  find_package(ament_cmake_pytest REQUIRED)
  ament_add_pytest_test(cup_yolo_runtime_test test/test_cup_yolo_node.py)
  find_package(ament_cmake_gtest REQUIRED)
  ament_add_gtest(measured_state_filter_test test/test_measured_state_filter.cpp)
  target_include_directories(measured_state_filter_test PRIVATE include)
  ament_target_dependencies(measured_state_filter_test sensor_msgs)
  ament_add_gtest(matched_observation_wait_test test/test_matched_observation_wait.cpp)
  target_include_directories(matched_observation_wait_test PRIVATE include)
  ament_add_gtest(deferred_start_reply_test test/test_deferred_start_reply.cpp)
  target_include_directories(deferred_start_reply_test PRIVATE include)
  ament_add_gtest(rgbd_shape_geometry_test test/test_rgbd_shape_geometry.cpp)
  target_include_directories(rgbd_shape_geometry_test PRIVATE include ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(rgbd_shape_geometry_test ${OpenCV_LIBRARIES})
  ament_add_gtest(grasp_geometry_test test/test_grasp_geometry.cpp)
  target_include_directories(grasp_geometry_test PRIVATE include)
  ament_add_gtest(center_gentle_test test/test_center_gentle.cpp)
  target_include_directories(center_gentle_test PRIVATE include)
  ament_add_gtest(visual_grasp_feedback_test test/test_visual_grasp_feedback.cpp)
  target_include_directories(visual_grasp_feedback_test PRIVATE include)
  ament_add_gtest(near_depth_tracking_test test/test_near_depth_tracking.cpp)
  target_include_directories(near_depth_tracking_test PRIVATE include)
  ament_add_gtest(color_lens_model_test test/test_color_lens_model.cpp)
  target_include_directories(color_lens_model_test PRIVATE include ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(color_lens_model_test ${OpenCV_LIBRARIES})
  add_executable(review_near_depth_policy test/review_near_depth_policy.cpp)
  target_include_directories(review_near_depth_policy PRIVATE include ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(review_near_depth_policy ${OpenCV_LIBRARIES})
  ament_add_gtest(near_depth_executor_test test/test_near_depth_executor.cpp)
  target_include_directories(near_depth_executor_test PRIVATE include)
  ament_target_dependencies(near_depth_executor_test
    diagnostic_msgs geometry_msgs moveit_core moveit_msgs moveit_ros_planning_interface rclcpp
    sensor_msgs std_msgs std_srvs trajectory_msgs tf2 tf2_geometry_msgs tf2_ros rmw_fastrtps_shared_cpp)
  target_link_libraries(near_depth_executor_test fastrtps)
  set_tests_properties(near_depth_executor_test PROPERTIES ENVIRONMENT "ROS_DOMAIN_ID=78")
  ament_add_gtest(rgbd_observation_test test/test_rgbd_observation.cpp)
  target_include_directories(rgbd_observation_test PRIVATE include)
  ament_target_dependencies(rgbd_observation_test diagnostic_msgs geometry_msgs)
  ament_add_gtest(center_observation_test test/test_center_observation.cpp)
  target_include_directories(center_observation_test PRIVATE include)
  ament_target_dependencies(center_observation_test diagnostic_msgs geometry_msgs)
  ament_add_gtest(frozen_model_checkpoint_test test/test_frozen_model_checkpoint.cpp)
  target_include_directories(frozen_model_checkpoint_test PRIVATE include)
  ament_target_dependencies(frozen_model_checkpoint_test diagnostic_msgs geometry_msgs)
  add_executable(review_center_pipeline test/review_center_pipeline.cpp)
  target_include_directories(review_center_pipeline PRIVATE include)
  ament_target_dependencies(review_center_pipeline diagnostic_msgs geometry_msgs)
  ament_add_pytest_test(center_pipeline_test test/test_center_pipeline.py
    ENV "PYTHONNOUSERSITE=1" "AUTO1_CENTER_REPLAY_BIN=$<TARGET_FILE:review_center_pipeline>")
  ament_add_pytest_test(fingertip_midpoint_reference_test test/test_fingertip_midpoint_reference.py)
  add_executable(review_target_directed_geometry test/review_target_directed_geometry.cpp)
  target_include_directories(review_target_directed_geometry PRIVATE include)
  ament_add_gtest(center_search_test test/test_center_search.cpp)
  target_include_directories(center_search_test PRIVATE include)
  ament_add_pytest_test(near_search_wiring_test test/test_near_search_wiring.py)
  ament_add_gtest(target_model_wait_test test/test_target_model_wait.cpp)
  target_include_directories(target_model_wait_test PRIVATE include)
  ament_add_pytest_test(
    piper_jog_adapter_test
    test/test_piper_jog_adapter.py
  )
  ament_add_pytest_test(motion_reply_delivery_test test/test_motion_reply_delivery.py)
  ament_add_pytest_test(motion_reply_delivery_dds_test test/test_motion_reply_delivery_dds.py)
  ament_add_pytest_test(checked_path_test test/test_checked_path.py)
  ament_add_pytest_test(adapter_output_pacing_test test/test_adapter_output_pacing.py)
  ament_add_pytest_test(feedback_isolation_test test/test_feedback_isolation.py)
  ament_add_pytest_test(path_handoff_audit_test test/test_path_handoff_audit.py)
  ament_add_gtest(pause_target_receipt_test test/test_pause_target.cpp)
  target_include_directories(pause_target_receipt_test PRIVATE include)
  ament_add_pytest_test(
    real_grasp_replay_test
    test/test_real_grasp_replay.py
  )
  ament_add_pytest_test(startup_script_test test/test_startup_script.py)
  ament_add_pytest_test(joint_feedback_check_test test/test_joint_feedback_check.py
    ENV "PYTHONNOUSERSITE=1")
  ament_add_pytest_test(image_frame_check_test test/test_image_frame_check.py
    ENV "PYTHONNOUSERSITE=1")
  ament_add_pytest_test(move_group_plugin_lifetime_test test/test_move_group_plugin_lifetime.py
    ENV "PYTHONNOUSERSITE=1")
  ament_add_pytest_test(can_stop_delivery_test test/test_can_stop_delivery.py)
  ament_add_pytest_test(runtime_resume_policy_test test/test_runtime_resume_policy.py
    ENV "PYTHONNOUSERSITE=1")
  ament_add_pytest_test(runtime_supervisor_integration_test test/test_runtime_supervisor_integration.py
    ENV "PYTHONNOUSERSITE=1")
  ament_add_pytest_test(display_instance_lock_test test/test_display_instance_lock.py)
  ament_add_pytest_test(support_scene_test test/test_support_scene.py)
  ament_add_pytest_test(camera_mount_geometry_test test/test_camera_mount_geometry.py)
  # Use system OpenCV/SciPy rather than the VM's incompatible user NumPy 2.
  ament_add_pytest_test(jaw_scene_review_test test/test_jaw_scene_review.py
    ENV "PYTHONNOUSERSITE=1")
  ament_add_pytest_test(calibration_sampling_test test/test_calibration_sampling.py
    ENV "PYTHONNOUSERSITE=1")
  ament_add_pytest_test(static_rgbd_test test/test_static_rgbd.py
    ENV "PYTHONNOUSERSITE=1")
  ament_add_pytest_test(camera_jaw_alignment_test test/test_camera_jaw_alignment.py
    ENV "PYTHONNOUSERSITE=1")
  ament_add_pytest_test(near_depth_wiring_test test/test_near_depth_wiring.py)
  ament_add_pytest_test(p4_open_loop_test test/test_p4_open_loop.py)
endif()

ament_package()
