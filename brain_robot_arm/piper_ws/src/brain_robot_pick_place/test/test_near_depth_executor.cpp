// Controller-free domain-78 tests of the ACTUAL executor methods. Feedback,
// images and TF are synthetic inputs. Admission tests may publish trajectories
// only in isolated domain 78, with no adapter, controller or hardware connected.
#include <cstdlib>
#include <gtest/gtest.h>
#include <urdf_parser/urdf_parser.h>
#define main unused_grasp_lift_program_main
#include "../src/grasp_lift_executor.cpp"
#undef main
namespace frozen_checkpoint=brain_robot_pick_place::frozen_checkpoint;

namespace brain_robot_pick_place
{
struct NearDepthReplayAccess
{
  static bool LevelRecoveryGuard(GraspLiftExecutor & n,int mode) {
    n.terminal_target_frozen_=true;n.coarse_depth_tracking_=false;
    n.geometric_center_grasp_enabled_=true;n.automatic_rgb_approach_enabled_=true;
    n.checkpoint_final_center_ready_=true;n.checkpoint_model_committed_=true;
    n.locked_center_valid_=true;
    if(mode==0)n.cancel_requested_=true;
    if(mode==1)n.coarse_depth_tracking_=true;
    if(mode==2)n.checkpoint_final_center_ready_=false;
    if(mode==3)n.checkpoint_model_committed_=false;
    if(mode==4)n.real_trajectory_observation_active_=true;
    const std::vector<geometry_msgs::msg::Pose> original(1);
    auto waypoints=original;
    const auto before=std::make_tuple(n.near_seed_stamp_ns_,n.near_reviewed_camera_travel_m_,
      n.near_camera_travel_m_,n.near_path_max_travel_m_,n.checkpoint_resume_max_travel_m_);
    const bool result=n.TryLevelAttitudeReplan(original,waypoints,0,0,{{0,0,0},{0,1,0,0}},
      Eigen::Vector3d::Zero(),n.now().nanoseconds(),Eigen::Isometry3d::Identity(),nullptr);
    return !result && waypoints==original && before==std::make_tuple(n.near_seed_stamp_ns_,
      n.near_reviewed_camera_travel_m_,n.near_camera_travel_m_,n.near_path_max_travel_m_,
      n.checkpoint_resume_max_travel_m_);
  }
  static void RepairFreshInput(GraspLiftExecutor & n, double coverage = .2) {
    Inputs(n); Reference(n); QualityStage(n);
    n.target_timeout_s_ = .6; n.grasp_landing_tolerance_m_ = .01;
    n.coarse_localization_active_ = true;
    n.target_point_camera_.point.z = .55;
    AtomicObservation(n, true, .55, coverage, coverage);
    auto center = CheckpointData(n).cube;
    center.source = n.rgbd_observations_.rbegin()->second.first;
    center.center = center.source.point; center.center.z += .0145;
    for (std::size_t i = 0; i < 8; ++i) {
      center.corners[i] = center.center;
      center.corners[i].x += (i&1 ? .0145 : -.0145);
      center.corners[i].y += (i&2 ? .0145 : -.0145);
      center.corners[i].z += (i&4 ? .0145 : -.0145);
    }
    n.center_observations_[rclcpp::Time(center.source.header.stamp).nanoseconds()] =
      {center, std::chrono::steady_clock::now()};
  }
  static bool RepairBootstrap(GraspLiftExecutor & n) {
    for (int i = 0; i < 3; ++i) {
      RepairFreshInput(n, .8); int64_t stamp;
      if (!ObservePair(n, stamp)) {return false;}
    }
    if (!n.ReliableDepthCentersConsistent()) {return false;}
    for (std::size_t i = 0; i < 3; ++i) {
      auto & center = n.reliable_depth_models_[i].view.geometric_center;
      const double offset = .02*(i+1);
      center.center.z += offset;
      for (auto & corner : center.corners) {corner.z += offset;}
    }
    return !n.ReliableDepthCentersConsistent();
  }
  static auto RepairLiveState(GraspLiftExecutor & n) {
    return std::make_tuple(n.locked_target_reference_, n.near_seed_stamp_ns_,
      n.near_seed_image_stamp_ns_, n.near_last_image_stamp_ns_, n.near_seed_.valid,
      n.near_seed_.color_z, n.near_camera_travel_m_, n.near_last_full_rgb_view_.stamp_ns,
      n.near_last_camera_origin_.x(), n.near_last_camera_origin_.y(), n.near_last_camera_origin_.z(),
      n.near_rgb_association_bad_frames_seen_, n.near_last_bad_association_stamp_ns_,
      n.near_view_recovery_, n.near_last_mode_predicted_);
  }
  static bool RepairConsistent(GraspLiftExecutor & n) {return n.ReliableDepthCentersConsistent();}
  static bool RepairWaiting(GraspLiftExecutor & n) {return n.coarse_history_repair_waiting_;}
  static int64_t RepairHistorySource(GraspLiftExecutor & n) {return n.reliable_depth_models_.back().view.stamp_ns;}
  static void RepairMissingCenter(GraspLiftExecutor & n) {n.center_observations_.clear();}
  static auto RepairTakeCurrentCenter(GraspLiftExecutor & n) {
    const auto found = n.center_observations_.find(
      rclcpp::Time(n.qualified_box_message_.header.stamp).nanoseconds());
    auto entry = *found; n.center_observations_.erase(found); return entry;
  }
  static void RepairLateInvalidProjection(GraspLiftExecutor & n) {n.near_calibration_.fx = NAN;}
  static void RepairMissingShape(GraspLiftExecutor & n) {
    n.qualified_box_message_.polygon.points.clear(); n.raw_box_valid_ = false;
  }
  static bool RepairPauseReady(GraspLiftExecutor & n) {return n.adapter_observation_pause_client_->service_is_ready();}
  static bool RepairPausedState(GraspLiftExecutor & n) {
    std::lock_guard<std::mutex> lock(n.published_state_mutex_);
    return n.last_published_state_ == "WAITING_FOR_MATCHED_RGB_TF";
  }
  static bool RepairWait(GraspLiftExecutor & n) {
    n.scene_wait_s_ = .08; n.trajectory_feedback_timeout_s_ = 1.2;
    n.near_depth_tracking_active_ = true;
    n.PublishState("DEPTH_GUIDED_COARSE_APPROACH");
    geometry_msgs::msg::PointStamped p; GraspLiftExecutor::LockedRgbView view;
    return n.WaitCoarseDepthView(p, view);
  }
  static void RepairDeliver(GraspLiftExecutor & n) {
    std::scoped_lock lock(n.target_mutex_, n.visual_mutex_, n.feedback_mutex_);
    RepairFreshInput(n);
  }
  static sensor_msgs::msg::JointState ReceivedJointSample(GraspLiftExecutor & n) {
    std::lock_guard<std::mutex> lock(n.feedback_mutex_);return n.latest_joint_state_;
  }
  static bool ExactFixtureTf(GraspLiftExecutor & n, int64_t stamp) {
    try {
      const auto t=n.tf_buffer_->lookupTransform("fixture_root","fixture_tip",
        tf2::TimePoint(std::chrono::nanoseconds(stamp)));
      return rclcpp::Time(t.header.stamp).nanoseconds()==stamp &&
        std::abs(t.transform.translation.x-.025)<1e-9;
    } catch (const tf2::TransformException &) {return false;}
  }
  static bool ExecuteAdmissionFixture(GraspLiftExecutor & n, bool & pre_output) {
    n.near_depth_tracking_active_=true;
    trajectory_msgs::msg::JointTrajectory trajectory;
    trajectory.joint_names={"joint1","joint2","joint3","joint4","joint5","joint6"};
    trajectory_msgs::msg::JointTrajectoryPoint start,finish;
    start.positions={0,0,0,0,0,0};
    // Keep this synthetic endpoint outside the REAL arrival tolerance so
    // admission cannot finish successfully before the observation expires.
    finish.positions={n.trajectory_feedback_tolerance_rad_+.1,0,0,0,0,0};
    finish.time_from_start.nanosec=100000000;
    trajectory.points={start,finish};
    return n.ExecuteArmTrajectory(trajectory,&pre_output);
  }
  static bool Cancelled(const GraspLiftExecutor & n) {return n.cancel_requested_;}
  static std::pair<bool,bool> CoarseSearchGuard(GraspLiftExecutor & n,
    bool coarse,bool frozen,bool already_searching,bool cancelled) {
    n.coarse_depth_tracking_=coarse;n.coarse_motion_in_progress_=true;
    n.terminal_target_frozen_=frozen;n.cancel_requested_=cancelled;
    geometry_msgs::msg::PoseStamped target;target.header.frame_id="base_link";
    trajectory_msgs::msg::JointTrajectory completed;bool blocked=false;
    const bool result=n.SearchCoarseLocalAttitude(target,nullptr,
      "AUTOMATIC_RGB_STEP_COARSE_FIXTURE",.008,.01745329252,&completed,
      nullptr,nullptr,already_searching,true,&blocked);
    return {result,blocked};
  }
  static bool ReferenceToolPose(GraspLiftExecutor & n,const moveit::core::RobotState & state,
    const std::string & frame,Eigen::Isometry3d & pose) {
    n.lift_reference_frame_=frame;n.end_effector_link_="gripper_base";
    return n.MeasuredToolPoseInReference(state,pose);
  }
  static void ResumeBudget(GraspLiftExecutor & n,double reviewed,double cap) {
    n.checkpoint_resume_active_=true;n.checkpoint_resume_max_travel_m_=cap;
    n.near_path_allowance_ready_=true;n.near_path_max_age_s_=100;
    n.near_path_max_travel_m_=cap;n.near_reviewed_camera_travel_m_=reviewed;
  }
  static bool ReserveResumeSegment(GraspLiftExecutor & n,double arc) {
    return n.ReserveReviewedVisualCameraTravel("AUTOMATIC_RGB_STEP_TEST",true,{{0,0,0},{arc,0,0}});
  }
  static bool TravelReviewRequested(GraspLiftExecutor & n) {return n.frozen_travel_review_requested_;}
  static void ClearTravelReview(GraspLiftExecutor & n) {n.frozen_travel_review_requested_=false;}
  static void EmittedPathActive(GraspLiftExecutor & n,bool value) {n.real_trajectory_observation_active_=value;}
  static void TravelReviewOnly(GraspLiftExecutor & n,bool value) {n.frozen_travel_review_only_=value;}
  static bool ReviewOutputGuard(GraspLiftExecutor & n) {
    geometry_msgs::msg::PoseStamped target;
    return n.ExecuteVisualPose(target,nullptr,"AUTOMATIC_RGB_STEP_TEST");
  }
  static bool InvalidRemainingReview(GraspLiftExecutor & n) {
    return n.ReviewFrozenRemainingTravel({},0,0,Eigen::Isometry3d::Identity());
  }
  static bool ReleaseUnissued(GraspLiftExecutor & n,double reviewed,double cap) {
    return n.ReleaseUnissuedReviewedVisualCameraTravel("AUTOMATIC_RGB_STEP_TEST",true,reviewed,cap);
  }
  static bool ResumeFeedback(GraspLiftExecutor & n) {return n.FreshFrozenResumeFeedback();}
  static bool ResumeReady(GraspLiftExecutor & n) {return n.FrozenResumeRequestReady();}
  static bool WorkerActive(GraspLiftExecutor & n) {
    std::lock_guard<std::mutex> lock(n.state_mutex_);return n.worker_active_;
  }
  static void OpenForResume(GraspLiftExecutor & n) {
    n.latest_gripper_feedback_.position[0]=double(n.gripper_open_value_)/1000000.;
  }
  static void StaleGripperForResume(GraspLiftExecutor & n) {
    n.gripper_feedback_received_time_-=std::chrono::seconds(2);
  }
  static void AlignWithoutDepth(GraspLiftExecutor & n) {
    std::lock_guard<std::mutex> lock(n.state_mutex_);
    n.real_grasp_enabled_=true;n.last_visual_state_="ALIGN_COMPLETE";n.depth_valid_=false;
  }
  static int64_t RawStamp(GraspLiftExecutor & n) {
    std::lock_guard<std::mutex> lock(n.visual_mutex_);
    return n.raw_box_stamp_ns_;
  }
  static frozen_checkpoint::Model CheckpointData(GraspLiftExecutor & n) {
    Reference(n);n.automatic_rgb_approach_enabled_=true;
    frozen_checkpoint::Model m;m.session="same_supervisor";m.geometry_sha256=std::string(64,'a');
    auto & s=m.cube.source;s.header=n.locked_target_reference_.header;
    s.header.stamp=n.now()-rclcpp::Duration::from_seconds(2.0);s.depth_stamp=s.header.stamp;
    s.point=n.locked_target_reference_.point;s.size.x=s.size.y=.033;s.size.z=s.point.z;
    s.samples=400;s.coverage=.9;s.span=.8;s.qualified=true;s.color_center_covered=true;
    m.cube.center=s.point;m.cube.center.z+=.0145;m.cube.edge_m=.029;
    for(std::size_t i=0;i<8;++i) {
      auto & p=m.cube.corners[i];auto face=i%4;
      p.x=m.cube.center.x+((face==1 || face==2) ? .0145 : -.0145);
      p.y=m.cube.center.y+(face>=2 ? .0145 : -.0145);
      p.z=m.cube.center.z+(i>=4 ? .0145 : -.0145);
    }
    m.calibration=n.near_calibration_;m.seed_box=m.last_box={.4,.4,.6,.6};
    m.width=m.height=200;m.seed_color_z=s.point.z;m.object_size=m.object_min_size=.033;
    m.last_rgb_stamp_ns=(n.now()-rclcpp::Duration::from_seconds(.1)).nanoseconds();
    m.camera_travel=.021;m.reviewed_allowance_ready=true;m.reviewed_max_age_s=100;
    m.reviewed_max_travel_m=.15;m.reviewed_camera_travel_m=.01;return m;
  }
  static bool InstallCheckpoint(GraspLiftExecutor & n,const frozen_checkpoint::Model & m) {
    return n.InstallFrozenModel(m,"same_supervisor",std::string(64,'a'));
  }
  static auto ExportCheckpoint(GraspLiftExecutor & n) {
    return n.ExportFrozenModel("same_supervisor",std::string(64,'a'));
  }
  static void CheckpointCancel(GraspLiftExecutor & n) {n.cancel_requested_=true;}
  static void CheckpointOutput(GraspLiftExecutor & n,const std::string & path) {
    n.checkpoint_session_="same_supervisor";n.checkpoint_geometry_=std::string(64,'a');
    n.checkpoint_output_=path;
  }
  static bool PersistCheckpoint(GraspLiftExecutor & n) {return n.PersistFrozenModel();}
  static bool RetainRetreat(GraspLiftExecutor & n,const geometry_msgs::msg::PoseStamped & p) {
    return n.RetainOriginalRetreat(p);
  }
  static bool ResumeRetreat(GraspLiftExecutor & n,geometry_msgs::msg::PoseStamped & p) {
    return n.FrozenOriginalRetreat(p);
  }
  static void ResumeMode(GraspLiftExecutor & n) {n.checkpoint_resume_active_=true;}
  static void ProvisionalCheckpoint(GraspLiftExecutor & n) {n.checkpoint_model_committed_=false;}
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
    QualityStage(n);
    // Exercise settled-frame pair collection, not in-flight coarse-step
    // monitoring (which deliberately reuses the already accepted model).
    n.coarse_motion_in_progress_ = false;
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
  static bool FrozenCaptureRgb(GraspLiftExecutor & n, const Eigen::Vector3d & delta,
    int64_t stamp_offset = 0, bool valid = true) {
    GraspLiftExecutor::LockedRgbView view;
    const auto stamp = rclcpp::Time(n.qualified_box_message_.header.stamp);
    view.valid = valid; view.stamp_ns = stamp.nanoseconds()+stamp_offset;
    view.correction = delta;
    return n.FrozenCenterInsideJaws(stamp, .0985, &view);
  }
  static void CaptureFixtureWithRotatedTool(GraspLiftExecutor & n) {
    Reference(n); FrozenApproach(n);
    auto & s = n.locked_center_;
    s.source.header = n.locked_target_reference_.header;
    s.source.point = n.locked_target_reference_.point;
    s.edge_m = .029;
    // With tool<-world rotation -90deg around Y, world X maps to tool Z.
    // Nonzero tool translation makes accidental vector-as-point TF fail.
    const double z = .13769714713430897;
    s.center.x = .2+z; s.center.y = .0010332855578298085;
    s.center.z = .3-.006774354203399613;
    for (int i = 0; i < 8; ++i) {
      s.corners[i] = s.center;
      s.corners[i].x += i&1 ? .0145 : -.0145;
      s.corners[i].y += i&2 ? .0145 : -.0145;
      s.corners[i].z += i&4 ? .0145 : -.0145;
    }
    n.locked_center_valid_ = true;
    geometry_msgs::msg::TransformStamped t;
    t.header.frame_id = "base_link"; t.child_frame_id = "gripper_base";
    t.header.stamp = n.qualified_box_message_.header.stamp;
    t.transform.translation.x = .2; t.transform.translation.z = .3;
    tf2::Quaternion q; q.setRPY(0., std::acos(-1.)/2., 0.);
    t.transform.rotation = tf2::toMsg(q);
    n.tf_buffer_->setTransform(t, "synthetic_rotated_tool_fixture", true);
  }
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
  static bool WaitCoarse(GraspLiftExecutor & n, double acquisition, double frame_age) {
    n.scene_wait_s_=acquisition;n.target_timeout_s_=frame_age;
    geometry_msgs::msg::PointStamped point;GraspLiftExecutor::LockedRgbView view;
    return n.WaitCoarseDepthView(point,view);
  }
  static void RefreshCoarseFeedback(GraspLiftExecutor & n) {
    std::lock_guard<std::mutex> lock(n.feedback_mutex_);
    n.latest_joint_state_.header.stamp=n.now();
    n.joint_state_received_time_=std::chrono::steady_clock::now();
  }
  static void NewCoarseSnapshot(GraspLiftExecutor & n) {
    std::scoped_lock lock(n.visual_mutex_,n.target_mutex_,n.feedback_mutex_);
    Inputs(n);
  }
  static bool WaypointReached(const grasp_geometry::DirectedPose & current,
    const grasp_geometry::DirectedPose & nominal,
    const grasp_geometry::DirectedPose * completed = nullptr) {
    return GraspLiftExecutor::RgbWaypointReached(current, nominal, .1358, .01, .12, completed);
  }
  static bool FineReached(const grasp_geometry::DirectedPose & current,
    const grasp_geometry::DirectedPose & goal) {
    return GraspLiftExecutor::RgbWaypointReached(current, goal, .1358, 1e-6, 1e-6);
  }
  static bool CaptureWaypointReached(const grasp_geometry::DirectedPose & current,
    const grasp_geometry::DirectedPose & goal) {
    return GraspLiftExecutor::RgbCaptureWaypointReached(current, goal, {0, 0, .1358},
      .010, .12, .002);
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
  static bool FinalCenterReady(const GraspLiftExecutor & n) {return n.checkpoint_final_center_ready_;}
  static int GuidancePromotion(GraspLiftExecutor & n) {
    return n.TryFinalizeGuidanceCenter(rclcpp::Time(n.qualified_box_message_.header.stamp).nanoseconds());
  }
  static std::size_t GuidanceHistory(const GraspLiftExecutor & n) {return n.guidance_near_models_.size();}
  static bool GuidanceHold(GraspLiftExecutor & n) {return n.WaitFinalizeGuidanceCenter();}
  static bool ResumeActive(const GraspLiftExecutor & n) {return n.checkpoint_resume_active_;}
  static void GuidanceCenterInput(GraspLiftExecutor & n,double range=.18) {
    Inputs(n,true);AtomicObservation(n,true,range,.9,.9);
    auto source=n.rgbd_observations_.at(rclcpp::Time(n.qualified_box_message_.header.stamp).nanoseconds()).first;
    source.depth_stamp=source.header.stamp;
    n.rgbd_observations_[rclcpp::Time(source.header.stamp).nanoseconds()].first=source;
    center_observation::Snapshot center;center.source=source;center.edge_m=.029;
    center.center=source.point;center.center.z+=.0145;
    for(std::size_t i=0;i<8;++i) {
      auto & p=center.corners[i];const auto face=i%4;
      p=center.center;p.x+=(face==1 || face==2)? .0145:-.0145;
      p.y+=face>=2? .0145:-.0145;p.z+=i>=4? .0145:-.0145;
    }
    n.center_observations_[rclcpp::Time(source.header.stamp).nanoseconds()]=
      {center,std::chrono::steady_clock::now()};
  }
  static void PregraspBoundary(GraspLiftExecutor & n) {n.collecting_terminal_center_ = true;}
  static void DeclineFrame(GraspLiftExecutor & n) {
    // The original confirmation needs qualified frames with reduced support;
    // an acquisition failure is not evidence of a genuine quality decline.
    Inputs(n, false); AtomicObservation(n, true, .17, .02, .03);
  }
  static bool PriorityHandoff(GraspLiftExecutor & n, bool & frozen) {
    geometry_msgs::msg::PointStamped p; GraspLiftExecutor::LockedRgbView view;
    return n.WaitCoarseDepthView(p, view, &frozen);
  }
  static void GroupAcquisitionWindow(GraspLiftExecutor & n, double seconds) {
    n.scene_wait_s_ = seconds;
  }
  static bool PriorityDepthStage(GraspLiftExecutor & n) {
    n.near_depth_tracking_active_ = true;
    return n.DepthApproachAndFreezeTerminal();
  }
  static auto FreezeRejection(GraspLiftExecutor & n) {return n.terminal_freeze_rejection_reason_;}
  static void MissingAllNewDepth(GraspLiftExecutor & n) {
    n.rgbd_observations_.clear(); n.center_observations_.clear();
    n.depth_valid_ = false;
  }
  static void InconsistentHandoffAndShortWindow(GraspLiftExecutor & n) {
    n.reliable_depth_models_.front().view.geometric_center.center.z += .04;
    n.coarse_history_repair_waiting_ = true; n.scene_wait_s_ = .08;
    n.near_depth_tracking_active_ = true;
  }
  static bool Frozen(GraspLiftExecutor & n) {return n.terminal_target_frozen_;}
  static int64_t CenterHandoffFixture(GraspLiftExecutor & n, double travel = .066867808) {
    ReliableHistory(n, .3);
    Reference(n);
    n.target_directed_grasp_enabled_ = true;
    // Synthetic OLD qualified center, followed by a newer coarse seed. The
    // real run had exactly this separation when fit quality later declined.
    for (auto & model : n.reliable_depth_models_) {
      model.view.stamp_ns -= 22000000000LL;
      model.reference.header.stamp = rclcpp::Time(model.view.stamp_ns);
      auto & center = model.view.geometric_center;
      center.source = model.quality;
      center.source.header = model.reference.header;
      center.source.point = model.reference.point;
      center.center = model.reference.point;
      center.center.z += .0145; center.edge_m = .029;
      for (std::size_t i = 0; i < 8; ++i) {
        center.corners[i] = center.center;
        center.corners[i].x += (i&1 ? .0145 : -.0145);
        center.corners[i].y += (i&2 ? .0145 : -.0145);
        center.corners[i].z += (i&4 ? .0145 : -.0145);
      }
      model.view.geometric_center_valid = true;
    }
    n.locked_target_reference_ = n.reliable_depth_models_.back().reference;
    n.locked_center_ = n.reliable_depth_models_.back().view.geometric_center;
    n.locked_center_valid_ = true;
    Inputs(n, false); ShiftCameraZ(n, travel);
    n.near_last_camera_origin_ = tf2::Vector3(0, 0, travel);
    n.near_last_image_stamp_ns_ = n.near_seed_stamp_ns_ = n.near_seed_image_stamp_ns_ =
      rclcpp::Time(n.qualified_box_message_.header.stamp).nanoseconds();
    n.near_camera_travel_m_ = 0;
    return n.reliable_depth_models_.back().view.stamp_ns;
  }
  static bool AllowanceReady(const GraspLiftExecutor & n) {return n.near_path_allowance_ready_;}
  static void MicrostepPreview(GraspLiftExecutor & n) {n.visual_microsteps_enabled_ = true;}
  static auto QualityHistorySize(GraspLiftExecutor & n) {return n.reliable_depth_models_.size();}
  static void CoarseMotion(GraspLiftExecutor & n) {n.coarse_motion_in_progress_ = true;}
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
  static void StuckCalibrationRequest(GraspLiftExecutor & n, unsigned attempts=1) {
    n.calibration_request_pending_=true;n.calibration_request_count_=attempts;
    n.calibration_request_started_=std::chrono::steady_clock::now()-std::chrono::seconds(6);
  }
  static unsigned CalibrationRequests(GraspLiftExecutor & n) {return n.calibration_request_count_;}
  static bool CalibrationTimerStopped(GraspLiftExecutor & n) {return n.calibration_timer_->is_canceled();}
  static bool FactoryLoaded(GraspLiftExecutor & n) {
    std::lock_guard<std::mutex> lock(n.visual_mutex_);
    return n.near_calibration_ready_ && n.near_calibration_.width == 640 &&
      n.near_calibration_.fx == 488.86849976;
  }
  static std::array<double, 5> FactoryDistortion(GraspLiftExecutor & n) {
    std::lock_guard<std::mutex> lock(n.visual_mutex_);
    return n.near_calibration_.distortion;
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

TEST_F(NearDepthExecutor, LevelRecoveryCancelledCannotAdoptOrSpend) {
  EXPECT_TRUE(NearDepthReplayAccess::LevelRecoveryGuard(*node,0));
}
TEST_F(NearDepthExecutor, LevelRecoveryCoarseCannotAdoptOrSpend) {
  EXPECT_TRUE(NearDepthReplayAccess::LevelRecoveryGuard(*node,1));
}
TEST_F(NearDepthExecutor, LevelRecoveryGuidanceCannotAdoptOrSpend) {
  EXPECT_TRUE(NearDepthReplayAccess::LevelRecoveryGuard(*node,2));
}
TEST_F(NearDepthExecutor, LevelRecoveryUncommittedCannotAdoptOrSpend) {
  EXPECT_TRUE(NearDepthReplayAccess::LevelRecoveryGuard(*node,3));
}
TEST_F(NearDepthExecutor, LevelRecoveryEmittedPathCannotAdoptOrSpend) {
  EXPECT_TRUE(NearDepthReplayAccess::LevelRecoveryGuard(*node,4));
}
TEST_F(NearDepthExecutor, LevelRecoveryMissingRobotCannotAdoptOrSpend) {
  EXPECT_TRUE(NearDepthReplayAccess::LevelRecoveryGuard(*node,5));
}

TEST_F(NearDepthExecutor, HistoryRepairNewCentersReplaceBadGroupWithoutMovingLiveSeed)
{
  ASSERT_TRUE(NearDepthReplayAccess::RepairBootstrap(*node));
  const auto live = NearDepthReplayAccess::RepairLiveState(*node);
  for (int i = 0; i < 3; ++i) {
    const auto old = NearDepthReplayAccess::RepairHistorySource(*node);
    NearDepthReplayAccess::RepairFreshInput(*node); int64_t stamp;
    EXPECT_FALSE(NearDepthReplayAccess::ObservePair(*node, stamp));
    EXPECT_GT(NearDepthReplayAccess::RepairHistorySource(*node), old);
    EXPECT_EQ(NearDepthReplayAccess::RepairLiveState(*node), live);
  }
  EXPECT_TRUE(NearDepthReplayAccess::RepairConsistent(*node));
  EXPECT_TRUE(NearDepthReplayAccess::RepairWaiting(*node));
  NearDepthReplayAccess::RepairFreshInput(*node); int64_t stamp;
  EXPECT_TRUE(NearDepthReplayAccess::ObservePair(*node, stamp));
  EXPECT_FALSE(NearDepthReplayAccess::RepairWaiting(*node));
}

TEST_F(NearDepthExecutor, HistoryRepairRepeatedSourceDoesNotBecomeThreeNewCenters)
{
  ASSERT_TRUE(NearDepthReplayAccess::RepairBootstrap(*node));
  NearDepthReplayAccess::RepairFreshInput(*node); int64_t stamp;
  EXPECT_FALSE(NearDepthReplayAccess::ObservePair(*node, stamp));
  const auto source = NearDepthReplayAccess::RepairHistorySource(*node);
  for (int i = 0; i < 4; ++i) {
    EXPECT_FALSE(NearDepthReplayAccess::ObservePair(*node, stamp));
    EXPECT_EQ(NearDepthReplayAccess::RepairHistorySource(*node), source);
  }
  EXPECT_FALSE(NearDepthReplayAccess::RepairConsistent(*node));
}

TEST_F(NearDepthExecutor, HistoryRepairMissingCenterCannotCommitDraftEffects)
{
  ASSERT_TRUE(NearDepthReplayAccess::RepairBootstrap(*node));
  const auto live = NearDepthReplayAccess::RepairLiveState(*node);
  const auto source = NearDepthReplayAccess::RepairHistorySource(*node);
  NearDepthReplayAccess::RepairFreshInput(*node);
  NearDepthReplayAccess::RepairMissingCenter(*node); int64_t stamp;
  EXPECT_FALSE(NearDepthReplayAccess::ObservePair(*node, stamp));
  EXPECT_EQ(NearDepthReplayAccess::RepairHistorySource(*node), source);
  EXPECT_EQ(NearDepthReplayAccess::RepairLiveState(*node), live);
}

TEST_F(NearDepthExecutor, HistoryRepairLateRejectionAndCancelKeepLiveModel)
{
  ASSERT_TRUE(NearDepthReplayAccess::RepairBootstrap(*node));
  const auto live = NearDepthReplayAccess::RepairLiveState(*node);
  const auto source = NearDepthReplayAccess::RepairHistorySource(*node);
  NearDepthReplayAccess::RepairFreshInput(*node);
  NearDepthReplayAccess::RepairLateInvalidProjection(*node); int64_t stamp;
  EXPECT_FALSE(NearDepthReplayAccess::ObservePair(*node, stamp));
  EXPECT_EQ(NearDepthReplayAccess::RepairLiveState(*node), live);
  EXPECT_EQ(NearDepthReplayAccess::RepairHistorySource(*node), source);
  NearDepthReplayAccess::RepairFreshInput(*node); NearDepthReplayAccess::CancelPair(*node);
  EXPECT_FALSE(NearDepthReplayAccess::ObservePair(*node, stamp));
  EXPECT_EQ(NearDepthReplayAccess::RepairLiveState(*node), live);
  EXPECT_EQ(NearDepthReplayAccess::RepairHistorySource(*node), source);
}

TEST_F(NearDepthExecutor, HistoryRepairDecliningQualityStillPairsDelayedSameFrameCenter)
{
  ASSERT_TRUE(NearDepthReplayAccess::RepairBootstrap(*node));
  const auto live = NearDepthReplayAccess::RepairLiveState(*node);
  const auto old = NearDepthReplayAccess::RepairHistorySource(*node);
  NearDepthReplayAccess::RepairFreshInput(*node);
  const auto center = NearDepthReplayAccess::RepairTakeCurrentCenter(*node);
  std::thread delivery([&]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    NearDepthReplayAccess::DeliverPairCenter(*node, center);
  });
  const auto started = std::chrono::steady_clock::now(); int64_t stamp;
  const bool accepted = NearDepthReplayAccess::ObservePair(*node, stamp);
  delivery.join();
  EXPECT_FALSE(accepted);
  EXPECT_GE(std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count(), .08);
  EXPECT_GT(NearDepthReplayAccess::RepairHistorySource(*node), old);
  EXPECT_EQ(NearDepthReplayAccess::RepairLiveState(*node), live);
}

TEST_F(NearDepthExecutor, HistoryRepairOutlastsOneCycleWithOriginalPauseThenNewInput)
{
  ASSERT_TRUE(NearDepthReplayAccess::RepairBootstrap(*node));
  NearDepthReplayAccess::RepairFreshInput(*node); int64_t stamp;
  ASSERT_FALSE(NearDepthReplayAccess::ObservePair(*node, stamp));
  NearDepthReplayAccess::RepairMissingShape(*node);
  auto producer = std::make_shared<rclcpp::Node>("history_repair_mock_pause");
  std::atomic<unsigned> requests{0};
  auto service = producer->create_service<std_srvs::srv::Trigger>(
    "/piper_jog_adapter/pause_for_observation",
    [&](const std_srvs::srv::Trigger::Request::SharedPtr, std_srvs::srv::Trigger::Response::SharedPtr response) {
      ++requests; response->success = true; response->message = "CANCELLED_NO_OUTPUT_V1 6 0 0 0 0 0 0";
    });
  auto publisher = producer->create_publisher<sensor_msgs::msg::JointState>(
    "/joint_states", rclcpp::SensorDataQoS().keep_last(1));
  rclcpp::executors::SingleThreadedExecutor executor; executor.add_node(producer);
  std::thread spin([&]() {executor.spin();});
  std::atomic<bool> running{true}, deliver{false};
  std::thread feedback([&]() {
    while (running) {
      sensor_msgs::msg::JointState q; q.header.stamp = producer->now();
      q.name = {"joint1", "joint2", "joint3", "joint4", "joint5", "joint6"};
      q.position.assign(6, 0.); publisher->publish(q);
      if (deliver) {NearDepthReplayAccess::RepairDeliver(*node);}
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
  });
  const auto ready_by = std::chrono::steady_clock::now()+std::chrono::seconds(3);
  while (!NearDepthReplayAccess::RepairPauseReady(*node) && std::chrono::steady_clock::now() < ready_by) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  auto waited = std::async(std::launch::async, [&]() {return NearDepthReplayAccess::RepairWait(*node);});
  const auto paused_by = std::chrono::steady_clock::now()+std::chrono::seconds(3);
  while (!NearDepthReplayAccess::RepairPausedState(*node) && std::chrono::steady_clock::now() < paused_by) {
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  EXPECT_TRUE(NearDepthReplayAccess::RepairPausedState(*node));
  EXPECT_EQ(waited.wait_for(std::chrono::milliseconds(0)), std::future_status::timeout);
  deliver = true;
  const auto result = waited.wait_for(std::chrono::seconds(5));
  if (result != std::future_status::ready) {NearDepthReplayAccess::CancelPair(*node);}
  const bool accepted = waited.get();
  running = false; feedback.join(); executor.cancel(); spin.join();
  EXPECT_TRUE(accepted); EXPECT_EQ(requests.load(), 1u);
  EXPECT_TRUE(NearDepthReplayAccess::RepairConsistent(*node));
  EXPECT_FALSE(NearDepthReplayAccess::RepairWaiting(*node));
}

static moveit::core::RobotModelPtr SyntheticMountedModel(double height,bool rotated=false)
{
  const std::string xml="<robot name='mounted_fixture'><link name='world'/><link name='base_link'/>"
    "<link name='gripper_base'/><joint name='fixed_base_joint' type='fixed'>"
    "<parent link='world'/><child link='base_link'/><origin xyz='0 0 "+std::to_string(height)+
    "' rpy='"+(rotated ? std::string(".1 -.2 .3") : std::string("0 0 0"))+"'/></joint>"
    "<joint name='fixed_tool' type='fixed'><parent link='base_link'/><child link='gripper_base'/>"
    "<origin xyz='.04 -.02 .30' rpy='0 0 0'/></joint></robot>";
  const auto urdf=urdf::parseURDF(xml);
  if(!urdf)throw std::runtime_error("Synthetic URDF rejected");
  auto srdf=std::make_shared<srdf::Model>();
  if(!srdf->initString(*urdf,"<robot name='mounted_fixture'/>"))
    throw std::runtime_error("Synthetic SRDF rejected");
  return std::make_shared<moveit::core::RobotModel>(urdf,srdf);
}

TEST_F(NearDepthExecutor, FeedbackArrivesWithoutSpinningSharedExecutorAndPreservesSource)
{
  // No executor spins node's default/image/model callback groups in this
  // test. Only its reserved feedback thread can deliver these real DDS inputs.
  auto sender=std::make_shared<rclcpp::Node>("isolated_feedback_source");
  auto publisher=sender->create_publisher<sensor_msgs::msg::JointState>(
    "/joint_states",rclcpp::SensorDataQoS().keep_last(1));
  auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(3);
  while(publisher->get_subscription_count()==0 && std::chrono::steady_clock::now()<deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  ASSERT_GT(publisher->get_subscription_count(),0u);
  sensor_msgs::msg::JointState sample;
  sample.header.stamp.sec=1234567;sample.header.stamp.nanosec=890;
  sample.name={"joint1","joint2","joint3","joint4","joint5","joint6"};
  sample.position={.1,.2,-.3,.4,.5,-.6};
  deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
  sensor_msgs::msg::JointState received;
  do {
    publisher->publish(sample);
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    received=NearDepthReplayAccess::ReceivedJointSample(*node);
  } while(received.header.stamp.sec!=sample.header.stamp.sec &&
    std::chrono::steady_clock::now()<deadline);
  EXPECT_EQ(received.header,sample.header);
  EXPECT_EQ(received.name,sample.name);
  EXPECT_EQ(received.position,sample.position);
}

TEST_F(NearDepthExecutor, ExternalMountDoesNotShiftCurrentPoseInTargetReference)
{
  for(double height:{0.,.010,.123})for(bool rotated:{false,true}) {
    moveit::core::RobotState state(SyntheticMountedModel(height,rotated));
    state.setToDefaultValues();state.update();Eigen::Isometry3d pose;
    ASSERT_TRUE(NearDepthReplayAccess::ReferenceToolPose(*node,state,"base_link",pose));
    EXPECT_NEAR(pose.translation().x(),.04,1e-12);
    EXPECT_NEAR(pose.translation().y(),-.02,1e-12);
    EXPECT_NEAR(pose.translation().z(),.30,1e-12);
    EXPECT_LT((pose.linear()-Eigen::Matrix3d::Identity()).norm(),1e-12);
  }
}

TEST_F(NearDepthExecutor, RgbMicrostepIsInvariantToExternalBaseHeight)
{
  grasp_geometry::DirectedPose baseline;
  for(double height:{0.,.010}) {
    moveit::core::RobotState state(SyntheticMountedModel(height));
    state.setToDefaultValues();state.update();Eigen::Isometry3d pose;
    ASSERT_TRUE(NearDepthReplayAccess::ReferenceToolPose(*node,state,"base_link",pose));
    const grasp_geometry::DirectedPose current{{pose.translation().x(),pose.translation().y(),pose.translation().z()},
      {0,0,0,1}};
    auto goal=current;goal.origin[2]-=.020;
    const auto step=visual_grasp::CorrectedPoseStep(current,goal,{0,0,0},{0,0,.1358},.008,.01745,.03);
    EXPECT_NEAR(step.origin[2],.292,1e-12);
    if(height==0.)baseline=step;
    else for(std::size_t i=0;i<3;++i)EXPECT_NEAR(step.origin[i],baseline.origin[i],1e-12);
  }
}

TEST_F(NearDepthExecutor, CoarseCandidateSearchCannotRecurseOrAffectFrozenFineRoute)
{
  EXPECT_EQ(NearDepthReplayAccess::CoarseSearchGuard(*node,true,false,true,false),
    (std::pair<bool,bool>{false,true}));
  EXPECT_EQ(NearDepthReplayAccess::CoarseSearchGuard(*node,false,false,false,false),
    (std::pair<bool,bool>{false,true}));
  EXPECT_EQ(NearDepthReplayAccess::CoarseSearchGuard(*node,true,true,false,false),
    (std::pair<bool,bool>{false,true}));
  EXPECT_EQ(NearDepthReplayAccess::CoarseSearchGuard(*node,true,false,true,true),
    (std::pair<bool,bool>{false,false}));
}

TEST_F(NearDepthExecutor, MissingMeasuredReferenceFailsWithoutInventingWorldAlias)
{
  moveit::core::RobotState state(SyntheticMountedModel(.010));
  state.setToDefaultValues();state.update();Eigen::Isometry3d pose=Eigen::Isometry3d::Identity();
  EXPECT_FALSE(NearDepthReplayAccess::ReferenceToolPose(*node,state,"missing_frame",pose));
  EXPECT_TRUE(pose.matrix().isIdentity());
}

TEST_F(NearDepthExecutor, ExplicitWorldPoseStillIncludesExternalMount)
{
  moveit::core::RobotState state(SyntheticMountedModel(.010));
  state.setToDefaultValues();state.update();Eigen::Isometry3d pose;
  ASSERT_TRUE(NearDepthReplayAccess::ReferenceToolPose(*node,state,"world",pose));
  EXPECT_NEAR(pose.translation().z(),.310,1e-12);
}

TEST_F(NearDepthExecutor, RestoredCheckpointPreservesCenterMeasurementAndSpentBudgets)
{
  const auto model=NearDepthReplayAccess::CheckpointData(*node);
  ASSERT_TRUE(frozen_checkpoint::Valid(model));
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  const auto exported=NearDepthReplayAccess::ExportCheckpoint(*node);
  EXPECT_EQ(frozen_checkpoint::Encode(model),frozen_checkpoint::Encode(exported));
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node),frozen_checkpoint::Stamp(model.cube.source.header.stamp));
  EXPECT_DOUBLE_EQ(NearDepthReplayAccess::Travel(*node),.021);
}

TEST_F(NearDepthExecutor, CheckpointRestoreRejectsConfigCalibrationOrStopWithoutChangingLock)
{
  const auto model=NearDepthReplayAccess::CheckpointData(*node);
  const auto before=NearDepthReplayAccess::Lock(*node);
  auto wrong=model;wrong.session="other_supervisor";
  EXPECT_FALSE(NearDepthReplayAccess::InstallCheckpoint(*node,wrong));
  wrong=model;wrong.geometry_sha256=std::string(64,'b');
  EXPECT_FALSE(NearDepthReplayAccess::InstallCheckpoint(*node,wrong));
  wrong=model;wrong.calibration.fx+=1;
  EXPECT_FALSE(NearDepthReplayAccess::InstallCheckpoint(*node,wrong));
  NearDepthReplayAccess::CheckpointCancel(*node);
  EXPECT_FALSE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node),before);
}

TEST_F(NearDepthExecutor, OriginalRetreatIsRetainedAndExportedBeforeResume)
{
  auto model=NearDepthReplayAccess::CheckpointData(*node);
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  geometry_msgs::msg::PoseStamped p;p.header.frame_id="base_link";
  p.pose.position.x=.2;p.pose.position.y=-.01;p.pose.position.z=.18;p.pose.orientation.w=1.;
  ASSERT_TRUE(NearDepthReplayAccess::RetainRetreat(*node,p));
  const auto exported=NearDepthReplayAccess::ExportCheckpoint(*node);
  ASSERT_TRUE(exported.original_retreat_ready);
  EXPECT_EQ(exported.original_retreat.origin,(grasp_geometry::Point{.2,-.01,.18}));
  EXPECT_EQ(exported.cube.center,model.cube.center);
  EXPECT_EQ(exported.cube.source.header,model.cube.source.header);
}

TEST_F(NearDepthExecutor, OriginalRetreatSurvivesRepeatedResumeAndIgnoresTailMidpoint)
{
  auto model=NearDepthReplayAccess::CheckpointData(*node);model.original_retreat_ready=true;
  model.original_retreat={{.2,-.01,.18},{0,0,0,1}};
  for(int i=0;i<5;++i) {
    ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
    NearDepthReplayAccess::ResumeMode(*node);
    geometry_msgs::msg::PoseStamped tail;tail.header.frame_id="base_link";
    tail.pose.position.z=.12;tail.pose.orientation.w=1.;
    ASSERT_TRUE(NearDepthReplayAccess::RetainRetreat(*node,tail));
    geometry_msgs::msg::PoseStamped kept;
    ASSERT_TRUE(NearDepthReplayAccess::ResumeRetreat(*node,kept));
    EXPECT_EQ(kept.header.frame_id,"base_link");
    EXPECT_DOUBLE_EQ(kept.pose.position.x,.2);EXPECT_DOUBLE_EQ(kept.pose.position.y,-.01);
    EXPECT_DOUBLE_EQ(kept.pose.position.z,.18);
    const auto exported=NearDepthReplayAccess::ExportCheckpoint(*node);
    EXPECT_EQ(exported.original_retreat.origin,model.original_retreat.origin);
    EXPECT_EQ(exported.cube.source.header,model.cube.source.header);model=exported;
  }
}

TEST_F(NearDepthExecutor, MissingOriginalRetreatDoesNotBecomeResumeMidpointOrVerticalGuess)
{
  auto model=NearDepthReplayAccess::CheckpointData(*node);
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  NearDepthReplayAccess::ResumeMode(*node);
  geometry_msgs::msg::PoseStamped tail;tail.header.frame_id="base_link";
  tail.pose.position.z=.12;tail.pose.orientation.w=1.;
  EXPECT_FALSE(NearDepthReplayAccess::RetainRetreat(*node,tail));
  geometry_msgs::msg::PoseStamped out;out.header.frame_id="sentinel";
  EXPECT_FALSE(NearDepthReplayAccess::ResumeRetreat(*node,out));
  EXPECT_EQ(out.header.frame_id,"sentinel");
  EXPECT_FALSE(NearDepthReplayAccess::ExportCheckpoint(*node).original_retreat_ready);
}

TEST_F(NearDepthExecutor, OriginalRetreatRejectsWrongFrameInvalidPoseAndCancel)
{
  auto model=NearDepthReplayAccess::CheckpointData(*node);
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  geometry_msgs::msg::PoseStamped p;p.header.frame_id="world";p.pose.orientation.w=1.;
  EXPECT_FALSE(NearDepthReplayAccess::RetainRetreat(*node,p));
  p.header.frame_id="base_link";p.pose.orientation.w=0.;
  EXPECT_FALSE(NearDepthReplayAccess::RetainRetreat(*node,p));
  p.pose.orientation.w=1.;ASSERT_TRUE(NearDepthReplayAccess::RetainRetreat(*node,p));
  NearDepthReplayAccess::CheckpointCancel(*node);
  EXPECT_FALSE(NearDepthReplayAccess::ResumeRetreat(*node,p));
}

TEST_F(NearDepthExecutor, FrozenCheckpointWriterUsesActualExecutorSnapshot)
{
  const auto model=NearDepthReplayAccess::CheckpointData(*node);
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  char pattern[]="/tmp/piper_executor_checkpoint_XXXXXX";
  const auto made=::mkdtemp(pattern);ASSERT_NE(made,nullptr);
  const std::string directory=made,path=directory+"/model";
  NearDepthReplayAccess::CheckpointOutput(*node,path);
  ASSERT_TRUE(NearDepthReplayAccess::PersistCheckpoint(*node));
  frozen_checkpoint::Model restored;
  ASSERT_TRUE(frozen_checkpoint::Load(path,model.session,model.geometry_sha256,restored));
  EXPECT_EQ(frozen_checkpoint::Encode(restored),frozen_checkpoint::Encode(model));
  EXPECT_EQ(::unlink(path.c_str()),0);EXPECT_EQ(::rmdir(directory.c_str()),0);
}

TEST_F(NearDepthExecutor, ProvisionalFreezeCannotBeExportedAsACommittedCheckpoint)
{
  const auto model=NearDepthReplayAccess::CheckpointData(*node);
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  NearDepthReplayAccess::ProvisionalCheckpoint(*node);
  EXPECT_THROW(NearDepthReplayAccess::ExportCheckpoint(*node),std::invalid_argument);
}

TEST_F(NearDepthExecutor, ReviewedSegmentBeforeMotionCanStillPersistAndCannotRaiseResumeCap)
{
  const auto model=NearDepthReplayAccess::CheckpointData(*node);
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  NearDepthReplayAccess::ResumeBudget(*node,.03,.1);
  ASSERT_TRUE(NearDepthReplayAccess::ReserveResumeSegment(*node,.008));
  const auto reserved=NearDepthReplayAccess::ExportCheckpoint(*node);
  EXPECT_DOUBLE_EQ(reserved.camera_travel,model.camera_travel);
  EXPECT_DOUBLE_EQ(reserved.reviewed_camera_travel_m,.038);
  EXPECT_DOUBLE_EQ(reserved.reviewed_max_travel_m,.1);
  EXPECT_TRUE(frozen_checkpoint::Valid(reserved));
  EXPECT_FALSE(NearDepthReplayAccess::ReserveResumeSegment(*node,.08));
  EXPECT_TRUE(NearDepthReplayAccess::TravelReviewRequested(*node));
  EXPECT_EQ(frozen_checkpoint::Encode(NearDepthReplayAccess::ExportCheckpoint(*node)),frozen_checkpoint::Encode(reserved));
}

TEST_F(NearDepthExecutor, ResumedLedgerCanConsumeOriginalSlackWithoutRaisingAbsoluteCap)
{
  const auto model=NearDepthReplayAccess::CheckpointData(*node);
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  NearDepthReplayAccess::ResumeBudget(*node,.065,.1);
  ASSERT_TRUE(NearDepthReplayAccess::ReserveResumeSegment(*node,.01));
  auto reserved=NearDepthReplayAccess::ExportCheckpoint(*node);
  EXPECT_DOUBLE_EQ(reserved.reviewed_camera_travel_m,.075);
  EXPECT_DOUBLE_EQ(reserved.reviewed_max_travel_m,.1);
  ASSERT_TRUE(NearDepthReplayAccess::ReserveResumeSegment(*node,.025));
  reserved=NearDepthReplayAccess::ExportCheckpoint(*node);
  EXPECT_NEAR(reserved.reviewed_camera_travel_m,.1,1e-12);
  EXPECT_DOUBLE_EQ(reserved.reviewed_max_travel_m,.1);
  EXPECT_FALSE(NearDepthReplayAccess::ReserveResumeSegment(*node,.001));
  EXPECT_TRUE(NearDepthReplayAccess::TravelReviewRequested(*node));
  EXPECT_EQ(frozen_checkpoint::Encode(NearDepthReplayAccess::ExportCheckpoint(*node)),
    frozen_checkpoint::Encode(reserved));
  EXPECT_EQ(reserved.cube.source.header.stamp,model.cube.source.header.stamp);
  EXPECT_DOUBLE_EQ(reserved.cube.center.z,model.cube.center.z);
}

TEST_F(NearDepthExecutor, TravelReviewIsPlanningOnlyAndCannotPublishEvenWithMissingRobot)
{
  NearDepthReplayAccess::TravelReviewOnly(*node,true);
  EXPECT_FALSE(NearDepthReplayAccess::ReviewOutputGuard(*node));
  EXPECT_FALSE(NearDepthReplayAccess::InvalidRemainingReview(*node));
  NearDepthReplayAccess::TravelReviewOnly(*node,false);
}

TEST_F(NearDepthExecutor, TravelReviewAllowsCurrentRgbOnlyWithoutRenewingFrozenSourceOrTravelPermission)
{
  const auto model=NearDepthReplayAccess::CheckpointData(*node);
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  NearDepthReplayAccess::ResumeBudget(*node,.14,.15);
  NearDepthReplayAccess::Travel(*node,.16);
  NearDepthReplayAccess::Inputs(*node,false);
  geometry_msgs::msg::PointStamped p;bool predicted=false;
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node,predicted,p));
  EXPECT_TRUE(NearDepthReplayAccess::TravelReviewRequested(*node));
  NearDepthReplayAccess::TravelReviewOnly(*node,true);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node,predicted,p));
  EXPECT_TRUE(predicted);
  NearDepthReplayAccess::TravelReviewOnly(*node,false);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node),frozen_checkpoint::Stamp(model.cube.source.header.stamp));
  EXPECT_NEAR(NearDepthReplayAccess::Travel(*node),.16,1e-12);
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node,predicted,p));
}

