#include <gtest/gtest.h>
#include "brain_robot_pick_place/matched_observation_wait.hpp"
namespace mo = brain_robot_pick_place::matched_observation;

TEST(PauseTarget, ReceiptIsStrictFiniteAndComplete)
{
  std::vector<double> target;
  EXPECT_TRUE(mo::ParsePauseTarget("CANCELLED_NO_OUTPUT_V1 0", target));
  EXPECT_TRUE(target.empty());
  EXPECT_TRUE(mo::ParsePauseTarget("CANCELLED_NO_OUTPUT_V1 6 0 0 0 -.0756 0 0", target));
  EXPECT_EQ(target.size(),6U);
  for (auto s : {"Old trajectory cancelled", "CANCELLED_NO_OUTPUT_V1 5 0 0 0 0 0",
      "CANCELLED_NO_OUTPUT_V1 6 0 0 0 nan 0 0", "CANCELLED_NO_OUTPUT_V1 6 0 0 0 0 0",
      "CANCELLED_NO_OUTPUT_V1 0 extra"}) {
    EXPECT_FALSE(mo::ParsePauseTarget(s,target)) << s;
  }
}

TEST(PauseTarget, StationaryAtOldActualIsNotArrivalAtLastEmittedTarget)
{
  std::vector<double> target{0,0,0,-.0756,0,0}, actual(6,0);
  mo::StationaryWindow stability;
  for (int tick=0; tick<100; ++tick) {
    if (!mo::PauseTargetReached(actual,target)) {stability.Reset();}
    else {EXPECT_FALSE(stability.Observe(actual,1000000000LL+tick*20000000LL,tick*.02));}
  }
  EXPECT_FALSE(mo::PauseTargetReached(actual,target));
  actual=target;
  EXPECT_TRUE(mo::PauseTargetReached(actual,target));
  EXPECT_FALSE(stability.Observe(actual,4000000000LL,4.));
  EXPECT_TRUE(stability.Observe(actual,4500000000LL,4.5));
  actual[3]+=.002001;
  EXPECT_FALSE(mo::PauseTargetReached(actual,target));
}
TEST(PauseHandoff, RecordedResidualNeedsStationarityNotImaginaryExactArrival) {
  const std::vector<double> target{-.0770141732588875,1.0556196852465627,
    -.95099716620103614,.0051225053481156,.56914291811560491,.0026909466030599696};
  const std::vector<double> actual{-4.360*.017444,60.515*.017444,
    -54.608*.017444,.302*.017444,32.688*.017444,0.};
  EXPECT_FALSE(mo::PauseTargetReached(actual,target)); // strict legacy helper unchanged
  EXPECT_TRUE(mo::PauseTargetReached(actual,target,.04));
  mo::StationaryWindow stable;
  EXPECT_FALSE(stable.Observe(actual,1000000000,10.));
  EXPECT_FALSE(stable.Observe(actual,1000000000,10.6)); // cached receipt never settles
  EXPECT_FALSE(stable.Observe(actual,1499999999,10.7));
  EXPECT_TRUE(stable.Observe(actual,1500000000,10.8));
}
TEST(PauseHandoff, LargePendingMoveStillCannotBeCalledStoppedAtOldActual) {
  const std::vector<double> actual(6,0.);
  std::vector<double> target=actual;target[3]=-.0756;
  EXPECT_FALSE(mo::PauseTargetReached(actual,target,.04));
  target[3]=.040001;
  EXPECT_FALSE(mo::PauseTargetReached(actual,target,.04));
  target[3]=.04;
  EXPECT_TRUE(mo::PauseTargetReached(actual,target,.04));
}
TEST(PauseHandoff, OrdinaryLandingCompatibilityDoesNotRelaxMeasuredMotionGate) {
  std::vector<double> actual(6,0.),target(6,0.);
  mo::StationaryWindow stable;
  EXPECT_FALSE(stable.Observe(actual,1000000000,1.));
  actual[0]=.003;
  EXPECT_TRUE(mo::PauseTargetReached(actual,target,.04));
  EXPECT_FALSE(stable.Observe(actual,1600000000,1.6)); // moving within landing tolerance
  actual[0]=.006;
  EXPECT_FALSE(stable.Observe(actual,2200000000,2.2));
  stable.Reset(); // source-age/receipt gap: no old stable span is retained
  EXPECT_FALSE(stable.Observe(actual,3000000000,3.));
  EXPECT_TRUE(stable.Observe(actual,3500000000,3.5));
}
TEST(PauseHandoff, InvalidFeedbackReceiptOrToleranceNeverReady) {
  std::vector<double> q(6,0.),target(6,0.);
  for (double tolerance:{0.,-.1,double(NAN),double(INFINITY)})
    EXPECT_FALSE(mo::PauseTargetReached(q,target,tolerance));
  target[2]=NAN;EXPECT_FALSE(mo::PauseTargetReached(q,target,.04));
  target[2]=0.;q[3]=NAN;EXPECT_FALSE(mo::PauseTargetReached(q,target,.04));
  q.resize(5);EXPECT_FALSE(mo::PauseTargetReached(q,target,.04));
  EXPECT_EQ(mo::FeedbackSample(true,.601,.01,true,.6),mo::Sample::FEEDBACK_UNAVAILABLE);
}
