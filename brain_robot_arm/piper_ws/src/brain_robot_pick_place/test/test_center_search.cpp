#include <gtest/gtest.h>

#include <limits>

#include "brain_robot_pick_place/center_search.hpp"

namespace s = brain_robot_pick_place::search;
const s::Bounds bounds{-1.35, 1.35, -0.60, 0.95};

TEST(SearchHoldBand, IncludesRealStartWithoutMovingFixedAnchor)
{
  const double anchor = -0.741928;
  const double measured = -0.743428;
  const auto band = s::MakeHoldBand(anchor, measured, 0.01);
  ASSERT_TRUE(band);
  EXPECT_GE(measured, anchor - band->below);
  EXPECT_LE(measured, anchor + band->above);
  EXPECT_NEAR(band->below, 0.0025, 1e-10);
  EXPECT_NEAR(band->above, 0.001, 1e-10);
  const auto opposite = s::MakeHoldBand(anchor, anchor + 0.0015, 0.01);
  ASSERT_TRUE(opposite);
  EXPECT_NEAR(opposite->above, 0.0025, 1e-10);
}

TEST(SearchHoldBand, CannotExpandBeyondFeedbackEnvelopeOrAcceptLargeDrift)
{
  const auto band = s::MakeHoldBand(0.0, 0.0098, 0.01);
  ASSERT_TRUE(band);
  EXPECT_DOUBLE_EQ(band->above, 0.01);
  EXPECT_FALSE(s::MakeHoldBand(0.0, 0.0101, 0.01));
  EXPECT_FALSE(s::MakeHoldBand(0.0, std::numeric_limits<double>::quiet_NaN(), 0.01));
  EXPECT_FALSE(s::MakeHoldBand(0.0, 0.0, 0.0));
}

TEST(CenterSearch, FirstImageWindowHasNoSweep)
{
  s::CenterFirstSearch plan;
  plan.Reset({0.0, 0.30}, bounds, 0.08, 0.12, 2.0, 10.0);
  for (double now : {10.0, 10.5, 11.99}) {
    const auto action = plan.Tick(now, {0.0, 0.30}, 0.01);
    EXPECT_EQ(action.phase, s::CenterPhase::HOLD);
    EXPECT_DOUBLE_EQ(action.target.horizontal, 0.0);
    EXPECT_DOUBLE_EQ(action.target.vertical, 0.30);
  }
}

TEST(CenterSearch, VisitsBothNearbySidesBeforeReturnAndExpansion)
{
  s::CenterFirstSearch plan;
  plan.Reset({0.0, 0.30}, bounds, 0.08, 0.12, 2.0, 0.0);
  auto action = plan.Tick(2.0, {0.0, 0.30}, 0.01);
  EXPECT_EQ(action.phase, s::CenterPhase::LOCAL_SCAN);
  EXPECT_DOUBLE_EQ(action.target.horizontal, 0.08);
  const s::Point expected[] = {{0.08, 0.30}, {-0.08, 0.30}, {0.0, 0.42},
    {0.08, 0.42}, {-0.08, 0.42}, {0.0, 0.18}, {0.08, 0.18}, {-0.08, 0.18}};
  for (const auto & point : expected) {
    EXPECT_NEAR(action.target.horizontal, point.horizontal, 1e-10);
    EXPECT_NEAR(action.target.vertical, point.vertical, 1e-10);
    action = plan.Tick(3.0, point, 0.01);
  }
  EXPECT_EQ(action.phase, s::CenterPhase::RETURN_CENTER);
  EXPECT_TRUE(plan.Active());
  action = plan.Tick(4.0, {0.0, 0.30}, 0.01);
  EXPECT_EQ(action.phase, s::CenterPhase::COMPLETE);
  EXPECT_FALSE(plan.Active());
}

TEST(CenterSearch, ElapsedTimeNeverPretendsWaypointOrReturnWasReached)
{
  s::CenterFirstSearch plan;
  plan.Reset({0.0, 0.30}, bounds, 0.08, 0.12, 2.0, 0.0);
  const auto action = plan.Tick(10000.0, {0.0, 0.30}, 0.01);
  EXPECT_EQ(action.phase, s::CenterPhase::LOCAL_SCAN);
  EXPECT_EQ(action.index, 0U);
  EXPECT_EQ(plan.Tick(20000.0, {0.0, 0.30}, 0.01).index, 0U);
}

