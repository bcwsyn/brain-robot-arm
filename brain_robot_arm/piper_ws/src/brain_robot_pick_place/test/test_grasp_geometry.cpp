#include <cmath>
#include <limits>
#include <gtest/gtest.h>
#include "brain_robot_pick_place/grasp_geometry.hpp"
#include "brain_robot_pick_place/target_directed_grasp.hpp"

namespace gg = brain_robot_pick_place::grasp_geometry;

TEST(GraspGeometry, LevelRecoveryPreservesActualTipAndHorizontalLine)
{
  const gg::Point anchor{0,0,.1358};
  const auto q=gg::LevelTool({-.135350945921,.989837092902,.005909549922,.043217220802},
    {.08395,.02339,-.99619});
  const gg::DirectedPose pose{{.482133247007,-.031133731554,.160818081990},q};
  const auto tip=gg::ReferencePoint(pose,anchor);
  for(double degrees:{-1.,1.,-2.,2.,-5.,5.}) {
    const auto result=gg::LevelPitchAtSameReference(pose,q,anchor,degrees*std::acos(-1.)/180.);
    const auto actual=gg::ReferencePoint(result,anchor);
    for(std::size_t i=0;i<3;++i) {EXPECT_NEAR(actual[i],tip[i],1e-12);}
    EXPECT_NEAR(gg::Rotate(result.orientation,{0,1,0})[2],0.,1e-9);
    EXPECT_NEAR(gg::QuaternionDistance(result.orientation,q),std::abs(degrees)*std::acos(-1.)/180.,1e-10);
  }
}

TEST(GraspGeometry, LevelRecoveryUsesOriginalBaselineWithoutAccumulatingPitch)
{
  const gg::Point anchor{.001,-.002,.1358};
  const auto q=gg::LevelTool({0,1,0,0},{.0871557,0,-.9961947});
  const gg::DirectedPose pose{{.48,-.03,.16},q};
  const auto first=gg::LevelPitchAtSameReference(pose,q,anchor,-.03);
  const auto second=gg::LevelPitchAtSameReference(first,q,anchor,-.03);
  EXPECT_NEAR(gg::QuaternionDistance(first.orientation,second.orientation),0.,1e-7);
  for(std::size_t i=0;i<3;++i) {EXPECT_NEAR(first.origin[i],second.origin[i],1e-12);}
}

TEST(GraspGeometry, LevelRecoveryRejectsUnlevelUnboundedAndNonfiniteCandidates)
{
  const gg::Point a{0,0,.1358};const gg::DirectedPose p{{.48,0,.16},{0,1,0,0}};
  EXPECT_THROW(gg::LevelPitchAtSameReference(p,p.orientation,a,.1),std::invalid_argument);
  EXPECT_THROW(gg::LevelPitchAtSameReference(p,{0,0,0,0},a,0.),std::invalid_argument);
  EXPECT_THROW(gg::LevelPitchAtSameReference(p,{.2,.9,.1,.1},a,.01),std::invalid_argument);
  EXPECT_THROW(gg::LevelPitchAtSameReference(p,p.orientation,{NAN,0,0},0.),std::invalid_argument);
  EXPECT_THROW(gg::LevelPitchAtSameReference(p,{0,0,0,1},a,0.),std::invalid_argument);
  const auto q=gg::LevelTool(p.orientation,{.2419219,0,-.9702957});
  EXPECT_THROW(gg::LevelPitchAtSameReference(p,q,a,-.08),std::invalid_argument);
}

TEST(GraspGeometry, LevelNearDownKeepsJawLineHorizontalAndFinalDescentVertical)
{
  const gg::Point anchor{0,0,.1358}, center{.434105125,-.099276324,.028310182};
  const gg::Quaternion initial{.1160010666,.8932724803,-.0464351238,.4318006575};
  for (const double degrees:{0.,5.,10.,15.}) {
    const double pitch=degrees*std::acos(-1.)/180.;
    const auto path=gg::LevelNearDownApproach({.217887458,-.070680345,.317418797},
      initial,center,anchor,.024,.005,pitch);
    ASSERT_FALSE(path.pregrasp.empty()); ASSERT_FALSE(path.descent.empty());
    const auto above=gg::ReferencePoint(path.pregrasp.back(),anchor);
    EXPECT_NEAR(above[2],center[2]+.024,1e-12);
    for (const auto& p:path.descent) {
      const auto tip=gg::ReferencePoint(p,anchor);
      EXPECT_NEAR(tip[0],center[0],1e-12); EXPECT_NEAR(tip[1],center[1],1e-12);
      EXPECT_NEAR(gg::Rotate(p.orientation,{0,1,0})[2],0.,1e-12);
      EXPECT_NEAR(gg::Rotate(p.orientation,{0,0,1})[2],-std::cos(pitch),1e-12);
      EXPECT_NEAR(gg::QuaternionDistance(p.orientation,path.pregrasp.back().orientation),0.,1e-7);
    }
    const auto end=gg::ReferencePoint(path.descent.back(),anchor);
    for (std::size_t k=0;k<3;++k) {EXPECT_NEAR(end[k],center[k],1e-12);}
  }
}

