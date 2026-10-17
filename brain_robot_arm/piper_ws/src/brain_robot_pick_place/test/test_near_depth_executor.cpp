// Controller-free domain-78 tests of the ACTUAL executor methods. Feedback,
// images and TF are synthetic memory inputs; no trajectory/gripper call runs.
#include <cstdlib>
#include <gtest/gtest.h>
#define main unused_grasp_lift_program_main
#include "../src/grasp_lift_executor.cpp"
#undef main

namespace brain_robot_pick_place
{
struct NearDepthReplayAccess
{
  static void Reference(GraspLiftExecutor & n,
    const std::string & mode = "model_fingertip_midpoint_experiment",
    const std::string & id = "MODEL_FINGERTIP_MIDPOINT_NOT_CALIBRATED",
    bool approved = false, const std::vector<double> & coordinates = {},
    double tip = .1358, const std::string & frame = "gripper_base") {
    n.geometric_center_grasp_enabled_ = true;
    n.grasp_capture_reference_mode_ = mode; n.grasp_capture_reference_id_ = id;
    n.grasp_capture_reference_approved_ = approved;
    n.grasp_capture_reference_tool_m_ = coordinates;
    n.gripper_tip_offset_m_ = tip; n.end_effector_link_ = frame;
  }
  static bool ReferenceReady(const GraspLiftExecutor & n) {return n.CenterReferenceReady();}
  static bool ReferenceApproved(const GraspLiftExecutor & n) {
    return n.grasp_capture_reference_approved_;
  }
  static auto ReferenceAnchor(const GraspLiftExecutor & n) {return n.ApproachAnchor();}
  static void CenterAtReference(GraspLiftExecutor & n) {
    auto & s = n.center_observations_.begin()->second.first;
    const auto anchor = n.ApproachAnchor();
    const std::array<double, 3> delta{
      anchor[0]-s.center.x, anchor[1]-s.center.y, anchor[2]-s.center.z};
    s.center.x = anchor[0]; s.center.y = anchor[1]; s.center.z = anchor[2];
    for (auto & p : s.corners) {p.x += delta[0]; p.y += delta[1]; p.z += delta[2];}
  }
  static void CenterInput(GraspLiftExecutor & n, bool approved = true) {
    n.geometric_center_grasp_enabled_ = true;
    n.grasp_capture_reference_approved_ = approved;
    n.grasp_capture_reference_id_ = "SYNTHETIC_OFFLINE_NOT_PHYSICAL_CALIBRATION";
    n.grasp_capture_reference_tool_m_ = {.005, -.002, .1348};
    center_observation::Snapshot s; s.edge_m = .029;
    s.source.header = n.target_point_camera_.header; s.source.point = n.target_point_camera_.point;
    s.center.x = .005; s.center.y = -.002; s.center.z = .1348;
    for (int i = 0; i < 8; ++i) {
      s.corners[i].x = s.center.x+(i&1 ? .0145 : -.0145);
      s.corners[i].y = s.center.y+(i&2 ? .0145 : -.0145);
      s.corners[i].z = s.center.z+(i&4 ? .0145 : -.0145);
    }
    n.center_observations_[rclcpp::Time(s.source.header.stamp).nanoseconds()] =
      {s, std::chrono::steady_clock::now()};
  }
  static bool CenterForSurface(GraspLiftExecutor & n) {
    center_observation::Snapshot s;
    return n.CenterForSurfaceLocked(n.locked_target_reference_, s);
  }
  static std::string CenterReason(GraspLiftExecutor & n) {
    center_observation::Snapshot s; std::string reason;
    n.CenterForSurfaceLocked(n.locked_target_reference_, s, &reason); return reason;
  }
  static void PairMode(GraspLiftExecutor & n, double timeout = .15) {
    QualityStage(n);  // Pair a NEW measured step, not an already executing step.
    AtomicObservation(n, true, n.target_point_camera_.point.z);
    CenterInput(n); n.target_timeout_s_ = timeout;
  }
  static auto TakePairCenter(GraspLiftExecutor & n) {
    auto entry = *n.center_observations_.begin(); n.center_observations_.clear();
    return std::make_pair(entry.first, entry.second);
  }
  template<class Entry> static void DeliverPairCenter(GraspLiftExecutor & n, const Entry & entry) {
    std::lock_guard<std::mutex> lock(n.target_mutex_);
    n.center_observations_[entry.first] = {entry.second.first, std::chrono::steady_clock::now()};
  }
  static auto TakePairRgbd(GraspLiftExecutor & n) {
    auto entry = *n.rgbd_observations_.begin(); n.rgbd_observations_.clear();
    return std::make_pair(entry.first, entry.second);
  }
  template<class Entry> static void DeliverPairRgbd(GraspLiftExecutor & n, const Entry & entry) {
    std::lock_guard<std::mutex> lock(n.target_mutex_);
    n.rgbd_observations_[entry.first] = {entry.second.first, std::chrono::steady_clock::now()};
  }
  static bool ObservePair(GraspLiftExecutor & n, int64_t & stamp_ns) {
    geometry_msgs::msg::PointStamped p; bool predicted = false;
    rclcpp::Time stamp(0, 0, n.get_clock()->get_clock_type());
    GraspLiftExecutor::LockedRgbView view;
    const bool ok = n.ObserveLockedTarget(p, stamp, predicted, nullptr, nullptr, nullptr, &view, true);
    stamp_ns = stamp.nanoseconds();
    return ok && !predicted && view.geometric_center_valid;
  }
  static void AdvancePairBox(GraspLiftExecutor & n) {
    std::lock_guard<std::mutex> lock(n.visual_mutex_);
    const auto stamp = rclcpp::Time(n.qualified_box_message_.header.stamp)+
      rclcpp::Duration::from_seconds(.001);
    n.qualified_box_message_.header.stamp = stamp;
  }
  static void ExpirePairImage(GraspLiftExecutor & n) {
    const auto original = rclcpp::Time(n.qualified_box_message_.header.stamp);
    const auto stamp = original-rclcpp::Duration::from_seconds(.13);
    auto rgbd = n.rgbd_observations_.extract(original.nanoseconds());
    rgbd.key() = stamp.nanoseconds(); rgbd.mapped().first.header.stamp = stamp;
    n.rgbd_observations_.insert(std::move(rgbd));
    auto center = n.center_observations_.extract(original.nanoseconds());
    center.key() = stamp.nanoseconds(); center.mapped().first.source.header.stamp = stamp;
    n.center_observations_.insert(std::move(center));
    n.qualified_box_message_.header.stamp = stamp;
  }
  static void StalePairFeedback(GraspLiftExecutor & n) {
    std::lock_guard<std::mutex> lock(n.feedback_mutex_);
    n.joint_state_received_time_ -= std::chrono::seconds(2);
  }
  static void CancelPair(GraspLiftExecutor & n) {n.cancel_requested_ = true;}
  static void CenterCacheStampMismatch(GraspLiftExecutor & n) {
    auto entry = *n.center_observations_.begin();
    n.center_observations_.clear();
    n.center_observations_.emplace(entry.first+1, entry.second);
  }
  static void CenterCacheWrongObject(GraspLiftExecutor & n) {
    n.center_observations_.begin()->second.first.source.point.x += .03;
  }
  static void CenterCacheStale(GraspLiftExecutor & n) {
    n.center_observations_.begin()->second.second -= std::chrono::seconds(2);
  }
  static void CenterCacheMissingTf(GraspLiftExecutor & n) {
    n.center_observations_.begin()->second.first.source.header.frame_id = "no_fixture_tf";
  }
  static auto CenterLock(GraspLiftExecutor & n) {return n.locked_center_.center;}
  static void CenterTooFar(GraspLiftExecutor & n) {
    n.locked_center_.center.z += .0183;
    for (auto & p : n.locked_center_.corners) {p.z += .0183;}
  }
  static bool UnacceptedAnchorThrows(GraspLiftExecutor & n) {
    try {n.ApproachAnchor(); return false;} catch (const std::invalid_argument &) {return true;}
  }
  static auto CenterReduced(const geometry_msgs::msg::PoseStamped & p,
    const Eigen::Isometry3d & current, const grasp_geometry::Point & c) {
    return GraspLiftExecutor::ReducedVisualOrientationAtSameTip(p, current, .1358, .5, &c);
  }
  static auto CenterLocal(const geometry_msgs::msg::PoseStamped & p,
    const grasp_geometry::Point & c) {
    return GraspLiftExecutor::LocalVisualAttitudeAtSameTip(p, .1358, Eigen::Vector3d::UnitY(), .03, &c);
  }
  static auto CenterPrefix(const geometry_msgs::msg::PoseStamped & p,
    const Eigen::Isometry3d & current, const grasp_geometry::Point & c) {
    return GraspLiftExecutor::VisualTranslationPrefix(p, current, .1358, .5, &c);
  }
  static void Inputs(GraspLiftExecutor & n, bool depth = true)
  {
    const auto receipt = std::chrono::steady_clock::now();
    const auto stamp = n.now() - rclcpp::Duration::from_seconds(.001);
    n.near_calibration_ = {201, 201, 100, 100, 100, 100, false,
      {1, 0, 0, 0, 1, 0, 0, 0, 1}, {0, 0, 0}};
    n.near_calibration_ready_ = true;
    n.target_model_locked_ = true;
    if (n.locked_target_reference_.header.frame_id.empty()) {
      n.locked_target_reference_.header.frame_id = "base_link";
      n.locked_target_reference_.header.stamp = stamp;
      n.locked_target_reference_.point.z = .1238;
    }
    n.locked_object_size_m_ = .033;
    n.qualified_box_message_.header.frame_id = "camera_depth_optical_frame";
    n.qualified_box_message_.header.stamp = stamp;
    n.qualified_box_message_.polygon.points.clear();
    for (const auto & xy : {std::pair<float, float>{.4, .4}, {.6, .4}, {.6, .6}, {.4, .6}}) {
      geometry_msgs::msg::Point32 p; p.x = xy.first; p.y = xy.second;
      n.qualified_box_message_.polygon.points.push_back(p);
    }
    n.qualified_box_received_ = receipt;
    n.raw_image_info_.header = n.qualified_box_message_.header;
    n.raw_image_info_.width = n.raw_image_info_.height = 200;
    auto mask = std::make_shared<sensor_msgs::msg::Image>();
    mask->header = n.qualified_box_message_.header;
    mask->width = mask->height = mask->step = 200; mask->encoding = "mono8";
    mask->data.resize(40000, 0);
    for (int y = 80; y < 120; ++y) {
      for (int x = 80; x < 120; ++x) {mask->data[y*200+x] = 255;}
    }
    n.qualified_masks_.clear();
    n.qualified_masks_[stamp.nanoseconds()] = {mask, receipt};
    n.latest_joint_state_.header.stamp = stamp;
    n.latest_joint_state_.name = {"joint1", "joint2", "joint3", "joint4", "joint5", "joint6"};
    n.latest_joint_state_.position = {0, 0, 0, 0, 0, 0};
    n.joint_state_received_time_ = receipt;
    n.latest_gripper_feedback_.header.stamp = stamp;
    n.latest_gripper_feedback_.name = {"gripper"};
    n.latest_gripper_feedback_.position = {.05};
    n.gripper_feedback_received_time_ = receipt;
    n.target_valid_ = n.depth_valid_ = depth;
    n.target_point_camera_ = n.locked_target_reference_;
    n.target_point_camera_.header = n.qualified_box_message_.header;
    n.target_size_.header = n.qualified_box_message_.header;
    n.target_size_.vector.x = n.target_size_.vector.y = .033;
    n.target_point_received_time_ = n.target_valid_received_time_ =
      n.depth_valid_received_time_ = n.target_size_received_time_ = receipt;
    for (const auto & frame : {"camera_depth_optical_frame", "gripper_base"}) {
      geometry_msgs::msg::TransformStamped transform;
      transform.header.frame_id = "base_link"; transform.child_frame_id = frame;
      transform.header.stamp = stamp; transform.transform.rotation.w = 1;
      n.tf_buffer_->setTransform(transform, "synthetic_offline_fixture", true);
    }
  }

