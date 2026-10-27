#include <gtest/gtest.h>
#include <opencv2/calib3d.hpp>
#include "brain_robot_pick_place/color_lens_model.hpp"
#include "brain_robot_pick_place/near_depth_tracking.hpp"
#include "brain_robot_pick_place/rgbd_shape_geometry.hpp"

namespace lens = brain_robot_pick_place::color_lens;
namespace nd = brain_robot_pick_place::near_depth;

static nd::Calibration Calibration(bool mirror = false)
{
  return {640, 480, 488.80865478515625, 488.80865478515625,
    315.5068054199219, 214.38182067871094, mirror,
    {.9998412728309631, .011080970056355, .01395333744585514,
      -.011040600016713142, .9999346137046814, -.0029670665971934795,
      -.013985303230583668, .0028125427197664976, .9998982548713684},
    {-.029824851989746094, .0002287428230047226, .0001407688856124878},
    {.0744049921631813, -.09923768788576126, -.00005459555904963054, 0,
      .00045431629405356944}};
}

TEST(ColorLens, ForwardAgreesWithOpenCVAcrossImage)
{
  const auto d = Calibration().distortion;
  for (int iy = -5; iy <= 5; ++iy) {
    for (int ix = -7; ix <= 7; ++ix) {
      const double x = ix*.1, y = iy*.1;
      std::vector<cv::Point3d> object{{x, y, 1}};
      std::vector<cv::Point2d> expected;
      cv::projectPoints(object, cv::Vec3d{}, cv::Vec3d{}, cv::Matx33d::eye(),
        cv::Mat(d), expected);
      double u, v;
      ASSERT_TRUE(lens::Distort(x, y, d, u, v));
      EXPECT_NEAR(u, expected[0].x, 1e-14);
      EXPECT_NEAR(v, expected[0].y, 1e-14);
      double back_x, back_y;
      ASSERT_TRUE(lens::Undistort(u, v, d, back_x, back_y));
      EXPECT_NEAR(x, back_x, 2e-12);
      EXPECT_NEAR(y, back_y, 2e-12);
    }
  }
}

TEST(ColorLens, InverseAgreesWithOpenCVOnActualRawPixelGrid)
{
  const auto c = Calibration();
  const cv::Matx33d k(c.fx, 0, c.cx, 0, c.fy, c.cy, 0, 0, 1);
  for (int u = 0; u < 640; u += 31) {
    for (int v = 0; v < 480; v += 23) {
      std::vector<cv::Point2d> input{{double(u), double(v)}}, expected;
      cv::undistortPoints(input, expected, k, cv::Mat(c.distortion), cv::noArray(),
        cv::noArray(), cv::TermCriteria(cv::TermCriteria::COUNT|cv::TermCriteria::EPS, 50, 1e-12));
      double x, y;
      ASSERT_TRUE(lens::Undistort((u-c.cx)/c.fx, (v-c.cy)/c.fy, c.distortion, x, y));
      EXPECT_NEAR(x, expected[0].x, 2e-12);
      EXPECT_NEAR(y, expected[0].y, 2e-12);
    }
  }
}

TEST(ColorLens, ZeroDistortionPreservesPinholeAndRejectsNonfinite)
{
  double x, y;
  ASSERT_TRUE(lens::Distort(.2, -.3, {}, x, y));
  EXPECT_DOUBLE_EQ(x, .2); EXPECT_DOUBLE_EQ(y, -.3);
  ASSERT_TRUE(lens::Undistort(.2, -.3, {}, x, y));
  EXPECT_DOUBLE_EQ(x, .2); EXPECT_DOUBLE_EQ(y, -.3);
  auto d = Calibration().distortion; d[3] = NAN;
  EXPECT_FALSE(lens::Distort(.1, .2, d, x, y));
  EXPECT_FALSE(lens::Undistort(.1, .2, d, x, y));
  EXPECT_FALSE(lens::Undistort(INFINITY, .2, {}, x, y));
}

TEST(ColorLens, DegenerateInverseDoesNotPretendSuccess)
{
  double x, y;
  EXPECT_FALSE(lens::Undistort(1, 0, {-1./3, 0, 0, 0, 0}, x, y));
}

TEST(ColorLens, DetectorAimAndExecutorResidualUseSameDistortedRay)
{
  for (const bool mirror : {false, true}) {
    const auto c = Calibration(mirror);
    const cv::Matx33d r(c.rotation.data());
    const cv::Vec3d t(c.translation.data());
    for (const auto p : {std::array<double, 3>{.025, .03, .16}, {-.02, .01, .38}}) {
      nd::Projection projection;
      ASSERT_TRUE(nd::Project(c, p, 320, 240, projection));
      const double u = projection.x*320, v = projection.y*240;
      cv::Vec3d back; double z;
      ASSERT_TRUE(brain_robot_pick_place::color_center_at_depth_z(
          {u, v}, {320, 240}, {640, 480}, c.fx, c.fy, c.cx, c.cy, c.mirror,
          r, t, p[2], back, z, c.distortion));
      for (int i = 0; i < 3; ++i) {EXPECT_NEAR(p[i], back[i], 2e-12);}
      std::array<double, 3> delta;
      const brain_robot_pick_place::visual_grasp::Box box{
        projection.x-.02, projection.y-.02, projection.x+.02, projection.y+.02};
      ASSERT_TRUE(nd::RgbResidual(c, p, box, 320, 240, delta));
      for (double value : delta) {EXPECT_NEAR(value, 0, 2e-12);}
      auto zero = c; zero.distortion = {};
      nd::Projection old;
      ASSERT_TRUE(nd::Project(zero, p, 320, 240, old));
      EXPECT_GT(std::hypot(projection.x-old.x, projection.y-old.y), 1e-6);
    }
  }
}

TEST(ColorLens, CorrectedRGBDisplacementRecoversKnownMetricTranslation)
{
  auto c = Calibration();
  const std::array<double, 3> p{.02, .03, .2};
  // Shift in COLOR X/Y only so that immutable color Z remains unchanged.
  const cv::Matx33d r(c.rotation.data());
  const cv::Vec3d delta_native = r.inv()*cv::Vec3d(.004, -.003, 0);
  std::array<double, 3> q;
  for (int i = 0; i < 3; ++i) {q[i] = p[i]+delta_native[i];}
  nd::Projection projection;
  ASSERT_TRUE(nd::Project(c, q, 320, 240, projection));
  const brain_robot_pick_place::visual_grasp::Box box{
    projection.x-.02, projection.y-.02, projection.x+.02, projection.y+.02};
  std::array<double, 3> measured;
  ASSERT_TRUE(nd::RgbResidual(c, p, box, 320, 240, measured));
  for (int i = 0; i < 3; ++i) {EXPECT_NEAR(measured[i], delta_native[i], 2e-12);}
}