TEST(GraspGeometry, LevelNearDownDoesNotRotateUnlevelFingersAtLowHeight)
{
  const gg::DirectedPose start{{.22,-.07,.32},{.3,.4,.1,.86}};
  const gg::Point anchor{0,0,.1358};
  const auto first=gg::ReferencePoint(start,anchor);
  const auto path=gg::LevelNearDownApproach(start.origin,start.orientation,
    {.43,-.10,.03},anchor,.024,.005,10.*std::acos(-1.)/180.);
  for (const auto& p:path.pregrasp) {
    if (gg::ReferencePoint(p,anchor)[2]<first[2]-1e-9) {
      EXPECT_NEAR(gg::Rotate(p.orientation,{0,1,0})[2],0.,1e-12);
    }
  }
}

TEST(GraspGeometry, LevelNearDownRejectsUnboundedPitchAndBadGeometry)
{
  const gg::Point o{.22,-.07,.32},c{.43,-.1,.03},a{0,0,.1358};
  const gg::Quaternion q{0,0,0,1};
  EXPECT_THROW(gg::LevelNearDownApproach(o,q,c,a,.024,.005,.3),std::invalid_argument);
  EXPECT_THROW(gg::LevelNearDownApproach(o,q,c,a,.024,.005,-.01),std::invalid_argument);
  EXPECT_THROW(gg::LevelNearDownApproach(o,q,c,a,0.,.005,.1),std::invalid_argument);
  EXPECT_THROW(gg::LevelNearDownApproach(o,q,{NAN,0,0},a,.024,.005,.1),std::invalid_argument);
}

TEST(GraspGeometry, DescentAttitudeCandidatesKeepCaptureTipAndOriginalStepBounds)
{
  const auto q = gg::AimTool({0, 0, 0, 1}, {.8, -.2, -.7});
  const gg::DirectedPose pre{{.30, -.08, .15}, q};
  const gg::DirectedPose end{{.32, -.09, .12}, q};
  const auto final_tip = gg::Tip(end.origin, gg::Rotate(q, {0, 0, 1}), .1358);
  for (double degrees : {-2., 2., -5., 5.}) {
    const double angle = degrees*std::acos(-1.)/180.;
    const auto path = gg::TipAnchoredDescentCandidate(pre, end, .1358, angle, .005);
    ASSERT_FALSE(path.empty());
    auto previous = pre;
    for (const auto & p : path) {
      const gg::Point d{p.origin[0]-previous.origin[0], p.origin[1]-previous.origin[1],
        p.origin[2]-previous.origin[2]};
      EXPECT_LE(std::sqrt(gg::Dot(d, d)), .005+1e-10);
      EXPECT_LE(gg::QuaternionDistance(p.orientation, previous.orientation), .02+1e-10);
      previous = p;
    }
    const auto tip = gg::Tip(path.back().origin,
      gg::Rotate(path.back().orientation, {0, 0, 1}), .1358);
    for (std::size_t i = 0; i < 3; ++i) {EXPECT_NEAR(tip[i], final_tip[i], 1e-12);}
    EXPECT_NEAR(gg::QuaternionDistance(q, path.back().orientation), std::abs(angle), 1e-10);
    const auto expected_q = gg::RotateOrientationAboutAxis(q, gg::Rotate(q, {0, 1, 0}), angle);
    EXPECT_NEAR(gg::QuaternionDistance(expected_q, path.back().orientation), 0., 1e-7);
  }
  EXPECT_EQ(pre.orientation, q); EXPECT_EQ(end.orientation, q);
}

