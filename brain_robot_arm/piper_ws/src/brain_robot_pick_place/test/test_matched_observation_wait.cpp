#include <gtest/gtest.h>
#include "brain_robot_pick_place/matched_observation_wait.hpp"
namespace mo = brain_robot_pick_place::matched_observation;

TEST(MatchedObservationWait, PauseReplyMayArriveAfter600msWithoutAssumingConfirmation)
{
  int elapsed_ms=0, ticks=0;
  const auto result=mo::AwaitPauseReply([] {return true;}, [&] {
    elapsed_ms+=20;
    return elapsed_ms>=800;
  }, [&] {return elapsed_ms>=45000;}, [&] {
    ++ticks; EXPECT_LT(elapsed_ms,800);
  });
  EXPECT_EQ(result,mo::ReplyWait::READY);
  EXPECT_EQ(elapsed_ms,800);
  EXPECT_EQ(ticks,39);
}

TEST(MatchedObservationWait, PauseReplyCannotOverrideCancellationOrExistingWaitDeadline)
{
  for (bool cancel_during_poll:{false,true}) {
    bool active=true;
    int elapsed_ms=0;
    const auto result=mo::AwaitPauseReply([&] {return active;}, [&] {
      elapsed_ms+=20;
      if (cancel_during_poll) {active=false;}
      return true;
    }, [&] {return elapsed_ms>=20;}, [] {FAIL()<<"cancelled/expired reply was retried";});
    EXPECT_EQ(result,cancel_during_poll ? mo::ReplyWait::CANCELLED : mo::ReplyWait::EXPIRED);
  }
  int elapsed_ms=0;
  EXPECT_EQ(mo::AwaitPauseReply([] {return true;}, [&] {elapsed_ms+=20;return false;},
    [&] {return elapsed_ms>=45000;}, [] {}),mo::ReplyWait::EXPIRED);
  EXPECT_EQ(elapsed_ms,45000);
}

TEST(MatchedObservationWait, DoesNotExitForManyExpiredFramesThenUsesFreshPair)
{
  int attempts=0, holds=0, ticks=0, ready=0;
  EXPECT_TRUE(mo::Wait([] {return true;}, [&] {
    return ++attempts>1000 ? mo::Sample::READY : mo::Sample::TIMING_UNAVAILABLE;
  }, [&] {++holds; return true;}, [&] {++ticks;}, [&](bool waited) {
    EXPECT_TRUE(waited); ++ready;
  }));
  EXPECT_EQ(attempts,1001); EXPECT_EQ(holds,1); EXPECT_EQ(ticks,1000); EXPECT_EQ(ready,1);
}

TEST(MatchedObservationWait, CancellationOrExternalGuardStopNeverResumes)
{
  for (bool after_attempt : {false,true}) {
    bool active=true;
    int ready=0;
    EXPECT_FALSE(mo::Wait([&] {return active;}, [&] {
      if (after_attempt) {active=false; return mo::Sample::READY;}
      return mo::Sample::TIMING_UNAVAILABLE;
    }, [] {return true;}, [&] {active=false;}, [&](bool) {++ready;}));
    EXPECT_EQ(ready,0);
  }
}

TEST(MatchedObservationWait, FailedHoldAckOrNonTimingRejectionDoesNotRetry)
{
  int ticks=0, ready=0, holds=0;
  EXPECT_FALSE(mo::Wait([] {return true;}, [] {return mo::Sample::TIMING_UNAVAILABLE;},
    [&] {++holds; return false;}, [&] {++ticks;}, [&](bool) {++ready;}));
  EXPECT_EQ(holds,1); EXPECT_EQ(ticks,0); EXPECT_EQ(ready,0);
  EXPECT_FALSE(mo::Wait([] {return true;}, [] {return mo::Sample::REJECTED;},
    [&] {++holds; return true;}, [&] {++ticks;}, [&](bool) {++ready;}));
  EXPECT_EQ(holds,1); EXPECT_EQ(ticks,0); EXPECT_EQ(ready,0);
}

TEST(MatchedObservationWait, InitiallyReadyNeedsNoHold)
{
  int holds=0, ticks=0;
  EXPECT_TRUE(mo::Wait([] {return true;}, [] {return mo::Sample::READY;},
    [&] {++holds; return true;}, [&] {++ticks;}, [](bool waited) {EXPECT_FALSE(waited);}));
  EXPECT_EQ(holds,0); EXPECT_EQ(ticks,0);
}

