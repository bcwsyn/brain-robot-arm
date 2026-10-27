#pragma once

#include <cerrno>
#include <cstdlib>
#include <fcntl.h>
#include <string>
#include <sys/stat.h>
#include <unistd.h>

namespace brain_robot_pick_place
{
// Persist BEFORE crossing a grasp phase boundary. This journal is not a saved
// trajectory or permission to replay one. A close boundary permanently vetoes
// automatic retry for this attempt, even if the process subsequently dies.
inline bool AppendRuntimeRecoveryEvent(const std::string & event)
{
  const char * path = std::getenv("BRAIN_ROBOT_RECOVERY_JOURNAL");
  if (!path || !*path) {return true;}  // Ordinary standalone launches unchanged.
  if (event.find_first_of("\r\n") != std::string::npos) {return false;}
  const int fd = ::open(path, O_WRONLY | O_APPEND | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
  if (fd < 0) {return false;}
  struct stat metadata {};
  bool ok = ::fstat(fd, &metadata) == 0 && S_ISREG(metadata.st_mode) &&
    metadata.st_uid == ::geteuid();
  const std::string record = event + "\n";
  std::size_t offset = 0;
  while (ok && offset < record.size()) {
    const auto written = ::write(fd, record.data() + offset, record.size() - offset);
    if (written < 0 && errno == EINTR) {continue;}
    if (written <= 0) {ok = false; break;}
    offset += static_cast<std::size_t>(written);
  }
  ok = ok && ::fsync(fd) == 0;
  return ::close(fd) == 0 && ok;
}
}  // namespace brain_robot_pick_place