TEST(GraspGeometry, ZeroDescentAttitudePreservesNominalEndpoint)
{
  const gg::DirectedPose start{{.1, .2, .3}, {0, 0, 0, 1}};
  const gg::DirectedPose end{{.1, .2, .26}, {0, 0, 0, 1}};
  const auto path = gg::TipAnchoredDescentCandidate(start, end, .1358, 0., .005);
  for (std::size_t i = 0; i < 3; ++i) {EXPECT_NEAR(path.back().origin[i], end.origin[i], 1e-12);}
  EXPECT_EQ(path.back().orientation, end.orientation);
}

TEST(GraspGeometry, DescentAttitudeRejectsNonfiniteOrUndefinedInput)
{
  const gg::DirectedPose p{{.1, .2, .3}, {0, 0, 0, 1}};
  EXPECT_THROW(gg::TipAnchoredDescentCandidate(p, p, .1358, NAN, .005), std::invalid_argument);
  EXPECT_THROW(gg::TipAnchoredDescentCandidate(p, p, .1358, .02, 0.), std::invalid_argument);
  EXPECT_THROW(gg::TipAnchoredDescentCandidate(p, p, 0., .02, .005), std::invalid_argument);
  auto bad = p; bad.origin[0] = NAN;
  EXPECT_THROW(gg::TipAnchoredDescentCandidate(p, bad, .1358, .02, .005), std::invalid_argument);
  bad = p; bad.orientation = {0, 0, 0, 0};
  EXPECT_THROW(gg::TipAnchoredDescentCandidate(bad, p, .1358, .02, .005), std::invalid_argument);
}

TEST(GraspGeometry, PairedApproachAttitudesKeepEveryOriginalTipAndBothEndpoints)
{
  const auto q = gg::AimTool({0, 0, 0, 1}, {.7, -.1, -.7});
  const auto nominal = gg::TargetDirectedApproach({.3, -.05, .25}, q,
    {.45, -.11, .03}, .1358, .024, .012, .005, .5, true);
  for (double degrees : {-2., 2., -5., 5.}) {
    const double angle = degrees * std::acos(-1.) / 180.;
    const auto candidate = gg::TipAnchoredApproachCandidate(nominal, .1358, angle);
    ASSERT_EQ(candidate.pregrasp.size(), nominal.pregrasp.size());
    ASSERT_EQ(candidate.descent.size(), nominal.descent.size());
    const auto check = [&](const auto & original, const auto & changed, bool ramp) {
        for (std::size_t i = 0; i < original.size(); ++i) {
          const auto tip = gg::Tip(original[i].origin,
            gg::Rotate(original[i].orientation, {0, 0, 1}), .1358);
          const auto actual = gg::Tip(changed[i].origin,
            gg::Rotate(changed[i].orientation, {0, 0, 1}), .1358);
          for (std::size_t k = 0; k < 3; ++k) {EXPECT_NEAR(actual[k], tip[k], 1e-12);}
          const double s = ramp ? double(i+1)/original.size() : 1.;
          EXPECT_NEAR(gg::QuaternionDistance(original[i].orientation,
            changed[i].orientation), std::abs(angle*s), 1e-7);
          const auto expected = gg::RotateOrientationAboutAxis(original[i].orientation,
            gg::Rotate(original[i].orientation, {0, 1, 0}), angle*s);
          EXPECT_NEAR(gg::QuaternionDistance(changed[i].orientation, expected), 0., 1e-7);
        }
      };
    check(nominal.pregrasp, candidate.pregrasp, true);
    check(nominal.descent, candidate.descent, false);
    EXPECT_NEAR(gg::QuaternionDistance(candidate.pregrasp.back().orientation,
      candidate.descent.front().orientation), 0., 1e-7);
  }
}

TEST(GraspGeometry, ZeroPairedAttitudeLeavesNominalOriginsAndOrientations)
{
  const gg::DirectedApproach nominal{{{{.1, .2, .3}, {0, 0, 0, 1}}},
    {{{.1, .2, .28}, {0, 0, 0, 1}}}};
  const auto candidate = gg::TipAnchoredApproachCandidate(nominal, .1358, 0.);
  for (std::size_t k = 0; k < 3; ++k) {
    EXPECT_NEAR(candidate.pregrasp[0].origin[k], nominal.pregrasp[0].origin[k], 1e-12);
    EXPECT_NEAR(candidate.descent[0].origin[k], nominal.descent[0].origin[k], 1e-12);
  }
  EXPECT_EQ(candidate.pregrasp[0].orientation, nominal.pregrasp[0].orientation);
  EXPECT_EQ(candidate.descent[0].orientation, nominal.descent[0].orientation);
}