  static bool Observe(GraspLiftExecutor & n, bool & predicted, geometry_msgs::msg::PointStamped & p)
  {
    rclcpp::Time stamp(0, 0, n.get_clock()->get_clock_type());
    return n.ObserveLockedTarget(p, stamp, predicted);
  }
  static bool Capture(GraspLiftExecutor & n) {return n.FreshFaceInsideJaws();}
  static bool ProjectedCovered(GraspLiftExecutor & n) {
    GraspLiftExecutor::LockedRgbView v;
    v.valid = true; v.stamp_ns = rclcpp::Time(n.qualified_box_message_.header.stamp).nanoseconds();
    v.calibration = n.near_calibration_; v.width = v.height = 200; v.box = {.4,.4,.6,.6};
    return n.FreshProjectedCaptureReferenceCovered(v, n.raw_image_info_);
  }
  static auto & Mask(GraspLiftExecutor & n) {return n.qualified_masks_.begin()->second;}
  static void MissingMask(GraspLiftExecutor & n) {n.qualified_masks_.clear();}
  static void BadProjection(GraspLiftExecutor & n, bool outside = false) {
    if (outside) {n.near_calibration_.translation[0] = 1.;}
    else {n.near_calibration_.fx = NAN;}
  }
  static void AdjacentMask(GraspLiftExecutor & n) {
    auto entry = n.qualified_masks_.extract(n.qualified_masks_.begin());
    entry.key() += 1; n.qualified_masks_.insert(std::move(entry));
  }
  static bool TrajectoryLimits(GraspLiftExecutor & n, const std::vector<double> & j4,
    double actual_j4, bool recovery, std::string & reason, bool future_start = false) {
    n.real_trajectory_joint_min_ = {-1.5, -.3, -1.4, -.8, -1.2, -3.14159};
    n.real_trajectory_joint_max_ = {1.5, 3.14159, .4, 1.2, 1.22108, 3.14159};
    trajectory_msgs::msg::JointTrajectory trajectory;
    trajectory.joint_names = {"joint1", "joint2", "joint3", "joint4", "joint5", "joint6"};
    for (std::size_t i = 0; i < j4.size(); ++i) {
      trajectory_msgs::msg::JointTrajectoryPoint point;
      point.positions = {0, 0, 0, j4[i], 0, 0};
      point.time_from_start = rclcpp::Duration::from_seconds(.1*(i+(future_start ? 1 : 0)));
      trajectory.points.push_back(point);
    }
    const std::array<double, 6> actual{0, 0, 0, actual_j4, 0, 0};
    return n.RealTrajectoryWithinLimits(trajectory, reason, recovery ? &actual : nullptr);
  }
  static void SetCaptureReference(GraspLiftExecutor & n, double u, double v) {
    n.final_capture_reference_uv_ = {u, v};
  }
  static void CaptureReferenceEvidence(GraspLiftExecutor & n, double u, double v, bool covered) {
    auto & s = n.rgbd_observations_.at(rclcpp::Time(n.target_point_camera_.header.stamp).nanoseconds()).first;
    s.capture_reference_present = true; s.capture_reference_u = u;
    s.capture_reference_v = v; s.capture_reference_covered = covered;
  }
  static bool Correction(GraspLiftExecutor & n, Eigen::Vector3d & delta) {
    return n.LockedRgbCorrection(delta);
  }
  static auto ReducedAttitude(const geometry_msgs::msg::PoseStamped & p,
    const Eigen::Isometry3d & current, double fraction) {
    return GraspLiftExecutor::ReducedVisualOrientationAtSameTip(p, current, .1358, fraction);
  }
  static bool RetryAttitude(GraspLiftExecutor & n, const std::string & stage, bool segment) {
    return n.CanRetryVisualOrientation(stage, segment);
  }
  static auto LocalAttitude(const geometry_msgs::msg::PoseStamped & p,
    const Eigen::Vector3d & axis, double angle, double tip = .1358) {
    return GraspLiftExecutor::LocalVisualAttitudeAtSameTip(p, tip, axis, angle);
  }
  static auto TranslationPrefix(const geometry_msgs::msg::PoseStamped & p,
    const Eigen::Isometry3d & current, double fraction) {
    return GraspLiftExecutor::VisualTranslationPrefix(p, current, .1358, fraction);
  }
  static bool RetryTranslation(GraspLiftExecutor & n, const std::string & stage, bool segment) {
    return n.CanRetryVisualTranslation(stage, segment);
  }
  static void FrozenApproach(GraspLiftExecutor & n) {
    n.automatic_rgb_approach_enabled_ = true; n.terminal_target_frozen_ = true;
    n.near_depth_tracking_active_ = true; n.coarse_depth_tracking_ = false;
  }
  static void InitialReviewedBudget(GraspLiftExecutor & n) {
    FrozenApproach(n); n.near_path_allowance_ready_ = true;
    n.near_reviewed_camera_travel_m_ = .01; n.near_path_max_travel_m_ = .21;
  }
  static bool ReserveCamera(GraspLiftExecutor & n,
    const std::vector<grasp_geometry::Point> & path, bool automatic = true) {
    return n.ReserveReviewedVisualCameraTravel("AUTOMATIC_RGB_STEP_52", automatic, path);
  }
  static auto CameraBudget(GraspLiftExecutor & n) {
    return std::make_pair(n.near_reviewed_camera_travel_m_, n.near_path_max_travel_m_);
  }
  static void CoarseStage(GraspLiftExecutor & n) {n.coarse_depth_tracking_ = true;}
  static bool WaypointReached(const grasp_geometry::DirectedPose & current,
    const grasp_geometry::DirectedPose & nominal,
    const grasp_geometry::DirectedPose * completed = nullptr) {
    return GraspLiftExecutor::RgbWaypointReached(current, nominal, .1358, .01, .12, completed);
  }
  static bool FineReached(const grasp_geometry::DirectedPose & current,
    const grasp_geometry::DirectedPose & goal) {
    return GraspLiftExecutor::RgbWaypointReached(current, goal, .1358, 1e-6, 1e-6);
  }
  static bool ViewGoal(GraspLiftExecutor & n, grasp_geometry::DirectedPose & nominal,
    const Eigen::Isometry3d & camera, visual_grasp::Box box, Eigen::Vector3d target,
    bool recovering = false, const std::array<double, 2> & desired = {.5, .5}) {
    GraspLiftExecutor::LockedRgbView view;
    view.valid = true; view.recovering = recovering; view.box = box;
    view.width = view.height = 200;
    view.calibration = {201, 201, 100, 100, 100, 100, false,
      {1, 0, 0, 0, 1, 0, 0, 0, 1}, {0, 0, 0}};
    view.target_reference = target;
    return n.GuardApproachView(nominal, camera, view, desired);
  }
  static bool RecordedViewGoal(GraspLiftExecutor & n, grasp_geometry::DirectedPose & nominal) {
    auto camera = Eigen::Isometry3d::Identity();
    camera.linear() << 0, 1, 0, -1, 0, 0, 0, 0, 1;
    camera.translation() = Eigen::Vector3d(-.07, 0, .0308);
    GraspLiftExecutor::LockedRgbView view;
    view.valid = view.recovering = true;
    view.box = {.265625, .7708333134651184, .40937501192092896, .9916666746139526};
    view.width = 320; view.height = 240;
    view.calibration = {640, 480, 488.80865478515625, 488.80865478515625,
      315.5068054199219, 214.38182067871094, false,
      {.9998412728309631, .011080970056355, .01395333744585514,
      -.011040600016713142, .9999346137046814, -.0029670665971934795,
      -.013985303230583668, .0028125427197664976, .9998982548713684},
      {-.029824851989746094, .0002287428230047226, .0001407688856124878}};
    // Archived 1791943924611050612 RGB bearing at frozen-model range;
    // nearest measured q, NOT exact image-time feedback or new physical depth.
    view.target_reference = Eigen::Vector3d(.4294887122528823, -.13695494730138663,
      .07313856784158082);
    return n.GuardApproachView(nominal, camera, view);
  }
  static bool ClipJointPrefix(GraspLiftExecutor & n,
    trajectory_msgs::msg::JointTrajectory & trajectory, std::size_t accepted,
    bool automatic_segment = true) {
    return n.ClipCheckedJointPrefix(trajectory, accepted, "AUTOMATIC_RGB_STEP_0", automatic_segment);
  }
  static auto DelayedCamera(GraspLiftExecutor & n, bool old_only = false) {
    n.camera_optical_frame_ = "delayed_camera_fixture";
    geometry_msgs::msg::TransformStamped t;
    t.header.frame_id = "base_link"; t.child_frame_id = n.camera_optical_frame_;
    t.header.stamp = n.qualified_box_message_.header.stamp;
    t.transform.rotation.w = 1;
    if (old_only) {
      t.header.stamp = rclcpp::Time(t.header.stamp)-rclcpp::Duration::from_seconds(.01);
      n.tf_buffer_->setTransform(t, "synthetic_old_only_fixture", false);
    }
    return t;
  }
  static void DeliverCamera(GraspLiftExecutor & n, const geometry_msgs::msg::TransformStamped & t) {
    n.tf_buffer_->setTransform(t, "synthetic_delayed_fixture", true);
  }
  static auto ImageStamp(GraspLiftExecutor & n) {return n.qualified_box_message_.header.stamp;}
  static void AgeFeedback(GraspLiftExecutor & n, double seconds) {
    n.latest_joint_state_.header.stamp = n.now()-rclcpp::Duration::from_seconds(seconds);
    n.joint_state_received_time_ = std::chrono::steady_clock::now()-
      std::chrono::duration_cast<std::chrono::steady_clock::duration>(std::chrono::duration<double>(seconds));
  }
  static void ShiftCameraY(GraspLiftExecutor & n, double value) {
    geometry_msgs::msg::TransformStamped t;
    t.header.frame_id = "base_link"; t.child_frame_id = "camera_depth_optical_frame";
    t.header.stamp = n.now(); t.transform.rotation.w = 1; t.transform.translation.y = value;
    n.tf_buffer_->setTransform(t, "synthetic_offline_fixture", true);
  }
  static void ShiftJawX(GraspLiftExecutor & n, double value) {
    geometry_msgs::msg::TransformStamped t;
    t.header.frame_id = "base_link"; t.child_frame_id = "gripper_base";
    t.header.stamp = n.now(); t.transform.rotation.w = 1; t.transform.translation.x = value;
    n.tf_buffer_->setTransform(t, "synthetic_offline_fixture", true);
  }
  static void ColourBoxY(GraspLiftExecutor & n, float top, float bottom) {
    auto & p = n.qualified_box_message_.polygon.points;
    p[0].y = p[1].y = top; p[2].y = p[3].y = bottom;
  }
  static void ClippedRaw(GraspLiftExecutor & n) {
    n.qualified_box_message_.polygon.points.clear();
    n.raw_box_ = {.4, .85, .6, 1}; n.raw_box_valid_ = true;
    n.raw_box_stamp_ns_ = n.now().nanoseconds()-1000000;
    n.raw_box_received_ = std::chrono::steady_clock::now();
  }
  static void ClippedCaptureFrame(GraspLiftExecutor & n, bool covered = true) {
    ClippedRaw(n);
    n.raw_box_ = {.4, .7, .6, 1};
    rgbd_observation::Snapshot s;
    s.header = n.raw_image_info_.header;
    s.header.stamp = rclcpp::Time(n.raw_box_stamp_ns_);
    s.capture_reference_present = true;
    s.capture_reference_u = n.final_capture_reference_uv_[0];
    s.capture_reference_v = n.final_capture_reference_uv_[1];
    s.capture_reference_covered = covered;
    n.rgbd_observations_[n.raw_box_stamp_ns_] = {s, std::chrono::steady_clock::now()};
  }
  static void NoSeed(GraspLiftExecutor & n) {n.near_seed_.valid = false;}
  static void Automatic(GraspLiftExecutor & n) {
    n.automatic_rgb_approach_enabled_ = true;
    n.quality_driven_depth_stage_enabled_ = false;  // Preserve legacy regressions explicitly.
  }
  static void Coarse(GraspLiftExecutor & n) {
    n.coarse_depth_tracking_ = true; n.quality_driven_depth_stage_enabled_ = false;
  }
  static void QualityStage(GraspLiftExecutor & n) {
    n.automatic_rgb_approach_enabled_ = n.coarse_depth_tracking_ = true;
    n.quality_driven_depth_stage_enabled_ = true;
  }
  static void AtomicObservation(GraspLiftExecutor & n, bool qualified = true, double z = .23,
    double coverage = .5, double span = .9, bool color_center_covered = true) {
    rgbd_observation::Snapshot s;
    s.header = n.target_point_camera_.header; s.point = n.target_point_camera_.point;
    s.point.z = z; s.size = n.target_size_.vector; s.size.z = z;
    s.qualified = qualified; s.samples = qualified ? 1800 : 16;
    s.color_center_covered = color_center_covered;
    s.coverage = coverage; s.span = span; s.mad_m = .002;
    n.rgbd_observations_[rclcpp::Time(s.header.stamp).nanoseconds()] =
      {s, std::chrono::steady_clock::now()};
  }
  static void ReliableHistory(GraspLiftExecutor & n, double range = .23) {
    QualityStage(n);
    for (int i = 0; i < 3; ++i) {
      Inputs(n, true); AtomicObservation(n, true, range);
      bool predicted = false; geometry_msgs::msg::PointStamped p;
      ASSERT_TRUE(Observe(n, predicted, p));
    }
  }
  static bool QualityFreeze(GraspLiftExecutor & n) {return n.FreezeReliableDepthModel("TEST_QUALITY_DROP");}
  static auto QualityHistorySize(GraspLiftExecutor & n) {return n.reliable_depth_models_.size();}
  static void CoarseMotion(GraspLiftExecutor & n, bool active = true) {
    n.coarse_motion_in_progress_ = active;
  }
  static bool ObserveStage(GraspLiftExecutor & n, bool & predicted) {
    geometry_msgs::msg::PointStamped p;
    rclcpp::Time stamp(0, 0, n.get_clock()->get_clock_type());
    return n.ObserveLockedTarget(p, stamp, predicted, nullptr, nullptr, nullptr, nullptr, true);
  }
  static void CenterHistory(GraspLiftExecutor & n, int count = 3) {
    QualityStage(n); n.coarse_motion_in_progress_ = false; n.target_timeout_s_ = .15;
    for (int i = 0; i < count; ++i) {
      Inputs(n); AtomicObservation(n, true, n.target_point_camera_.point.z);
      CenterInput(n, false); Reference(n);
      bool predicted = false;
      ASSERT_TRUE(ObserveStage(n, predicted)); ASSERT_FALSE(predicted);
    }
  }
  static void WeakQualifiedDepth(GraspLiftExecutor & n) {
    // Retained trial56 packet quality, not a synthetic new centre.
    AtomicObservation(n, true, .357, .025793650793650792, .081730769230769232);
    n.rgbd_observations_.at(rclcpp::Time(n.target_point_camera_.header.stamp).nanoseconds()).
      first.samples = 27;
  }
  static void ClearMeasurements(GraspLiftExecutor & n, bool rgbd = false) {
    n.center_observations_.clear();
    if (rgbd) {n.rgbd_observations_.clear();}
  }
  static bool HandoffRequested(const GraspLiftExecutor & n) {
    return n.coarse_depth_quality_declined_;
  }
  static bool Frozen(const GraspLiftExecutor & n) {return n.terminal_target_frozen_;}
  static auto ReliableCenter(const GraspLiftExecutor & n) {
    return n.reliable_depth_models_.back().view.geometric_center.center;
  }
  static void StaleRgb(GraspLiftExecutor & n) {
    n.qualified_box_received_ -= std::chrono::seconds(2);
  }
  static void MissingImageTf(GraspLiftExecutor & n) {
    // The fixtures use STATIC transforms; Buffer::clear() retains them.
    // Request an actually absent camera frame instead of pretending TF is gone.
    n.camera_optical_frame_ = "no_fixture_camera_tf";
  }
  static void OldSeed(GraspLiftExecutor & n, double age_s) {
    n.near_seed_stamp_ns_ = (n.now()-rclcpp::Duration::from_seconds(age_s)).nanoseconds();
  }
  static void MeasurementZ(GraspLiftExecutor & n, double z) {n.target_point_camera_.point.z = z;}
  static void WrongDepthStamp(GraspLiftExecutor & n) {
    n.target_point_camera_.header.stamp = n.now()-rclcpp::Duration::from_seconds(.01);
  }
  static bool TerminalCommit(GraspLiftExecutor & n, double range = .1238,
    const std::string & frame = "base_link") {
    GraspLiftExecutor::LockedRgbView view;
    view.valid = view.measured_rgbd = true; view.box = {.4, .4, .6, .6};
    view.stamp_ns = rclcpp::Time(n.qualified_box_message_.header.stamp).nanoseconds();
    view.measured_color_range_m = range;
    view.measured_size_m = view.measured_min_size_m = .033;
    auto reference = n.locked_target_reference_; reference.header.frame_id = frame;
    if (n.geometric_center_grasp_enabled_) {
      view.geometric_center_valid = n.CenterForSurfaceLocked(reference, view.geometric_center);
    }
    return n.CommitTerminalDepthLock(reference, view);
  }
  static void LostRGB(GraspLiftExecutor & n) {n.qualified_box_message_.polygon.points.clear();}
  static void MissingAxis(GraspLiftExecutor & n) {n.latest_joint_state_.name.pop_back();}
  static void BadOpening(GraspLiftExecutor & n) {n.latest_gripper_feedback_.position[0] = .1019;}
  static bool DepthFlag(GraspLiftExecutor & n) {return n.depth_valid_;}
  static auto SeedStamp(GraspLiftExecutor & n) {return n.near_seed_stamp_ns_;}
  static auto SeedImageStamp(GraspLiftExecutor & n) {return n.near_seed_image_stamp_ns_;}
  static void ShiftCameraZ(GraspLiftExecutor & n, double value) {
    geometry_msgs::msg::TransformStamped t;
    t.header.frame_id = "base_link"; t.child_frame_id = "camera_depth_optical_frame";
    t.header.stamp = n.now(); t.transform.rotation.w = 1; t.transform.translation.z = value;
    n.tf_buffer_->setTransform(t, "synthetic_offline_fixture", true);
  }
  static auto Seed(GraspLiftExecutor & n) {return n.near_seed_;}
  static void Travel(GraspLiftExecutor & n, double value) {n.near_camera_travel_m_ = value;}
  static double Travel(GraspLiftExecutor & n) {return n.near_camera_travel_m_;}
  static void ReviewedAllowance(GraspLiftExecutor & n, double path_m) {
    n.near_path_allowance_ready_ = true;
    n.near_path_max_travel_m_ = path_m + n.near_depth_prediction_max_travel_m_;
    n.near_path_max_age_s_ = 100;
  }
  static void MoveObservation(GraspLiftExecutor & n, double x) {n.target_point_camera_.point.x = x;}
  static void ShiftColourBox(GraspLiftExecutor & n, float x) {
    for (auto & p : n.qualified_box_message_.polygon.points) {p.x += x;}
  }
  static auto Lock(GraspLiftExecutor & n) {return n.locked_target_reference_;}
  static void InvalidateCalibration(GraspLiftExecutor & n) {n.near_calibration_ready_ = false;}
  static void KnownContour(GraspLiftExecutor & n) {
    CenterHistory(n); ASSERT_TRUE(QualityFreeze(n)); Inputs(n, false);
    n.raw_box_ = {.4,.4,.6,.6}; n.raw_box_valid_ = true;
    n.raw_box_stamp_ns_ = rclcpp::Time(n.qualified_box_message_.header.stamp).nanoseconds();
    n.raw_box_received_ = n.qualified_box_received_;
    n.near_last_command_image_stamp_ns_ = n.raw_box_stamp_ns_-1;
    n.raw_masks_ = n.qualified_masks_; n.qualified_masks_.clear();
    n.qualified_box_message_.polygon.points.clear();
  }
  static bool KnownReady(GraspLiftExecutor & n) {return n.LockedRgbContinuationReady();}
  static bool WaitKnown(GraspLiftExecutor & n) {return n.WaitApproachVisualBox();}
  static bool ObserveKnown(GraspLiftExecutor & n, bool & predicted, bool & known) {
    geometry_msgs::msg::PointStamped p; rclcpp::Time t(0,0,n.get_clock()->get_clock_type());
    GraspLiftExecutor::LockedRgbView view;
    const bool ok=n.ObserveLockedTarget(p,t,predicted,nullptr,nullptr,nullptr,&view,true);
    known=view.known_target_contour; return ok;
  }
  static bool CoveredKnown(GraspLiftExecutor & n) {
    GraspLiftExecutor::LockedRgbView v;
    v.valid=v.known_target_contour=true; v.stamp_ns=n.raw_box_stamp_ns_;
    v.calibration=n.near_calibration_; v.width=v.height=200; v.box=n.raw_box_;
    return n.FreshProjectedCaptureReferenceCovered(v,n.raw_image_info_);
  }
  static auto & RawMask(GraspLiftExecutor & n) {return n.raw_masks_.begin()->second;}
  static void MissingRawMask(GraspLiftExecutor & n) {n.raw_masks_.clear();}
  static void AdjacentRawMask(GraspLiftExecutor & n) {
    auto entry=n.raw_masks_.extract(n.raw_masks_.begin()); entry.key()+=1;
    n.raw_masks_.insert(std::move(entry));
  }
  static void UnfreezeKnown(GraspLiftExecutor & n) {n.terminal_target_frozen_=false;}
  static void StaleKnown(GraspLiftExecutor & n) {n.raw_box_received_-=std::chrono::seconds(1);}
  static void LostKnown(GraspLiftExecutor & n) {n.raw_box_valid_=false;}
  static void OtherKnown(GraspLiftExecutor & n) {n.raw_box_={.75,.75,.95,.95};}
  static bool FactoryLoaded(GraspLiftExecutor & n) {
    std::lock_guard<std::mutex> lock(n.visual_mutex_);
    return n.near_calibration_ready_ && n.near_calibration_.width == 640 &&
      n.near_calibration_.fx == 488.86849976;
  }
};
}  // namespace brain_robot_pick_place