TEST_F(NearDepthExecutor, TravelReviewDoesNotWaiveLostRgbOrMissingJoint)
{
  const auto model=NearDepthReplayAccess::CheckpointData(*node);
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  NearDepthReplayAccess::ResumeBudget(*node,.14,.15);
  NearDepthReplayAccess::Travel(*node,.16);
  NearDepthReplayAccess::TravelReviewOnly(*node,true);
  geometry_msgs::msg::PointStamped p;bool predicted=false;
  NearDepthReplayAccess::Inputs(*node,false);NearDepthReplayAccess::LostRGB(*node);
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node,predicted,p));
  NearDepthReplayAccess::Inputs(*node,false);NearDepthReplayAccess::MissingAxis(*node);
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node,predicted,p));
  NearDepthReplayAccess::TravelReviewOnly(*node,false);
}

TEST_F(NearDepthExecutor, TravelReviewCannotClassifyAnEmittedPathOrExpiredModelAsUnissuedTravel)
{
  const auto model=NearDepthReplayAccess::CheckpointData(*node);
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  NearDepthReplayAccess::ResumeBudget(*node,.14,.15);
  NearDepthReplayAccess::Travel(*node,.16);
  NearDepthReplayAccess::Inputs(*node,false);
  NearDepthReplayAccess::EmittedPathActive(*node,true);
  geometry_msgs::msg::PointStamped p;bool predicted=false;
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node,predicted,p));
  EXPECT_FALSE(NearDepthReplayAccess::TravelReviewRequested(*node));
  NearDepthReplayAccess::EmittedPathActive(*node,false);
  NearDepthReplayAccess::OldSeed(*node,101);
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node,predicted,p));
  EXPECT_FALSE(NearDepthReplayAccess::TravelReviewRequested(*node));
}