TEST(GraspGeometry, PairedAttitudeRejectsInvalidOrIncompleteGeometry)
{
  const gg::DirectedApproach nominal{{{{.1, .2, .3}, {0, 0, 0, 1}}},
    {{{.1, .2, .28}, {0, 0, 0, 1}}}};
  EXPECT_THROW(gg::TipAnchoredApproachCandidate(nominal, 0., .03), std::invalid_argument);
  EXPECT_THROW(gg::TipAnchoredApproachCandidate(nominal, .1358, NAN), std::invalid_argument);
  auto bad = nominal; bad.pregrasp.clear();
  EXPECT_THROW(gg::TipAnchoredApproachCandidate(bad, .1358, .03), std::invalid_argument);
  bad = nominal; bad.descent.clear();
  EXPECT_THROW(gg::TipAnchoredApproachCandidate(bad, .1358, .03), std::invalid_argument);
  bad = nominal; bad.pregrasp[0].origin[0] = NAN;
  EXPECT_THROW(gg::TipAnchoredApproachCandidate(bad, .1358, .03), std::invalid_argument);
  bad = nominal; bad.descent[0].orientation = {0, 0, 0, 0};
  EXPECT_THROW(gg::TipAnchoredApproachCandidate(bad, .1358, .03), std::invalid_argument);
}

TEST(GraspGeometry, DirectedApproachAimsAtOneTargetWhileAttitudeChanges)
{
  const gg::Point surface{0.43, -0.11, 0.08};
  const gg::Point start{0.29, -0.07, 0.31};
  const auto q = gg::AimTool({0, 0, 0, 1}, {0.5, -0.1, -0.8});
  const auto path = gg::TargetDirectedApproach(start, q, surface, 0.1358, 0.024, 0.012, 0.005);
  ASSERT_FALSE(path.pregrasp.empty());
  ASSERT_FALSE(path.descent.empty());
  EXPECT_EQ(path.pregrasp.front().origin, start);
  auto last = gg::DirectedPose{start, q};
  for (const auto & segment : {path.pregrasp, path.descent}) {
    for (const auto & p : segment) {
      gg::Point delta{};
      for (std::size_t i = 0; i < 3; ++i) {delta[i] = p.origin[i] - last.origin[i];}
      EXPECT_LE(std::sqrt(gg::Dot(delta, delta)), 0.005 + 1e-10);
      EXPECT_LE(gg::QuaternionDistance(p.orientation, last.orientation), 0.020 + 1e-10);
      if (p.origin != start) {
        const auto axis = gg::Rotate(p.orientation, {0, 0, 1});
        const auto ray = gg::Unit({surface[0] - p.origin[0], surface[1] - p.origin[1],
          surface[2] - p.origin[2]});
        EXPECT_NEAR(gg::Dot(axis, ray), 1.0, 1e-10);
      }
      last = p;
    }
  }
  const auto pre = path.pregrasp.back();
  const auto pre_tip = gg::Tip(pre.origin, gg::Rotate(pre.orientation, {0, 0, 1}), 0.1358);
  EXPECT_NEAR(gg::CompareTips(pre_tip, surface,
      gg::Rotate(pre.orientation, {0, 0, 1})).distance_m, 0.024, 1e-10);
  const auto final = path.descent.back();
  const auto final_axis = gg::Rotate(final.orientation, {0, 0, 1});
  const auto final_tip = gg::Tip(final.origin, final_axis, 0.1358);
  EXPECT_NEAR(final_axis[2], -1.0, 1e-12);
  EXPECT_NEAR(final_tip[0], surface[0], 1e-12);
  EXPECT_NEAR(final_tip[1], surface[1], 1e-12);
  EXPECT_NEAR(final_tip[2], surface[2] - 0.012, 1e-12);
  EXPECT_GT(gg::QuaternionDistance(pre.orientation, final.orientation), 0.01);
}

