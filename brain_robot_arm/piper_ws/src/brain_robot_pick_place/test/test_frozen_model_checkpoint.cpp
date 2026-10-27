#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include "brain_robot_pick_place/frozen_model_checkpoint.hpp"
#include "brain_robot_pick_place/frozen_cuboid_rgb.hpp"

namespace cp=brain_robot_pick_place::frozen_checkpoint;

static cp::Model Example()
{
  cp::Model m;m.session="same_supervisor_abc";m.geometry_sha256=std::string(64,'a');
  auto & s=m.cube.source;s.header.frame_id="base_link";
  s.header.stamp.sec=1792643110;s.header.stamp.nanosec=992607288;
  s.depth_stamp=s.header.stamp;s.qualified=true;s.coverage=.9;s.samples=400;s.span=.8;s.mad_m=.001;
  s.point.x=.210159664;s.point.y=-.012451874;s.point.z=.0345;
  s.size.x=s.size.y=.029;s.size.z=.15;s.color_center_covered=true;
  m.cube.center=s.point;m.cube.center.z=.020;m.cube.edge_m=.029;
  for (std::size_t i=0;i<8;++i) {
    auto & p=m.cube.corners[i];auto face=i%4;
    p.x=m.cube.center.x+((face==1 || face==2) ? .0145 : -.0145);
    p.y=m.cube.center.y+(face>=2 ? .0145 : -.0145);
    p.z=m.cube.center.z+(i>=4 ? .0145 : -.0145);
  }
  auto & c=m.calibration;c.width=640;c.height=480;c.fx=503.3532287259206;c.fy=507.18485655021414;
  c.cx=315.0396090224744;c.cy=210.58077260582803;c.rotation={1,0,0,0,1,0,0,0,1};
  c.distortion={.07440499216,-.09923768789,-.00005459555905,0,.00045431629405};
  m.seed_box={.3,.3,.5,.5};m.last_box={.4,.65,.6,.9};
  m.seed_color_z=.161438;m.object_size=.036206;m.object_min_size=.029;
  m.camera_travel=.068; m.width=320;m.height=240;
  m.last_rgb_stamp_ns=1792643126792808239LL;
  m.seed_camera_origin={.05,-.01,.18};m.last_camera_origin={.07,-.01,.13};return m;
}

TEST(FrozenCheckpoint, RoundtripPreservesOldMeasurementNotCurrentImageTime)
{
  const auto original=Example();ASSERT_TRUE(cp::Valid(original));cp::Model restored;
  ASSERT_TRUE(cp::Decode(cp::Encode(original),original.session,original.geometry_sha256,restored));
  EXPECT_EQ(cp::Encode(original),cp::Encode(restored));
  EXPECT_EQ(restored.cube.source.header,original.cube.source.header);
  EXPECT_EQ(restored.cube.source.depth_stamp,original.cube.source.depth_stamp);
  EXPECT_LT(cp::Stamp(restored.cube.source.header.stamp),restored.last_rgb_stamp_ns);
  EXPECT_EQ(restored.cube.center,original.cube.center);EXPECT_EQ(restored.cube.corners,original.cube.corners);
  EXPECT_DOUBLE_EQ(restored.camera_travel,original.camera_travel);
  EXPECT_EQ(restored.calibration.distortion,original.calibration.distortion);
}

TEST(FrozenCheckpoint, WrongSessionOrGeometryCannotRestoreAndDoesNotMutateOutput)
{
  const auto original=Example();const auto bytes=cp::Encode(original);cp::Model dest=original;
  dest.session="sentinel";const auto saved=cp::Encode(dest);
  EXPECT_FALSE(cp::Decode(bytes,"another_supervisor",original.geometry_sha256,dest));
  EXPECT_EQ(saved,cp::Encode(dest));
  EXPECT_FALSE(cp::Decode(bytes,original.session,std::string(64,'b'),dest));
  EXPECT_EQ(saved,cp::Encode(dest));
}

