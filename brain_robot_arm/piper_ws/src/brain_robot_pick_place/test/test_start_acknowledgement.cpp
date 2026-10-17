#include <stdexcept>
#include <vector>
#include <gtest/gtest.h>
#include "brain_robot_pick_place/start_acknowledgement.hpp"

namespace su = brain_robot_pick_place::startup;

TEST(StartAcknowledgement, StartsOnceOnlyAfterResponseAccepted)
{
  std::vector<int> events;
  EXPECT_TRUE(su::AcknowledgeStart(true,
      [&]() {events.push_back(1); return su::ReplyStatus::SENT;},
      [&]() {events.push_back(2);}, [&]() {events.push_back(3);}));
  EXPECT_EQ(events, (std::vector<int>{1, 2}));
}

TEST(StartAcknowledgement, LateReaderRetriesOnlySameResponseThenStartsOnce)
{
  int replies = 0, starts = 0, cancels = 0;
  EXPECT_TRUE(su::AcknowledgeStart(true,
      [&]() {
        EXPECT_EQ(starts, 0);
        return ++replies == 3 ? su::ReplyStatus::SENT : su::ReplyStatus::READER_NOT_READY;
      }, [&]() {++starts;}, [&]() {++cancels;}));
  EXPECT_EQ(replies, 3);
  EXPECT_EQ(starts, 1);
  EXPECT_EQ(cancels, 0);
}

TEST(StartAcknowledgement, MissingReaderNeverStartsAndCancelsAcceptedState)
{
  int replies = 0, starts = 0, cancels = 0;
  EXPECT_FALSE(su::AcknowledgeStart(true,
      [&]() {++replies; return su::ReplyStatus::READER_NOT_READY;},
      [&]() {++starts;}, [&]() {++cancels;}));
  EXPECT_EQ(replies, 3);
  EXPECT_EQ(starts, 0);
  EXPECT_EQ(cancels, 1);
}

TEST(StartAcknowledgement, TransportErrorIsNotRetried)
{
  int replies = 0, starts = 0, cancels = 0;
  EXPECT_FALSE(su::AcknowledgeStart(true,
      [&]() {++replies; return su::ReplyStatus::ERROR;},
      [&]() {++starts;}, [&]() {++cancels;}));
  EXPECT_EQ(replies, 1);
  EXPECT_EQ(starts, 0);
  EXPECT_EQ(cancels, 1);
}

TEST(StartAcknowledgement, RejectionDoesNotStartOrCancelAnotherActiveSequence)
{
  int starts = 0, cancels = 0;
  EXPECT_TRUE(su::AcknowledgeStart(false, []() {return su::ReplyStatus::SENT;},
      [&]() {++starts;}, [&]() {++cancels;}));
  EXPECT_FALSE(su::AcknowledgeStart(false, []() {return su::ReplyStatus::ERROR;},
      [&]() {++starts;}, [&]() {++cancels;}));
  EXPECT_EQ(starts, 0);
  EXPECT_EQ(cancels, 0);
}

TEST(StartAcknowledgement, ExceptionCancelsAcceptedStateWithoutRetry)
{
  int replies = 0, starts = 0, cancels = 0;
  EXPECT_THROW(su::AcknowledgeStart(true,
      [&]() -> su::ReplyStatus {++replies; throw std::runtime_error("injected");},
      [&]() {++starts;}, [&]() {++cancels;}), std::runtime_error);
  EXPECT_EQ(replies, 1);
  EXPECT_EQ(starts, 0);
  EXPECT_EQ(cancels, 1);
}

TEST(StartAcknowledgement, WorkerCreationFailureCancelsAndDoesNotResendResponse)
{
  int replies = 0, starts = 0, cancels = 0;
  EXPECT_THROW(su::AcknowledgeStart(true,
      [&]() {++replies; return su::ReplyStatus::SENT;},
      [&]() {++starts; throw std::runtime_error("injected worker failure");},
      [&]() {++cancels;}), std::runtime_error);
  EXPECT_EQ(replies, 1);
  EXPECT_EQ(starts, 1);
  EXPECT_EQ(cancels, 1);
}
