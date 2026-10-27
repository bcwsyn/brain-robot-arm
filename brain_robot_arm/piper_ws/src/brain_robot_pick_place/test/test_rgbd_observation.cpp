#include <gtest/gtest.h>
#include <limits>
#include "brain_robot_pick_place/rgbd_observation.hpp"
namespace ro = brain_robot_pick_place::rgbd_observation;

ro::Snapshot Good()
{
  ro::Snapshot s; s.header.frame_id = "camera_depth_optical_frame"; s.header.stamp.sec = 1;
  s.qualified = true; s.point.z = .227; s.size.x = s.size.y = .037; s.size.z = .227;
  s.samples = 1811; s.coverage = .473; s.span = .9; s.mad_m = .002; return s;
}

TEST(RgbdObservation, RoundTripKeepsAtomicStampMeasurementAndQuality)
{
  const auto original = Good(); ro::Snapshot parsed;
  ASSERT_TRUE(ro::Decode(ro::Encode(original), parsed));
  EXPECT_EQ(parsed.header, original.header); EXPECT_EQ(parsed.point, original.point);
  EXPECT_EQ(parsed.size, original.size); EXPECT_DOUBLE_EQ(parsed.coverage, original.coverage);
  EXPECT_DOUBLE_EQ(parsed.samples, 1811); EXPECT_TRUE(parsed.qualified);
}

TEST(RgbdObservation, InvalidDepthCannotBecomeQualifiedBecauseRawPointStillExists)
{
  auto s = Good(); s.qualified = false; s.point.z = .255; s.samples = 16;
  ro::Snapshot parsed; ASSERT_TRUE(ro::Decode(ro::Encode(s), parsed));
  EXPECT_FALSE(parsed.qualified); EXPECT_DOUBLE_EQ(parsed.point.z, .255);
  EXPECT_TRUE(ro::Declined(parsed, {Good(), Good(), Good()}));
}

TEST(RgbdObservation, SeparateCaptureReferenceKeepsOriginalImageCentreMeaning)
{
  auto s = Good(); s.color_center_covered = false;
  s.capture_reference_present = true; s.capture_reference_covered = true;
  s.capture_reference_u = .5375; s.capture_reference_v = .825;
  ro::Snapshot parsed; ASSERT_TRUE(ro::Decode(ro::Encode(s), parsed));
  EXPECT_FALSE(parsed.color_center_covered); EXPECT_TRUE(parsed.capture_reference_covered);
  EXPECT_TRUE(parsed.capture_reference_present);
  EXPECT_DOUBLE_EQ(parsed.capture_reference_u, .5375);
  EXPECT_DOUBLE_EQ(parsed.capture_reference_v, .825);
  EXPECT_EQ(ro::ColorReferencePixel(.5375, .825, 320, 240), (std::array<int, 2>{172,198}));
  EXPECT_EQ(ro::ColorReferencePixel(.5, .5, 320, 240), (std::array<int, 2>{160,120}));
  EXPECT_EQ(ro::ColorReferencePixel(1., 1., 320, 240), (std::array<int, 2>{319,239}));
  EXPECT_THROW(ro::ColorReferencePixel(-.1, .5, 320, 240), std::invalid_argument);
}

TEST(RgbdObservation, ReferenceMetadataMustBeCompleteFiniteAndWithinImage)
{
  auto s = Good(); s.capture_reference_present = true;
  ro::Snapshot parsed; auto m = ro::Encode(s);
  m.status[0].values.pop_back(); EXPECT_FALSE(ro::Decode(m, parsed));
  s.capture_reference_u = 1.01; EXPECT_FALSE(ro::Decode(ro::Encode(s), parsed));
  s.capture_reference_u = .5; m = ro::Encode(s);
  m.status[0].values.back().value = "2"; EXPECT_FALSE(ro::Decode(m, parsed));
  s.capture_reference_present = false;
  ASSERT_TRUE(ro::Decode(ro::Encode(s), parsed)); EXPECT_FALSE(parsed.capture_reference_present);
}

TEST(RgbdObservation, OriginalColourCentreEvidenceIsIndependentOfDepthQualification)
{
  auto s = Good(); s.qualified = false; s.color_center_covered = true;
  ro::Snapshot parsed; ASSERT_TRUE(ro::Decode(ro::Encode(s), parsed));
  EXPECT_FALSE(parsed.qualified); EXPECT_TRUE(parsed.color_center_covered);
  s.color_center_covered = false;
  ASSERT_TRUE(ro::Decode(ro::Encode(s), parsed)); EXPECT_FALSE(parsed.color_center_covered);
  auto message = ro::Encode(s);
  for (auto & v : message.status[0].values) {
    if (v.key == "color_center_covered") {v.value = "2";}
  }
  EXPECT_FALSE(ro::Decode(message, parsed));
  message = ro::Encode(s); message.status[0].name = "purple_cube_rgbd_observation/v1";
  EXPECT_FALSE(ro::Decode(message, parsed));  // Older producer cannot imply centre coverage.
}