TEST(FrozenCheckpoint, OriginalRetreatRoundtripPreservesIntentAndSourceAcrossRestarts)
{
  auto original=Example();original.original_retreat_ready=true;
  original.original_retreat={{.47461656869871927,-.024024632976715008,.16668936394517261},
    {-.11290952436673017,.992647363545157,.004929736297203353,.04333991986803547}};
  ASSERT_TRUE(cp::Valid(original));auto bytes=cp::Encode(original);
  EXPECT_EQ(bytes.find("PIPER_FROZEN_MODEL_V4\n"),0U);
  for(int i=0;i<10;++i) {
    cp::Model restored;
    ASSERT_TRUE(cp::Decode(bytes,original.session,original.geometry_sha256,restored));
    ASSERT_TRUE(restored.original_retreat_ready);
    EXPECT_EQ(restored.original_retreat.origin,original.original_retreat.origin);
    EXPECT_EQ(restored.original_retreat.orientation,original.original_retreat.orientation);
    EXPECT_EQ(restored.cube.source.header,original.cube.source.header);
    EXPECT_DOUBLE_EQ(restored.camera_travel,original.camera_travel);
    EXPECT_EQ(cp::Encode(restored),bytes);bytes=cp::Encode(restored);
  }
}

TEST(FrozenCheckpoint, LegacyV2RemainsReadableButNeverInventsAnOriginalRetreat)
{
  auto m=Example();auto encoded=cp::Encode(m);
  auto split=encoded.rfind('\n',encoded.size()-2);auto payload=encoded.substr(0,split+1);
  const auto marker=std::to_string(m.last_rgb_stamp_ns)+" ";const auto at=payload.rfind(marker);
  ASSERT_NE(at,std::string::npos);
  payload.erase(at+marker.size()-1);payload+='\n';
  payload.replace(0,std::string("PIPER_FROZEN_MODEL_V4").size(),"PIPER_FROZEN_MODEL_V2");
  std::ostringstream check;check<<payload<<std::hex<<cp::Checksum(payload)<<'\n';
  cp::Model restored;ASSERT_TRUE(cp::Decode(check.str(),m.session,m.geometry_sha256,restored));
  EXPECT_FALSE(restored.original_retreat_ready);
  EXPECT_FALSE(restored.final_center_ready);
  EXPECT_EQ(restored.cube.source.header,m.cube.source.header);
  EXPECT_EQ(restored.cube.center,m.cube.center);
}

TEST(FrozenCheckpoint, GuidanceAndFinalPurposeSurviveRepeatedRestartWithoutPromotion)
{
  for(bool final:{false,true}) {
    auto m=Example();m.final_center_ready=final;
    auto bytes=cp::Encode(m);
    for(int restart=0;restart<10;++restart) {
      cp::Model loaded;ASSERT_TRUE(cp::Decode(bytes,m.session,m.geometry_sha256,loaded));
      EXPECT_EQ(loaded.final_center_ready,final);
      EXPECT_EQ(loaded.cube.source.header,m.cube.source.header);
      EXPECT_DOUBLE_EQ(loaded.camera_travel,m.camera_travel);
      EXPECT_EQ(cp::Encode(loaded),bytes);bytes=cp::Encode(loaded);
    }
  }
}

TEST(FrozenCheckpoint, LegacyV3PreservesRetreatButCannotInventFinalPurpose)
{
  auto m=Example();m.original_retreat_ready=true;
  m.original_retreat={{.1,.2,.3},{0,0,0,1}};
  auto bytes=cp::Encode(m);const auto split=bytes.rfind('\n',bytes.size()-2);
  auto payload=bytes.substr(0,split+1);
  ASSERT_EQ(payload.substr(payload.size()-3),"1 \n");
  payload.erase(payload.size()-3);payload+='\n';
  payload.replace(0,std::string("PIPER_FROZEN_MODEL_V4").size(),"PIPER_FROZEN_MODEL_V3");
  std::ostringstream check;check<<payload<<std::hex<<cp::Checksum(payload)<<'\n';
  cp::Model loaded;ASSERT_TRUE(cp::Decode(check.str(),m.session,m.geometry_sha256,loaded));
  EXPECT_FALSE(loaded.final_center_ready);EXPECT_TRUE(loaded.original_retreat_ready);
  EXPECT_EQ(loaded.original_retreat.origin,m.original_retreat.origin);
}

