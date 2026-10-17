#include <gtest/gtest.h>
#include "brain_robot_pick_place/center_observation.hpp"
#include "brain_robot_pick_place/visual_grasp_feedback.hpp"
namespace co = brain_robot_pick_place::center_observation;
namespace gg = brain_robot_pick_place::grasp_geometry;
namespace vg = brain_robot_pick_place::visual_grasp;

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