using brain_robot_pick_place::GraspLiftExecutor;
using brain_robot_pick_place::NearDepthReplayAccess;
namespace grasp_geometry = brain_robot_pick_place::grasp_geometry;
namespace visual_grasp = brain_robot_pick_place::visual_grasp;

class NearDepthExecutor : public ::testing::Test
{
protected:
  static void SetUpTestSuite()
  {
    ASSERT_NE(std::getenv("ROS_DOMAIN_ID"), nullptr);
    ASSERT_STREQ(std::getenv("ROS_DOMAIN_ID"), "78");
    rclcpp::init(0, nullptr);
  }
  static void TearDownTestSuite() {rclcpp::shutdown();}
  void SetUp() override
  {
    auto options = rclcpp::NodeOptions().automatically_declare_parameters_from_overrides(true);
    options.parameter_overrides({{"simulation_only", false}, {"auto_execute", false},
      {"real_grasp_enabled", false}, {"near_depth_rgb_tracking_enabled", true},
      {"static_target_lock", true}, {"lift_reference_frame", "base_link"},
      {"camera_optical_frame", "camera_depth_optical_frame"}});
    node = std::make_shared<GraspLiftExecutor>(options);
    NearDepthReplayAccess::Inputs(*node);
  }
  std::shared_ptr<GraspLiftExecutor> node;
};

TEST_F(NearDepthExecutor, ActualLimitsAllowMeasuredMonotoneInwardStartNotNewBounds)
{
  for (double side : {-1., 1.}) {
    const double bound = side < 0 ? -.8 : 1.2;
    const double actual = bound + side*.000226056;
    const std::vector<double> path{actual, bound + side*.0001, bound, bound - side*.02};
    std::string reason;
    EXPECT_FALSE(NearDepthReplayAccess::TrajectoryLimits(*node, path, actual, false, reason));
    EXPECT_TRUE(NearDepthReplayAccess::TrajectoryLimits(*node, path, actual, true, reason));
    EXPECT_DOUBLE_EQ(path.front(), actual);  // The reference was not clamped.
  }
}

TEST_F(NearDepthExecutor, ActualLimitsRejectOutwardRecoveryReexitAndOutsideEndpoint)
{
  for (double side : {-1., 1.}) {
    const double bound = side < 0 ? -.8 : 1.2;
    const double actual = bound + side*.000226056;
    std::string reason;
    for (const auto & path : std::vector<std::vector<double>>{
        {actual, actual + side*.001, bound},
        {actual, bound, bound + side*.0001, bound},
        {actual, bound + side*.0001}, {actual}}) {
      EXPECT_FALSE(NearDepthReplayAccess::TrajectoryLimits(*node, path, actual, true, reason));
    }
  }
}

TEST_F(NearDepthExecutor, ActualLimitsRequireMeasuredSmallStartAtTimeZero)
{
  for (double side : {-1., 1.}) {
    const double bound = side < 0 ? -.8 : 1.2;
    const double actual = bound + side*.000226056;
    std::string reason;
    EXPECT_FALSE(NearDepthReplayAccess::TrajectoryLimits(*node,
      {actual, bound}, bound - side*.01, true, reason));
    EXPECT_FALSE(NearDepthReplayAccess::TrajectoryLimits(*node,
      {bound + side*.15, bound}, bound + side*.15, true, reason));
    EXPECT_FALSE(NearDepthReplayAccess::TrajectoryLimits(*node,
      {actual, bound}, actual, true, reason, true));
    EXPECT_FALSE(NearDepthReplayAccess::TrajectoryLimits(*node,
      {NAN, bound}, actual, true, reason));
  }
}

TEST_F(NearDepthExecutor, ActualLimitsStillRejectNewOutsideDestinationFromBoundedStart)
{
  std::string reason;
  EXPECT_FALSE(NearDepthReplayAccess::TrajectoryLimits(*node, {0, -.8001}, 0, true, reason));
  EXPECT_FALSE(NearDepthReplayAccess::TrajectoryLimits(*node, {0, 1.2001}, 0, true, reason));
  EXPECT_TRUE(NearDepthReplayAccess::TrajectoryLimits(*node, {0, .1}, 0, false, reason));
}

TEST_F(NearDepthExecutor, RealMethodsSwitchToRGBPredictionWithoutRefreshingDepthOrLock)
{
  geometry_msgs::msg::PointStamped p;
  bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  EXPECT_FALSE(predicted);
  const auto locked = NearDepthReplayAccess::Lock(*node);
  NearDepthReplayAccess::Inputs(*node, false);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  EXPECT_TRUE(predicted);
  EXPECT_FALSE(NearDepthReplayAccess::DepthFlag(*node));
  EXPECT_EQ(p.header.stamp, locked.header.stamp);
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node).header.stamp, locked.header.stamp);
  EXPECT_DOUBLE_EQ(p.point.z, locked.point.z);
}

TEST_F(NearDepthExecutor, ActualGuardCentresRgbBeforeTheObjectReachesImageEdge)
{
  grasp_geometry::DirectedPose goal{{0, 0, 0}, {0, 0, 0, 1}};
  auto camera = Eigen::Isometry3d::Identity(); camera.translation().x() = .03;
  ASSERT_TRUE(NearDepthReplayAccess::ViewGoal(*node, goal, camera,
    {.4, .6, .6, .8}, {.03, .10, .3}));
  EXPECT_GT(grasp_geometry::QuaternionDistance(goal.orientation, {0, 0, 0, 1}), .01);
}

TEST_F(NearDepthExecutor, ActualGuardUsesCaptureReferenceWithoutChangingLockedTarget)
{
  const grasp_geometry::DirectedPose initial{{0, 0, 0}, {0, 0, 0, 1}};
  auto camera = Eigen::Isometry3d::Identity(); camera.translation().x() = .03;
  const auto lock = NearDepthReplayAccess::Lock(*node);
  auto centred = initial;
  EXPECT_FALSE(NearDepthReplayAccess::ViewGoal(*node, centred, camera,
    {.4, .4, .6, .6}, {.03, 0, .3}));
  auto capturing = initial;
  ASSERT_TRUE(NearDepthReplayAccess::ViewGoal(*node, capturing, camera,
    {.4, .4, .6, .6}, {.03, 0, .3}, false, {.5375, .825}));
  EXPECT_GT(grasp_geometry::QuaternionDistance(capturing.orientation, initial.orientation), .01);
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), lock);
}

TEST_F(NearDepthExecutor, ActualReviewedReservationPreservesLockAndEpisodeSlack)
{
  NearDepthReplayAccess::InitialReviewedBudget(*node);
  const auto lock = NearDepthReplayAccess::Lock(*node);
  ASSERT_TRUE(NearDepthReplayAccess::ReserveCamera(*node, {{0, 0, 0}, {.25, 0, 0}}));
  const auto budget = NearDepthReplayAccess::CameraBudget(*node);
  EXPECT_NEAR(budget.first, .26, 1e-12); EXPECT_NEAR(budget.second, .29, 1e-12);
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), lock);
  ASSERT_TRUE(NearDepthReplayAccess::ReserveCamera(*node, {{0, 0, 0}, {0, 0, 0}}));
  EXPECT_EQ(NearDepthReplayAccess::CameraBudget(*node), budget);
}

TEST_F(NearDepthExecutor, ReservationDoesNotChangePreviewOrCoarseEpisode)
{
  const std::vector<grasp_geometry::Point> path{{0, 0, 0}, {.25, 0, 0}};
  NearDepthReplayAccess::InitialReviewedBudget(*node);
  const auto budget = NearDepthReplayAccess::CameraBudget(*node);
  EXPECT_TRUE(NearDepthReplayAccess::ReserveCamera(*node, path, false));
  EXPECT_EQ(NearDepthReplayAccess::CameraBudget(*node), budget);
  NearDepthReplayAccess::CoarseStage(*node);
  EXPECT_TRUE(NearDepthReplayAccess::ReserveCamera(*node, path));
  EXPECT_EQ(NearDepthReplayAccess::CameraBudget(*node), budget);
}

TEST_F(NearDepthExecutor, InvalidReviewedPathCannotGrantCameraTravel)
{
  NearDepthReplayAccess::InitialReviewedBudget(*node);
  const auto budget = NearDepthReplayAccess::CameraBudget(*node);
  EXPECT_FALSE(NearDepthReplayAccess::ReserveCamera(*node, {{0, 0, 0}}));
  EXPECT_FALSE(NearDepthReplayAccess::ReserveCamera(*node, {{0, 0, 0}, {NAN, 0, 0}}));
  EXPECT_EQ(NearDepthReplayAccess::CameraBudget(*node), budget);
}

TEST_F(NearDepthExecutor, ActualGuardImpossibleFixedTipDoesNotReturnStationaryRecovery)
{
  const grasp_geometry::DirectedPose current{{0, 0, 0}, {0, 0, 0, 1}};
  auto goal = current;
  auto camera = Eigen::Isometry3d::Identity();
  camera.translation() = Eigen::Vector3d(.07, 0, .03);
  ASSERT_TRUE(NearDepthReplayAccess::ViewGoal(*node, goal, camera,
    {.3, .77, .5, .99}, {0, .03, .1358}, true));
  const auto step = visual_grasp::CorrectedPoseStep(current, goal, {0, 0, 0},
    .1358, .008, .01745329252, .03);
  EXPECT_FALSE(NearDepthReplayAccess::FineReached(current, step));
}

TEST_F(NearDepthExecutor, ArchivedLowerEdgeGetsARealBoundedPoseRequest)
{
  const grasp_geometry::DirectedPose current{{.36511897763540807, -.12206212563558047,
    .22576990363770105}, {.1254544229538081, .9777775573317267,
    -.016248697342347317, .1671771993257627}};
  auto goal = current;
  ASSERT_TRUE(NearDepthReplayAccess::RecordedViewGoal(*node, goal));
  const auto next = visual_grasp::CorrectedPoseStep(current, goal, {0, 0, 0},
    .1358, .008, .01745329252, .03);
  EXPECT_FALSE(NearDepthReplayAccess::FineReached(current, next));
  const auto a = grasp_geometry::Tip(current.origin,
    grasp_geometry::Rotate(current.orientation, {0, 0, 1}), .1358);
  const auto b = grasp_geometry::Tip(next.origin,
    grasp_geometry::Rotate(next.orientation, {0, 0, 1}), .1358);
  EXPECT_LE(grasp_geometry::CompareTips(a, b, {0, 0, 1}).distance_m, .008+1e-12);
  EXPECT_LE(grasp_geometry::QuaternionDistance(current.orientation, next.orientation),
    .01745329252+1e-12);
  std::cout << std::setprecision(12) << "AUTOMATIC_RGB_STEP_900 POSE_REQUEST frame=base_link xyz=("
    << next.origin[0] << "," << next.origin[1] << "," << next.origin[2] << ") q=("
    << next.orientation[0] << "," << next.orientation[1] << ","
    << next.orientation[2] << "," << next.orientation[3] << ")\n";
  const std::array<double, 6> q{-.330947568, 1.846586952, -1.379558740,
    .046627812, .855750308, -.100355332};
  for (int i = 0; i < 6; ++i) {
    std::cout << "AUTOMATIC_RGB_STEP_900 PLAN_START joint" << i+1 << "=" << q[i] << "\n";
  }
}

TEST_F(NearDepthExecutor, NoInitialDepthCannotBootstrapPrediction)
{
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::NoSeed(*node);
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node, predicted, p));
}

TEST_F(NearDepthExecutor, ScaleDiagnosticsExposeOriginalRatiosWithoutChangingRejectionOrSeed)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  const auto seed = NearDepthReplayAccess::Seed(*node);
  const auto stamp = NearDepthReplayAccess::SeedStamp(*node);
  const auto image_stamp = NearDepthReplayAccess::SeedImageStamp(*node);
  EXPECT_GT(image_stamp, 0);
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::ShiftCameraZ(*node, .070);
  // This synthetic view change exceeds the normal 30mm episode allowance.
  // Model an already-reviewed path so the ORIGINAL scale branch is reached.
  NearDepthReplayAccess::ReviewedAllowance(*node, .080);
  testing::internal::CaptureStderr();
  const bool accepted = NearDepthReplayAccess::Observe(*node, predicted, p);
  const auto log = testing::internal::GetCapturedStderr();
  EXPECT_FALSE(accepted);
  EXPECT_NE(log.find("NEAR_RGB_SCALE_DETAIL"), std::string::npos);
  const auto ratio_position = log.find("width_ratio=");
  EXPECT_NE(ratio_position, std::string::npos);
  if (ratio_position != std::string::npos) {
    EXPECT_NEAR(std::stod(log.substr(ratio_position+12)), (.1238-.070)/.1238, 1e-12);
  }
  EXPECT_NE(log.find("original_bounds=(0.65,1.5)"), std::string::npos);
  EXPECT_NE(log.find("NEAR_RGB_SCALE_GEOMETRY"), std::string::npos);
  EXPECT_NE(log.find("NOT_IMAGE_TIME_Q"), std::string::npos);
  // The existing generic reject warning is throttled across observations.
  // DETAIL is emitted only by the scale branch; don't depend on that throttle.
  EXPECT_NE(log.find("depth_used=0"), std::string::npos);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), stamp);
  EXPECT_EQ(NearDepthReplayAccess::SeedImageStamp(*node), image_stamp);
  EXPECT_DOUBLE_EQ(NearDepthReplayAccess::Seed(*node).color_z, seed.color_z);
  EXPECT_FALSE(NearDepthReplayAccess::DepthFlag(*node));
}