TEST_F(NearDepthExecutor, ProvenUnissuedLedgerReleasePersistsButRetainsActualAndPriorTravel)
{
  const auto model=NearDepthReplayAccess::CheckpointData(*node);
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  NearDepthReplayAccess::ResumeBudget(*node,.065,.1);
  char pattern[]="/tmp/piper_unissued_ledger_XXXXXX";
  const auto made=::mkdtemp(pattern);ASSERT_NE(made,nullptr);
  const std::string directory=made,path=directory+"/model";
  NearDepthReplayAccess::CheckpointOutput(*node,path);
  for(int i=0;i<10;++i) {
    ASSERT_TRUE(NearDepthReplayAccess::ReserveResumeSegment(*node,.01));
    ASSERT_TRUE(NearDepthReplayAccess::ReleaseUnissued(*node,.065,.1));
  }
  NearDepthReplayAccess::Travel(*node,.068);
  ASSERT_TRUE(NearDepthReplayAccess::ReserveResumeSegment(*node,.01));
  ASSERT_TRUE(NearDepthReplayAccess::ReleaseUnissued(*node,.065,.1));
  frozen_checkpoint::Model restored;
  ASSERT_TRUE(frozen_checkpoint::Load(path,model.session,model.geometry_sha256,restored));
  EXPECT_DOUBLE_EQ(restored.reviewed_camera_travel_m,.068);
  EXPECT_DOUBLE_EQ(restored.camera_travel,.068);
  EXPECT_DOUBLE_EQ(restored.reviewed_max_travel_m,.1);
  EXPECT_EQ(restored.cube.source.header.stamp,model.cube.source.header.stamp);
  EXPECT_DOUBLE_EQ(restored.cube.center.z,model.cube.center.z);
  EXPECT_EQ(::unlink(path.c_str()),0);EXPECT_EQ(::rmdir(directory.c_str()),0);
}