TEST(MatchedObservationWait, Recorded621msIsUnavailableNotReadyAndKeeps600msGate)
{
  EXPECT_EQ(mo::FeedbackSample(true, .621856, .590178, true, .6),
    mo::Sample::FEEDBACK_UNAVAILABLE);
  EXPECT_EQ(mo::FeedbackSample(true, .6, .6, true, .6), mo::Sample::READY);
  EXPECT_EQ(mo::FeedbackSample(true, .599, .601, true, .6), mo::Sample::FEEDBACK_UNAVAILABLE);
  EXPECT_EQ(mo::FeedbackSample(false, 1000., 1000., false, .6), mo::Sample::FEEDBACK_UNAVAILABLE);
  EXPECT_EQ(mo::FeedbackSample(true, .01, .01, false, .6), mo::Sample::REJECTED);
  EXPECT_EQ(mo::FeedbackSample(true, -.001, .01, true, .6), mo::Sample::REJECTED);
  EXPECT_EQ(mo::FeedbackSample(true, .01, -.001, true, .6), mo::Sample::REJECTED);
  EXPECT_EQ(mo::FeedbackSample(true, NAN, .01, true, .6), mo::Sample::REJECTED);
}

TEST(MatchedObservationWait, FeedbackGapRequiresConfirmedHoldAndFreshReplanNotOldPath)
{
  int attempts=0, holds=0, ready=0;
  bool old_path=true;
  EXPECT_TRUE(mo::Wait([] {return true;}, [&] {
    if (++attempts == 1) {return mo::FeedbackSample(true, .621856, .590178, true, .6);}
    EXPECT_FALSE(old_path);
    return mo::FeedbackSample(true, .01, .01, true, .6);
  }, [&] {++holds; old_path=false; return true;}, [] {}, [&](bool waited) {
    EXPECT_TRUE(waited); EXPECT_FALSE(old_path); ++ready;
  }));
  EXPECT_EQ(holds,1); EXPECT_EQ(ready,1);
  EXPECT_FALSE(mo::Wait([] {return true;}, [] {return mo::Sample::FEEDBACK_UNAVAILABLE;},
    [] {return false;}, [] {FAIL()<<"unconfirmed hold must stop";},
    [](bool) {FAIL()<<"unconfirmed hold must never resume";}));
}

TEST(MatchedObservationWait, FeedbackGapDuringImageWaitRenewsSettlingAndCancellationWins)
{
  int attempts=0, holds=0;
  EXPECT_TRUE(mo::Wait([] {return true;}, [&] {
    ++attempts;
    if (attempts <= 2) {return mo::Sample::TIMING_UNAVAILABLE;}
    if (attempts == 3) {return mo::Sample::FEEDBACK_UNAVAILABLE;}
    return mo::Sample::READY;
  }, [&] {++holds; return true;}, [] {}, [](bool waited) {EXPECT_TRUE(waited);}));
  EXPECT_EQ(holds,2);
  bool active=true;
  EXPECT_FALSE(mo::Wait([&] {return active;}, [] {return mo::Sample::FEEDBACK_UNAVAILABLE;},
    [&] {active=false; return true;}, [] {}, [](bool) {FAIL()<<"cancelled task resumed";}));
}

TEST(MatchedObservationWait, StationarityRequiresFreshSourceSpanAndRestartsAfterGap)
{
  mo::StationaryWindow window;
  std::vector<double> q(6, 0.);
  EXPECT_FALSE(window.Observe(q,1000000000,10.));
  EXPECT_FALSE(window.Observe(q,1000000000,10.6));  // cached sample, not measured stability
  EXPECT_FALSE(window.Observe(q,1499000000,10.7));
  EXPECT_TRUE(window.Observe(q,1500000000,10.8));
  window.Reset();  // No part of a previous fresh span survives a timing gap.
  EXPECT_FALSE(window.Observe(q,2000000000,11.));
  q[4]=.003;
  EXPECT_FALSE(window.Observe(q,2300000000,11.3));
  EXPECT_FALSE(window.Observe(q,2600000000,11.6));
  EXPECT_TRUE(window.Observe(q,2800000000,11.9));
  q[1]=NAN;
  EXPECT_FALSE(window.Observe(q,3000000000,12.));
}
