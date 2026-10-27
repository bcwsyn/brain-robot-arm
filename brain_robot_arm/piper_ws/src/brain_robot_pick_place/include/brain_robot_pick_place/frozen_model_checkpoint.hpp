#pragma once

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <iomanip>
#include <limits>
#include <locale>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>
#include "brain_robot_pick_place/center_observation.hpp"
#include "brain_robot_pick_place/near_depth_tracking.hpp"

namespace brain_robot_pick_place::frozen_checkpoint
{
// Data transport only: this library never creates a ROS node, publisher,
// service, CAN socket or permission to move. The caller must separately prove
// journal eligibility, current feedback, exact-image TF/RGB and collision checks.
struct Model
{
  std::string session, geometry_sha256;
  center_observation::Snapshot cube;
  near_depth::Calibration calibration;
  visual_grasp::Box seed_box{}, last_box{};
  double seed_color_z{}, object_size{}, object_min_size{}, camera_travel{};
  bool reviewed_allowance_ready{false};
  double reviewed_max_age_s{}, reviewed_max_travel_m{}, reviewed_camera_travel_m{};
  std::array<double,3> checked_camera_offset{};
  std::array<double, 3> seed_camera_origin{}, last_camera_origin{};
  int width{}, height{};
  int64_t last_rgb_stamp_ns{};
  // Task intent in base_link, not an executable trajectory or measured pose.
  bool original_retreat_ready{false};
  grasp_geometry::DirectedPose original_retreat{{0,0,0},{0,0,0,1}};
  // A cached steering model is not a final grasp-center authorization.
  bool final_center_ready{true};
};

inline bool ValidRetreat(const grasp_geometry::DirectedPose & p)
{
  double squared=0;
  for(double v:p.origin) {if(!std::isfinite(v)) {return false;}}
  for(double v:p.orientation) {if(!std::isfinite(v)) {return false;}squared+=v*v;}
  return std::isfinite(squared) && std::abs(squared-1.)<=1e-6;
}

inline int64_t Stamp(const builtin_interfaces::msg::Time & t)
{
  return int64_t(t.sec)*1000000000+t.nanosec;
}

inline bool Valid(const Model & m)
{
  if(!ValidRetreat(m.original_retreat)) {return false;}
  if (m.session.empty() || m.session.size()>128 || m.geometry_sha256.size()!=64 ||
    m.session.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_-")!=std::string::npos ||
    m.geometry_sha256.find_first_not_of("0123456789abcdef")!=std::string::npos ||
    m.cube.source.header.frame_id!="base_link" || !m.cube.source.qualified ||
    m.cube.source.coverage<.5 || m.cube.source.samples<100 ||
    m.cube.source.header.stamp.nanosec>=1000000000 || m.cube.source.depth_stamp.nanosec>=1000000000 ||
    Stamp(m.cube.source.header.stamp)<=0 || Stamp(m.cube.source.depth_stamp)<=0 ||
    std::abs(Stamp(m.cube.source.header.stamp)-Stamp(m.cube.source.depth_stamp))>40000000 ||
    m.last_rgb_stamp_ns<Stamp(m.cube.source.header.stamp) ||
    !near_depth::Valid(m.calibration) || !visual_grasp::Valid(m.seed_box) ||
    !visual_grasp::Valid(m.last_box) || m.width<=1 || m.height<=1 || m.width>8192 || m.height>8192)
  {return false;}
  const auto & s=m.cube.source;
  for (double v : {m.cube.edge_m,m.seed_color_z,m.object_size,m.object_min_size,m.camera_travel,
      s.capture_reference_u,s.capture_reference_v,s.point.x,s.point.y,s.point.z,
      s.size.x,s.size.y,s.size.z,s.samples,s.coverage,s.span,s.mad_m,
      m.cube.center.x,m.cube.center.y,m.cube.center.z})
  {if (!std::isfinite(v)) {return false;}}
  if (m.cube.edge_m<.01 || m.cube.edge_m>.10 || m.seed_color_z<=.001 ||
    m.object_min_size<.01 || m.object_size<m.object_min_size || m.object_size>.25 ||
    m.camera_travel<0 || m.camera_travel>2 || s.coverage>1 || s.span<0 || s.span>1 || s.mad_m<0 ||
    s.capture_reference_u<0 || s.capture_reference_u>1 || s.capture_reference_v<0 || s.capture_reference_v>1)
  {return false;}
  for (auto origin : {m.seed_camera_origin,m.last_camera_origin}) {
    for (double v : origin) {if (!std::isfinite(v)) {return false;}}
  }
  for (auto v : {m.reviewed_max_age_s,m.reviewed_max_travel_m,m.reviewed_camera_travel_m}) {
    if (!std::isfinite(v) || v<0) {return false;}
  }
  for (double v : m.checked_camera_offset) {if (!std::isfinite(v)) {return false;}}
  if (m.reviewed_allowance_ready && (m.reviewed_max_age_s<=0 ||
    m.reviewed_max_travel_m<m.camera_travel || m.reviewed_camera_travel_m>m.reviewed_max_travel_m))
  {return false;}
  std::array<double,3> mean{};
  for (const auto & p : m.cube.corners) {
    for (double v : {p.x,p.y,p.z}) {if (!std::isfinite(v)) {return false;}}
    mean[0]+=p.x/8;mean[1]+=p.y/8;mean[2]+=p.z/8;
  }
  if (std::hypot(std::hypot(mean[0]-m.cube.center.x,mean[1]-m.cube.center.y),mean[2]-m.cube.center.z)>1e-6)
  {return false;}
  auto delta=[&](std::size_t i) {return grasp_geometry::Point{
      m.cube.corners[i].x-m.cube.corners[0].x,m.cube.corners[i].y-m.cube.corners[0].y,
      m.cube.corners[i].z-m.cube.corners[0].z};};
  const auto a=delta(1),b=delta(3),c=delta(4);
  for (auto e : {a,b,c}) {
    if (std::abs(std::sqrt(grasp_geometry::Dot(e,e))-m.cube.edge_m)>1e-6) {return false;}
  }
  if (std::abs(grasp_geometry::Dot(a,b))>1e-8 || std::abs(grasp_geometry::Dot(a,c))>1e-8 ||
    std::abs(grasp_geometry::Dot(b,c))>1e-8) {return false;}
  for (std::size_t i=0;i<8;++i) {
    auto actual=delta(i);auto face=i%4;
    for (std::size_t k=0;k<3;++k) {
      if (std::abs(actual[k]-((face==1 || face==2 ? a[k] : 0)+(face>=2 ? b[k] : 0)+(i>=4 ? c[k] : 0)))>1e-6)
      {return false;}
    }
  }
  return true;
}

// Corruption detection, NOT authentication against an owner who can also
// rewrite the checksum. File ownership/session/config binding are separate.
inline uint64_t Checksum(const std::string & value)
{
  uint64_t h=14695981039346656037ULL;
  for (unsigned char ch : value) {h=(h^ch)*1099511628211ULL;}
  return h;
}

inline std::string Encode(const Model & m)
{
  if (!Valid(m)) {throw std::invalid_argument("Invalid frozen model checkpoint");}
  std::ostringstream out;out.imbue(std::locale::classic());
  out<<std::setprecision(std::numeric_limits<double>::max_digits10);
  auto point=[&](const auto & p) {out<<p.x<<' '<<p.y<<' '<<p.z<<' ';};
  auto box=[&](const auto & b) {out<<b.left<<' '<<b.top<<' '<<b.right<<' '<<b.bottom<<' ';};
  const auto & s=m.cube.source;const auto & c=m.calibration;
  out<<"PIPER_FROZEN_MODEL_V4\n"<<std::quoted(m.session)<<' '<<std::quoted(m.geometry_sha256)<<' '
     <<std::quoted(s.header.frame_id)<<' '<<s.header.stamp.sec<<' '<<s.header.stamp.nanosec<<' '
     <<s.depth_stamp.sec<<' '<<s.depth_stamp.nanosec<<' '<<s.qualified<<' '<<s.color_center_covered<<' '
     <<s.capture_reference_present<<' '<<s.capture_reference_covered<<' '
     <<s.capture_reference_u<<' '<<s.capture_reference_v<<' ';
  point(s.point);point(s.size);
  out<<s.samples<<' '<<s.coverage<<' '<<s.span<<' '<<s.mad_m<<' '<<m.cube.edge_m<<' ';
  point(m.cube.center);for (const auto & p : m.cube.corners) {point(p);}
  out<<c.width<<' '<<c.height<<' '<<c.fx<<' '<<c.fy<<' '<<c.cx<<' '<<c.cy<<' '<<c.mirror<<' ';
  for (auto v : c.rotation) {out<<v<<' ';}for (auto v : c.translation) {out<<v<<' ';}
  for (auto v : c.distortion) {out<<v<<' ';}
  box(m.seed_box);box(m.last_box);
  out<<m.seed_color_z<<' '<<m.object_size<<' '<<m.object_min_size<<' '<<m.camera_travel<<' ';
  out<<m.reviewed_allowance_ready<<' '<<m.reviewed_max_age_s<<' '<<m.reviewed_max_travel_m<<' '<<m.reviewed_camera_travel_m<<' ';
  for (auto v : m.checked_camera_offset) {out<<v<<' ';}
  for (auto v : m.seed_camera_origin) {out<<v<<' ';}for (auto v : m.last_camera_origin) {out<<v<<' ';}
  out<<m.width<<' '<<m.height<<' '<<m.last_rgb_stamp_ns<<' '<<m.original_retreat_ready<<' ';
  for(auto v:m.original_retreat.origin) {out<<v<<' ';}
  for(auto v:m.original_retreat.orientation) {out<<v<<' ';}
  out<<m.final_center_ready<<' ';
  out<<'\n';
  auto payload=out.str();out<<std::hex<<Checksum(payload)<<'\n';return out.str();
}

inline bool Decode(const std::string & bytes, const std::string & session,
  const std::string & geometry_sha256, Model & destination)
{
  if (bytes.size()>32768 || bytes.empty() || bytes.back()!='\n') {return false;}
  const auto end=bytes.rfind('\n',bytes.size()-2);
  if (end==std::string::npos) {return false;}
  const auto payload=bytes.substr(0,end+1);
  std::istringstream check(bytes.substr(end+1));check.imbue(std::locale::classic());
  uint64_t expected=0;check>>std::hex>>expected;check>>std::ws;
  if (!check.eof() || expected!=Checksum(payload)) {return false;}
  std::istringstream in(payload);in.imbue(std::locale::classic());
  Model m;auto & s=m.cube.source;auto & c=m.calibration;std::string version;
  auto point=[&](auto & p) {in>>p.x>>p.y>>p.z;};
  auto box=[&](auto & b) {in>>b.left>>b.top>>b.right>>b.bottom;};
  in>>version>>std::quoted(m.session)>>std::quoted(m.geometry_sha256)>>std::quoted(s.header.frame_id)
    >>s.header.stamp.sec>>s.header.stamp.nanosec>>s.depth_stamp.sec>>s.depth_stamp.nanosec
    >>s.qualified>>s.color_center_covered>>s.capture_reference_present>>s.capture_reference_covered
    >>s.capture_reference_u>>s.capture_reference_v;
  point(s.point);point(s.size);
  in>>s.samples>>s.coverage>>s.span>>s.mad_m>>m.cube.edge_m;
  point(m.cube.center);for (auto & p : m.cube.corners) {point(p);}
  in>>c.width>>c.height>>c.fx>>c.fy>>c.cx>>c.cy>>c.mirror;
  for (auto & v : c.rotation) {in>>v;}for (auto & v : c.translation) {in>>v;}
  for (auto & v : c.distortion) {in>>v;}
  box(m.seed_box);box(m.last_box);
  in>>m.seed_color_z>>m.object_size>>m.object_min_size>>m.camera_travel;
  in>>m.reviewed_allowance_ready>>m.reviewed_max_age_s>>m.reviewed_max_travel_m>>m.reviewed_camera_travel_m;
  for (auto & v : m.checked_camera_offset) {in>>v;}
  for (auto & v : m.seed_camera_origin) {in>>v;}for (auto & v : m.last_camera_origin) {in>>v;}
  in>>m.width>>m.height>>m.last_rgb_stamp_ns;
  if(version=="PIPER_FROZEN_MODEL_V3" || version=="PIPER_FROZEN_MODEL_V4") {
    in>>m.original_retreat_ready;
    for(auto & v:m.original_retreat.origin) {in>>v;}
    for(auto & v:m.original_retreat.orientation) {in>>v;}
  }
  // Legacy records have no explicit purpose: never invent final authority.
  m.final_center_ready=false;
  if(version=="PIPER_FROZEN_MODEL_V4") {in>>m.final_center_ready;}
  const bool parsed=bool(in);in>>std::ws;
  if (!parsed || !in.eof() || (version!="PIPER_FROZEN_MODEL_V2" && version!="PIPER_FROZEN_MODEL_V3" &&
    version!="PIPER_FROZEN_MODEL_V4") ||
    m.session!=session || m.geometry_sha256!=geometry_sha256 || !Valid(m)) {return false;}
  destination=std::move(m);return true;
}

inline bool PrivateFile(const struct stat & st)
{
  return S_ISREG(st.st_mode) && st.st_uid==::geteuid() && st.st_nlink==1 && (st.st_mode&0077)==0;
}

inline bool Save(const std::string & path, const Model & m)
{
  std::string bytes;try {bytes=Encode(m);} catch (const std::exception &) {return false;}
  struct stat existing{};
  if (::lstat(path.c_str(),&existing)==0) {if (!PrivateFile(existing)) {return false;}}
  else if (errno!=ENOENT) {return false;}
  std::vector<char> temporary(path.begin(),path.end());
  const std::string suffix=".pending_XXXXXX";temporary.insert(temporary.end(),suffix.begin(),suffix.end());
  temporary.push_back('\0');const int fd=::mkstemp(temporary.data());
  if (fd<0) {return false;}
  std::size_t offset=0;bool ok=true;
  while (offset<bytes.size()) {
    auto n=::write(fd,bytes.data()+offset,bytes.size()-offset);
    if (n<0 && errno==EINTR) {continue;}if (n<=0) {ok=false;break;}offset+=n;
  }
  ok=ok && ::fsync(fd)==0;
  const bool closed=::close(fd)==0;ok=ok && closed;
  if (ok) {ok=::rename(temporary.data(),path.c_str())==0;}
  if (!ok) {::unlink(temporary.data());return false;}  // Only our exclusive new temp file.
  auto slash=path.find_last_of('/');
  const auto parent=slash==std::string::npos ? "." : path.substr(0,slash);
  const int directory=::open(parent.c_str(),O_RDONLY|O_DIRECTORY|O_CLOEXEC);
  if (directory<0) {return false;}
  ok=::fsync(directory)==0;const bool dc=::close(directory)==0;return ok && dc;
}

inline bool ReadPrivate(const std::string & path,std::string & destination)
{
  const int fd=::open(path.c_str(),O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK);
  if (fd<0) {return false;}struct stat st{};
  bool ok=::fstat(fd,&st)==0 && PrivateFile(st) && st.st_size>0 && st.st_size<=32768;
  std::string bytes;
  if (ok) {
    bytes.resize(st.st_size);std::size_t offset=0;
    while (offset<bytes.size()) {
      auto n=::read(fd,bytes.data()+offset,bytes.size()-offset);
      if (n<0 && errno==EINTR) {continue;}if (n<=0) {ok=false;break;}offset+=n;
    }
    char extra;if (::read(fd,&extra,1)!=0) {ok=false;}
  }
  const bool closed=::close(fd)==0;
  if (!ok || !closed) {return false;}
  destination=std::move(bytes);return true;
}

inline bool Load(const std::string & path, const std::string & session,
  const std::string & geometry_sha256, Model & destination)
{
  std::string bytes;return ReadPrivate(path,bytes) && Decode(bytes,session,geometry_sha256,destination);
}

// Written by the read-only recovery verifier ONLY after whole-journal CAN
// eligibility, fresh normal controller status and settled feedback pass.
// Never take the expected session/path from this file itself.
inline bool Permit(const std::string & path,const std::string & session,
  const std::string & checkpoint,const std::string & veto,int64_t now_ns)
{
  if (path.empty() || session.empty() || checkpoint.empty() || veto.empty()) {return false;}
  struct stat stopped{};
  if (::lstat(veto.c_str(),&stopped)==0 || errno!=ENOENT) {return false;}
  std::string bytes;if (!ReadPrivate(path,bytes) || bytes.empty() || bytes.back()!='\n') {return false;}
  std::istringstream in(bytes);std::string schema,s,c,v,issued_text,extra;
  if (!std::getline(in,schema) || !std::getline(in,s) || !std::getline(in,c) ||
    !std::getline(in,v) || !std::getline(in,issued_text) || std::getline(in,extra) ||
    schema!="PIPER_FROZEN_RESUME_PERMIT_V1" || s!=session || c!=checkpoint || v!=veto)
  {return false;}
  std::istringstream number(issued_text);int64_t issued=0;number>>issued;const bool parsed=bool(number);
  number>>std::ws;
  return parsed && number.eof() && issued>0 && now_ns>=issued && now_ns-issued<=30000000000LL;
}

// Intersect a newly collision/limit-reviewed remaining path with the OLD
// absolute bounds. A restart is never a new depth measurement or free travel.
inline bool IntersectBudget(bool old_ready,double old_age,double old_travel,
  double measured_age,double spent_travel,double planned_seconds,double camera_arc,
  double & new_age,double & new_travel)
{
  for (double x : {old_age,old_travel,measured_age,spent_travel,planned_seconds,camera_arc,new_age,new_travel})
  {if (!std::isfinite(x) || x<0) {return false;}}
  if (!old_ready || old_age<=0 || old_travel<=0) {return false;}
  const auto age=std::min(old_age,new_age),travel=std::min(old_travel,new_travel);
  if (measured_age+planned_seconds>age || spent_travel+camera_arc>travel) {return false;}
  new_age=age;new_travel=travel;return true;
}

// A newly FULLY reviewed remaining path may replace the old travel estimate.
// Retain spent/possibly-issued motion and the original absolute source-age
// limit. No restart or review adds another correction margin.
inline bool ReconcileReviewedRemainingBudget(bool old_ready,double old_age,double old_travel,
  double measured_age,double spent_travel,double planned_seconds,double camera_arc,
  double & new_age,double & new_travel)
{
  for (double x : {old_age,old_travel,measured_age,spent_travel,planned_seconds,camera_arc,new_age})
  {if (!std::isfinite(x) || x<0) {return false;}}
  if (!old_ready || old_age<=0 || old_travel<=0 ||
    !std::isfinite(spent_travel+camera_arc)) {return false;}
  const double age=std::min(old_age,new_age);
  if (measured_age+planned_seconds>age) {return false;}
  new_travel=std::max(old_travel,spent_travel+camera_arc);
  new_age=age;return true;
}

inline bool LevelRemainingTail(const grasp_geometry::DirectedPose & current,
  const grasp_geometry::Point & center,const grasp_geometry::Point & anchor,
  double clearance,double position_tolerance,double orientation_tolerance,
  grasp_geometry::DirectedApproach & destination)
{
  namespace gg=grasp_geometry;
  for (double x : {clearance,position_tolerance,orientation_tolerance})
  {if (!std::isfinite(x) || x<=0) {return false;}}
  for (const auto & p : {current.origin,center,anchor}) {
    for (double x : p) {if (!std::isfinite(x)) {return false;}}
  }
  try {
    const auto q=gg::UnitQuaternion(current.orientation);
    const auto tip=gg::ReferencePoint({current.origin,q},anchor);
    const auto axis=gg::Rotate(q,{0,0,1}),line=gg::Rotate(q,{0,1,0});
    // Original near-down range and original landing tolerance; no low wrist
    // turn is invented. The caller must still plan/check the COMPLETE tail.
    if (axis[2]>-std::cos(15.*std::acos(-1.)/180.)+1e-12 ||
      std::abs(line[2])>std::sin(orientation_tolerance) ||
      std::hypot(tip[0]-center[0],tip[1]-center[1])>position_tolerance ||
      tip[2]<center[2]-position_tolerance || tip[2]>center[2]+clearance+position_tolerance)
    {return false;}
    const auto offset=gg::Rotate(q,anchor);gg::DirectedPose goal,middle;
    goal.orientation=middle.orientation=q;
    for (std::size_t k=0;k<3;++k) {
      goal.origin[k]=center[k]-offset[k];middle.origin[k]=(current.origin[k]+goal.origin[k])/2;
    }
    gg::DirectedApproach out;out.pregrasp={middle};out.descent={goal};
    destination=std::move(out);return true;
  } catch (const std::exception &) {return false;}
}
}  // namespace brain_robot_pick_place::frozen_checkpoint