TEST_F(NearDepthExecutor, AutomaticScaleMismatchContinuesVisualCorrectionWithoutRelockOrClose)
{
  // Exercise the owning executor, not only the standalone scale-policy helper.
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  const auto locked = NearDepthReplayAccess::Lock(*node);
  const auto seed = NearDepthReplayAccess::Seed(*node);
  const auto stamp = NearDepthReplayAccess::SeedStamp(*node);
  const auto image_stamp = NearDepthReplayAccess::SeedImageStamp(*node);
  NearDepthReplayAccess::Automatic(*node);
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::ShiftCameraZ(*node, .070);
  NearDepthReplayAccess::ReviewedAllowance(*node, .080);
  NearDepthReplayAccess::ShiftColourBox(*node, .03f);
  Eigen::Vector3d correction;
  testing::internal::CaptureStderr();
  const bool accepted = NearDepthReplayAccess::Correction(*node, correction);
  const auto log = testing::internal::GetCapturedStderr();
  EXPECT_TRUE(accepted);
  EXPECT_GT(correction.norm(), .001);  // Live colour residual still reaches correction.
  EXPECT_NE(log.find("NEAR_RGB_SCALE_ADVISORY_CONTINUE_VISUAL_CORRECTION"), std::string::npos);
  EXPECT_NE(log.find("NEAR_RGB_SCALE_DETAIL"), std::string::npos);
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node).header.stamp, locked.header.stamp);
  EXPECT_DOUBLE_EQ(NearDepthReplayAccess::Lock(*node).point.z, locked.point.z);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), stamp);
  EXPECT_EQ(NearDepthReplayAccess::SeedImageStamp(*node), image_stamp);
  EXPECT_DOUBLE_EQ(NearDepthReplayAccess::Seed(*node).color_z, seed.color_z);
  EXPECT_FALSE(NearDepthReplayAccess::DepthFlag(*node));
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));  // Final jaw decision unchanged.
  NearDepthReplayAccess::LostRGB(*node);
  EXPECT_FALSE(NearDepthReplayAccess::Correction(*node, correction));
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::MissingAxis(*node);
  EXPECT_FALSE(NearDepthReplayAccess::Correction(*node, correction));
}

TEST_F(NearDepthExecutor, DelayedExactTfRecoversSameFrameWithoutRelock)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  const auto lock = NearDepthReplayAccess::Lock(*node);
  const auto seed_stamp = NearDepthReplayAccess::SeedStamp(*node);
  NearDepthReplayAccess::Automatic(*node);
  NearDepthReplayAccess::Inputs(*node, false);
  const auto image_stamp = NearDepthReplayAccess::ImageStamp(*node);
  const auto t = NearDepthReplayAccess::DelayedCamera(*node);
  std::thread arrival([this, t]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(330));
    NearDepthReplayAccess::DeliverCamera(*node, t);
  });
  Eigen::Vector3d correction;
  testing::internal::CaptureStderr();
  const bool accepted = NearDepthReplayAccess::Correction(*node, correction);
  arrival.join();
  const auto log = testing::internal::GetCapturedStderr();
  EXPECT_TRUE(accepted);
  EXPECT_NE(log.find("NEAR_RGB_EXACT_TF_WAIT"), std::string::npos);
  EXPECT_NE(log.find("NEAR_RGB_EXACT_TF_RECOVERED"), std::string::npos);
  EXPECT_NE(log.find("image_stamp="+std::to_string(rclcpp::Time(image_stamp).nanoseconds())), std::string::npos);
  EXPECT_EQ(NearDepthReplayAccess::ImageStamp(*node), image_stamp);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), seed_stamp);
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node).header.stamp, lock.header.stamp);
  EXPECT_FALSE(NearDepthReplayAccess::DepthFlag(*node));
}

TEST_F(NearDepthExecutor, OldLatestTfCannotSubstituteForExactImageAfterFiniteRetries)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  NearDepthReplayAccess::Automatic(*node);
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::DelayedCamera(*node, true);
  Eigen::Vector3d correction;
  testing::internal::CaptureStderr();
  const bool accepted = NearDepthReplayAccess::Correction(*node, correction);
  const auto log = testing::internal::GetCapturedStderr();
  EXPECT_FALSE(accepted);
  EXPECT_NE(log.find("attempt=3"), std::string::npos);
  EXPECT_NE(log.find("NEAR_RGB_EXACT_TF_FAILED"), std::string::npos);
  EXPECT_NE(log.find("error="), std::string::npos);
  EXPECT_EQ(log.find("NEAR_RGB_EXACT_TF_RECOVERED"), std::string::npos);
}

TEST_F(NearDepthExecutor, FeedbackAgingDuringExactTfWaitStillBlocksCorrection)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  NearDepthReplayAccess::Automatic(*node);
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::AgeFeedback(*node, .4);
  const auto t = NearDepthReplayAccess::DelayedCamera(*node);
  std::thread arrival([this, t]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(330));
    NearDepthReplayAccess::DeliverCamera(*node, t);
  });
  Eigen::Vector3d correction;
  const bool accepted = NearDepthReplayAccess::Correction(*node, correction);
  arrival.join();
  EXPECT_FALSE(accepted);
  EXPECT_FALSE(NearDepthReplayAccess::DepthFlag(*node));
}

TEST_F(NearDepthExecutor, ReducedVisualAttitudesPreserveTipAndKeepTurningTowardTarget)
{
  Eigen::Isometry3d current = Eigen::Isometry3d::Identity();
  current.translation() = Eigen::Vector3d(.35, -.12, .26);
  geometry_msgs::msg::PoseStamped target;
  target.header.frame_id = "base_link"; target.header.stamp = node->now();
  target.pose.position.x = .356; target.pose.position.y = -.116; target.pose.position.z = .255;
  const Eigen::Quaterniond desired(Eigen::AngleAxisd(.01745329252, Eigen::Vector3d::UnitY()));
  target.pose.orientation.x = desired.x(); target.pose.orientation.y = desired.y();
  target.pose.orientation.z = desired.z(); target.pose.orientation.w = desired.w();
  const Eigen::Vector3d local_tip(0, 0, .1358);
  const Eigen::Vector3d tip = Eigen::Vector3d(.356, -.116, .255) + desired * local_tip;
  for (double fraction : {.75, .50, .25}) {
    const auto p = NearDepthReplayAccess::ReducedAttitude(target, current, fraction);
    const Eigen::Quaterniond q(p.pose.orientation.w, p.pose.orientation.x,
      p.pose.orientation.y, p.pose.orientation.z);
    const Eigen::Vector3d point(p.pose.position.x, p.pose.position.y, p.pose.position.z);
    EXPECT_LT((point + q * local_tip - tip).norm(), 1e-12);
    EXPECT_NEAR(Eigen::Quaterniond(current.rotation()).angularDistance(q),
      fraction * .01745329252, 1e-12);
    EXPECT_GT(Eigen::Quaterniond(current.rotation()).angularDistance(q), 0);
    EXPECT_EQ(p.header.frame_id, target.header.frame_id);
    EXPECT_EQ(p.header.stamp, target.header.stamp);
  }
}

TEST_F(NearDepthExecutor, ReducedVisualAttitudeRejectsZeroFractionAndInvalidQuaternion)
{
  geometry_msgs::msg::PoseStamped p;
  p.pose.orientation.w = 1;
  const auto current = Eigen::Isometry3d::Identity();
  EXPECT_THROW(NearDepthReplayAccess::ReducedAttitude(p, current, 0), std::invalid_argument);
  EXPECT_THROW(NearDepthReplayAccess::ReducedAttitude(p, current, 1), std::invalid_argument);
  EXPECT_THROW(NearDepthReplayAccess::ReducedAttitude(p, current, -1.01), std::invalid_argument);
  p.pose.orientation.w = 0;
  EXPECT_THROW(NearDepthReplayAccess::ReducedAttitude(p, current, .5), std::invalid_argument);
}

TEST_F(NearDepthExecutor, ReverseVisualAttitudesPreserveTipAndStayWithinRequestedAngularStep)
{
  Eigen::Isometry3d current = Eigen::Isometry3d::Identity();
  const Eigen::Quaterniond start(Eigen::AngleAxisd(.6, Eigen::Vector3d::UnitX()));
  current.linear() = start.toRotationMatrix();
  current.translation() = Eigen::Vector3d(.35, -.12, .26);
  geometry_msgs::msg::PoseStamped target;
  target.header.frame_id = "base_link"; target.header.stamp = node->now();
  const Eigen::Vector3d origin(.356, -.116, .255), local_tip(0, 0, .1358);
  const Eigen::Quaterniond desired = start * Eigen::Quaterniond(
    Eigen::AngleAxisd(.01745329252, Eigen::Vector3d::UnitY()));
  target.pose.position.x = origin.x(); target.pose.position.y = origin.y();
  target.pose.position.z = origin.z();
  target.pose.orientation.x = desired.x(); target.pose.orientation.y = desired.y();
  target.pose.orientation.z = desired.z(); target.pose.orientation.w = desired.w();
  for (double fraction : {-.25, -.50, -.75, -1.0}) {
    const auto p = NearDepthReplayAccess::ReducedAttitude(target, current, fraction);
    const Eigen::Quaterniond q(p.pose.orientation.w, p.pose.orientation.x,
      p.pose.orientation.y, p.pose.orientation.z);
    const Eigen::Vector3d position(p.pose.position.x, p.pose.position.y, p.pose.position.z);
    EXPECT_LT((position + q * local_tip - origin - desired * local_tip).norm(), 1e-12);
    EXPECT_NEAR(start.angularDistance(q), -fraction * .01745329252, 1e-12);
    EXPECT_LE(start.angularDistance(q), .01745329252 + 1e-12);
    EXPECT_LT((start.conjugate() * q).vec().dot(Eigen::Vector3d::UnitY()), 0);
    EXPECT_EQ(p.header.frame_id, target.header.frame_id);
    EXPECT_EQ(p.header.stamp, target.header.stamp);
  }
}

TEST_F(NearDepthExecutor, LocalVisualAttitudesPreserveRequestedTipAndRotateInToolAxes)
{
  geometry_msgs::msg::PoseStamped target;
  target.header.frame_id = "base_link"; target.header.stamp = node->now();
  target.pose.position.x = .319855060228; target.pose.position.y = -.045030765375;
  target.pose.position.z = .193140246351;
  target.pose.orientation.x = .155607547437; target.pose.orientation.y = .918469992250;
  target.pose.orientation.z = -.066800372132; target.pose.orientation.w = .357402958578;
  const Eigen::Quaterniond desired = Eigen::Quaterniond(target.pose.orientation.w,
    target.pose.orientation.x, target.pose.orientation.y, target.pose.orientation.z).normalized();
  const Eigen::Vector3d origin(target.pose.position.x, target.pose.position.y, target.pose.position.z);
  const Eigen::Vector3d local_tip(0, 0, .1358);
  for (const Eigen::Vector3d axis : {Eigen::Vector3d(1, 0, 0), Eigen::Vector3d(0, 1, 0)}) {
    for (const double degrees : {-2., 2., -5., 5.}) {
      const double angle = degrees * std::acos(-1.) / 180.;
      const auto p = NearDepthReplayAccess::LocalAttitude(target, axis, angle);
      const Eigen::Quaterniond q(p.pose.orientation.w, p.pose.orientation.x,
        p.pose.orientation.y, p.pose.orientation.z);
      const Eigen::Vector3d point(p.pose.position.x, p.pose.position.y, p.pose.position.z);
      EXPECT_LT((point + q * local_tip - origin - desired * local_tip).norm(), 1e-12);
      const Eigen::Quaterniond expected = desired * Eigen::Quaterniond(Eigen::AngleAxisd(angle, axis));
      EXPECT_LT(q.angularDistance(expected), 1e-12);
      EXPECT_NEAR(desired.angularDistance(q), std::abs(angle), 1e-12);
      EXPECT_EQ(p.header, target.header);
    }
  }
}

TEST_F(NearDepthExecutor, LocalVisualAttitudeRejectsInvalidGeometry)
{
  geometry_msgs::msg::PoseStamped p; p.pose.orientation.w = 1;
  const Eigen::Vector3d axis(1, 0, 0);
  const double nan = std::numeric_limits<double>::quiet_NaN();
  EXPECT_THROW(NearDepthReplayAccess::LocalAttitude(p, axis, nan), std::invalid_argument);
  EXPECT_THROW(NearDepthReplayAccess::LocalAttitude(p, Eigen::Vector3d::Zero(), .03), std::invalid_argument);
  EXPECT_THROW(NearDepthReplayAccess::LocalAttitude(p, Eigen::Vector3d(nan, 0, 0), .03), std::invalid_argument);
  EXPECT_THROW(NearDepthReplayAccess::LocalAttitude(p, axis, .03, 0), std::invalid_argument);
  p.pose.position.z = nan;
  EXPECT_THROW(NearDepthReplayAccess::LocalAttitude(p, axis, .03), std::invalid_argument);
  p.pose.position.z = 0; p.pose.orientation.w = 0;
  EXPECT_THROW(NearDepthReplayAccess::LocalAttitude(p, axis, .03), std::invalid_argument);
}

TEST_F(NearDepthExecutor, ReducedAttitudeRetryIsOnlyAutomaticApproachPlanning)
{
  EXPECT_FALSE(NearDepthReplayAccess::RetryAttitude(*node, "AUTOMATIC_RGB_STEP_107", true));
  NearDepthReplayAccess::Automatic(*node);
  EXPECT_TRUE(NearDepthReplayAccess::RetryAttitude(*node, "AUTOMATIC_RGB_STEP_107", true));
  EXPECT_FALSE(NearDepthReplayAccess::RetryAttitude(*node, "AUTOMATIC_RGB_STEP_107", false));
  EXPECT_FALSE(NearDepthReplayAccess::RetryAttitude(*node, "VISUAL_PREVIEW", true));
  EXPECT_FALSE(NearDepthReplayAccess::RetryAttitude(*node, "TARGET_DIRECTED_DESCENT", true));
}

TEST_F(NearDepthExecutor, CompletedReachableAttitudeAdvancesAtOriginalNominalTip)
{
  namespace gg = brain_robot_pick_place::grasp_geometry;
  const gg::DirectedPose nominal{{.3, -.1, .2}, {0, std::sin(.3/2), 0, std::cos(.3/2)}};
  const auto tip = gg::Tip(nominal.origin, gg::Rotate(nominal.orientation, {0, 0, 1}), .1358);
  gg::DirectedPose completed{{tip[0], tip[1], tip[2]-.1358}, {0, 0, 0, 1}};
  auto measured = completed;
  measured.origin[0] += .0008;  // Actual stuck-step feedback was within 0.5--0.8 mm.
  EXPECT_FALSE(NearDepthReplayAccess::WaypointReached(measured, nominal));
  EXPECT_TRUE(NearDepthReplayAccess::WaypointReached(measured, nominal, &completed));
}

TEST_F(NearDepthExecutor, ReachableAttitudeCannotSkipAnUnreachedTipOrChangedCorrection)
{
  namespace gg = brain_robot_pick_place::grasp_geometry;
  gg::DirectedPose nominal{{.3, -.1, .2}, {0, 0, 0, 1}};
  const auto completed = nominal;
  auto measured = completed; measured.origin[2] += .0101;
  EXPECT_FALSE(NearDepthReplayAccess::WaypointReached(measured, nominal, &completed));
  measured = completed; nominal.origin[0] += .02;
  EXPECT_FALSE(NearDepthReplayAccess::WaypointReached(measured, nominal, &completed));
}

TEST_F(NearDepthExecutor, ReachableAttitudeStillRequiresActualOrientationArrival)
{
  namespace gg = brain_robot_pick_place::grasp_geometry;
  const gg::DirectedPose completed{{.3, -.1, .2}, {0, 0, 0, 1}};
  auto measured = completed;
  measured.orientation = {0, std::sin(.13/2), 0, std::cos(.13/2)};
  const auto axis = gg::Rotate(measured.orientation, {0, 0, 1});
  const auto tip = gg::Tip(completed.origin, {0, 0, 1}, .1358);
  for (int i = 0; i < 3; ++i) {measured.origin[i] = tip[i] - axis[i]*.1358;}
  EXPECT_FALSE(NearDepthReplayAccess::WaypointReached(measured, completed, &completed));
}

TEST_F(NearDepthExecutor, WithoutCompletedCandidateOriginalOrientationRuleRemains)
{
  namespace gg = brain_robot_pick_place::grasp_geometry;
  const gg::DirectedPose nominal{{.3, -.1, .2}, {0, 0, 0, 1}};
  EXPECT_TRUE(NearDepthReplayAccess::WaypointReached(nominal, nominal));
  auto measured = nominal; measured.origin[0] += .011;
  EXPECT_FALSE(NearDepthReplayAccess::WaypointReached(measured, nominal));
}