TEST_F(NearDepthExecutor, FrozenResumeRequiresFreshSixAxesAndOpenGripperTogether)
{
  NearDepthReplayAccess::OpenForResume(*node);
  EXPECT_TRUE(NearDepthReplayAccess::ResumeFeedback(*node));
  NearDepthReplayAccess::BadOpening(*node);
  EXPECT_FALSE(NearDepthReplayAccess::ResumeFeedback(*node));
  NearDepthReplayAccess::Inputs(*node);NearDepthReplayAccess::OpenForResume(*node);
  NearDepthReplayAccess::MissingAxis(*node);
  EXPECT_FALSE(NearDepthReplayAccess::ResumeFeedback(*node));
  NearDepthReplayAccess::Inputs(*node);NearDepthReplayAccess::OpenForResume(*node);
  NearDepthReplayAccess::StaleGripperForResume(*node);
  EXPECT_FALSE(NearDepthReplayAccess::ResumeFeedback(*node));
  NearDepthReplayAccess::Inputs(*node);NearDepthReplayAccess::OpenForResume(*node);
  NearDepthReplayAccess::AgeFeedback(*node,2.);
  EXPECT_FALSE(NearDepthReplayAccess::ResumeFeedback(*node));
}

TEST_F(NearDepthExecutor, InstalledModelAndFreshFeedbackDoNotGrantResumeAuthority)
{
  const auto model=NearDepthReplayAccess::CheckpointData(*node);
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  NearDepthReplayAccess::OpenForResume(*node);
  EXPECT_TRUE(NearDepthReplayAccess::ResumeFeedback(*node));
  EXPECT_FALSE(NearDepthReplayAccess::ResumeReady(*node));
  EXPECT_FALSE(NearDepthReplayAccess::WorkerActive(*node));
}

