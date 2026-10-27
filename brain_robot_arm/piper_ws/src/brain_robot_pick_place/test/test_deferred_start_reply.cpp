#include <gtest/gtest.h>
#include <stdexcept>
#include "brain_robot_pick_place/deferred_start_reply.hpp"
namespace su=brain_robot_pick_place::startup;
using Clock=su::DeferredStartReply::Clock;
using namespace std::chrono_literals;

TEST(DeferredStartReply, LateReaderCommitsOnlyOnceWithoutRepeatingStartRequest)
{
  auto now=Clock::time_point{};
  su::DeferredStartReply reply(true,now+2s);
  int sends=0,starts=0,cancels=0;
  auto send=[&](){++sends;if(now<Clock::time_point{}+500ms){now+=100ms;return su::ReplyStatus::READER_NOT_READY;}return su::ReplyStatus::SENT;};
  auto poll=[&](){return reply.Poll([&](){return now;},[](){return true;},send,[&](){++starts;},[&](){++cancels;});};
  while(poll()==su::ReplyProgress::PENDING){EXPECT_EQ(starts,0);now+=50ms;}
  EXPECT_EQ(starts,1);EXPECT_EQ(cancels,0);EXPECT_GT(sends,3);
  auto count=sends;EXPECT_EQ(poll(),su::ReplyProgress::SENT);EXPECT_EQ(sends,count);EXPECT_EQ(starts,1);
}

TEST(DeferredStartReply, StopBetweenAttemptsCannotCommitOrOverwriteStoppedState)
{
  auto now=Clock::time_point{};bool allowed=true;
  su::DeferredStartReply reply(true,now+2s);int sends=0,starts=0,cancels=0;
  auto poll=[&](){return reply.Poll([&](){return now;},[&](){return allowed;},[&](){++sends;return su::ReplyStatus::READER_NOT_READY;},[&](){++starts;},[&](){++cancels;});};
  EXPECT_EQ(poll(),su::ReplyProgress::PENDING);allowed=false;
  EXPECT_EQ(poll(),su::ReplyProgress::CANCELLED);EXPECT_EQ(sends,1);EXPECT_EQ(starts,0);EXPECT_EQ(cancels,1);
  EXPECT_EQ(poll(),su::ReplyProgress::CANCELLED);EXPECT_EQ(cancels,1);
}

TEST(DeferredStartReply, ReaderNeverArrivesExpiresWithoutMotion)
{
  auto now=Clock::time_point{};su::DeferredStartReply reply(true,now+2s);
  int starts=0,cancels=0;
  auto poll=[&](){return reply.Poll([&](){return now;},[](){return true;},[](){return su::ReplyStatus::READER_NOT_READY;},[&](){++starts;},[&](){++cancels;});};
  EXPECT_EQ(poll(),su::ReplyProgress::PENDING);now+=2s;
  EXPECT_EQ(poll(),su::ReplyProgress::EXPIRED);EXPECT_EQ(starts,0);EXPECT_EQ(cancels,1);
  EXPECT_EQ(reply.attempts(),1U);
}

TEST(DeferredStartReply, StaleFeedbackAfterSuccessfulSendDoesNotStart)
{
  auto now=Clock::time_point{};bool fresh=true;
  su::DeferredStartReply reply(true,now+2s);int starts=0,cancels=0;
  EXPECT_EQ(reply.Poll([&](){return now;},[&](){return fresh;},[&](){fresh=false;return su::ReplyStatus::SENT;},[&](){++starts;},[&](){++cancels;}),su::ReplyProgress::CANCELLED);
  EXPECT_EQ(starts,0);EXPECT_EQ(cancels,1);
}

TEST(DeferredStartReply, SuccessfulSendAfterDeadlineDoesNotStart)
{
  auto now=Clock::time_point{};su::DeferredStartReply reply(true,now+2s);
  int starts=0,cancels=0;
  EXPECT_EQ(reply.Poll([&](){return now;},[](){return true;},[&](){now+=2s;return su::ReplyStatus::SENT;},[&](){++starts;},[&](){++cancels;}),su::ReplyProgress::EXPIRED);
  EXPECT_EQ(starts,0);EXPECT_EQ(cancels,1);
}

TEST(DeferredStartReply, RejectedRequestNeverCancelsAnExistingSequence)
{
  auto now=Clock::time_point{};su::DeferredStartReply reply(false,now+2s);
  int starts=0,cancels=0;
  EXPECT_EQ(reply.Poll([&](){return now;},[](){return false;},[](){return su::ReplyStatus::SENT;},[&](){++starts;},[&](){++cancels;}),su::ReplyProgress::SENT);
  EXPECT_EQ(starts,0);EXPECT_EQ(cancels,0);
}

TEST(DeferredStartReply, ErrorNeverRetriesAndCancelsOnce)
{
  auto now=Clock::time_point{};su::DeferredStartReply reply(true,now+2s);int sends=0,cancels=0;
  auto poll=[&](){return reply.Poll([&](){return now;},[](){return true;},[&](){++sends;return su::ReplyStatus::ERROR;},[](){FAIL();},[&](){++cancels;});};
  EXPECT_EQ(poll(),su::ReplyProgress::ERROR);EXPECT_EQ(poll(),su::ReplyProgress::ERROR);EXPECT_EQ(sends,1);EXPECT_EQ(cancels,1);
}

TEST(DeferredStartReply, ThrowingSendOrWorkerCancelsOnceWithoutRetry)
{
  for(bool fail_worker:{false,true}){
    auto now=Clock::time_point{};su::DeferredStartReply reply(true,now+2s);int sends=0,cancels=0;
    auto poll=[&](){return reply.Poll([&](){return now;},[](){return true;},[&](){++sends;if(!fail_worker)throw std::runtime_error("send");return su::ReplyStatus::SENT;},[](){throw std::runtime_error("worker");},[&](){++cancels;});};
    EXPECT_THROW(poll(),std::runtime_error);EXPECT_EQ(reply.progress(),su::ReplyProgress::ERROR);EXPECT_EQ(cancels,1);
    EXPECT_EQ(poll(),su::ReplyProgress::ERROR);EXPECT_EQ(cancels,1);EXPECT_EQ(sends,1);
  }
}