TEST(FrozenCheckpoint, InvalidPurposeBitRejectsEvenWithRecomputedChecksum)
{
  auto m=Example();auto bytes=cp::Encode(m);const auto split=bytes.rfind('\n',bytes.size()-2);
  auto payload=bytes.substr(0,split+1);ASSERT_EQ(payload.substr(payload.size()-3),"1 \n");
  payload[payload.size()-3]='2';
  std::ostringstream check;check<<payload<<std::hex<<cp::Checksum(payload)<<'\n';
  cp::Model loaded=m;EXPECT_FALSE(cp::Decode(check.str(),m.session,m.geometry_sha256,loaded));
  EXPECT_EQ(cp::Encode(loaded),cp::Encode(m));
}

TEST(FrozenCheckpoint, InvalidOriginalRetreatCannotSerialize)
{
  for(int kind=0;kind<5;++kind) {
    auto m=Example();m.original_retreat_ready=true;
    if(kind==0)m.original_retreat.origin[0]=NAN;
    if(kind==1)m.original_retreat.origin[2]=INFINITY;
    if(kind==2)m.original_retreat.orientation={0,0,0,0};
    if(kind==3)m.original_retreat.orientation[3]=2;
    if(kind==4)m.original_retreat.orientation[1]=NAN;
    EXPECT_FALSE(cp::Valid(m));EXPECT_THROW(cp::Encode(m),std::invalid_argument);
  }
}

TEST(FrozenCheckpoint, ReviewedBudgetIsPreservedRatherThanReplenishedByRestart)
{
  auto m=Example();m.reviewed_allowance_ready=true;m.reviewed_max_age_s=500;
  m.reviewed_max_travel_m=.15;m.reviewed_camera_travel_m=.01;
  m.checked_camera_offset={.01,-.02,.03};
  cp::Model restored;
  ASSERT_TRUE(cp::Decode(cp::Encode(m),m.session,m.geometry_sha256,restored));
  EXPECT_EQ(cp::Encode(restored),cp::Encode(m));
  EXPECT_DOUBLE_EQ(restored.camera_travel,.068);
  EXPECT_DOUBLE_EQ(restored.reviewed_max_travel_m-restored.camera_travel,.15-.068);
  m.reviewed_max_travel_m=.06;EXPECT_FALSE(cp::Valid(m));
  m.reviewed_max_travel_m=.15;m.reviewed_camera_travel_m=.1;EXPECT_TRUE(cp::Valid(m));
  m.reviewed_camera_travel_m=.151;EXPECT_FALSE(cp::Valid(m));
}

TEST(FrozenCheckpoint, RestoredWorldCubeYieldsSameCurrentImageResidualWithoutNewDepth)
{
  const auto original=Example();cp::Model restored;
  ASSERT_TRUE(cp::Decode(cp::Encode(original),original.session,original.geometry_sha256,restored));
  auto residual=[](const cp::Model & m) {
      // Synthetic fresh camera pose looking down at the frozen WORLD cube.
      // No depth input exists in this calculation; original source stamp stays old.
      auto camera=[](const geometry_msgs::msg::Point & p) {
          return std::array<double,3>{p.x-.210,p.y+.012,.160-p.z};};
      std::array<std::array<double,3>,8> corners;
      for(std::size_t i=0;i<8;++i) {corners[i]=camera(m.cube.corners[i]);}
      std::array<double,3> output;
      const brain_robot_pick_place::visual_grasp::Box observed{.43,.35,.58,.60};
      if(!brain_robot_pick_place::near_depth::FrozenCuboidRgbResidual(m.calibration,
        camera(m.cube.center),corners,observed,m.width,m.height,output))
      {throw std::runtime_error("Original frozen projection rejected");}
      return output;
    };
  EXPECT_EQ(residual(original),residual(restored));
  EXPECT_EQ(cp::Stamp(restored.cube.source.header.stamp),1792643110992607288LL);
  EXPECT_EQ(restored.last_rgb_stamp_ns,1792643126792808239LL);
}