TEST(CenterSearch, CancellationPreventsLaterExpansion)
{
  s::CenterFirstSearch plan;
  plan.Reset({0.0, 0.30}, bounds, 0.08, 0.12, 2.0, 0.0);
  plan.Cancel();  // Target acquisition or the controller's fault/stop path.
  EXPECT_FALSE(plan.Active());
  EXPECT_EQ(plan.Tick(10000.0, {0.0, 0.30}, 0.01).phase, s::CenterPhase::INACTIVE);
}

TEST(CenterSearch, NearbyWaypointsStayInsideOriginalSearchBounds)
{
  s::CenterFirstSearch plan;
  plan.Reset({1.34, 0.94}, bounds, 0.08, 0.12, 0.0, 0.0);
  auto action = plan.Tick(0.0, {1.34, 0.94}, 0.005);
  for (int step = 0; step < 12 && plan.Active(); ++step) {
    EXPECT_LE(action.target.horizontal, bounds.horizontal_max);
    EXPECT_GE(action.target.horizontal, bounds.horizontal_min);
    EXPECT_LE(action.target.vertical, bounds.vertical_max);
    EXPECT_GE(action.target.vertical, bounds.vertical_min);
    action = plan.Tick(0.1 * step, action.target, 0.005);
  }
  EXPECT_EQ(action.phase, s::CenterPhase::COMPLETE);
}

TEST(CenterSearch, FinalPartialStepLandsOnBoundaryRatherThanOvershooting)
{
  EXPECT_DOUBLE_EQ(s::BoundedStep(0.90, 0.95, 0.20), 0.95);
  EXPECT_DOUBLE_EQ(s::BoundedStep(-0.55, -0.60, 0.20), -0.60);
  EXPECT_NEAR(s::BoundedStep(0.0, -1.35, 0.20), -0.20, 1e-12);
  const auto clamped = bounds.Clamp({-2.0, 1.10});
  EXPECT_DOUBLE_EQ(clamped.horizontal, -1.35);
  EXPECT_DOUBLE_EQ(clamped.vertical, 0.95);
}

TEST(CenterSearch, ActualBoundaryCrossingCanReverseWithoutOscillating)
{
  EXPECT_TRUE(s::BoundaryReached(0.97, 0.95, 1, 0.01));
  EXPECT_TRUE(s::BoundaryReached(-1.37, -1.35, -1, 0.01));
  EXPECT_FALSE(s::BoundaryReached(0.90, 0.95, 1, 0.01));
  EXPECT_FALSE(s::BoundaryReached(-1.20, -1.35, -1, 0.01));
}

TEST(CenterSearch, NonFiniteParametersAndFeedbackAreRejected)
{
  s::CenterFirstSearch plan;
  const double nan = std::numeric_limits<double>::quiet_NaN();
  EXPECT_THROW(plan.Reset({0.0, 0.30}, bounds, 0.08, 0.12, nan, 0.0), std::invalid_argument);
  plan.Reset({0.0, 0.30}, bounds, 0.08, 0.12, 2.0, 0.0);
  EXPECT_THROW(plan.Tick(0.0, {nan, 0.30}, 0.01), std::invalid_argument);
}

TEST(NearLook, HoldsOriginalViewBeforeMovingAndRequiresMeasuredArrival)
{
  s::NearLook look;
  look.Reset({1.1344640137963142, -.6981317007977318}, 2., 10.);
  EXPECT_EQ(look.Tick(11.99, {.942464432, -1.269242884}, .01), s::NearPhase::HOLD);
  EXPECT_EQ(look.Tick(12., {.942464432, -1.269242884}, .01), s::NearPhase::MOVE);
  EXPECT_EQ(look.Tick(9999., {.942464432, -1.269242884}, .01), s::NearPhase::MOVE);
}

TEST(NearLook, SettlesAtMeasuredNearViewBeforeLocalScan)
{
  s::NearLook look;
  look.Reset({1.1, -.7}, 2., 0.);
  EXPECT_EQ(look.Tick(3., {1.1, -.7}, .01), s::NearPhase::SETTLE);
  EXPECT_EQ(look.Tick(4.99, {1.1, -.7}, .01), s::NearPhase::SETTLE);
  EXPECT_EQ(look.Tick(5., {1.1, -.7}, .01), s::NearPhase::COMPLETE);
  EXPECT_FALSE(look.Active());
}