TEST(GraspGeometry, DirectedAimHasNoPresetYawAndHandlesOppositeDirections)
{
  const gg::Quaternion q{0, 0, std::sin(0.4), std::cos(0.4)};
  const auto aimed = gg::AimTool(q, {0, 0, -1});
  EXPECT_NEAR(gg::Rotate(aimed, {0, 0, 1})[2], -1.0, 1e-12);
  const auto unchanged = gg::AimTool(q, {0, 0, 1});
  EXPECT_NEAR(gg::QuaternionDistance(q, unchanged), 0.0, 1e-12);
  gg::Quaternion opposite = q;
  for (double & v : opposite) {v = -v;}
  EXPECT_NEAR(gg::QuaternionDistance(gg::Slerp(q, opposite, 0.5), q), 0.0, 1e-12);
}

TEST(GraspGeometry, SynchronizedTurnTranslatesImmediatelyAndPreservesCaptureEndpoint)
{
  const gg::Point start{.232925, -.070458, .213741};
  const gg::Point surface{.413131, -.113936, .062490};
  const gg::Quaternion q{.139338, .936617, -.047305, .317957};
  const auto old_path = gg::TargetDirectedApproach(start, q, surface, .1358, .024, .012, .005, .5);
  const auto path = gg::TargetDirectedApproach(start, q, surface, .1358, .024, .012, .005, .5, true);
  ASSERT_FALSE(path.pregrasp.empty()); ASSERT_FALSE(path.descent.empty());
  EXPECT_NE(path.pregrasp.front().origin, start);
  EXPECT_GT(gg::QuaternionDistance(path.pregrasp.front().orientation, q), 1e-5);
  const auto final = path.descent.back();
  for (std::size_t i = 0; i < 3; ++i) {
    EXPECT_NEAR(final.origin[i], old_path.descent.back().origin[i], 1e-12);
  }
  EXPECT_NEAR(gg::QuaternionDistance(final.orientation, old_path.descent.back().orientation), 0, 1e-7);
  auto last = gg::DirectedPose{start, q};
  for (const auto & segment : {path.pregrasp, path.descent}) {
    for (const auto & p : segment) {
      const gg::Point delta{p.origin[0]-last.origin[0], p.origin[1]-last.origin[1],
        p.origin[2]-last.origin[2]};
      EXPECT_LE(std::sqrt(gg::Dot(delta, delta)), .005+1e-10);
      EXPECT_LE(gg::QuaternionDistance(p.orientation, last.orientation), .02+1e-10);
      last = p;
    }
  }
  const auto pre = path.pregrasp.back();
  const auto pre_axis = gg::Rotate(pre.orientation, {0, 0, 1});
  EXPECT_NEAR(gg::CompareTips(gg::Tip(pre.origin, pre_axis, .1358), surface,
    pre_axis).axial_m, -.024, 1e-12);
  const auto axis = gg::Rotate(final.orientation, {0, 0, 1});
  EXPECT_NEAR(gg::CompareTips(gg::Tip(final.origin, axis, .1358), surface, axis).axial_m, .012, 1e-12);
}

TEST(GraspGeometry, DirectedSlantedEntryStillAimsAtTargetWithNoFixedAttitude)
{
  const gg::Point start{0.17, -0.05, 0.29};
  const gg::Point surface{0.43, -0.11, 0.08};
  const gg::Quaternion q{0.126, 0.932, -0.045, 0.335};
  const auto path = gg::TargetDirectedApproach(start, q, surface, .1358, .024, .012, .005, .5);
  const auto & p = path.descent.back();
  const auto axis = gg::Rotate(p.orientation, {0, 0, 1});
  const auto ray = gg::Unit({surface[0] - start[0], surface[1] - start[1],
    surface[2] - start[2]});
  EXPECT_GT(axis[2], -1.0);
  EXPECT_LT(axis[2], ray[2]);
  EXPECT_NEAR(gg::Dot(axis, gg::Unit({surface[0] - p.origin[0],
      surface[1] - p.origin[1], surface[2] - p.origin[2]})), 1.0, 1e-12);
  EXPECT_GT(gg::QuaternionDistance(path.pregrasp.back().orientation, p.orientation), .01);
  const auto tip = gg::Tip(p.origin, axis, .1358);
  EXPECT_NEAR(gg::CompareTips(tip, surface, axis).axial_m, .012, 1e-12);
  EXPECT_THROW(gg::TargetDirectedApproach(start, q, surface, .1358, .024, .012, .005, 0.0),
    std::invalid_argument);
}