TEST(FrozenCheckpoint, ReviewedReservationCanPrecedeMeasuredMotionWithoutLosingCheckpoint)
{
  auto m=Example();m.camera_travel=0;m.reviewed_allowance_ready=true;
  m.reviewed_max_age_s=100;m.reviewed_max_travel_m=.0384;m.reviewed_camera_travel_m=.008;
  ASSERT_TRUE(cp::Valid(m));
  cp::Model restored;ASSERT_TRUE(cp::Decode(cp::Encode(m),m.session,m.geometry_sha256,restored));
  EXPECT_DOUBLE_EQ(restored.camera_travel,0);
  EXPECT_DOUBLE_EQ(restored.reviewed_camera_travel_m,.008);
  m.reviewed_camera_travel_m=.0385;EXPECT_FALSE(cp::Valid(m));
}

TEST(FrozenCheckpoint, EveryTruncationAndCorruptedPayloadFailWithoutMutation)
{
  auto m=Example();const auto bytes=cp::Encode(m);cp::Model destination=m;
  for (std::size_t n=0;n<bytes.size();++n) {
    EXPECT_FALSE(cp::Decode(bytes.substr(0,n),m.session,m.geometry_sha256,destination))<<n;
  }
  auto damaged=bytes;damaged[damaged.find("base_link")]='X';
  EXPECT_FALSE(cp::Decode(damaged,m.session,m.geometry_sha256,destination));
  EXPECT_FALSE(cp::Decode(bytes+"EXTRA\n",m.session,m.geometry_sha256,destination));
  EXPECT_EQ(cp::Encode(destination),bytes);
}

TEST(FrozenCheckpoint, InvalidGeometricOrProvenanceInputsNeverSerialize)
{
  for (int kind=0;kind<12;++kind) {
    auto m=Example();
    if(kind==0)m.cube.center.x+=.01;
    if(kind==1)m.cube.corners[0].x+=.01;
    if(kind==2)m.cube.source.qualified=false;
    if(kind==3)m.cube.source.header.frame_id="camera_depth_optical_frame";
    if(kind==4)m.cube.source.depth_stamp.sec-=1;
    if(kind==5)m.calibration.fx=NAN;
    if(kind==6)m.last_rgb_stamp_ns=1;
    if(kind==7)m.camera_travel=-.1;
    if(kind==8)m.cube.source.coverage=.1;
    if(kind==9)m.seed_color_z=0;
    if(kind==10)m.last_camera_origin[1]=NAN;
    if(kind==11)m.cube.source.capture_reference_u=2;
    EXPECT_FALSE(cp::Valid(m))<<kind;
    EXPECT_THROW(cp::Encode(m),std::invalid_argument)<<kind;
  }
}

class FrozenCheckpointFiles : public testing::Test
{
protected:
  std::string directory,path;
  void SetUp() override {
    char pattern[]="/tmp/piper_frozen_checkpoint_test_XXXXXX";
    auto made=::mkdtemp(pattern);ASSERT_NE(made,nullptr);directory=made;path=directory+"/model";
  }
  void TearDown() override {std::filesystem::remove_all(directory);}  // Exact owned mkdtemp test tree only.
};

TEST(FrozenCheckpoint, RestartBudgetIntersectionCannotReplenishAbsoluteAgeOrTravel)
{
  double age=1000,travel=1;
  ASSERT_TRUE(cp::IntersectBudget(true,100,.15,20,.07,3,.04,age,travel));
  EXPECT_DOUBLE_EQ(age,100);EXPECT_DOUBLE_EQ(travel,.15);
  age=1000;travel=1;
  EXPECT_FALSE(cp::IntersectBudget(true,100,.15,101,.07,3,.04,age,travel));
  EXPECT_DOUBLE_EQ(age,1000);EXPECT_DOUBLE_EQ(travel,1);
  EXPECT_FALSE(cp::IntersectBudget(true,100,.15,20,.14,3,.02,age,travel));
  EXPECT_FALSE(cp::IntersectBudget(false,100,.15,20,.07,3,.04,age,travel));
  EXPECT_FALSE(cp::IntersectBudget(true,100,.15,20,.07,NAN,.04,age,travel));
}