TEST_F(NearDepthExecutor, TranslationPrefixesKeepTurnAndReduceTipNotWristTravel)
{
  Eigen::Isometry3d current = Eigen::Isometry3d::Identity();
  current.translation() = Eigen::Vector3d(.3, -.1, .2);
  const Eigen::Vector3d local_tip(0, 0, .1358);
  const Eigen::Vector3d full_delta(.003, -.002, -.004952405934);
  const Eigen::Quaterniond q(Eigen::AngleAxisd(.01745329252, Eigen::Vector3d::UnitY()));
  const Eigen::Vector3d origin = current * local_tip + full_delta - q * local_tip;
  geometry_msgs::msg::PoseStamped target;
  target.header.frame_id = "base_link"; target.header.stamp.sec = 123;
  target.pose.position.x = origin.x(); target.pose.position.y = origin.y(); target.pose.position.z = origin.z();
  target.pose.orientation.x = q.x(); target.pose.orientation.y = q.y();
  target.pose.orientation.z = q.z(); target.pose.orientation.w = q.w();
  for (const double fraction : {.5, .25}) {
    const auto p = NearDepthReplayAccess::TranslationPrefix(target, current, fraction);
    const Eigen::Vector3d prefix_tip = Eigen::Vector3d(p.pose.position.x, p.pose.position.y,
      p.pose.position.z) + q * local_tip;
    EXPECT_LT((prefix_tip - current * local_tip - fraction * full_delta).norm(), 1e-12);
    EXPECT_EQ(p.pose.orientation, target.pose.orientation);
    EXPECT_EQ(p.header, target.header);
  }
}

TEST_F(NearDepthExecutor, TranslationPrefixRejectsZeroOrExpandedMovementAndInvalidPose)
{
  geometry_msgs::msg::PoseStamped target; target.pose.orientation.w = 1;
  const Eigen::Isometry3d current = Eigen::Isometry3d::Identity();
  for (const double fraction : {0., -1., 1., 2., std::numeric_limits<double>::quiet_NaN()}) {
    EXPECT_THROW(NearDepthReplayAccess::TranslationPrefix(target, current, fraction), std::invalid_argument);
  }
  target.pose.orientation.w = 0;
  EXPECT_THROW(NearDepthReplayAccess::TranslationPrefix(target, current, .5), std::invalid_argument);
}

TEST_F(NearDepthExecutor, TranslationRetryOnlyUsesFrozenAutomaticTerminalSegments)
{
  NearDepthReplayAccess::Automatic(*node);
  EXPECT_FALSE(NearDepthReplayAccess::RetryTranslation(*node, "AUTOMATIC_RGB_STEP_49", true));
  NearDepthReplayAccess::FrozenApproach(*node);
  EXPECT_TRUE(NearDepthReplayAccess::RetryTranslation(*node, "AUTOMATIC_RGB_STEP_49", true));
  EXPECT_FALSE(NearDepthReplayAccess::RetryTranslation(*node, "AUTOMATIC_RGB_STEP_49", false));
  EXPECT_FALSE(NearDepthReplayAccess::RetryTranslation(*node, "VISUAL_PREVIEW", true));
  EXPECT_FALSE(NearDepthReplayAccess::RetryTranslation(*node, "TARGET_DIRECTED_DESCENT", true));
  NearDepthReplayAccess::Coarse(*node);
  EXPECT_FALSE(NearDepthReplayAccess::RetryTranslation(*node, "AUTOMATIC_RGB_STEP_COARSE_0", true));
}

TEST_F(NearDepthExecutor, JointTravelReplansAfterOnlyTheAlreadyCheckedMovingPrefix)
{
  NearDepthReplayAccess::Automatic(*node);
  trajectory_msgs::msg::JointTrajectory trajectory;
  trajectory.joint_names = {"joint1"};
  for (double angle : {0., .04, .081, .12}) {
    trajectory_msgs::msg::JointTrajectoryPoint p; p.positions = {angle};
    p.time_from_start.sec = trajectory.points.size(); trajectory.points.push_back(p);
  }
  const auto original = trajectory;
  ASSERT_TRUE(NearDepthReplayAccess::ClipJointPrefix(*node, trajectory, 2));
  ASSERT_EQ(trajectory.points.size(), 2u);
  EXPECT_EQ(trajectory.joint_names, original.joint_names);
  EXPECT_EQ(trajectory.points[0], original.points[0]);
  EXPECT_EQ(trajectory.points[1], original.points[1]);
  EXPECT_LE(std::abs(trajectory.points.back().positions[0]), .08);
}

TEST_F(NearDepthExecutor, JointTravelCannotClipPreviewOrAnInsufficientCheckedPrefix)
{
  NearDepthReplayAccess::Automatic(*node);
  trajectory_msgs::msg::JointTrajectory trajectory;
  trajectory.joint_names = {"joint1"}; trajectory.points.resize(4);
  const auto original = trajectory;
  EXPECT_FALSE(NearDepthReplayAccess::ClipJointPrefix(*node, trajectory, 2, false));
  EXPECT_FALSE(NearDepthReplayAccess::ClipJointPrefix(*node, trajectory, 1));
  EXPECT_FALSE(NearDepthReplayAccess::ClipJointPrefix(*node, trajectory, 4));
  EXPECT_FALSE(NearDepthReplayAccess::ClipJointPrefix(*node, trajectory, 5));
  EXPECT_EQ(trajectory, original);
}

TEST_F(NearDepthExecutor, CoarseDepthRefreshesSameIdentityDespiteLongRangeModelBias)
{
  NearDepthReplayAccess::Automatic(*node); NearDepthReplayAccess::Coarse(*node);
  NearDepthReplayAccess::MeasurementZ(*node, .22);
  geometry_msgs::msg::PointStamped reference; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, reference));
  EXPECT_FALSE(predicted);
  EXPECT_DOUBLE_EQ(reference.point.z, .22);
  EXPECT_DOUBLE_EQ(NearDepthReplayAccess::Lock(*node).point.z, .22);
  EXPECT_DOUBLE_EQ(NearDepthReplayAccess::Seed(*node).color_z, .22);
}

TEST_F(NearDepthExecutor, CoarseDepthCannotAdvanceWithoutSameFrameDepthOrContinuousIdentity)
{
  NearDepthReplayAccess::Automatic(*node); NearDepthReplayAccess::Coarse(*node);
  geometry_msgs::msg::PointStamped reference; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, reference));
  const auto locked = NearDepthReplayAccess::Lock(*node);
  NearDepthReplayAccess::Inputs(*node, false);
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node, predicted, reference));
  NearDepthReplayAccess::Inputs(*node, true); NearDepthReplayAccess::WrongDepthStamp(*node);
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node, predicted, reference));
  NearDepthReplayAccess::Inputs(*node, true); NearDepthReplayAccess::ShiftColourBox(*node, .3f);
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node, predicted, reference));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), locked);
}

TEST_F(NearDepthExecutor, TerminalCommitOnceIgnoresLaterDepthWithoutChangingTheLock)
{
  NearDepthReplayAccess::Automatic(*node); NearDepthReplayAccess::Coarse(*node);
  geometry_msgs::msg::PointStamped reference; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, reference));
  ASSERT_TRUE(NearDepthReplayAccess::TerminalCommit(*node));
  const auto locked = NearDepthReplayAccess::Lock(*node);
  const auto seed = NearDepthReplayAccess::SeedStamp(*node);
  NearDepthReplayAccess::Inputs(*node, true); NearDepthReplayAccess::MeasurementZ(*node, .35);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, reference));
  EXPECT_TRUE(predicted);  // The control point is frozen, not a new depth claim.
  EXPECT_EQ(reference, locked);
  EXPECT_TRUE(NearDepthReplayAccess::DepthFlag(*node));
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), seed);
  EXPECT_FALSE(NearDepthReplayAccess::TerminalCommit(*node));
}

TEST_F(NearDepthExecutor, CoarseMotionKeepsStepPointAndAllowsAsynchronousDepth)
{
  NearDepthReplayAccess::Automatic(*node); NearDepthReplayAccess::Coarse(*node);
  geometry_msgs::msg::PointStamped reference; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, reference));
  const auto locked = NearDepthReplayAccess::Lock(*node);
  NearDepthReplayAccess::CoarseMotion(*node);
  NearDepthReplayAccess::Inputs(*node, false);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, reference));
  EXPECT_TRUE(predicted); EXPECT_EQ(NearDepthReplayAccess::Lock(*node), locked);
  NearDepthReplayAccess::Inputs(*node, true); NearDepthReplayAccess::MeasurementZ(*node, .14);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, reference));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), locked);
}

TEST_F(NearDepthExecutor, FreshCoarseDepthRefreshesOnlyItsOwnStepPredictionAllowance)
{
  NearDepthReplayAccess::Automatic(*node); NearDepthReplayAccess::Coarse(*node);
  NearDepthReplayAccess::OldSeed(*node, 31);
  NearDepthReplayAccess::Travel(*node, .04);
  geometry_msgs::msg::PointStamped reference; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, reference));
  EXPECT_DOUBLE_EQ(NearDepthReplayAccess::Travel(*node), 0);
  EXPECT_EQ(NearDepthReplayAccess::SeedImageStamp(*node),
    rclcpp::Time(NearDepthReplayAccess::ImageStamp(*node)).nanoseconds());
  NearDepthReplayAccess::CoarseMotion(*node);
  NearDepthReplayAccess::Inputs(*node, false);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, reference));
  EXPECT_TRUE(predicted);
}

TEST_F(NearDepthExecutor, FrozenTerminalUsesRGBWithoutDepthButStillRequiresActualFeedback)
{
  NearDepthReplayAccess::Automatic(*node); NearDepthReplayAccess::Coarse(*node);
  geometry_msgs::msg::PointStamped reference; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, reference));
  ASSERT_TRUE(NearDepthReplayAccess::TerminalCommit(*node));
  NearDepthReplayAccess::Inputs(*node, false);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, reference));
  EXPECT_TRUE(predicted); EXPECT_FALSE(NearDepthReplayAccess::DepthFlag(*node));
  NearDepthReplayAccess::MissingAxis(*node);
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node, predicted, reference));
}

TEST_F(NearDepthExecutor, TerminalCommitRejectsWrongFrameOrOutsideTheStagingRange)
{
  NearDepthReplayAccess::Automatic(*node); NearDepthReplayAccess::Coarse(*node);
  EXPECT_FALSE(NearDepthReplayAccess::TerminalCommit(*node, .25));
  EXPECT_FALSE(NearDepthReplayAccess::TerminalCommit(*node, .1238, "other_reference"));
}

TEST_F(NearDepthExecutor, AtomicQualityRejectsAdjacentFrameBoolAndKeepsLastWorldModel)
{
  NearDepthReplayAccess::ReliableHistory(*node);
  const auto locked = NearDepthReplayAccess::Lock(*node);
  const auto seed = NearDepthReplayAccess::SeedStamp(*node);
  NearDepthReplayAccess::Inputs(*node, true);  // Stale Bool/raw may still claim validity.
  NearDepthReplayAccess::AtomicObservation(*node, false, .255, .04, .03);
  bool predicted = false; geometry_msgs::msg::PointStamped p;
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node, predicted, p));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), locked);
  ASSERT_TRUE(NearDepthReplayAccess::QualityFreeze(*node));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), locked);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), seed);  // Never turn old depth into fresh depth.
  EXPECT_TRUE(NearDepthReplayAccess::DepthFlag(*node));
}

TEST_F(NearDepthExecutor, QualifiedButShrunkenDepthStripCannotReplaceTarget)
{
  NearDepthReplayAccess::ReliableHistory(*node);
  const auto locked = NearDepthReplayAccess::Lock(*node);
  NearDepthReplayAccess::Inputs(*node, true);
  NearDepthReplayAccess::AtomicObservation(*node, true, .255, .04, .03);
  bool predicted = false; geometry_msgs::msg::PointStamped p;
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node, predicted, p));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), locked);
  ASSERT_TRUE(NearDepthReplayAccess::QualityFreeze(*node));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), locked);
}

TEST_F(NearDepthExecutor, QualityFreezeCompensatesCameraMotionAndDoesNotRequireTwentyCm)
{
  NearDepthReplayAccess::ReliableHistory(*node, .3);
  const auto locked = NearDepthReplayAccess::Lock(*node);
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::AtomicObservation(*node, false, .33, .02, .03);
  NearDepthReplayAccess::ShiftCameraZ(*node, .005);
  ASSERT_TRUE(NearDepthReplayAccess::QualityFreeze(*node));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), locked);
  EXPECT_NEAR(NearDepthReplayAccess::Travel(*node), .005, 1e-9);
  bool predicted = false; geometry_msgs::msg::PointStamped p;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  EXPECT_TRUE(predicted); EXPECT_EQ(p, locked);
}

TEST_F(NearDepthExecutor, QualityFreezeStillNeedsLiveSameObjectAndActualSixAxisFeedback)
{
  NearDepthReplayAccess::ReliableHistory(*node);
  const auto locked = NearDepthReplayAccess::Lock(*node);
  NearDepthReplayAccess::Inputs(*node, false); NearDepthReplayAccess::LostRGB(*node);
  EXPECT_FALSE(NearDepthReplayAccess::QualityFreeze(*node));
  NearDepthReplayAccess::Inputs(*node, false); NearDepthReplayAccess::MissingAxis(*node);
  EXPECT_FALSE(NearDepthReplayAccess::QualityFreeze(*node));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), locked);
}

TEST_F(NearDepthExecutor, MissingAtomicObservationCannotUseRawBoolToBuildReliableHistory)
{
  NearDepthReplayAccess::QualityStage(*node);
  bool predicted = false; geometry_msgs::msg::PointStamped p;
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node, predicted, p));
  EXPECT_EQ(NearDepthReplayAccess::QualityHistorySize(*node), 0u);
  EXPECT_FALSE(NearDepthReplayAccess::QualityFreeze(*node));
}

TEST_F(NearDepthExecutor, ChangingSilhouetteCentreDoesNotRelockOrStopSurfacePointInsideCube)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  const auto locked = NearDepthReplayAccess::Lock(*node);
  const auto seed_stamp = NearDepthReplayAccess::SeedStamp(*node);
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::ShiftColourBox(*node, .05f);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  EXPECT_TRUE(predicted);
  EXPECT_EQ(p.header.stamp, locked.header.stamp);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), seed_stamp);
  NearDepthReplayAccess::ShiftColourBox(*node, .2f);
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node, predicted, p));
}

TEST_F(NearDepthExecutor, DepthRecoveryDoesNotReplaceTargetOrRefreshSeed)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  const auto locked = NearDepthReplayAccess::Lock(*node);
  const auto seed_stamp = NearDepthReplayAccess::SeedStamp(*node);
  const auto seed = NearDepthReplayAccess::Seed(*node);
  NearDepthReplayAccess::Travel(*node, .012);
  NearDepthReplayAccess::Inputs(*node, false);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  ASSERT_TRUE(predicted);
  NearDepthReplayAccess::Inputs(*node, true);
  NearDepthReplayAccess::MoveObservation(*node, .001);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  EXPECT_FALSE(predicted);
  EXPECT_DOUBLE_EQ(p.point.x, locked.point.x);
  EXPECT_EQ(p.header.stamp, locked.header.stamp);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), seed_stamp);
  EXPECT_DOUBLE_EQ(NearDepthReplayAccess::Seed(*node).color_z, seed.color_z);
  EXPECT_DOUBLE_EQ(NearDepthReplayAccess::Travel(*node), .012);
}

TEST_F(NearDepthExecutor, FreshDepthCannotBypassLockedIdentityAtClosure)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  NearDepthReplayAccess::Inputs(*node, true);
  NearDepthReplayAccess::MoveObservation(*node, .06);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
}

TEST_F(NearDepthExecutor, ProgramComputesRgbCorrectionWhenCurrentDepthIsMissing)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  const auto locked = NearDepthReplayAccess::Lock(*node);
  NearDepthReplayAccess::Inputs(*node, false);
  Eigen::Vector3d correction;
  ASSERT_TRUE(NearDepthReplayAccess::Correction(*node, correction));
  EXPECT_TRUE(correction.allFinite());
  EXPECT_NEAR(correction.z(), 0, 1e-12);
  EXPECT_FALSE(NearDepthReplayAccess::DepthFlag(*node));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node).header.stamp, locked.header.stamp);
}

TEST_F(NearDepthExecutor, ProjectionOutsideSilhouetteCanActuallyProduceBoundedCorrection)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  const auto locked = NearDepthReplayAccess::Lock(*node);
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::ShiftColourBox(*node, .12f);
  Eigen::Vector3d correction;
  ASSERT_TRUE(NearDepthReplayAccess::Correction(*node, correction));
  EXPECT_GT(correction.x(), .025);
  EXPECT_LT(correction.norm(), .04);
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node).header.stamp, locked.header.stamp);
}