TEST(NearLook, DriftRestartsSettlingAndTargetOrStopCancellationIsFinal)
{
  s::NearLook look;
  look.Reset({1.1, -.7}, 2., 0.);
  EXPECT_EQ(look.Tick(3., {1.1, -.7}, .01), s::NearPhase::SETTLE);
  EXPECT_EQ(look.Tick(4., {1.1, -.72}, .01), s::NearPhase::MOVE);
  EXPECT_EQ(look.Tick(5., {1.1, -.7}, .01), s::NearPhase::SETTLE);
  EXPECT_EQ(look.Tick(6.99, {1.1, -.7}, .01), s::NearPhase::SETTLE);
  look.Cancel();
  EXPECT_FALSE(look.Active());
  EXPECT_EQ(look.Tick(9999., {1.1, -.7}, .01), s::NearPhase::INACTIVE);
}

TEST(NearLook, J2J3SegmentKeepsOneCommonRatioAndNeverOvershoots)
{
  s::Point current{.942464432, -1.269242884};
  const s::Point target{1.1344640137963142, -.6981317007977318};
  for (int i = 0; i < 4; ++i) {
    const auto next = s::PairedStep(current, target, .20);
    EXPECT_LE(std::abs(next.horizontal-current.horizontal), .200000001);
    EXPECT_LE(std::abs(next.vertical-current.vertical), .200000001);
    if (current.horizontal != target.horizontal && current.vertical != target.vertical) {
      EXPECT_NEAR((next.horizontal-current.horizontal)/(target.horizontal-current.horizontal),
        (next.vertical-current.vertical)/(target.vertical-current.vertical), 1e-10);
    }
    current = next;
  }
  EXPECT_DOUBLE_EQ(current.horizontal, target.horizontal);
  EXPECT_DOUBLE_EQ(current.vertical, target.vertical);
  EXPECT_THROW(s::PairedStep(current, target, 0.), std::invalid_argument);
  s::NearLook look;
  EXPECT_THROW(look.Reset(target, -1., 0.), std::invalid_argument);
  EXPECT_THROW(look.Tick(0., {NAN, 0.}, .01), std::invalid_argument);
}

TEST(NearLook, RecordedUpperLimitStallSelectsReframeNotAnotherPositiveWristJog)
{
  EXPECT_TRUE(s::UpperLimitBlocksAlignment(1.222266192, 1.22108, .135, .01));
  EXPECT_TRUE(s::UpperLimitBlocksAlignment(1.214, 1.22108, .135, .01));
  EXPECT_FALSE(s::UpperLimitBlocksAlignment(1.10, 1.22108, .135, .01));
  EXPECT_FALSE(s::UpperLimitBlocksAlignment(1.222266192, 1.22108, -.135, .01));
  EXPECT_FALSE(s::UpperLimitBlocksAlignment(1.222266192, 1.22108, 0., .01));
  EXPECT_FALSE(s::UpperLimitBlocksAlignment(NAN, 1.22108, .135, .01));
}

TEST(SearchHandoff, RecordedThirdSegmentCannotReplayOutsideStartAfterFeedbackMovedInward)
{
  EXPECT_FALSE(s::StartStillMatchesFeedback(1.221812648, 1.219963584,
    -1.22108, 1.22108, .01));
  EXPECT_TRUE(s::StartStillMatchesFeedback(1.219963584, 1.219963584,
    -1.22108, 1.22108, .01));
  EXPECT_FALSE(s::StartStillMatchesFeedback(1.221812648, 1.2215,
    -1.22108, 1.22108, .01));
}

TEST(SearchHandoff, OriginalMeasuredInwardPrefixAllowedButNotMoreOutwardOrLargeDrift)
{
  EXPECT_TRUE(s::StartStillMatchesFeedback(1.222266192, 1.222266192,
    -1.22108, 1.22108, .01));
  EXPECT_TRUE(s::StartStillMatchesFeedback(-1.222, -1.223,
    -1.22108, 1.22108, .01));
  EXPECT_FALSE(s::StartStillMatchesFeedback(-1.223, -1.222,
    -1.22108, 1.22108, .01));
  EXPECT_FALSE(s::StartStillMatchesFeedback(.2, .22, -1., 1., .01));
  EXPECT_FALSE(s::StartStillMatchesFeedback(NAN, 0., -1., 1., .01));
  EXPECT_FALSE(s::StartStillMatchesFeedback(0., 0., -1., 1., 0.));
}