TEST(FrozenCheckpoint, ReviewedRemainingTravelCanReplaceOldEstimateWithoutNewSlack)
{
  double age=1000,travel=1;
  ASSERT_TRUE(cp::ReconcileReviewedRemainingBudget(true,100,.33847697241709351,
    20,.335149853,3,.009,age,travel));
  EXPECT_DOUBLE_EQ(age,100);
  EXPECT_NEAR(travel,.344149853,1e-12);  // No extra .030 on review.
}

TEST(FrozenCheckpoint, RepeatedRemainingReviewDoesNotReplenishOrChargeItsPlan)
{
  double age=100,travel=.1;
  for (int i=0;i<100;++i) {
    ASSERT_TRUE(cp::ReconcileReviewedRemainingBudget(true,100,travel,20,.08,3,.04,age,travel));
    EXPECT_DOUBLE_EQ(age,100);EXPECT_NEAR(travel,.12,1e-12);
  }
  // The old remaining margin can be consumed, not multiplied by restarts.
  ASSERT_TRUE(cp::ReconcileReviewedRemainingBudget(true,100,travel,20,.10,3,.01,age,travel));
  EXPECT_NEAR(travel,.12,1e-12);
}

TEST(FrozenCheckpoint, RemainingReviewStillRejectsExpiredSourceAndInvalidAccounting)
{
  double age=1000,travel=.7;
  for (int kind=0;kind<5;++kind) {
    EXPECT_FALSE(cp::ReconcileReviewedRemainingBudget(kind!=0,100,.1,
      kind==1 ? 101 : 20,kind==2 ? -.1 : .09,kind==3 ? NAN : 3,
      kind==4 ? NAN : .02,age,travel));
    EXPECT_DOUBLE_EQ(age,1000);EXPECT_DOUBLE_EQ(travel,.7);
  }
}

TEST(FrozenCheckpoint, RemainingReviewRetainsPossiblyIssuedTravelEvenBeyondSavedEstimate)
{
  double age=100,travel=.1;
  ASSERT_TRUE(cp::ReconcileReviewedRemainingBudget(true,100,.1,20,.14,3,.02,age,travel));
  EXPECT_NEAR(travel,.16,1e-12);EXPECT_DOUBLE_EQ(age,100);
}

TEST(FrozenCheckpoint, RemainingTailPreservesActualLevelAttitudeAndOriginalCenter)
{
  namespace gg=brain_robot_pick_place::grasp_geometry;
  const gg::Point center{.21,-.01,.02},anchor{0,0,.1358};
  const gg::DirectedPose current{{.21,-.01,.1618},{1,0,0,0}};
  gg::DirectedApproach tail;
  ASSERT_TRUE(cp::LevelRemainingTail(current,center,anchor,.024,.008,.02,tail));
  ASSERT_EQ(tail.pregrasp.size(),1u);ASSERT_EQ(tail.descent.size(),1u);
  EXPECT_EQ(tail.descent.back().orientation,current.orientation);
  const auto final_tip=gg::ReferencePoint(tail.descent.back(),anchor);
  for(std::size_t i=0;i<3;++i) {EXPECT_NEAR(final_tip[i],center[i],1e-12);}
  EXPECT_LT(tail.pregrasp.back().origin[2],current.origin[2]);
  auto bad=current;bad.orientation={0,0,0,1};
  EXPECT_FALSE(cp::LevelRemainingTail(bad,center,anchor,.024,.008,.02,tail));
  bad=current;bad.origin[0]+=.03;
  EXPECT_FALSE(cp::LevelRemainingTail(bad,center,anchor,.024,.008,.02,tail));
  bad=current;bad.origin[2]+=.08;
  EXPECT_FALSE(cp::LevelRemainingTail(bad,center,anchor,.024,.008,.02,tail));
  bad=current;bad.orientation=gg::RotateOrientationAboutAxis(current.orientation,{1,0,0},.1);
  EXPECT_FALSE(cp::LevelRemainingTail(bad,center,anchor,.024,.008,.02,tail));
}