TEST_F(NearDepthExecutor, LargeRgbCorrectionContinuesSameIdentityWithoutRelocking)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  const auto locked = NearDepthReplayAccess::Lock(*node);
  const auto seed_stamp = NearDepthReplayAccess::SeedStamp(*node);
  NearDepthReplayAccess::Automatic(*node);
  Eigen::Vector3d correction;
  for (float shift : {.10f, .20f}) {
    NearDepthReplayAccess::Inputs(*node, false);
    NearDepthReplayAccess::ShiftColourBox(*node, shift);
    ASSERT_TRUE(NearDepthReplayAccess::Correction(*node, correction));
  }
  EXPECT_GT(correction.norm(), .04);
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node).header.stamp, locked.header.stamp);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), seed_stamp);
  NearDepthReplayAccess::Inputs(*node, false);
  EXPECT_FALSE(NearDepthReplayAccess::Correction(*node, correction));  // Identity jump, not magnitude.
}

TEST_F(NearDepthExecutor, RecoveredDepthOutlierDoesNotAbortRgbApproachOrAuthorizeClose)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  const auto locked = NearDepthReplayAccess::Lock(*node);
  NearDepthReplayAccess::Automatic(*node);
  NearDepthReplayAccess::Inputs(*node, true);
  NearDepthReplayAccess::MoveObservation(*node, .06);
  Eigen::Vector3d correction;
  EXPECT_TRUE(NearDepthReplayAccess::Correction(*node, correction));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node).header.stamp, locked.header.stamp);
  EXPECT_TRUE(NearDepthReplayAccess::DepthFlag(*node));  // Do not falsify detector flags.
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
}

TEST_F(NearDepthExecutor, FrozenAutomaticCaptureReusesApproachAssociationButKeepsOriginalWorldPoint)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  const auto locked = NearDepthReplayAccess::Lock(*node);
  const auto seed_stamp = NearDepthReplayAccess::SeedStamp(*node);
  NearDepthReplayAccess::FrozenApproach(*node);
  Eigen::Vector3d correction;
  for (float shift : {.10f, .20f}) {
    NearDepthReplayAccess::Inputs(*node, false);
    NearDepthReplayAccess::ShiftColourBox(*node, shift);
    ASSERT_TRUE(NearDepthReplayAccess::Correction(*node, correction));
  }
  ASSERT_GT(correction.norm(), .04);
  NearDepthReplayAccess::SetCaptureReference(*node, .7, .5);
  NearDepthReplayAccess::AtomicObservation(*node, false, .1238, .5, .9, false);
  NearDepthReplayAccess::CaptureReferenceEvidence(*node, .7, .5, true);
  EXPECT_TRUE(NearDepthReplayAccess::Capture(*node));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node).header.stamp, locked.header.stamp);
  EXPECT_DOUBLE_EQ(NearDepthReplayAccess::Lock(*node).point.x, locked.point.x);
  EXPECT_DOUBLE_EQ(NearDepthReplayAccess::Lock(*node).point.z, locked.point.z);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), seed_stamp);
  // The compensated ray must NOT be substituted for the immutable capture
  // point. A genuine point outside the jaw midplane still fails geometry.
  NearDepthReplayAccess::ShiftJawX(*node, .04);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
  NearDepthReplayAccess::ShiftJawX(*node, 0);
  NearDepthReplayAccess::CaptureReferenceEvidence(*node, .7, .5, false);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
  NearDepthReplayAccess::CaptureReferenceEvidence(*node, .7, .5, true);
  NearDepthReplayAccess::Travel(*node, 1.0);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
}

TEST_F(NearDepthExecutor, FrozenAutomaticCaptureStillRejectsLiveIdentityJump)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  NearDepthReplayAccess::FrozenApproach(*node);
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::ShiftColourBox(*node, .30f);
  NearDepthReplayAccess::AtomicObservation(*node, false);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
}

TEST_F(NearDepthExecutor, PartialViewRecoversKnownIdentityButCannotAuthorizeClose)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::ReviewedAllowance(*node, .15);
  NearDepthReplayAccess::ShiftCameraY(*node, -.10);
  NearDepthReplayAccess::ColourBoxY(*node, .78f, .98f);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  const auto seed_stamp = NearDepthReplayAccess::SeedStamp(*node);
  NearDepthReplayAccess::ClippedRaw(*node);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  EXPECT_TRUE(predicted);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), seed_stamp);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
}

TEST_F(NearDepthExecutor, FrozenAutomaticCaptureAcceptsPartialCubeWithOriginalJawChecks)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::ReviewedAllowance(*node, .15);
  NearDepthReplayAccess::ShiftCameraY(*node, -.075);
  NearDepthReplayAccess::ColourBoxY(*node, .70f, .90f);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  const auto seed_stamp = NearDepthReplayAccess::SeedStamp(*node);
  NearDepthReplayAccess::FrozenApproach(*node);
  NearDepthReplayAccess::SetCaptureReference(*node, .5375, .825);
  NearDepthReplayAccess::ClippedCaptureFrame(*node);
  EXPECT_TRUE(NearDepthReplayAccess::Capture(*node));
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), seed_stamp);
  // Visible contour overlap is a range, not equality of the two centres.
  NearDepthReplayAccess::ClippedCaptureFrame(*node, false);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
  NearDepthReplayAccess::ClippedCaptureFrame(*node);
  NearDepthReplayAccess::BadOpening(*node);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
}

TEST_F(NearDepthExecutor, PartialCaptureStillRejectsStaleFeedbackAndUnseededIdentity)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  NearDepthReplayAccess::FrozenApproach(*node);
  NearDepthReplayAccess::ClippedCaptureFrame(*node);
  NearDepthReplayAccess::AgeFeedback(*node, 10);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::ClippedCaptureFrame(*node);
  NearDepthReplayAccess::NoSeed(*node);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
}

TEST_F(NearDepthExecutor, FrozenPartialViewWithinExistingAlignmentRangeNeedsNoExtraAim)
{
  NearDepthReplayAccess::FrozenApproach(*node);
  grasp_geometry::DirectedPose nominal{{0, 0, 0}, {0, 0, 0, 1}};
  Eigen::Isometry3d camera = Eigen::Isometry3d::Identity();
  const double y = (.81*200-100)/100*.2;
  EXPECT_FALSE(NearDepthReplayAccess::ViewGoal(*node, nominal, camera,
    {.4, .7, .6, 1}, {0, y, .2}, true, {.5, .81}));
  EXPECT_DOUBLE_EQ(nominal.origin[0], 0);
  EXPECT_DOUBLE_EQ(nominal.origin[1], 0);
  EXPECT_DOUBLE_EQ(nominal.origin[2], 0);
  EXPECT_DOUBLE_EQ(nominal.orientation[3], 1);
}

TEST_F(NearDepthExecutor, CheckedPathAllowanceCanExceed30mmButRemainsFinite)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  NearDepthReplayAccess::Travel(*node, .05);
  NearDepthReplayAccess::Inputs(*node, false);
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node, predicted, p));
  NearDepthReplayAccess::ReviewedAllowance(*node, .10);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  EXPECT_TRUE(predicted);
  NearDepthReplayAccess::Travel(*node, .131);
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node, predicted, p));
}

TEST_F(NearDepthExecutor, ActualLostRGBAndMissingAxisAreRejected)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::LostRGB(*node);
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node, predicted, p));
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::MissingAxis(*node);
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node, predicted, p));
}

TEST_F(NearDepthExecutor, ActualJawCheckSupportsBothModesButRejectsImpossibleOpening)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  NearDepthReplayAccess::AtomicObservation(*node);
  EXPECT_TRUE(NearDepthReplayAccess::Capture(*node));  // Fresh measured branch.
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::AtomicObservation(*node, false);
  EXPECT_TRUE(NearDepthReplayAccess::Capture(*node));  // Associated prediction branch.
  NearDepthReplayAccess::BadOpening(*node);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
}

TEST_F(NearDepthExecutor, FinalCenterIsNecessaryButDoesNotBlockIntermediateRgbObservation)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  NearDepthReplayAccess::AtomicObservation(*node, true, .1238, .5, .9, false);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
  NearDepthReplayAccess::AtomicObservation(*node, true, .1238, .5, .9, true);
  EXPECT_TRUE(NearDepthReplayAccess::Capture(*node));
  NearDepthReplayAccess::BadOpening(*node);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));  // Centre alone is not enough.
}

TEST_F(NearDepthExecutor, FinalCenterRequiresExactFrameRatherThanAnOlderTrueFlag)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  NearDepthReplayAccess::AtomicObservation(*node);
  NearDepthReplayAccess::Inputs(*node, false);  // New image, no matching centre record.
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
  NearDepthReplayAccess::Inputs(*node, false);  // The bounded wait expired the previous RGB frame.
  NearDepthReplayAccess::AtomicObservation(*node, false, .1238, .5, .9, true);
  EXPECT_TRUE(NearDepthReplayAccess::Capture(*node));  // RGB works without new depth.
}

TEST_F(NearDepthExecutor, SeparateFinalCaptureReferenceDoesNotRequireImageCentre)
{
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  NearDepthReplayAccess::SetCaptureReference(*node, .5375, .825);
  NearDepthReplayAccess::AtomicObservation(*node, true, .1238, .5, .9, false);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));  // Legacy centre flag cannot certify new point.
  NearDepthReplayAccess::CaptureReferenceEvidence(*node, .5375, .825, true);
  EXPECT_TRUE(NearDepthReplayAccess::Capture(*node));
  NearDepthReplayAccess::CaptureReferenceEvidence(*node, .5, .5, true);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));  // Producer/consumer mismatch rejected.
  NearDepthReplayAccess::CaptureReferenceEvidence(*node, .5375, .825, false);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
  NearDepthReplayAccess::CaptureReferenceEvidence(*node, .5375, .825, true);
  NearDepthReplayAccess::BadOpening(*node);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));  // Geometry/opening checks remain.
}

TEST_F(NearDepthExecutor, CenterInputRejectsMissingCalibrationWithoutNominalTipFallback)
{
  NearDepthReplayAccess::CenterInput(*node, false);
  EXPECT_FALSE(NearDepthReplayAccess::CenterForSurface(*node));
  EXPECT_TRUE(NearDepthReplayAccess::UnacceptedAnchorThrows(*node));
}

TEST_F(NearDepthExecutor, ExplicitModelReferenceUsesDistalLineMidpointNotInnerFaceCentroid)
{
  NearDepthReplayAccess::Reference(*node);
  ASSERT_TRUE(NearDepthReplayAccess::ReferenceReady(*node));
  EXPECT_FALSE(NearDepthReplayAccess::ReferenceApproved(*node));
  const auto anchor = NearDepthReplayAccess::ReferenceAnchor(*node);
  EXPECT_EQ(anchor, (grasp_geometry::Point{0, 0, .1358}));
  EXPECT_NE(anchor[2], .13058958057170778);
  for (double opening : {0., .025, .05, .1}) {
    const grasp_geometry::Point left{0, -opening/2, .1358}, right{0, opening/2, .1358};
    for (int i = 0; i < 3; ++i) {EXPECT_DOUBLE_EQ((left[i]+right[i])/2, anchor[i]);}
  }
}

TEST_F(NearDepthExecutor, ExplicitTipReferencePlansTipMidpointToCubeCenterWithoutInsertion)
{
  namespace gg = brain_robot_pick_place::grasp_geometry;
  NearDepthReplayAccess::Reference(*node);
  const auto anchor = NearDepthReplayAccess::ReferenceAnchor(*node);
  for (const gg::Point center : {gg::Point{.32, -.04, .065}, {.24, .07, .12}}) {
    const auto path = gg::CenterDirectedApproach({.1, -.1, .4}, {0, 0, 0, 1},
      center, anchor, .035, .005, .5);
    ASSERT_FALSE(path.descent.empty());
    const auto & end = path.descent.back();
    const auto reached = gg::ReferencePoint(end, anchor);
    const auto offset = gg::Rotate(end.orientation, anchor);
    for (int i = 0; i < 3; ++i) {
      EXPECT_NEAR(reached[i], center[i], 1e-12);
      EXPECT_NEAR(end.origin[i], center[i]-offset[i], 1e-12);
    }
  }
}

TEST_F(NearDepthExecutor, ExplicitTipReferenceRejectsAmbiguousOrInvalidModelInputs)
{
  const std::string mode = "model_fingertip_midpoint_experiment";
  const std::string id = "MODEL_FINGERTIP_MIDPOINT_NOT_CALIBRATED";
  const auto rejected = [&]() {
      EXPECT_FALSE(NearDepthReplayAccess::ReferenceReady(*node));
      EXPECT_TRUE(NearDepthReplayAccess::UnacceptedAnchorThrows(*node));
    };
  NearDepthReplayAccess::Reference(*node, mode, id, true); rejected();
  NearDepthReplayAccess::Reference(*node, mode, id, false, {0, 0, .13058958057170778}); rejected();
  NearDepthReplayAccess::Reference(*node, mode, ""); rejected();
  NearDepthReplayAccess::Reference(*node, mode, "CALIBRATED_REFERENCE"); rejected();
  NearDepthReplayAccess::Reference(*node, "calibrated", id); rejected();
  NearDepthReplayAccess::Reference(*node, "typo", id, true, {0, 0, .1358}); rejected();
  NearDepthReplayAccess::Reference(*node, mode, id, false, {}, .1358, "link8"); rejected();
  for (double tip : {0., -.1358, double(NAN), double(INFINITY)}) {
    NearDepthReplayAccess::Reference(*node, mode, id, false, {}, tip); rejected();
  }
}

TEST_F(NearDepthExecutor, OriginalMoveItLink6AndItsIdentityFixedGripperBaseUseTheSameAnchor)
{
  NearDepthReplayAccess::Reference(*node);
  const auto gripper_anchor = NearDepthReplayAccess::ReferenceAnchor(*node);
  NearDepthReplayAccess::Reference(*node, "model_fingertip_midpoint_experiment",
    "MODEL_FINGERTIP_MIDPOINT_NOT_CALIBRATED", false, {}, .1358, "link6");
  ASSERT_TRUE(NearDepthReplayAccess::ReferenceReady(*node));
  EXPECT_EQ(NearDepthReplayAccess::ReferenceAnchor(*node), gripper_anchor);
}

TEST_F(NearDepthExecutor, ExplicitTipReferenceStillRequiresExactCenterProvenance)
{
  NearDepthReplayAccess::CenterInput(*node, false);
  NearDepthReplayAccess::Reference(*node);
  ASSERT_TRUE(NearDepthReplayAccess::CenterForSurface(*node));
  NearDepthReplayAccess::CenterCacheStampMismatch(*node);
  EXPECT_FALSE(NearDepthReplayAccess::CenterForSurface(*node));
  NearDepthReplayAccess::CenterInput(*node, false); NearDepthReplayAccess::Reference(*node);
  NearDepthReplayAccess::CenterCacheWrongObject(*node);
  EXPECT_FALSE(NearDepthReplayAccess::CenterForSurface(*node));
  NearDepthReplayAccess::CenterInput(*node, false); NearDepthReplayAccess::Reference(*node);
  NearDepthReplayAccess::CenterCacheMissingTf(*node);
  EXPECT_FALSE(NearDepthReplayAccess::CenterForSurface(*node));
  NearDepthReplayAccess::CenterInput(*node, false); NearDepthReplayAccess::Reference(*node);
  NearDepthReplayAccess::CenterCacheStale(*node);
  EXPECT_FALSE(NearDepthReplayAccess::CenterForSurface(*node));
}

TEST_F(NearDepthExecutor, ExplicitTipReferenceFeedsOriginalFrozenCenterAndFeedbackCloseChecks)
{
  NearDepthReplayAccess::Automatic(*node); NearDepthReplayAccess::Coarse(*node);
  NearDepthReplayAccess::CenterInput(*node, false); NearDepthReplayAccess::Reference(*node);
  NearDepthReplayAccess::CenterAtReference(*node);
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  ASSERT_TRUE(NearDepthReplayAccess::TerminalCommit(*node));
  NearDepthReplayAccess::AtomicObservation(*node, true, .1238);
  const auto center = NearDepthReplayAccess::CenterLock(*node);
  EXPECT_DOUBLE_EQ(center.x, 0); EXPECT_DOUBLE_EQ(center.y, 0);
  EXPECT_DOUBLE_EQ(center.z, .1358);
  EXPECT_TRUE(NearDepthReplayAccess::Capture(*node));
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::AtomicObservation(*node, false, .1238);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  EXPECT_TRUE(predicted); EXPECT_EQ(NearDepthReplayAccess::CenterLock(*node), center);
  EXPECT_TRUE(NearDepthReplayAccess::Capture(*node));
  EXPECT_FALSE(NearDepthReplayAccess::TerminalCommit(*node));
  NearDepthReplayAccess::CenterTooFar(*node);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
}

