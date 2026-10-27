#include <gtest/gtest.h>
#include "brain_robot_pick_place/center_observation.hpp"
#include "brain_robot_pick_place/visual_grasp_feedback.hpp"
namespace co = brain_robot_pick_place::center_observation;
namespace gg = brain_robot_pick_place::grasp_geometry;
namespace vg = brain_robot_pick_place::visual_grasp;

TEST(CenterObservation, RoughPairWaitCatchesRecordedLatencyWithoutRenewingFreshness)
{
  EXPECT_TRUE(co::OptionalPairWindowOpen(.12, .10, .60));
  EXPECT_TRUE(co::OptionalPairWindowOpen(.43, .40, .60));
  EXPECT_FALSE(co::OptionalPairWindowOpen(.451, .40, .60));
  EXPECT_FALSE(co::OptionalPairWindowOpen(.10, .451, .60));
  EXPECT_FALSE(co::OptionalPairWindowOpen(.601, .10, .60));
  EXPECT_FALSE(co::OptionalPairWindowOpen(-.01, .10, .60));
  EXPECT_FALSE(co::OptionalPairWindowOpen(.10, .10, 0.));
  EXPECT_FALSE(co::OptionalPairWindowOpen(NAN, .10, .60));
}

static co::Snapshot Cube(const gg::Point & c)
{
  co::Snapshot s; s.edge_m = .029;
  s.center.x = c[0]; s.center.y = c[1]; s.center.z = c[2];
  for (int i = 0; i < 8; ++i) {
    s.corners[i].x = c[0]+(i&1 ? .0145 : -.0145);
    s.corners[i].y = c[1]+(i&2 ? .0145 : -.0145);
    s.corners[i].z = c[2]+(i&4 ? .0145 : -.0145);
  }
  return s;
}

TEST(CenterObservation, CaptureUsesCenterNotPermissiveSurfaceTipSlack)
{
  const gg::Point reference{.005, -.002, .120};
  EXPECT_TRUE(co::InsideJaws(Cube(reference), reference, .100, .010));
  auto remote = reference; remote[2] += .0183;
  EXPECT_FALSE(co::InsideJaws(Cube(remote), reference, .100, .010));
  EXPECT_FALSE(co::InsideJaws(Cube(reference), reference, .025, .010));
  EXPECT_FALSE(co::InsideJaws(Cube(reference), {NAN, 0, .12}, .100, .010));
}

TEST(CenterObservation, RejectsRecordedEightMillimeterEarlyCloseWithoutChangingLandingSphere)
{
  const gg::Point reference{0., 0., .1358};
  const auto recorded = Cube({.003159196, .000883038, .144443663});
  ASSERT_TRUE(co::InsideJaws(recorded, reference, .0985, .010));
  EXPECT_FALSE(co::InsideJawsAtCenterDepth(recorded, reference, .0985, .010, .002));
  auto at_depth = recorded;
  at_depth.center.z = reference[2] + .0019;
  for (auto & p : at_depth.corners) {p.z -= .144443663-at_depth.center.z;}
  EXPECT_TRUE(co::InsideJawsAtCenterDepth(at_depth, reference, .0985, .010, .002));
  // Preserve the original lateral clearance and position-sphere failures.
  EXPECT_FALSE(co::InsideJawsAtCenterDepth(at_depth, reference, .025, .010, .002));
  EXPECT_FALSE(co::InsideJawsAtCenterDepth(Cube({.011, 0., .1358}), reference, .0985, .010, .002));
}

TEST(CenterObservation, IndependentCaptureDepthToleranceIsFiniteSymmetricAndCannotWidenLanding)
{
  const gg::Point reference{.005, -.002, .120};
  for (double sign : {-1., 1.}) {
    auto near = reference; near[2] += sign*.00199;
    auto far = reference; far[2] += sign*.00201;
    EXPECT_TRUE(co::InsideJawsAtCenterDepth(Cube(near), reference, .099, .010, .002));
    EXPECT_FALSE(co::InsideJawsAtCenterDepth(Cube(far), reference, .099, .010, .002));
  }
  for (double bad : {0., -.001, double(INFINITY), double(NAN), .011}) {
    EXPECT_FALSE(co::InsideJawsAtCenterDepth(Cube(reference), reference, .099, .010, bad));
  }
}