TEST(GraspGeometry, DirectedApproachRejectsUndefinedGeometry)
{
  const gg::Point p{0, 0, 0};
  const gg::Quaternion q{0, 0, 0, 1};
  EXPECT_THROW(gg::TargetDirectedApproach(p, q, p, .1358, .024, .012, .005),
    std::invalid_argument);
  EXPECT_THROW(gg::TargetDirectedApproach(p, q, {0, 0, .14}, .1358, .024, .012, .005),
    std::invalid_argument);
  EXPECT_THROW(gg::TargetDirectedApproach(p, q, {0, 0, .30}, .1358, .024, .14, .005),
    std::invalid_argument);
  EXPECT_THROW(gg::TargetDirectedApproach(p, q, {0, 0, .30}, .1358, .024, .012, NAN),
    std::invalid_argument);
  EXPECT_THROW(gg::AimTool(q, {0, 0, 0}), std::invalid_argument);
  EXPECT_THROW(gg::AimTool({0, 0, 0, 0}, {0, 0, -1}), std::invalid_argument);
}

TEST(GraspGeometry, PosePitchRotationComposesInReferenceFrameAndZeroRestores)
{
  const double angle = 5.0 * std::acos(-1.0) / 180.0;
  const auto pitched = gg::RotateOrientationAboutAxis({0, 0, 0, 1}, {0, 2, 0}, angle);
  EXPECT_NEAR(pitched[0], 0.0, 1e-12);
  EXPECT_NEAR(pitched[1], std::sin(angle / 2), 1e-12);
  EXPECT_NEAR(pitched[2], 0.0, 1e-12);
  EXPECT_NEAR(pitched[3], std::cos(angle / 2), 1e-12);
  const gg::Quaternion yaw{0, 0, std::sin(0.4), std::cos(0.4)};
  const auto unchanged = gg::RotateOrientationAboutAxis(yaw, {1, 0, 0}, 0.0);
  for (std::size_t i = 0; i < yaw.size(); ++i) {
    EXPECT_NEAR(unchanged[i], yaw[i], 1e-12);
  }
  const auto composed = gg::RotateOrientationAboutAxis(yaw, {0, 1, 0}, angle);
  EXPECT_NEAR(composed[0], std::sin(angle / 2) * yaw[2], 1e-12);
  EXPECT_NEAR(composed[1], std::sin(angle / 2) * yaw[3], 1e-12);
}

TEST(GraspGeometry, PosePitchRotationRejectsUndefinedInputs)
{
  EXPECT_THROW(gg::RotateOrientationAboutAxis({0, 0, 0, 1}, {0, 0, 0}, 0.1),
    std::invalid_argument);
  EXPECT_THROW(gg::RotateOrientationAboutAxis({0, 0, 0, 0}, {0, 1, 0}, 0.1),
    std::invalid_argument);
  EXPECT_THROW(gg::RotateOrientationAboutAxis({0, 0, 0, 1}, {0, 1, 0}, NAN),
    std::invalid_argument);
}

TEST(GraspGeometry, FreshJawCaptureRejectsRemoteOrOffCentreCube)
{
  EXPECT_FALSE(gg::FaceInsideJawCapture({0.0, 0.0, 0.2858}, 0.1358, 0.033, 0.050));
  EXPECT_FALSE(gg::FaceInsideJawCapture({0.0434, 0.02735, 0.108}, 0.1358, 0.040, 0.0462));
  EXPECT_FALSE(gg::FaceInsideJawCapture({0.0, 0.015, 0.1238}, 0.1358, 0.033, 0.050));
}

TEST(GraspGeometry, FreshJawCaptureNeedsOpeningAndFiniteMeasuredFace)
{
  EXPECT_TRUE(gg::FaceInsideJawCapture({0.0, 0.0, 0.1238}, 0.1358, 0.033, 0.050));
  EXPECT_FALSE(gg::FaceInsideJawCapture({0.0, 0.0, 0.1238}, 0.1358, 0.050, 0.0462));
  EXPECT_FALSE(gg::FaceInsideJawCapture({NAN, 0.0, 0.1238}, 0.1358, 0.033, 0.050));
}