TEST(RgbdObservation, RelativeSupportLossSwitchesWithoutFixedRangeOrObjectSize)
{
  auto bad = Good(); bad.samples = 36; bad.coverage = .045; bad.span = .03;
  bad.point.z = .255;  // May look perfectly stable while only background remains.
  EXPECT_TRUE(ro::Declined(bad, {Good(), Good(), Good()}));
  bad.point.z = .8; bad.size.x = bad.size.y = .08;
  EXPECT_TRUE(ro::Declined(bad, {Good(), Good(), Good()}));
  auto good = Good(); good.point.z = .1; good.samples *= 4;
  EXPECT_FALSE(ro::Declined(good, {Good(), Good(), Good()}));
}

TEST(RgbdObservation, PartialOrInvalidHistoryDoesNotAuthorizeModelHandoff)
{
  auto bad = Good(); bad.qualified = false;
  EXPECT_FALSE(ro::Declined(bad, {Good(), Good()}));
  EXPECT_FALSE(ro::Declined(bad, {Good(), bad, Good()}));
}

TEST(RgbdObservation, DecoderRejectsIncompleteContradictoryOrNonfiniteRecords)
{
  auto message = ro::Encode(Good()); ro::Snapshot parsed;
  message.status[0].values.pop_back(); EXPECT_FALSE(ro::Decode(message, parsed));
  message = ro::Encode(Good()); message.status[0].level = message.status[0].WARN;
  EXPECT_FALSE(ro::Decode(message, parsed));
  message = ro::Encode(Good()); message.status[0].values[1].value = "nan";
  EXPECT_FALSE(ro::Decode(message, parsed));
  message = ro::Encode(Good()); message.status[0].values.push_back(message.status[0].values[0]);
  EXPECT_FALSE(ro::Decode(message, parsed));
  message = ro::Encode(Good()); message.header.stamp.sec = 0;
  EXPECT_FALSE(ro::Decode(message, parsed));
}

TEST(RgbdObservation, UnqualifiedFrameAndAcquisitionFailureNeverAuthorizeFreeze)
{
  ro::ConfirmedDecline gate;
  auto bad = Good(); bad.qualified = false;
  for (int i = 0; i < 20; ++i) {
    bad.header.stamp.nanosec = i*20000000;
    EXPECT_FALSE(gate.Observe(bad, true, true, .6));
  }
}

TEST(RgbdObservation, ThreeDistinctQualifiedDeclinesNeedConsistentModel)
{
  ro::ConfirmedDecline gate; auto s = Good();
  EXPECT_FALSE(gate.Observe(s, true, true, .6));
  EXPECT_FALSE(gate.Observe(s, true, true, .6));  // Same image is not a second vote.
  s.header.stamp.nanosec = 200000000;
  EXPECT_FALSE(gate.Observe(s, true, true, .6));
  s.header.stamp.nanosec = 400000000;
  EXPECT_TRUE(gate.Observe(s, true, true, .6));
  gate.Reset();
  EXPECT_FALSE(gate.Observe(s, true, false, .6));
}

TEST(RgbdObservation, RecoveryInvalidFrameAndLongGapResetDeclineConfirmation)
{
  for (int interruption = 0; interruption < 3; ++interruption) {
    ro::ConfirmedDecline gate; auto s = Good();
    EXPECT_FALSE(gate.Observe(s, true, true, .6));
    s.header.stamp.nanosec = 200000000;
    EXPECT_FALSE(gate.Observe(s, interruption != 0, interruption != 1, .6));
    if (interruption == 2) {s.header.stamp.sec = 2;}
    s.header.stamp.nanosec = 400000000;
    EXPECT_FALSE(gate.Observe(s, true, true, .6));
  }
}

TEST(RgbdObservation, WorldCenterConsistencyUsesOriginalToleranceNotDesiredHeight)
{
  std::array<geometry_msgs::msg::Point, 3> points;
  for (auto & p : points) {p.x = .5; p.z = .037;}
  EXPECT_TRUE(ro::ConsistentCenters(points, .010));  // Does NOT prove absolute accuracy.
  points[2].z += .011;
  EXPECT_FALSE(ro::ConsistentCenters(points, .010));
  points[2].z = std::numeric_limits<double>::quiet_NaN();
  EXPECT_FALSE(ro::ConsistentCenters(points, .010));
}