TEST(CenterObservation, OriginalLevelCenterPathReachesTheNewDepthGateWithoutAnyNewDepth)
{
  const gg::Point reference{0., 0., .1358}, center{.464113390, -.106285087, .026871119};
  const auto path = gg::LevelNearDownApproach({.20, -.05, .35}, {0., 1., 0., 0.},
    center, reference, .024, .005, 10.*std::acos(-1.)/180., 0.);
  ASSERT_GT(path.descent.size(), 2u);
  std::size_t passing = 0;
  for (const auto & pose : path.descent) {
    const gg::Point delta{center[0]-pose.origin[0], center[1]-pose.origin[1], center[2]-pose.origin[2]};
    const auto & q = pose.orientation;
    const auto local = gg::Rotate({-q[0], -q[1], -q[2], q[3]}, delta);
    if (co::InsideJawsAtCenterDepth(Cube(local), reference, .099, .010, .002)) {++passing;}
  }
  EXPECT_EQ(passing, 1u);  // Last original point suffices; no extra micro-adjustment loop.
}

TEST(CenterObservation, OffAxisReferenceReachesCenterWithoutAnotherHalfEdge)
{
  const gg::Point reference{.019, -.011, .128}, center{.32, -.04, .065};
  auto path = gg::CenterDirectedApproach({.1, -.1, .4}, {0, 0, 0, 1},
    center, reference, .035, .005, .5);
  const auto & end = path.descent.back();
  const auto reached = gg::ReferencePoint(end, reference);
  for (int i = 0; i < 3; ++i) {EXPECT_NEAR(reached[i], center[i], 1e-12);}
  const auto offset = gg::Rotate(end.orientation, reference);
  for (int i = 0; i < 3; ++i) {EXPECT_NEAR(end.origin[i], center[i]-offset[i], 1e-12);}
  const auto paired = gg::TipAnchoredApproachCandidate(path, reference, .05);
  const auto preserved = gg::ReferencePoint(paired.descent.back(), reference);
  for (int i = 0; i < 3; ++i) {EXPECT_NEAR(preserved[i], center[i], 1e-12);}
  const auto descent = gg::TipAnchoredDescentCandidate(path.pregrasp.back(),
    end, reference, -.05, .005);
  const auto final = gg::ReferencePoint(descent.back(), reference);
  for (int i = 0; i < 3; ++i) {EXPECT_NEAR(final[i], center[i], 1e-12);}
}

TEST(CenterObservation, CorrectedMicrostepsBoundActualCaptureReferenceNotNominalTip)
{
  const gg::Point reference{.019, -.011, .128};
  const gg::DirectedPose current{{.1, .2, .3}, {0, 0, 0, 1}};
  auto goal = current; goal.origin[0] += .04;
  goal.orientation = gg::RotateOrientationAboutAxis(goal.orientation, {0, 1, 0}, .2);
  auto next = vg::CorrectedPoseStep(current, goal, {0, 0, 0}, reference, .008, .01745, .03);
  const auto a = gg::ReferencePoint(current, reference), b = gg::ReferencePoint(next, reference);
  EXPECT_LE(std::hypot(std::hypot(a[0]-b[0], a[1]-b[1]), a[2]-b[2]), .0080000001);
  EXPECT_LE(gg::QuaternionDistance(current.orientation, next.orientation), .0174500001);
}

TEST(CenterObservation, CameraAimPreservesOffAxisCaptureReference)
{
  const gg::Point reference{.019, -.011, .128};
  gg::DirectedPose goal{{.1, .2, .3}, {0, 0, 0, 1}};
  const gg::DirectedPose camera{{.04, .01, .02}, {0, 0, 0, 1}};
  const auto before = gg::ReferencePoint(goal, reference);
  ASSERT_TRUE(vg::AimCameraAtFixedTip(goal, camera, {.13, .21, .55}, {0, 0, 1}, reference));
  const auto after = gg::ReferencePoint(goal, reference);
  for (int i = 0; i < 3; ++i) {EXPECT_NEAR(before[i], after[i], 1e-12);}
}