TEST_F(FrozenCheckpointFiles, PermitBindsSessionPathVetoAndFreshMonotonicIssuance)
{
  const std::string input=directory+"/model",veto=directory+"/veto";
  const int64_t issued=100000000000LL;
  {std::ofstream out(path);out<<"PIPER_FROZEN_RESUME_PERMIT_V1\nsame_supervisor\n"<<input<<'\n'<<veto<<'\n'<<issued<<'\n';}
  ASSERT_EQ(::chmod(path.c_str(),0600),0);
  EXPECT_TRUE(cp::Permit(path,"same_supervisor",input,veto,issued+1));
  EXPECT_FALSE(cp::Permit(path,"other_supervisor",input,veto,issued+1));
  EXPECT_FALSE(cp::Permit(path,"same_supervisor",directory+"/other_model",veto,issued+1));
  EXPECT_FALSE(cp::Permit(path,"same_supervisor",input,veto,issued-1));
  EXPECT_FALSE(cp::Permit(path,"same_supervisor",input,veto,issued+30000000001LL));
  {std::ofstream out(veto);out<<"EXTERNAL_STOP";}
  EXPECT_FALSE(cp::Permit(path,"same_supervisor",input,veto,issued+1));
  ASSERT_EQ(::unlink(veto.c_str()),0);
  {std::ofstream out(path,std::ios::app);out<<"EXTRA\n";}
  EXPECT_FALSE(cp::Permit(path,"same_supervisor",input,veto,issued+1));
}

TEST_F(FrozenCheckpointFiles, AtomicFileRoundtripHasPrivateOwnerAndNoPendingFiles)
{
  const auto m=Example();ASSERT_TRUE(cp::Save(path,m));struct stat st{};
  ASSERT_EQ(::lstat(path.c_str(),&st),0);EXPECT_TRUE(cp::PrivateFile(st));
  cp::Model restored;ASSERT_TRUE(cp::Load(path,m.session,m.geometry_sha256,restored));
  EXPECT_EQ(cp::Encode(m),cp::Encode(restored));
  auto next=m;next.camera_travel+=.01;ASSERT_TRUE(cp::Save(path,next));
  ASSERT_TRUE(cp::Load(path,m.session,m.geometry_sha256,restored));
  EXPECT_DOUBLE_EQ(restored.camera_travel,next.camera_travel);
  EXPECT_EQ(std::distance(std::filesystem::directory_iterator(directory),std::filesystem::directory_iterator{}),1);
}

TEST_F(FrozenCheckpointFiles, SymlinksHardlinksPublicFilesAndFifosAreRefused)
{
  auto m=Example();ASSERT_TRUE(cp::Save(path,m));cp::Model restored;
  std::string link=directory+"/link";ASSERT_EQ(::symlink(path.c_str(),link.c_str()),0);
  EXPECT_FALSE(cp::Load(link,m.session,m.geometry_sha256,restored));EXPECT_FALSE(cp::Save(link,m));
  std::string hard=directory+"/hard";ASSERT_EQ(::link(path.c_str(),hard.c_str()),0);
  EXPECT_FALSE(cp::Load(path,m.session,m.geometry_sha256,restored));EXPECT_FALSE(cp::Save(path,m));
  ASSERT_EQ(::unlink(hard.c_str()),0);ASSERT_EQ(::chmod(path.c_str(),0644),0);
  EXPECT_FALSE(cp::Load(path,m.session,m.geometry_sha256,restored));EXPECT_FALSE(cp::Save(path,m));
  auto fifo=directory+"/fifo";ASSERT_EQ(::mkfifo(fifo.c_str(),0600),0);
  EXPECT_FALSE(cp::Load(fifo,m.session,m.geometry_sha256,restored));EXPECT_FALSE(cp::Save(fifo,m));
}

TEST_F(FrozenCheckpointFiles, MissingOrOversizedFilesDoNotBecomeEmptyModels)
{
  const auto m=Example();cp::Model output=m;
  EXPECT_FALSE(cp::Load(path,m.session,m.geometry_sha256,output));
  {std::ofstream stream(path);stream<<std::string(32769,'X');}
  ASSERT_EQ(::chmod(path.c_str(),0600),0);
  EXPECT_FALSE(cp::Load(path,m.session,m.geometry_sha256,output));
  EXPECT_EQ(cp::Encode(output),cp::Encode(m));
}
