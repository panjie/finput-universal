#pragma once
#include "engine.hpp"
#include <optional>
#include <sys/types.h>
namespace finput {
// A private, ordered SOCK_SEQPACKET pair. Only processes from this build share
// it.
int serve(Engine &engine, int fd);
std::string manageSocketPath(const std::string &profile);
bool requestManageWords(const std::string &profile, const std::string &lang,
                        const std::string &request, std::string &reply);
class Channel {
  int fd = -1;
  pid_t pid = -1;
  bool start(const char *popup = nullptr);
  void closeWorker();

public:
  Channel() = default;
  Channel(const Channel &) = delete;
  Channel &operator=(const Channel &) = delete;
  ~Channel();
  int openPopup(const char *path) { return start(path) ? fd : -1; }
  void closePopup() { closeWorker(); }
  std::optional<Result> request(Request req);
};
} // namespace finput