TEST(CenterObservation, RecordedRgbCorrectionRejectsPrematureCenterDepthCapture)
{
  const gg::Point reference{0., 0., .1358};
  const auto recorded = Cube({.006774354203399613, .0010332855578298085,
      .13769714713430897});
  const gg::Point correction{-.007054660562656687, .0004949306545342167,
    .0023324673630687543};
  ASSERT_TRUE(co::InsideJawsAtCenterDepth(recorded, reference, .0985, .010, .002));
  EXPECT_NEAR(recorded.center.z-reference[2], .0018971471343089685, 1e-12);
  EXPECT_NEAR(recorded.center.z+correction[2]-reference[2], .004229614497377715, 1e-12);
  EXPECT_FALSE(co::InsideJawsWithRgbPoseConsistency(
    recorded, reference, .0985, .010, .002, correction, .030));
  // Complete the existing corrected pose goal in one <=8mm translation.
  // It must then be capturable, not merely become a new perpetual refusal.
  gg::Point travel{recorded.center.x+correction[0]-reference[0],
    recorded.center.y+correction[1]-reference[1],
    recorded.center.z+correction[2]-reference[2]};
  ASSERT_LT(std::sqrt(gg::Dot(travel, travel)), .008);
  auto reached = recorded;
  reached.center.x -= travel[0]; reached.center.y -= travel[1]; reached.center.z -= travel[2];
  for (auto & p : reached.corners) {p.x -= travel[0]; p.y -= travel[1]; p.z -= travel[2];}
  EXPECT_TRUE(co::InsideJawsWithRgbPoseConsistency(
    reached, reference, .0985, .010, .002, correction, .030));
}

TEST(CenterObservation, RgbConsistencyLeavesFrozenMeasurementAndProvenanceUnchanged)
{
  const gg::Point reference{0., 0., .1358};
  auto recorded = Cube(reference);
  recorded.source.header.frame_id = "base_link";
  recorded.source.header.stamp.sec = 123;
  recorded.source.header.stamp.nanosec = 456;
  recorded.source.depth_stamp.sec = 122;
  recorded.source.point.x = .4; recorded.source.point.y = -.1; recorded.source.point.z = .03;
  const auto original = recorded;
  EXPECT_TRUE(co::InsideJawsWithRgbPoseConsistency(
    recorded, reference, .099, .010, .002, {.001, -.001, .001}, .030));
  EXPECT_EQ(recorded.center, original.center);
  EXPECT_EQ(recorded.corners, original.corners);
  EXPECT_EQ(recorded.source.header, original.source.header);
  EXPECT_EQ(recorded.source.depth_stamp, original.source.depth_stamp);
  EXPECT_EQ(recorded.source.point, original.source.point);
  EXPECT_EQ(recorded.edge_m, original.edge_m);
}

TEST(CenterObservation, RgbDepthUsesMotionGoalButCannotBypassOriginalLandingSphere)
{
  const gg::Point reference{0., 0., .1358};
  // When the RGB-corrected motion goal is reached, do not also demand being
  // within 2mm of the superseded uncorrected goal. Keep its original 10mm sphere.
  EXPECT_TRUE(co::InsideJawsWithRgbPoseConsistency(
    Cube({0., 0., .1398}), reference, .099, .010, .002, {0., 0., -.004}, .030));
  EXPECT_FALSE(co::InsideJawsWithRgbPoseConsistency(
    Cube({0., 0., .1468}), reference, .099, .010, .002, {0., 0., -.011}, .030));
  for (double dz : {0., .0019, .0021, -.0019, -.0021}) {
    const auto cube = Cube({0., 0., reference[2]+dz});
    EXPECT_EQ(co::InsideJawsWithRgbPoseConsistency(
      cube, reference, .099, .010, .002, {0., 0., 0.}, .030),
      co::InsideJawsAtCenterDepth(cube, reference, .099, .010, .002));
  }
}

TEST(CenterObservation, RgbConsistencyRetainsAllCornerClearanceAndFiniteBounds)
{
  const gg::Point reference{0., 0., .1358};
  const auto cube = Cube(reference);
  ASSERT_TRUE(co::InsideJawsAtCenterDepth(cube, reference, .035, .010, .002));
  // The corrected center remains close enough, but a cube corner no longer
  // clears the measured jaws. Checking the corrected center alone is wrong.
  EXPECT_FALSE(co::InsideJawsWithRgbPoseConsistency(
    cube, reference, .035, .010, .002, {0., .002, 0.}, .030));
  for (const gg::Point delta : {gg::Point{NAN, 0., 0.}, gg::Point{0., INFINITY, 0.},
      gg::Point{0., 0., NAN}, gg::Point{.031, 0., 0.}}) {
    EXPECT_FALSE(co::InsideJawsWithRgbPoseConsistency(
      cube, reference, .099, .010, .002, delta, .030));
  }
  for (double limit : {0., -.001, double(NAN), double(INFINITY)}) {
    EXPECT_FALSE(co::InsideJawsWithRgbPoseConsistency(
      cube, reference, .099, .010, .002, {0., 0., 0.}, limit));
  }
}