TEST_F(NearDepthExecutor, ProjectedAnchorCoverageDoesNotUseLegacyFixedPixel)
{
  NearDepthReplayAccess::Reference(*node);
  NearDepthReplayAccess::SetCaptureReference(*node, .9, .9);
  EXPECT_TRUE(NearDepthReplayAccess::ProjectedCovered(*node));
  // The projected anchor is around (.5,.5), not the legacy (.9,.9).
  auto & mask = NearDepthReplayAccess::Mask(*node).first;
  for (int y = 95; y < 120; ++y) {
    for (int x = 95; x < 120; ++x) {mask->data[y*200+x] = 0;}
  }
  EXPECT_FALSE(NearDepthReplayAccess::ProjectedCovered(*node));  // Still inside bbox, outside contour.
}

TEST_F(NearDepthExecutor, ProjectedCoverageRejectsMissingAdjacentStaleOrWrongFrameMask)
{
  NearDepthReplayAccess::Reference(*node);
  NearDepthReplayAccess::MissingMask(*node);
  EXPECT_FALSE(NearDepthReplayAccess::ProjectedCovered(*node));
  NearDepthReplayAccess::Inputs(*node); NearDepthReplayAccess::AdjacentMask(*node);
  EXPECT_FALSE(NearDepthReplayAccess::ProjectedCovered(*node));
  NearDepthReplayAccess::Inputs(*node);
  NearDepthReplayAccess::Mask(*node).second -= std::chrono::seconds(2);
  EXPECT_FALSE(NearDepthReplayAccess::ProjectedCovered(*node));
  NearDepthReplayAccess::Inputs(*node);
  NearDepthReplayAccess::Mask(*node).first->header.frame_id = "other_camera";
  EXPECT_FALSE(NearDepthReplayAccess::ProjectedCovered(*node));
}

TEST_F(NearDepthExecutor, ProjectedCoverageRejectsInvalidCalibrationIdentityAndFeedback)
{
  NearDepthReplayAccess::Reference(*node);
  NearDepthReplayAccess::Mask(*node).first->data[20*200+20] = 255;
  EXPECT_FALSE(NearDepthReplayAccess::ProjectedCovered(*node));
  NearDepthReplayAccess::Inputs(*node); NearDepthReplayAccess::AgeFeedback(*node, 2);
  EXPECT_FALSE(NearDepthReplayAccess::ProjectedCovered(*node));
  NearDepthReplayAccess::Inputs(*node); NearDepthReplayAccess::BadProjection(*node);
  EXPECT_FALSE(NearDepthReplayAccess::ProjectedCovered(*node));
  NearDepthReplayAccess::Inputs(*node); NearDepthReplayAccess::BadProjection(*node, true);
  EXPECT_FALSE(NearDepthReplayAccess::ProjectedCovered(*node));
  NearDepthReplayAccess::Inputs(*node); NearDepthReplayAccess::Reference(*node, "unknown_mode");
  EXPECT_FALSE(NearDepthReplayAccess::ProjectedCovered(*node));
}

TEST_F(NearDepthExecutor, ProjectedColorSuccessStillRequiresOriginalThreeDimensionalCenterGate)
{
  NearDepthReplayAccess::Automatic(*node); NearDepthReplayAccess::Coarse(*node);
  NearDepthReplayAccess::CenterInput(*node, false); NearDepthReplayAccess::Reference(*node);
  NearDepthReplayAccess::CenterAtReference(*node);
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  ASSERT_TRUE(NearDepthReplayAccess::TerminalCommit(*node));
  NearDepthReplayAccess::AtomicObservation(*node, true, .1238);
  NearDepthReplayAccess::SetCaptureReference(*node, .9, .9);
  NearDepthReplayAccess::CaptureReferenceEvidence(*node, .9, .9, false);
  EXPECT_TRUE(NearDepthReplayAccess::Capture(*node));
  NearDepthReplayAccess::CenterTooFar(*node);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
}

TEST_F(NearDepthExecutor, ExplicitTipReferenceCannotBypassStaleFeedbackOrOpening)
{
  NearDepthReplayAccess::Automatic(*node); NearDepthReplayAccess::Coarse(*node);
  NearDepthReplayAccess::CenterInput(*node, false); NearDepthReplayAccess::Reference(*node);
  NearDepthReplayAccess::CenterAtReference(*node);
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  ASSERT_TRUE(NearDepthReplayAccess::TerminalCommit(*node));
  NearDepthReplayAccess::AtomicObservation(*node, true, .1238);
  ASSERT_TRUE(NearDepthReplayAccess::Capture(*node));
  NearDepthReplayAccess::BadOpening(*node);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::AtomicObservation(*node, false, .1238);
  ASSERT_TRUE(NearDepthReplayAccess::Capture(*node));
  NearDepthReplayAccess::AgeFeedback(*node, 2);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
}

TEST_F(NearDepthExecutor, ReferenceModeIsLoadedThroughROSParametersWithoutArmingHardware)
{
  auto options = rclcpp::NodeOptions().automatically_declare_parameters_from_overrides(true);
  options.parameter_overrides({{"simulation_only", false}, {"auto_execute", false},
    {"real_grasp_enabled", false}, {"geometric_center_grasp_enabled", true},
    {"grasp_capture_reference_mode", "model_fingertip_midpoint_experiment"},
    {"grasp_capture_reference_approved", false},
    {"grasp_capture_reference_id", "MODEL_FINGERTIP_MIDPOINT_NOT_CALIBRATED"},
    {"end_effector_link", "gripper_base"}, {"gripper_tip_offset_m", .1358}});
  auto configured = std::make_shared<GraspLiftExecutor>(options);
  ASSERT_TRUE(NearDepthReplayAccess::ReferenceReady(*configured));
  EXPECT_FALSE(NearDepthReplayAccess::ReferenceApproved(*configured));
  EXPECT_EQ(NearDepthReplayAccess::ReferenceAnchor(*configured),
    (grasp_geometry::Point{0, 0, .1358}));
}

TEST_F(NearDepthExecutor, ActualAttitudeRetriesAndTranslationPrefixPreserveOffAxisCaptureReference)
{
  const grasp_geometry::Point reference{.019, -.011, .128};
  geometry_msgs::msg::PoseStamped target;
  target.pose.position.x = .1; target.pose.position.y = .2; target.pose.position.z = .3;
  target.pose.orientation.y = std::sin(.02); target.pose.orientation.w = std::cos(.02);
  const auto current = Eigen::Isometry3d::Identity();
  const auto anchor = [&](const auto & p) {
      return grasp_geometry::ReferencePoint({{p.pose.position.x, p.pose.position.y, p.pose.position.z},
        {p.pose.orientation.x, p.pose.orientation.y, p.pose.orientation.z, p.pose.orientation.w}},
        reference);
    };
  const auto expected = anchor(target);
  for (const auto & p : {NearDepthReplayAccess::CenterReduced(target, current, reference),
      NearDepthReplayAccess::CenterLocal(target, reference)}) {
    const auto actual = anchor(p);
    for (int i = 0; i < 3; ++i) {EXPECT_NEAR(actual[i], expected[i], 1e-12);}
  }
  const auto prefix = anchor(NearDepthReplayAccess::CenterPrefix(target, current, reference));
  for (int i = 0; i < 3; ++i) {EXPECT_NEAR(prefix[i], (reference[i]+expected[i])*.5, 1e-12);}
}

TEST_F(NearDepthExecutor, CenterInputRequiresExactSameFrameSameObjectAndFreshReceipt)
{
  NearDepthReplayAccess::CenterInput(*node);
  ASSERT_TRUE(NearDepthReplayAccess::CenterForSurface(*node));
  NearDepthReplayAccess::CenterCacheStampMismatch(*node);
  EXPECT_FALSE(NearDepthReplayAccess::CenterForSurface(*node));
  NearDepthReplayAccess::CenterInput(*node);
  NearDepthReplayAccess::CenterCacheWrongObject(*node);
  EXPECT_FALSE(NearDepthReplayAccess::CenterForSurface(*node));
  NearDepthReplayAccess::CenterInput(*node);
  NearDepthReplayAccess::CenterCacheMissingTf(*node);
  EXPECT_FALSE(NearDepthReplayAccess::CenterForSurface(*node));
  NearDepthReplayAccess::CenterInput(*node);
  NearDepthReplayAccess::CenterCacheStale(*node);
  EXPECT_FALSE(NearDepthReplayAccess::CenterForSurface(*node));
}

TEST_F(NearDepthExecutor, PairWaitAcceptsDelayedCenterForPinnedImageWithoutFrameHop)
{
  NearDepthReplayAccess::PairMode(*node);
  const auto entry = NearDepthReplayAccess::TakePairCenter(*node);
  const auto future = std::async(std::launch::async, [&]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      NearDepthReplayAccess::AdvancePairBox(*node);
      NearDepthReplayAccess::DeliverPairCenter(*node, entry);
    });
  int64_t stamp = 0;
  EXPECT_TRUE(NearDepthReplayAccess::ObservePair(*node, stamp));
  EXPECT_EQ(stamp, entry.first);
  future.wait();
}

TEST_F(NearDepthExecutor, PairWaitAcceptsDelayedRgbdWhenCenterArrivesFirst)
{
  NearDepthReplayAccess::PairMode(*node);
  const auto entry = NearDepthReplayAccess::TakePairRgbd(*node);
  const auto future = std::async(std::launch::async, [&]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(30));
      NearDepthReplayAccess::DeliverPairRgbd(*node, entry);
    });
  int64_t stamp = 0;
  EXPECT_TRUE(NearDepthReplayAccess::ObservePair(*node, stamp));
  EXPECT_EQ(stamp, entry.first);
  future.wait();
}

TEST_F(NearDepthExecutor, PairWaitRejectsMissingCenterWithoutMutatingLockOrSeed)
{
  NearDepthReplayAccess::PairMode(*node, .06);
  NearDepthReplayAccess::TakePairCenter(*node);
  const auto locked = NearDepthReplayAccess::Lock(*node);
  const auto started = std::chrono::steady_clock::now();
  int64_t stamp = 0;
  EXPECT_FALSE(NearDepthReplayAccess::ObservePair(*node, stamp));
  const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
  EXPECT_GE(elapsed, .04); EXPECT_LT(elapsed, .14);
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), locked);
  EXPECT_FALSE(NearDepthReplayAccess::Seed(*node).valid);
}

TEST_F(NearDepthExecutor, PairWaitNeverBorrowsAdjacentCenterOrFollowsNewerBox)
{
  NearDepthReplayAccess::PairMode(*node, .06);
  const auto old = NearDepthReplayAccess::TakePairCenter(*node);
  auto adjacent = old;
  adjacent.first += 1000000;
  adjacent.second.first.source.header.stamp = rclcpp::Time(adjacent.first);
  NearDepthReplayAccess::DeliverPairCenter(*node, adjacent);
  const auto future = std::async(std::launch::async, [&]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      NearDepthReplayAccess::AdvancePairBox(*node);
    });
  int64_t stamp = 0;
  EXPECT_FALSE(NearDepthReplayAccess::ObservePair(*node, stamp));
  EXPECT_EQ(stamp, old.first);
  future.wait();
}

TEST_F(NearDepthExecutor, PairWaitUsesRemainingImageAgeNotANewTimeout)
{
  NearDepthReplayAccess::PairMode(*node);
  NearDepthReplayAccess::ExpirePairImage(*node);
  const auto entry = NearDepthReplayAccess::TakePairCenter(*node);
  const auto future = std::async(std::launch::async, [&]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      NearDepthReplayAccess::DeliverPairCenter(*node, entry);
    });
  int64_t stamp = 0;
  const auto started = std::chrono::steady_clock::now();
  EXPECT_FALSE(NearDepthReplayAccess::ObservePair(*node, stamp));
  EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count(), .08);
  future.wait();
}

TEST_F(NearDepthExecutor, PairWaitStopsWhenActualFeedbackExpires)
{
  NearDepthReplayAccess::PairMode(*node);
  NearDepthReplayAccess::TakePairCenter(*node);
  const auto future = std::async(std::launch::async, [&]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      NearDepthReplayAccess::StalePairFeedback(*node);
    });
  int64_t stamp = 0;
  const auto started = std::chrono::steady_clock::now();
  EXPECT_FALSE(NearDepthReplayAccess::ObservePair(*node, stamp));
  EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count(), .10);
  future.wait();
}

TEST_F(NearDepthExecutor, PairWaitHonorsCancellationWithoutMotion)
{
  NearDepthReplayAccess::PairMode(*node);
  NearDepthReplayAccess::TakePairCenter(*node);
  const auto future = std::async(std::launch::async, [&]() {
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
      NearDepthReplayAccess::CancelPair(*node);
    });
  int64_t stamp = 0;
  EXPECT_FALSE(NearDepthReplayAccess::ObservePair(*node, stamp));
  future.wait();
}

TEST_F(NearDepthExecutor, PairWaitRetainsSourceIdentityRejectionAfterPairing)
{
  NearDepthReplayAccess::PairMode(*node);
  NearDepthReplayAccess::CenterCacheWrongObject(*node);
  int64_t stamp = 0;
  EXPECT_FALSE(NearDepthReplayAccess::ObservePair(*node, stamp));
  EXPECT_EQ(NearDepthReplayAccess::CenterReason(*node), "CENTER_SOURCE_POINT_MISMATCH");
}

TEST_F(NearDepthExecutor, PairWaitRetainsCenterReceiptAgeRejection)
{
  NearDepthReplayAccess::PairMode(*node);
  NearDepthReplayAccess::CenterCacheStale(*node);
  int64_t stamp = 0;
  EXPECT_FALSE(NearDepthReplayAccess::ObservePair(*node, stamp));
  EXPECT_EQ(NearDepthReplayAccess::CenterReason(*node), "CENTER_RECEIPT_AGE");
}

TEST_F(NearDepthExecutor, PairWaitRetainsExactTfRejectionAndReportsItsBranch)
{
  NearDepthReplayAccess::PairMode(*node);
  NearDepthReplayAccess::CenterCacheMissingTf(*node);
  int64_t stamp = 0;
  EXPECT_FALSE(NearDepthReplayAccess::ObservePair(*node, stamp));
  EXPECT_EQ(NearDepthReplayAccess::CenterReason(*node).find("CENTER_EXACT_TF_UNAVAILABLE:"), 0u);
}

TEST_F(NearDepthExecutor, PairWaitRetainsExistingCaptureReferenceGate)
{
  NearDepthReplayAccess::PairMode(*node);
  NearDepthReplayAccess::Reference(*node, "unknown_mode");
  int64_t stamp = 0;
  EXPECT_FALSE(NearDepthReplayAccess::ObservePair(*node, stamp));
  EXPECT_EQ(NearDepthReplayAccess::CenterReason(*node), "CAPTURE_REFERENCE_NOT_READY");
}

TEST_F(NearDepthExecutor, CenterMotionWeakDepthKeepsItsAcceptedStepSnapshot)
{
  NearDepthReplayAccess::CenterHistory(*node);
  const auto lock = NearDepthReplayAccess::Lock(*node);
  const auto seed = NearDepthReplayAccess::SeedStamp(*node);
  NearDepthReplayAccess::CoarseMotion(*node);
  NearDepthReplayAccess::Inputs(*node);
  NearDepthReplayAccess::WeakQualifiedDepth(*node);
  NearDepthReplayAccess::ClearMeasurements(*node);
  bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::ObserveStage(*node, predicted));
  EXPECT_TRUE(predicted);
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), lock);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), seed);
  EXPECT_EQ(NearDepthReplayAccess::QualityHistorySize(*node), 3u);
  EXPECT_FALSE(NearDepthReplayAccess::HandoffRequested(*node));
  EXPECT_FALSE(NearDepthReplayAccess::Frozen(*node));
}

