#include <gtest/gtest.h>
#include <algorithm>
#include <limits>
#include <random>
#include "brain_robot_pick_place/measured_state_filter.hpp"

using Message = sensor_msgs::msg::JointState;
using brain_robot_pick_place::FilterMeasuredState;

Message Valid()
{
  Message q;
  q.header.frame_id = "original-measurement-frame";
  q.header.stamp.sec = 123;
  q.header.stamp.nanosec = 456789;
  q.name = {"joint1", "joint2", "joint3", "joint4", "joint5", "joint6", "gripper"};
  q.position = {.1, -.2, .3, -.4, .5, -.6, .0992};
  return q;
}

TEST(MeasuredStateFilter, ExactSourceHeaderAndOriginalFingerMapping)
{
  const auto input = Valid();
  Message output;
  ASSERT_TRUE(FilterMeasuredState(input, output));
  EXPECT_EQ(output.header, input.header);
  ASSERT_EQ(output.name.size(), 8u);
  EXPECT_EQ(output.name[6], "joint7");
  EXPECT_EQ(output.name[7], "joint8");
  for (int j = 0; j < 6; ++j) {EXPECT_DOUBLE_EQ(output.position[j], input.position[j]);}
  EXPECT_DOUBLE_EQ(output.position[6], .0496);
  EXPECT_DOUBLE_EQ(output.position[7], -.0496);
  EXPECT_TRUE(output.velocity.empty());
  EXPECT_TRUE(output.effort.empty());
}

TEST(MeasuredStateFilter, OriginalMechanicalOverrunClampsModelOnly)
{
  for (const double opening : {0., .05, .1, .1003, .103}) {
    auto input = Valid();
    input.position[6] = opening;
    Message output;
    ASSERT_TRUE(FilterMeasuredState(input, output));
    EXPECT_DOUBLE_EQ(output.position[6], std::min(opening, .1)/2.);
    EXPECT_DOUBLE_EQ(output.position[7], -std::min(opening, .1)/2.);
    EXPECT_DOUBLE_EQ(input.position[6], opening);
  }
}

TEST(MeasuredStateFilter, MissingOrInvalidOpeningNeverSynthesizesFingers)
{
  const double bad[] = {-.001, .103001, NAN, INFINITY};
  for (const double opening : bad) {
    auto input = Valid();
    input.position[6] = opening;
    Message output;
    EXPECT_FALSE(FilterMeasuredState(input, output));
    EXPECT_TRUE(output.position.empty());
  }
  auto input = Valid();
  input.name.pop_back();
  Message output;
  EXPECT_FALSE(FilterMeasuredState(input, output));
}

TEST(MeasuredStateFilter, MissingDuplicateOrNonfiniteSixAxisStateIsRejected)
{
  for (int j = 0; j < 6; ++j) {
    auto input = Valid();
    input.position[j] = NAN;
    Message output;
    EXPECT_FALSE(FilterMeasuredState(input, output));
    input = Valid();
    input.name[j] = "not_a_joint";
    EXPECT_FALSE(FilterMeasuredState(input, output));
  }
  auto input = Valid();
  input.name[5] = "joint1";
  Message output;
  EXPECT_FALSE(FilterMeasuredState(input, output));
  input = Valid();
  input.position.resize(5);
  EXPECT_FALSE(FilterMeasuredState(input, output));
}

TEST(MeasuredStateFilter, RandomValidInputMatchesOriginalOrderAndMapping)
{
  std::mt19937 rng(20261024);
  std::uniform_real_distribution<double> angle(-3., 3.), opening(0., .103);
  for (int iteration = 0; iteration < 500; ++iteration) {
    auto input = Valid();
    for (int j = 0; j < 6; ++j) {input.position[j] = angle(rng);}
    input.position[6] = opening(rng);
    std::vector<int> order{0,1,2,3,4,5,6};
    std::shuffle(order.begin(), order.end(), rng);
    Message shuffled;
    shuffled.header = input.header;
    for (int j : order) {
      shuffled.name.push_back(input.name[j]);
      shuffled.position.push_back(input.position[j]);
    }
    Message output;
    ASSERT_TRUE(FilterMeasuredState(shuffled, output));
    int at = 0;
    for (int j : order) {
      if (j < 6) {
        EXPECT_EQ(output.name[at], input.name[j]);
        EXPECT_DOUBLE_EQ(output.position[at], input.position[j]);
        ++at;
      }
    }
    EXPECT_EQ(output.header, input.header);
    EXPECT_DOUBLE_EQ(output.position[6], std::min(input.position[6], .1)/2.);
  }
}