// Real service request/response in domain 78. This fixture has no MoveGroup,
// trajectory server or robot receiver. Negative requests must never launch a worker.
TEST_F(NearDepthExecutor, ActualFrozenServiceRejectsWithoutPermitAndStartsNoWorker)
{
  auto client_node=std::make_shared<rclcpp::Node>("offline_frozen_service_client");
  auto client=client_node->create_client<std_srvs::srv::Trigger>("/grasp_lift_executor/resume_frozen");
  rclcpp::executors::MultiThreadedExecutor executor(rclcpp::ExecutorOptions(),4);
  executor.add_node(node);executor.add_node(client_node);
  std::thread spin([&](){executor.spin();});
  struct Cleanup {
    rclcpp::executors::MultiThreadedExecutor & executor;std::thread & spin;
    ~Cleanup(){executor.cancel();if(spin.joinable()){spin.join();}}
  } cleanup{executor,spin};
  ASSERT_TRUE(client->wait_for_service(std::chrono::seconds(3)));
  auto request=std::make_shared<std_srvs::srv::Trigger::Request>();
  auto result=client->async_send_request(request);
  ASSERT_EQ(result.wait_for(std::chrono::seconds(3)),std::future_status::ready);
  const auto response=result.get();
  EXPECT_FALSE(response->success);
  EXPECT_NE(response->message.find("Frozen resume rejected"),std::string::npos);
  EXPECT_FALSE(NearDepthReplayAccess::WorkerActive(*node));
}

TEST_F(NearDepthExecutor, OrdinaryExecuteStillRequiresNewDepthEvenWithInstalledModel)
{
  const auto model=NearDepthReplayAccess::CheckpointData(*node);
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  NearDepthReplayAccess::AlignWithoutDepth(*node);
  auto client_node=std::make_shared<rclcpp::Node>("offline_normal_execute_client");
  auto client=client_node->create_client<std_srvs::srv::Trigger>("/grasp_lift_executor/execute");
  rclcpp::executors::MultiThreadedExecutor executor(rclcpp::ExecutorOptions(),4);
  executor.add_node(node);executor.add_node(client_node);
  std::thread spin([&](){executor.spin();});
  struct Cleanup {
    rclcpp::executors::MultiThreadedExecutor & executor;std::thread & spin;
    ~Cleanup(){executor.cancel();if(spin.joinable()){spin.join();}}
  } cleanup{executor,spin};
  ASSERT_TRUE(client->wait_for_service(std::chrono::seconds(3)));
  auto result=client->async_send_request(std::make_shared<std_srvs::srv::Trigger::Request>());
  ASSERT_EQ(result.wait_for(std::chrono::seconds(3)),std::future_status::ready);
  const auto response=result.get();
  EXPECT_FALSE(response->success);
  EXPECT_NE(response->message.find("fresh, stable, unclipped RGB-D target"),std::string::npos);
  EXPECT_FALSE(NearDepthReplayAccess::WorkerActive(*node));
}