TEST_F(NearDepthExecutor, CenterMotionNeedsNeitherNewRgbdNorNewCenterButNextStepDoes)
{
  NearDepthReplayAccess::CenterHistory(*node);
  const auto lock = NearDepthReplayAccess::Lock(*node);
  NearDepthReplayAccess::CoarseMotion(*node);
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::ClearMeasurements(*node, true);
  bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::ObserveStage(*node, predicted));
  EXPECT_TRUE(predicted);
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), lock);
  NearDepthReplayAccess::CoarseMotion(*node, false);
  NearDepthReplayAccess::Inputs(*node);
  NearDepthReplayAccess::AtomicObservation(*node, true, lock.point.z);
  EXPECT_FALSE(NearDepthReplayAccess::ObserveStage(*node, predicted));
  EXPECT_FALSE(NearDepthReplayAccess::HandoffRequested(*node));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), lock);
}

TEST_F(NearDepthExecutor, CenterMotionDoesNotConsumeEvenQualifiedUnpairedNewDepth)
{
  NearDepthReplayAccess::CenterHistory(*node);
  const auto lock = NearDepthReplayAccess::Lock(*node);
  const auto seed = NearDepthReplayAccess::SeedStamp(*node);
  NearDepthReplayAccess::CoarseMotion(*node);
  NearDepthReplayAccess::Inputs(*node);
  NearDepthReplayAccess::AtomicObservation(*node, true, .14);
  NearDepthReplayAccess::ClearMeasurements(*node);
  bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::ObserveStage(*node, predicted));
  EXPECT_TRUE(predicted);
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), lock);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), seed);
}

TEST_F(NearDepthExecutor, CenterMotionStillRejectsIdentityLossAndMissingActualFeedback)
{
  NearDepthReplayAccess::CenterHistory(*node);
  NearDepthReplayAccess::CoarseMotion(*node);
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::ClearMeasurements(*node, true);
  bool predicted = false;
  NearDepthReplayAccess::ShiftColourBox(*node, .3f);
  EXPECT_FALSE(NearDepthReplayAccess::ObserveStage(*node, predicted));
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::MissingAxis(*node);
  EXPECT_FALSE(NearDepthReplayAccess::ObserveStage(*node, predicted));
}

TEST_F(NearDepthExecutor, CenterMotionStillRejectsStaleRgbAndMissingExactTf)
{
  NearDepthReplayAccess::CenterHistory(*node);
  NearDepthReplayAccess::CoarseMotion(*node);
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::ClearMeasurements(*node, true);
  bool predicted = false;
  NearDepthReplayAccess::StaleRgb(*node);
  EXPECT_FALSE(NearDepthReplayAccess::ObserveStage(*node, predicted));
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::MissingImageTf(*node);
  EXPECT_FALSE(NearDepthReplayAccess::ObserveStage(*node, predicted));
}

TEST_F(NearDepthExecutor, CenterMotionCannotBootstrapWithoutReliableSeed)
{
  NearDepthReplayAccess::PairMode(*node);
  NearDepthReplayAccess::CoarseMotion(*node);
  NearDepthReplayAccess::ClearMeasurements(*node, true);
  bool predicted = false;
  EXPECT_FALSE(NearDepthReplayAccess::ObserveStage(*node, predicted));
  EXPECT_FALSE(NearDepthReplayAccess::Seed(*node).valid);
  EXPECT_EQ(NearDepthReplayAccess::QualityHistorySize(*node), 0u);
}

TEST_F(NearDepthExecutor, CenterMotionRetainsCancellationAndPredictionAgeTravelBounds)
{
  NearDepthReplayAccess::CenterHistory(*node);
  NearDepthReplayAccess::CoarseMotion(*node);
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::ClearMeasurements(*node, true);
  bool predicted = false;
  NearDepthReplayAccess::Travel(*node, 10.);
  EXPECT_FALSE(NearDepthReplayAccess::ObserveStage(*node, predicted));
  NearDepthReplayAccess::Travel(*node, 0.);
  NearDepthReplayAccess::OldSeed(*node, 1000.);
  EXPECT_FALSE(NearDepthReplayAccess::ObserveStage(*node, predicted));
  NearDepthReplayAccess::OldSeed(*node, .001);
  ASSERT_TRUE(NearDepthReplayAccess::ObserveStage(*node, predicted));
  NearDepthReplayAccess::CancelPair(*node);
  EXPECT_FALSE(NearDepthReplayAccess::ObserveStage(*node, predicted));
}

TEST_F(NearDepthExecutor, CenterQualityDeclineHandoffsBeforeWaitingForImpossibleNewCenter)
{
  NearDepthReplayAccess::CenterHistory(*node);
  const auto lock = NearDepthReplayAccess::Lock(*node);
  const auto seed = NearDepthReplayAccess::SeedStamp(*node);
  const auto center = NearDepthReplayAccess::ReliableCenter(*node);
  NearDepthReplayAccess::Inputs(*node);
  NearDepthReplayAccess::WeakQualifiedDepth(*node);
  NearDepthReplayAccess::ClearMeasurements(*node);
  bool predicted = false;
  EXPECT_FALSE(NearDepthReplayAccess::ObserveStage(*node, predicted));
  ASSERT_TRUE(NearDepthReplayAccess::HandoffRequested(*node));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), lock);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), seed);
  ASSERT_TRUE(NearDepthReplayAccess::QualityFreeze(*node));
  EXPECT_TRUE(NearDepthReplayAccess::Frozen(*node));
  EXPECT_EQ(NearDepthReplayAccess::CenterLock(*node), center);
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), lock);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), seed);
}

TEST_F(NearDepthExecutor, CenterHandoffStillRequiresThreeReliableMeasurements)
{
  NearDepthReplayAccess::CenterHistory(*node, 2);
  const auto lock = NearDepthReplayAccess::Lock(*node);
  NearDepthReplayAccess::Inputs(*node);
  NearDepthReplayAccess::WeakQualifiedDepth(*node);
  NearDepthReplayAccess::ClearMeasurements(*node);
  bool predicted = false;
  EXPECT_FALSE(NearDepthReplayAccess::ObserveStage(*node, predicted));
  EXPECT_FALSE(NearDepthReplayAccess::HandoffRequested(*node));
  EXPECT_FALSE(NearDepthReplayAccess::QualityFreeze(*node));
  EXPECT_FALSE(NearDepthReplayAccess::Frozen(*node));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), lock);
}

TEST_F(NearDepthExecutor, KnownCubeContinuesWithoutRepeatingInitialShapeQualification)
{
  NearDepthReplayAccess::KnownContour(*node);
  const auto center=NearDepthReplayAccess::CenterLock(*node);
  const auto lock=NearDepthReplayAccess::Lock(*node);
  const auto seed=NearDepthReplayAccess::SeedStamp(*node);
  EXPECT_TRUE(NearDepthReplayAccess::KnownReady(*node));
  EXPECT_TRUE(NearDepthReplayAccess::WaitKnown(*node));
  bool predicted=false,known=false;
  EXPECT_TRUE(NearDepthReplayAccess::ObserveKnown(*node,predicted,known));
  EXPECT_TRUE(predicted); EXPECT_TRUE(known);
  EXPECT_FALSE(NearDepthReplayAccess::DepthFlag(*node));
  EXPECT_EQ(NearDepthReplayAccess::CenterLock(*node),center);
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node),lock);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node),seed);
}

TEST_F(NearDepthExecutor, KnownCubeCannotBootstrapInitialRecognition)
{
  NearDepthReplayAccess::KnownContour(*node); NearDepthReplayAccess::UnfreezeKnown(*node);
  EXPECT_FALSE(NearDepthReplayAccess::KnownReady(*node));
  EXPECT_FALSE(NearDepthReplayAccess::WaitKnown(*node));
  bool p=false,k=false; EXPECT_FALSE(NearDepthReplayAccess::ObserveKnown(*node,p,k));
}

TEST_F(NearDepthExecutor, KnownCubeCannotBypassMissingReliableSeed)
{
  NearDepthReplayAccess::KnownContour(*node); NearDepthReplayAccess::NoSeed(*node);
  EXPECT_FALSE(NearDepthReplayAccess::KnownReady(*node));
  EXPECT_FALSE(NearDepthReplayAccess::WaitKnown(*node));
}

TEST_F(NearDepthExecutor, KnownCubeStillNeedsLiveColourRatherThanOldPixels)
{
  NearDepthReplayAccess::KnownContour(*node); NearDepthReplayAccess::LostKnown(*node);
  EXPECT_FALSE(NearDepthReplayAccess::WaitKnown(*node));
  bool p=false,k=false; EXPECT_FALSE(NearDepthReplayAccess::ObserveKnown(*node,p,k));
}

TEST_F(NearDepthExecutor, KnownCubeStillRejectsStaleColourReceipt)
{
  NearDepthReplayAccess::KnownContour(*node); NearDepthReplayAccess::StaleKnown(*node);
  EXPECT_FALSE(NearDepthReplayAccess::WaitKnown(*node));
  bool p=false,k=false; EXPECT_FALSE(NearDepthReplayAccess::ObserveKnown(*node,p,k));
}

TEST_F(NearDepthExecutor, KnownCubeDoesNotRelockOntoAnUnrelatedColourJump)
{
  NearDepthReplayAccess::KnownContour(*node); NearDepthReplayAccess::OtherKnown(*node);
  bool p=false,k=false; EXPECT_FALSE(NearDepthReplayAccess::ObserveKnown(*node,p,k));
}

TEST_F(NearDepthExecutor, KnownCubeRetainsActualFeedbackAndExactTfGates)
{
  NearDepthReplayAccess::KnownContour(*node); NearDepthReplayAccess::MissingAxis(*node);
  bool p=false,k=false; EXPECT_FALSE(NearDepthReplayAccess::ObserveKnown(*node,p,k));
  NearDepthReplayAccess::Inputs(*node,false);
  NearDepthReplayAccess::LostRGB(*node); NearDepthReplayAccess::MissingImageTf(*node);
  EXPECT_FALSE(NearDepthReplayAccess::ObserveKnown(*node,p,k));
}

TEST_F(NearDepthExecutor, KnownCubeCaptureUsesExactCurrentRawContourNotBoundingBox)
{
  NearDepthReplayAccess::KnownContour(*node);
  EXPECT_TRUE(NearDepthReplayAccess::CoveredKnown(*node));
  auto & mask=NearDepthReplayAccess::RawMask(*node).first;
  // Original 201px calibration projected on 200px image gives uv=.4975,
  // pixel(99,99), not the rounded image centre (100,100).
  mask->data[99*200+99]=0;  // Bbox unchanged; actual projected pixel uncovered.
  EXPECT_FALSE(NearDepthReplayAccess::CoveredKnown(*node));
}

TEST_F(NearDepthExecutor, KnownCubeCaptureRejectsMissingCurrentMask)
{
  NearDepthReplayAccess::KnownContour(*node); NearDepthReplayAccess::MissingRawMask(*node);
  EXPECT_FALSE(NearDepthReplayAccess::CoveredKnown(*node));
}

TEST_F(NearDepthExecutor, KnownCubeCaptureCannotBorrowAnAdjacentFrameMask)
{
  NearDepthReplayAccess::KnownContour(*node); NearDepthReplayAccess::AdjacentRawMask(*node);
  EXPECT_FALSE(NearDepthReplayAccess::CoveredKnown(*node));
}

TEST_F(NearDepthExecutor, KnownCubeCaptureRejectsWrongMaskIdentityAndFrame)
{
  NearDepthReplayAccess::KnownContour(*node);
  auto & mask=NearDepthReplayAccess::RawMask(*node).first;
  mask->header.frame_id="other_frame";
  EXPECT_FALSE(NearDepthReplayAccess::CoveredKnown(*node));
  mask->header.frame_id="camera_depth_optical_frame";
  mask->data[80*200+80]=0; mask->data[80*200+79]=255; // changes mask bbox
  EXPECT_FALSE(NearDepthReplayAccess::CoveredKnown(*node));
}

TEST_F(NearDepthExecutor, CenterFrozenModelIgnoresLaterDepthAndKeepsFeedbackRequired)
{
  NearDepthReplayAccess::CenterHistory(*node);
  ASSERT_TRUE(NearDepthReplayAccess::QualityFreeze(*node));
  const auto lock = NearDepthReplayAccess::Lock(*node);
  const auto center = NearDepthReplayAccess::CenterLock(*node);
  const auto seed = NearDepthReplayAccess::SeedStamp(*node);
  NearDepthReplayAccess::Inputs(*node);
  NearDepthReplayAccess::AtomicObservation(*node, true, .357);
  NearDepthReplayAccess::ClearMeasurements(*node);
  NearDepthReplayAccess::CenterInput(*node, false);
  NearDepthReplayAccess::Reference(*node);
  NearDepthReplayAccess::CenterAtReference(*node);
  bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::ObserveStage(*node, predicted));
  EXPECT_TRUE(predicted);
  EXPECT_EQ(NearDepthReplayAccess::CenterLock(*node), center);
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), lock);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), seed);
  NearDepthReplayAccess::MissingAxis(*node);
  EXPECT_FALSE(NearDepthReplayAccess::ObserveStage(*node, predicted));
}

TEST_F(NearDepthExecutor, CenterTerminalCommitFeedsOriginalFinalCheckAndNeverRelocks)
{
  NearDepthReplayAccess::Automatic(*node); NearDepthReplayAccess::Coarse(*node);
  NearDepthReplayAccess::CenterInput(*node);
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  ASSERT_TRUE(NearDepthReplayAccess::TerminalCommit(*node));
  NearDepthReplayAccess::AtomicObservation(*node, true, .1238);
  const auto center = NearDepthReplayAccess::CenterLock(*node);
  EXPECT_TRUE(NearDepthReplayAccess::Capture(*node));
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::AtomicObservation(*node, false, .1238);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  EXPECT_TRUE(predicted);
  EXPECT_EQ(NearDepthReplayAccess::CenterLock(*node), center);
  EXPECT_TRUE(NearDepthReplayAccess::Capture(*node));
  EXPECT_FALSE(NearDepthReplayAccess::TerminalCommit(*node));
  NearDepthReplayAccess::AgeFeedback(*node, 2);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
}

TEST_F(NearDepthExecutor, PermissiveOldFaceGateCannotCloseBeforeFrozenCenterReachesCaptureReference)
{
  NearDepthReplayAccess::Automatic(*node); NearDepthReplayAccess::Coarse(*node);
  NearDepthReplayAccess::CenterInput(*node);
  geometry_msgs::msg::PointStamped p; bool predicted = false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  ASSERT_TRUE(NearDepthReplayAccess::TerminalCommit(*node));
  NearDepthReplayAccess::AtomicObservation(*node, true, .1238);
  EXPECT_TRUE(NearDepthReplayAccess::Capture(*node));
  NearDepthReplayAccess::CenterTooFar(*node);
  EXPECT_FALSE(NearDepthReplayAccess::Capture(*node));
}

TEST_F(NearDepthExecutor, FactoryCalibrationReadThroughStandardROSParameterService)
{
  NearDepthReplayAccess::InvalidateCalibration(*node);
  auto detector = std::make_shared<rclcpp::Node>("cube_detector");
  detector->declare_parameter("software_registration_enabled", true);
  detector->declare_parameter("color_calibration_width", 640);
  detector->declare_parameter("color_calibration_height", 480);
  detector->declare_parameter("color_fx", 488.86849976);
  detector->declare_parameter("color_fy", 488.86849976);
  detector->declare_parameter("color_cx", 310.73052979);
  detector->declare_parameter("color_cy", 209.03765869);
  detector->declare_parameter("color_mirror_horizontal", false);
  detector->declare_parameter("depth_to_color_rotation",
    std::vector<double>{1, 0, 0, 0, 1, 0, 0, 0, 1});
  detector->declare_parameter("depth_to_color_translation_m", std::vector<double>{0, 0, 0});
  rclcpp::executors::SingleThreadedExecutor executor;
  executor.add_node(node); executor.add_node(detector);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (!NearDepthReplayAccess::FactoryLoaded(*node) && std::chrono::steady_clock::now() < deadline) {
    executor.spin_some();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_TRUE(NearDepthReplayAccess::FactoryLoaded(*node));
}