TEST(GraspGeometry, InsertionUsesSmallerFaceAndCapsTravel)
{
  EXPECT_DOUBLE_EQ(gg::SurfaceInsertion(0.020, 0.4, 0.012), 0.008);
  EXPECT_DOUBLE_EQ(gg::SurfaceInsertion(0.038, 0.4, 0.012), 0.012);
  EXPECT_THROW(gg::SurfaceInsertion(0.0, 0.4, 0.012), std::invalid_argument);
  EXPECT_THROW(gg::SurfaceInsertion(0.030, 0.5, 0.012), std::invalid_argument);
  EXPECT_THROW(gg::SurfaceInsertion(NAN, 0.4, 0.012), std::invalid_argument);
}

TEST(GraspGeometry, LegacyPositiveGapLeavesFingertipsOutsideObject)
{
  const gg::Point surface{0.260, -0.092, 0.136};
  const gg::Point axis{std::sin(0.35), 0.0, -std::cos(0.35)};
  const auto wrist = gg::ToolOrigin(surface, axis, 0.1358, 0.018);
  const auto tip = gg::Tip(wrist, axis, 0.1358);
  const auto error = gg::CompareTips(tip, surface, axis);
  EXPECT_NEAR(error.axial_m, -0.018, 1e-12);
  EXPECT_NEAR(error.lateral_m, 0.0, 1e-9);
  EXPECT_GT(tip[2], surface[2]);
}

TEST(GraspGeometry, CorrectedApproachCrossesSurfaceWithFixedOrientation)
{
  const gg::Point surface{0.260, -0.092, 0.136};
  const gg::Point axis{std::sin(0.35), 0.0, -std::cos(0.35)};
  const double insertion = gg::SurfaceInsertion(0.032, 0.4, 0.012);
  const auto pre = gg::ToolOrigin(surface, axis, 0.1358, 0.024);
  const auto final = gg::ToolOrigin(surface, axis, 0.1358, -insertion);
  const auto tip = gg::Tip(final, axis, 0.1358);
  const auto error = gg::CompareTips(tip, surface, axis);
  EXPECT_NEAR(error.axial_m, insertion, 1e-12);
  EXPECT_NEAR(error.lateral_m, 0.0, 1e-9);
  EXPECT_LT(tip[2], surface[2]);
  EXPECT_NEAR(gg::CompareTips(final, pre, axis).distance_m, 0.036, 1e-12);
}

TEST(GraspGeometry, FarOrSidewaysLandingIsNotAnAcceptedEndpoint)
{
  const gg::Point expected{0.26, -0.09, 0.124};
  const gg::Point axis{0.0, 0.0, -1.0};
  const auto far = gg::CompareTips({0.26, -0.09, 0.224}, expected, axis);
  EXPECT_NEAR(far.distance_m, 0.1, 1e-12);
  EXPECT_NEAR(far.axial_m, -0.1, 1e-12);
  EXPECT_GT(far.distance_m, 0.020);
  const auto sideways = gg::CompareTips({0.29, -0.09, 0.124}, expected, axis);
  EXPECT_NEAR(sideways.lateral_m, 0.03, 1e-12);
  EXPECT_GT(sideways.distance_m, 0.008);
}

TEST(GraspGeometry, CloseOnlyAfterLandingAndAtMostOneCorrection)
{
  const gg::LandingLimits limits{0.008, 0.12, 0.020, 0.20};
  EXPECT_EQ(gg::DecideLanding({0.004, 0.0, 0.004}, 0.01, limits, false),
    gg::LandingDecision::ACCEPT);
  EXPECT_EQ(gg::DecideLanding({0.010, 0.0, 0.010}, 0.01, limits, false),
    gg::LandingDecision::CORRECT_ONCE);
  EXPECT_EQ(gg::DecideLanding({0.010, 0.0, 0.010}, 0.01, limits, true),
    gg::LandingDecision::REJECT);
  EXPECT_EQ(gg::DecideLanding({0.100, -0.100, 0.0}, 0.01, limits, false),
    gg::LandingDecision::REJECT);
  EXPECT_EQ(gg::DecideLanding({0.003, 0.0, 0.003}, 0.40, limits, false),
    gg::LandingDecision::REJECT);
  EXPECT_EQ(gg::DecideLanding({NAN, 0.0, 0.0}, 0.0, limits, false),
    gg::LandingDecision::REJECT);
}