TEST_F(NearDepthExecutor, RestoredCheckpointCanObserveFreshRgbWithoutNewDepth)
{
  const auto model=NearDepthReplayAccess::CheckpointData(*node);
  NearDepthReplayAccess::Inputs(*node,false);
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  bool predicted=false;geometry_msgs::msg::PointStamped point;
  EXPECT_TRUE(NearDepthReplayAccess::Observe(*node,predicted,point));
  EXPECT_TRUE(predicted);
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node).header,model.cube.source.header);
}

TEST_F(NearDepthExecutor, RestoredCheckpointDoesNotOverrideStaleActualFeedback)
{
  const auto model=NearDepthReplayAccess::CheckpointData(*node);
  NearDepthReplayAccess::Inputs(*node,false);
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  NearDepthReplayAccess::AgeFeedback(*node,2.0);
  bool predicted=false;geometry_msgs::msg::PointStamped point;
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node,predicted,point));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node).header,model.cube.source.header);
}

TEST_F(NearDepthExecutor, RestoredCheckpointDoesNotReplenishExpiredReviewedModelAge)
{
  auto model=NearDepthReplayAccess::CheckpointData(*node);model.reviewed_max_age_s=.01;
  NearDepthReplayAccess::Inputs(*node,false);
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,model));
  bool predicted=false;geometry_msgs::msg::PointStamped point;
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node,predicted,point));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node).header,model.cube.source.header);
}

TEST_F(NearDepthExecutor, FreshRgbCallbackContinuesWhileDefaultGroupIsBusy)
{
  // Actual DDS callback scheduling, domain 78 only. No MoveGroup, robot SDK,
  // trajectory, enable or gripper client is constructed or invoked.
  auto probe = std::make_shared<rclcpp::Node>("offline_rgb_callback_probe");
  auto publisher = probe->create_publisher<geometry_msgs::msg::PolygonStamped>(
    "/brain_robot_vision/raw_color_bbox", rclcpp::QoS(1).reliable());
  std::atomic<bool> entered{false}, release{false}, claimed{false};
  auto blocker = node->create_wall_timer(std::chrono::milliseconds(10), [&]() {
      if (claimed.exchange(true)) {return;}
      entered = true;
      while (!release.load()) {std::this_thread::sleep_for(std::chrono::milliseconds(1));}
    });
  blocker->cancel();
  rclcpp::executors::MultiThreadedExecutor executor(rclcpp::ExecutorOptions(), 4);
  executor.add_node(node);
  std::thread spin([&]() {executor.spin();});
  struct Cleanup {
    std::atomic<bool> & release;
    rclcpp::executors::MultiThreadedExecutor & executor;
    std::thread & spin;
    ~Cleanup() {release = true; executor.cancel(); if (spin.joinable()) {spin.join();}}
  } cleanup{release, executor, spin};
  const auto until = [](auto predicate, double seconds) {
      const auto end = std::chrono::steady_clock::now()+std::chrono::duration<double>(seconds);
      while (!predicate() && std::chrono::steady_clock::now() < end) {
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
      }
      return predicate();
    };
  ASSERT_TRUE(until([&]() {return publisher->get_subscription_count() > 0;}, 3.));
  geometry_msgs::msg::PolygonStamped message;
  message.header.frame_id = "camera_color_optical_frame";
  for (const auto & xy : {std::pair<float,float>{.4,.4}, {.6,.4}, {.6,.6}, {.4,.6}}) {
    geometry_msgs::msg::Point32 point; point.x=xy.first; point.y=xy.second;
    message.polygon.points.push_back(point);
  }
  message.header.stamp = node->now();
  const auto first = rclcpp::Time(message.header.stamp).nanoseconds();
  publisher->publish(message);
  ASSERT_TRUE(until([&]() {return NearDepthReplayAccess::RawStamp(*node) >= first;}, 2.));
  blocker->reset();
  ASSERT_TRUE(until([&]() {return entered.load();}, 1.));
  message.header.stamp = node->now();
  const auto fresh = rclcpp::Time(message.header.stamp).nanoseconds();
  ASSERT_GT(fresh, first);
  publisher->publish(message);
  // A fresh RGB message must not wait behind a blocked unrelated callback.
  // Old single-group wiring deterministically exceeds the original 0.6 s
  // freshness limit here; no timestamp or threshold is changed by this test.
  EXPECT_TRUE(until([&]() {return NearDepthReplayAccess::RawStamp(*node) >= fresh;}, .65));
}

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

TEST_F(NearDepthExecutor, CoarseAcquisitionCanOutlastOneFrameWithoutAcceptingStaleFrame)
{
  NearDepthReplayAccess::Automatic(*node);NearDepthReplayAccess::Coarse(*node);
  NearDepthReplayAccess::LostRGB(*node);
  std::atomic<bool> stop{false};
  std::thread arrival([&]() {
    const auto start=std::chrono::steady_clock::now();bool delivered=false;
    while(!stop) {
      NearDepthReplayAccess::RefreshCoarseFeedback(*node);
      if(!delivered && std::chrono::steady_clock::now()-start>std::chrono::milliseconds(200)) {
        NearDepthReplayAccess::NewCoarseSnapshot(*node);delivered=true;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
  });
  const auto start=std::chrono::steady_clock::now();
  const bool accepted=NearDepthReplayAccess::WaitCoarse(*node,.6,.08);
  const auto elapsed=std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count();
  stop=true;arrival.join();
  EXPECT_TRUE(accepted);EXPECT_GT(elapsed,.15);EXPECT_LT(elapsed,.6);
}

TEST_F(NearDepthExecutor, CoarseAcquisitionNeverRejuvenatesMissingImage)
{
  NearDepthReplayAccess::Automatic(*node);NearDepthReplayAccess::Coarse(*node);
  NearDepthReplayAccess::LostRGB(*node);
  std::atomic<bool> stop{false};
  std::thread feedback([&]() {
    while(!stop) {NearDepthReplayAccess::RefreshCoarseFeedback(*node);
      std::this_thread::sleep_for(std::chrono::milliseconds(10));}
  });
  const bool accepted=NearDepthReplayAccess::WaitCoarse(*node,.15,.08);
  stop=true;feedback.join();EXPECT_FALSE(accepted);
}

TEST_F(NearDepthExecutor, CoarseAcquisitionStopsForStaleFeedbackAndCancellation)
{
  NearDepthReplayAccess::Automatic(*node);NearDepthReplayAccess::Coarse(*node);
  NearDepthReplayAccess::AgeFeedback(*node,2.);
  EXPECT_FALSE(NearDepthReplayAccess::WaitCoarse(*node,.5,.08));
  NearDepthReplayAccess::Inputs(*node);NearDepthReplayAccess::CancelPair(*node);
  EXPECT_FALSE(NearDepthReplayAccess::WaitCoarse(*node,.5,.08));
}

TEST_F(NearDepthExecutor, PreOutputStaleObservationReportsDiscardWithoutPublishingOrCancelling)
{
  NearDepthReplayAccess::Automatic(*node);NearDepthReplayAccess::Coarse(*node);
  geometry_msgs::msg::PointStamped reference;bool predicted=false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node,predicted,reference));
  NearDepthReplayAccess::CoarseMotion(*node);
  NearDepthReplayAccess::AgeFeedback(*node,2.);
  bool pre_output=false;
  testing::internal::CaptureStderr();
  EXPECT_FALSE(NearDepthReplayAccess::ExecuteAdmissionFixture(*node,pre_output));
  const auto log=testing::internal::GetCapturedStderr();
  EXPECT_TRUE(pre_output);EXPECT_FALSE(NearDepthReplayAccess::Cancelled(*node));
  EXPECT_EQ(log.find("Real arm trajectory endpoint:"),std::string::npos);
}

TEST_F(NearDepthExecutor, ObservationLossAfterPublicationCannotAuthorizePreOutputRetry)
{
  NearDepthReplayAccess::Automatic(*node);NearDepthReplayAccess::Coarse(*node);
  geometry_msgs::msg::PointStamped reference;bool predicted=false;
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node,predicted,reference));
  NearDepthReplayAccess::CoarseMotion(*node);
  bool pre_output=true;
  testing::internal::CaptureStderr();
  EXPECT_FALSE(NearDepthReplayAccess::ExecuteAdmissionFixture(*node,pre_output));
  const auto log=testing::internal::GetCapturedStderr();
  EXPECT_FALSE(pre_output);EXPECT_TRUE(NearDepthReplayAccess::Cancelled(*node));
  EXPECT_NE(log.find("Real arm trajectory endpoint:"),std::string::npos);
}

TEST_F(NearDepthExecutor, CancellationCannotPublishOrAuthorizePreOutputRetry)
{
  NearDepthReplayAccess::Automatic(*node);NearDepthReplayAccess::Coarse(*node);
  NearDepthReplayAccess::CancelPair(*node);
  bool pre_output=true;
  testing::internal::CaptureStderr();
  EXPECT_FALSE(NearDepthReplayAccess::ExecuteAdmissionFixture(*node,pre_output));
  const auto log=testing::internal::GetCapturedStderr();
  EXPECT_FALSE(pre_output);EXPECT_TRUE(NearDepthReplayAccess::Cancelled(*node));
  EXPECT_EQ(log.find("Real arm trajectory endpoint:"),std::string::npos);
}

TEST_F(NearDepthExecutor, CoarseAcquisitionHoldsForNewFeedbackInsteadOfFaultingOnOneOldSample)
{
  NearDepthReplayAccess::Automatic(*node);NearDepthReplayAccess::Coarse(*node);
  NearDepthReplayAccess::AgeFeedback(*node,2.);
  std::thread arrival([&]() {
    std::this_thread::sleep_for(std::chrono::milliseconds(120));
    NearDepthReplayAccess::NewCoarseSnapshot(*node);
  });
  const bool accepted=NearDepthReplayAccess::WaitCoarse(*node,.5,.2);
  arrival.join();EXPECT_TRUE(accepted);
}

TEST_F(NearDepthExecutor, ActualTfListenerReceivesBestEffortWhileDefaultGroupIsBlocked)
{
  auto pub_node=std::make_shared<rclcpp::Node>("synthetic_tf_only");
  auto pub=pub_node->create_publisher<tf2_msgs::msg::TFMessage>("/tf",rclcpp::QoS(1).best_effort());
  std::atomic<bool> entered{false},release{false};
  auto timer=node->create_wall_timer(std::chrono::milliseconds(1),[&]() {
    entered=true;
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(3);
    while(!release && std::chrono::steady_clock::now()<end)
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
  });
  rclcpp::executors::SingleThreadedExecutor executor;executor.add_node(node);
  std::thread spinning([&]() {executor.spin();});
  const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
  while((!entered || !pub->get_subscription_count()) && std::chrono::steady_clock::now()<deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  const auto baseline=node->now()-rclcpp::Duration::from_seconds(1.);
  for(int i=0;i<2;++i) {
    geometry_msgs::msg::TransformStamped t;t.header.frame_id="fixture_root";
    t.child_frame_id="fixture_tip";
    t.header.stamp=baseline+rclcpp::Duration::from_seconds(.1*i);
    t.transform.rotation.w=1.;t.transform.translation.x=.05*i;
    tf2_msgs::msg::TFMessage message;message.transforms={t};pub->publish(message);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  }
  const auto stamp=(baseline+rclcpp::Duration::from_seconds(.05)).nanoseconds();
  bool matched=false;
  while(!matched && std::chrono::steady_clock::now()<deadline) {
    matched=NearDepthReplayAccess::ExactFixtureTf(*node,stamp);
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  release=true;timer->cancel();executor.cancel();spinning.join();
  EXPECT_TRUE(entered);EXPECT_TRUE(matched);
}

TEST_F(NearDepthExecutor, ActualFeedbackSubscriptionRunsWhileDefaultCallbackIsBlocked)
{
  auto publisher_node=std::make_shared<rclcpp::Node>("synthetic_feedback_only");
  auto publisher=publisher_node->create_publisher<sensor_msgs::msg::JointState>(
    "/joint_states",rclcpp::SensorDataQoS().keep_last(1));
  std::atomic<bool> entered{false},release{false};
  auto blocker=node->create_wall_timer(std::chrono::milliseconds(1),[&]() {
    entered=true;
    const auto end=std::chrono::steady_clock::now()+std::chrono::seconds(2);
    while(!release && std::chrono::steady_clock::now()<end) {
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  });
  rclcpp::executors::MultiThreadedExecutor executor(rclcpp::ExecutorOptions(),4);
  executor.add_node(node);executor.add_node(publisher_node);
  std::thread spinning([&]() {executor.spin();});
  const auto entry_deadline=std::chrono::steady_clock::now()+std::chrono::seconds(1);
  while(!entered && std::chrono::steady_clock::now()<entry_deadline) {
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  NearDepthReplayAccess::Automatic(*node);NearDepthReplayAccess::Coarse(*node);
  NearDepthReplayAccess::NewCoarseSnapshot(*node);
  NearDepthReplayAccess::AgeFeedback(*node,2.);
  sensor_msgs::msg::JointState message;message.header.stamp=node->now();
  message.name={"joint1","joint2","joint3","joint4","joint5","joint6"};
  message.position={0,0,0,0,0,0};
  publisher->publish(message);
  const bool accepted=NearDepthReplayAccess::WaitCoarse(*node,.3,.3);
  release=true;blocker->cancel();executor.cancel();spinning.join();
  EXPECT_TRUE(entered);EXPECT_TRUE(accepted);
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

TEST_F(NearDepthExecutor, TerminalRgbDepthCannotBeSkippedButLateralToleranceIsNotTightened)
{
  namespace gg = brain_robot_pick_place::grasp_geometry;
  gg::DirectedPose current{{.3, -.1, .2}, {0, 0, 0, 1}}, nominal = current;
  nominal.origin[2] += .004229614497;
  ASSERT_TRUE(NearDepthReplayAccess::WaypointReached(current, nominal));
  EXPECT_FALSE(NearDepthReplayAccess::CaptureWaypointReached(current, nominal));
  nominal = current; nominal.origin[0] += .007; nominal.origin[2] += .0019;
  EXPECT_TRUE(NearDepthReplayAccess::CaptureWaypointReached(current, nominal));
  // A world-X error is axial when the tool's Z axis points along world X.
  current.orientation = {0., std::sin(std::acos(-1.)/4.), 0., std::cos(std::acos(-1.)/4.)};
  nominal = current; nominal.origin[0] += .004229614497;
  ASSERT_TRUE(NearDepthReplayAccess::WaypointReached(current, nominal));
  EXPECT_FALSE(NearDepthReplayAccess::CaptureWaypointReached(current, nominal));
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

TEST_F(NearDepthExecutor, CenterHandoffChargesOldTravelButOnlyAuthorizesFullPathPlanning)
{
  const auto original_stamp = NearDepthReplayAccess::CenterHandoffFixture(*node);
  const auto locked = NearDepthReplayAccess::Lock(*node);
  ASSERT_TRUE(NearDepthReplayAccess::QualityFreeze(*node));
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), original_stamp);
  EXPECT_EQ(NearDepthReplayAccess::SeedImageStamp(*node), original_stamp);
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), locked);
  EXPECT_NEAR(NearDepthReplayAccess::Travel(*node), .066867808, 1e-9);
  EXPECT_FALSE(NearDepthReplayAccess::AllowanceReady(*node));
  bool predicted = false; geometry_msgs::msg::PointStamped p;
  // Planning-only is NOT observation/output admission: the original 30mm
  // gate still rejects until a complete checked-path allowance exists.
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node, predicted, p));
  // Fixture supplies consumed history + 20mm checked path + original extra.
  NearDepthReplayAccess::ReviewedAllowance(*node, .066867808 + .020);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  EXPECT_TRUE(predicted);
  EXPECT_EQ(p, locked);
  EXPECT_NEAR(NearDepthReplayAccess::Travel(*node), .066867808, 1e-9); // No double charge.
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::ShiftCameraZ(*node, .076867808);
  ASSERT_TRUE(NearDepthReplayAccess::Observe(*node, predicted, p));
  EXPECT_NEAR(NearDepthReplayAccess::Travel(*node), .076867808, 1e-9);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), original_stamp);
  NearDepthReplayAccess::AgeFeedback(*node, 1.0);
  EXPECT_FALSE(NearDepthReplayAccess::Observe(*node, predicted, p));
}

TEST_F(NearDepthExecutor, CenterHandoffStillRequiresLiveIdentityAndActualFeedback)
{
  NearDepthReplayAccess::CenterHandoffFixture(*node);
  NearDepthReplayAccess::LostRGB(*node);
  EXPECT_FALSE(NearDepthReplayAccess::QualityFreeze(*node));
  NearDepthReplayAccess::Inputs(*node, false);
  NearDepthReplayAccess::MissingAxis(*node);
  EXPECT_FALSE(NearDepthReplayAccess::QualityFreeze(*node));
}

TEST_F(NearDepthExecutor, GuidanceFarQualityHandoffDoesNotAuthorizeFinalCenter)
{
  const auto source=NearDepthReplayAccess::CenterHandoffFixture(*node,.005);
  ASSERT_TRUE(NearDepthReplayAccess::QualityFreeze(*node));
  EXPECT_TRUE(NearDepthReplayAccess::Frozen(*node));
  EXPECT_FALSE(NearDepthReplayAccess::FinalCenterReady(*node));
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node),source);
}

TEST_F(NearDepthExecutor, GuidancePurposeIsPreservedByActualExecutorExportInstall)
{
  auto m=NearDepthReplayAccess::CheckpointData(*node);m.final_center_ready=false;
  for(int i=0;i<5;++i) {
    ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,m));
    EXPECT_FALSE(NearDepthReplayAccess::FinalCenterReady(*node));
    m=NearDepthReplayAccess::ExportCheckpoint(*node);EXPECT_FALSE(m.final_center_ready);
  }
  m.final_center_ready=true;ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,m));
  EXPECT_TRUE(NearDepthReplayAccess::FinalCenterReady(*node));
}

TEST_F(NearDepthExecutor, GuidanceThreeNearCentersCommitNewSourceOnlyOnThird)
{
  const auto old=NearDepthReplayAccess::CenterHandoffFixture(*node,.005);
  ASSERT_TRUE(NearDepthReplayAccess::QualityFreeze(*node));
  const auto locked=NearDepthReplayAccess::Lock(*node);
  for(int i=0;i<2;++i) {
    NearDepthReplayAccess::GuidanceCenterInput(*node);
    EXPECT_EQ(NearDepthReplayAccess::GuidancePromotion(*node),0);
    EXPECT_EQ(NearDepthReplayAccess::GuidanceHistory(*node),std::size_t(i+1));
    EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node),old);
    EXPECT_EQ(NearDepthReplayAccess::Lock(*node),locked);
    EXPECT_FALSE(NearDepthReplayAccess::FinalCenterReady(*node));
  }
  NearDepthReplayAccess::ResumeMode(*node);
  NearDepthReplayAccess::GuidanceCenterInput(*node);
  ASSERT_EQ(NearDepthReplayAccess::GuidancePromotion(*node),1);
  EXPECT_TRUE(NearDepthReplayAccess::FinalCenterReady(*node));
  EXPECT_GT(NearDepthReplayAccess::SeedStamp(*node),old);
  EXPECT_FALSE(NearDepthReplayAccess::AllowanceReady(*node)); // New complete plan still required.
  EXPECT_FALSE(NearDepthReplayAccess::ResumeActive(*node));
  EXPECT_NEAR(NearDepthReplayAccess::Lock(*node).point.z,.18,1e-9);
}

TEST_F(NearDepthExecutor, GuidanceRepeatedFrameIsNotThreeNearMeasurements)
{
  NearDepthReplayAccess::CenterHandoffFixture(*node,.005);ASSERT_TRUE(NearDepthReplayAccess::QualityFreeze(*node));
  NearDepthReplayAccess::GuidanceCenterInput(*node);
  for(int i=0;i<5;++i)EXPECT_EQ(NearDepthReplayAccess::GuidancePromotion(*node),0);
  EXPECT_EQ(NearDepthReplayAccess::GuidanceHistory(*node),1U);
  EXPECT_FALSE(NearDepthReplayAccess::FinalCenterReady(*node));
}

TEST_F(NearDepthExecutor, GuidanceFarCentersCannotBecomeFinalEvenWhenConsistent)
{
  const auto old=NearDepthReplayAccess::CenterHandoffFixture(*node,.005);
  ASSERT_TRUE(NearDepthReplayAccess::QualityFreeze(*node));
  for(int i=0;i<3;++i) {
    NearDepthReplayAccess::GuidanceCenterInput(*node,.3);
    EXPECT_EQ(NearDepthReplayAccess::GuidancePromotion(*node),0);
  }
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node),old);
  EXPECT_EQ(NearDepthReplayAccess::GuidanceHistory(*node),0U);
}

TEST_F(NearDepthExecutor, GuidanceMissingCenterAndStaleFeedbackCannotMutateModel)
{
  const auto old=NearDepthReplayAccess::CenterHandoffFixture(*node,.005);
  ASSERT_TRUE(NearDepthReplayAccess::QualityFreeze(*node));
  const auto locked=NearDepthReplayAccess::Lock(*node);
  NearDepthReplayAccess::GuidanceCenterInput(*node);NearDepthReplayAccess::RepairMissingCenter(*node);
  EXPECT_EQ(NearDepthReplayAccess::GuidancePromotion(*node),0);
  NearDepthReplayAccess::GuidanceCenterInput(*node);NearDepthReplayAccess::AgeFeedback(*node,1.0);
  EXPECT_EQ(NearDepthReplayAccess::GuidancePromotion(*node),0);
  EXPECT_EQ(NearDepthReplayAccess::GuidanceHistory(*node),0U);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node),old);
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node),locked);
  EXPECT_TRUE(NearDepthReplayAccess::Frozen(*node));
}

TEST_F(NearDepthExecutor, GuidanceHoldNeverClosesWhenNearCenterCannotBeProduced)
{
  const auto old=NearDepthReplayAccess::CenterHandoffFixture(*node,.005);
  ASSERT_TRUE(NearDepthReplayAccess::QualityFreeze(*node));
  NearDepthReplayAccess::MissingAllNewDepth(*node);
  NearDepthReplayAccess::GroupAcquisitionWindow(*node,.06);
  EXPECT_FALSE(NearDepthReplayAccess::GuidanceHold(*node));
  EXPECT_FALSE(NearDepthReplayAccess::FinalCenterReady(*node));
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node),old);
}

TEST_F(NearDepthExecutor, GuidanceFinalModelDoesNotRequireAnyNewDepth)
{
  auto m=NearDepthReplayAccess::CheckpointData(*node);m.final_center_ready=true;
  ASSERT_TRUE(NearDepthReplayAccess::InstallCheckpoint(*node,m));
  NearDepthReplayAccess::MissingAllNewDepth(*node);
  EXPECT_EQ(NearDepthReplayAccess::GuidancePromotion(*node),1);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node),frozen_checkpoint::Stamp(m.cube.source.header.stamp));
}

TEST_F(NearDepthExecutor, PriorityHandoffFreezesExistingCentersWithoutNewDepthOrCenter)
{
  const auto source = NearDepthReplayAccess::CenterHandoffFixture(*node, .005);
  const auto target = NearDepthReplayAccess::Lock(*node);
  NearDepthReplayAccess::PregraspBoundary(*node);
  NearDepthReplayAccess::MissingAllNewDepth(*node);
  bool frozen = false;
  EXPECT_FALSE(NearDepthReplayAccess::PriorityHandoff(*node, frozen));
  ASSERT_TRUE(frozen);
  EXPECT_TRUE(NearDepthReplayAccess::Frozen(*node));
  EXPECT_EQ(NearDepthReplayAccess::Lock(*node), target);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), source);
  EXPECT_FALSE(NearDepthReplayAccess::AllowanceReady(*node));
}

TEST_F(NearDepthExecutor, ThirdReliableFarFrameContinuesCoarseWithoutPrematureFreeze)
{
  for (int i = 0; i < 2; ++i) {
    NearDepthReplayAccess::RepairFreshInput(*node, .8);
    int64_t stamp = 0;
    ASSERT_TRUE(NearDepthReplayAccess::ObservePair(*node, stamp));
  }
  ASSERT_EQ(NearDepthReplayAccess::QualityHistorySize(*node), 2u);
  NearDepthReplayAccess::RepairFreshInput(*node, .8);
  bool frozen = false;
  EXPECT_TRUE(NearDepthReplayAccess::PriorityHandoff(*node, frozen));
  EXPECT_FALSE(frozen);
  EXPECT_FALSE(NearDepthReplayAccess::Frozen(*node));
  EXPECT_EQ(NearDepthReplayAccess::QualityHistorySize(*node), 3u);
}

TEST_F(NearDepthExecutor, CenterGroupOpportunityCollectsThreeDistinctFrames)
{
  NearDepthReplayAccess::RepairFreshInput(*node, .8);
  bool frozen = false;
  auto operation = std::async(std::launch::async, [&]() {
    return NearDepthReplayAccess::PriorityHandoff(*node, frozen);
  });
  std::this_thread::sleep_for(std::chrono::milliseconds(80));
  EXPECT_EQ(operation.wait_for(std::chrono::milliseconds(0)), std::future_status::timeout);
  NearDepthReplayAccess::RepairDeliver(*node);
  std::this_thread::sleep_for(std::chrono::milliseconds(80));
  EXPECT_EQ(operation.wait_for(std::chrono::milliseconds(0)), std::future_status::timeout);
  NearDepthReplayAccess::RepairDeliver(*node);
  ASSERT_EQ(operation.wait_for(std::chrono::seconds(2)), std::future_status::ready);
  EXPECT_TRUE(operation.get());
  EXPECT_FALSE(frozen);
  EXPECT_EQ(NearDepthReplayAccess::QualityHistorySize(*node), 3u);
  EXPECT_TRUE(NearDepthReplayAccess::RepairConsistent(*node));
}

TEST_F(NearDepthExecutor, CenterGroupOpportunityKeepsZeroCenterRoughLocalization)
{
  NearDepthReplayAccess::RepairFreshInput(*node, .8);
  NearDepthReplayAccess::RepairMissingCenter(*node);
  bool frozen = false;
  EXPECT_TRUE(NearDepthReplayAccess::PriorityHandoff(*node, frozen));
  EXPECT_FALSE(frozen);
  EXPECT_EQ(NearDepthReplayAccess::QualityHistorySize(*node), 0u);
}

TEST_F(NearDepthExecutor, CenterGroupOpportunityDoesNotAddAcquisitionTimeout)
{
  NearDepthReplayAccess::RepairFreshInput(*node, .8);
  NearDepthReplayAccess::GroupAcquisitionWindow(*node, .08);
  bool frozen = false;
  const auto started = std::chrono::steady_clock::now();
  EXPECT_TRUE(NearDepthReplayAccess::PriorityHandoff(*node, frozen));
  EXPECT_FALSE(frozen);
  EXPECT_EQ(NearDepthReplayAccess::QualityHistorySize(*node), 1u);
  EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count(), .6);
}

TEST_F(NearDepthExecutor, CenterGroupOpportunityUsesOnlyOriginalImagePairMargin)
{
  NearDepthReplayAccess::RepairFreshInput(*node, .8);
  bool frozen = false;
  const auto started = std::chrono::steady_clock::now();
  EXPECT_TRUE(NearDepthReplayAccess::PriorityHandoff(*node, frozen));
  EXPECT_FALSE(frozen);
  EXPECT_EQ(NearDepthReplayAccess::QualityHistorySize(*node), 1u);
  const double elapsed = std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count();
  EXPECT_GE(elapsed, .30);
  EXPECT_LT(elapsed, .60);
}

TEST_F(NearDepthExecutor, ConfirmedQualityDeclineHandsOffWithoutNewCenterOrDistanceGate)
{
  const auto source = NearDepthReplayAccess::CenterHandoffFixture(*node, .005);
  NearDepthReplayAccess::MissingAllNewDepth(*node);
  bool predicted = false; geometry_msgs::msg::PointStamped point;
  for (int i = 0; i < 2; ++i) {
    NearDepthReplayAccess::DeclineFrame(*node);
    EXPECT_FALSE(NearDepthReplayAccess::Observe(*node, predicted, point));
    EXPECT_FALSE(NearDepthReplayAccess::Frozen(*node));
  }
  NearDepthReplayAccess::DeclineFrame(*node);
  bool frozen = false;
  EXPECT_FALSE(NearDepthReplayAccess::PriorityHandoff(*node, frozen));
  ASSERT_TRUE(frozen);
  EXPECT_EQ(NearDepthReplayAccess::SeedStamp(*node), source);
  EXPECT_FALSE(NearDepthReplayAccess::AllowanceReady(*node));
}

TEST_F(NearDepthExecutor, PriorityHandoffReturnsFromDepthStageBeforeAnotherRoughPlan)
{
  NearDepthReplayAccess::CenterHandoffFixture(*node, .005);
  NearDepthReplayAccess::PregraspBoundary(*node);
  NearDepthReplayAccess::MissingAllNewDepth(*node);
  // No MoveGroup/robot model or planning services exist in this fixture.
  // Returning successfully proves the initial acquisition hands off before FK/planning.
  EXPECT_TRUE(NearDepthReplayAccess::PriorityDepthStage(*node));
  EXPECT_TRUE(NearDepthReplayAccess::Frozen(*node));
}

TEST_F(NearDepthExecutor, PriorityHandoffRejectsLostRgbWithoutRoughFallback)
{
  NearDepthReplayAccess::CenterHandoffFixture(*node, .005);
  NearDepthReplayAccess::PregraspBoundary(*node);
  NearDepthReplayAccess::LostRGB(*node);
  bool frozen = true;
  EXPECT_FALSE(NearDepthReplayAccess::PriorityHandoff(*node, frozen));
  EXPECT_FALSE(frozen);
  EXPECT_FALSE(NearDepthReplayAccess::Frozen(*node));
  EXPECT_EQ(NearDepthReplayAccess::FreezeRejection(*node),
    "LIVE_OBSERVATION:COLOR_SHAPE_UNAVAILABLE");
}

TEST_F(NearDepthExecutor, PriorityHandoffRejectsMissingAxisWithSpecificReason)
{
  NearDepthReplayAccess::CenterHandoffFixture(*node, .005);
  NearDepthReplayAccess::PregraspBoundary(*node);
  NearDepthReplayAccess::MissingAxis(*node);
  bool frozen = true;
  EXPECT_FALSE(NearDepthReplayAccess::PriorityHandoff(*node, frozen));
  EXPECT_FALSE(frozen);
  EXPECT_FALSE(NearDepthReplayAccess::Frozen(*node));
  EXPECT_EQ(NearDepthReplayAccess::FreezeRejection(*node),
    "LIVE_OBSERVATION:INCOMPLETE_ACTUAL_FEEDBACK");
}

TEST_F(NearDepthExecutor, PriorityHandoffStaleFeedbackCannotWaitForeverOrAdmitMotion)
{
  NearDepthReplayAccess::CenterHandoffFixture(*node, .005);
  NearDepthReplayAccess::PregraspBoundary(*node);
  NearDepthReplayAccess::AgeFeedback(*node, 1.);
  bool frozen = true;
  const auto started = std::chrono::steady_clock::now();
  EXPECT_FALSE(NearDepthReplayAccess::PriorityHandoff(*node, frozen));
  EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count(), .6);
  EXPECT_FALSE(frozen);
  EXPECT_EQ(NearDepthReplayAccess::FreezeRejection(*node),
    "LIVE_OBSERVATION:STALE_ACTUAL_FEEDBACK");
}

TEST_F(NearDepthExecutor, PriorityHandoffMissingNearCenterCannotRenewHistoryWait)
{
  NearDepthReplayAccess::CenterHandoffFixture(*node, .005);
  NearDepthReplayAccess::InconsistentHandoffAndShortWindow(*node);
  NearDepthReplayAccess::MissingAllNewDepth(*node);
  NearDepthReplayAccess::LostRGB(*node);
  bool frozen = true;
  const auto started = std::chrono::steady_clock::now();
  EXPECT_FALSE(NearDepthReplayAccess::PriorityHandoff(*node, frozen));
  EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now()-started).count(), .6);
  EXPECT_FALSE(frozen);
  EXPECT_FALSE(NearDepthReplayAccess::Frozen(*node));
}

TEST_F(NearDepthExecutor, PreviewModeDoesNotReceiveThePlanningOnlyHandoff)
{
  NearDepthReplayAccess::CenterHandoffFixture(*node);
  NearDepthReplayAccess::MicrostepPreview(*node);
  EXPECT_FALSE(NearDepthReplayAccess::QualityFreeze(*node));
  EXPECT_FALSE(NearDepthReplayAccess::AllowanceReady(*node));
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

TEST_F(NearDepthExecutor, FrozenCaptureRotatesSameImageRgbVectorWithoutTranslatingOrRelocking)
{
  NearDepthReplayAccess::CaptureFixtureWithRotatedTool(*node);
  const auto before = NearDepthReplayAccess::CenterLock(*node);
  ASSERT_TRUE(NearDepthReplayAccess::FrozenCaptureRgb(*node, {0., 0., 0.}));
  // World X correction becomes local Z, reproducing 1.897 -> 4.229mm.
  EXPECT_FALSE(NearDepthReplayAccess::FrozenCaptureRgb(*node,
    {.0023324673630687543, .0004949306545342167, .007054660562656687}));
  EXPECT_EQ(NearDepthReplayAccess::CenterLock(*node), before);
  EXPECT_FALSE(NearDepthReplayAccess::FrozenCaptureRgb(*node, {0., 0., 0.}, 1));
  EXPECT_FALSE(NearDepthReplayAccess::FrozenCaptureRgb(*node, {0., 0., 0.}, 0, false));
  EXPECT_FALSE(NearDepthReplayAccess::FrozenCaptureRgb(*node, {NAN, 0., 0.}));
  EXPECT_FALSE(NearDepthReplayAccess::FrozenCaptureRgb(*node, {.031, 0., 0.}));
}

TEST_F(NearDepthExecutor, FactoryCalibrationReadThroughStandardROSParameterService)
{
  NearDepthReplayAccess::InvalidateCalibration(*node);
  NearDepthReplayAccess::StuckCalibrationRequest(*node);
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
  const std::vector<double> d{.0744049921631813, -.09923768788576126,
    -.00005459555904963054, 0, .00045431629405356944};
  detector->declare_parameter("color_distortion", d);
  rclcpp::executors::SingleThreadedExecutor executor;
  executor.add_node(node); executor.add_node(detector);
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(3);
  while (!NearDepthReplayAccess::FactoryLoaded(*node) && std::chrono::steady_clock::now() < deadline) {
    executor.spin_some();
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_TRUE(NearDepthReplayAccess::FactoryLoaded(*node));
  EXPECT_EQ(NearDepthReplayAccess::CalibrationRequests(*node),2u);
  const auto received = NearDepthReplayAccess::FactoryDistortion(*node);
  EXPECT_EQ(std::vector<double>(received.begin(), received.end()), d);
}

TEST_F(NearDepthExecutor, CalibrationMissingRepliesStopAtThreeWithoutFabricatingModel)
{
  NearDepthReplayAccess::InvalidateCalibration(*node);
  NearDepthReplayAccess::StuckCalibrationRequest(*node,3);
  rclcpp::executors::SingleThreadedExecutor executor;executor.add_node(node);
  const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(2);
  while(!NearDepthReplayAccess::CalibrationTimerStopped(*node) &&
    std::chrono::steady_clock::now()<deadline) {
    executor.spin_some();std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_TRUE(NearDepthReplayAccess::CalibrationTimerStopped(*node));
  EXPECT_EQ(NearDepthReplayAccess::CalibrationRequests(*node),3u);
  EXPECT_FALSE(NearDepthReplayAccess::FactoryLoaded(*node));
}
