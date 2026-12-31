#include "channel.hpp"
#include "wire.hpp"
#include <cerrno>
#include <cstdlib>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace finput {
bool Channel::start(const char *popup) {
  int pair[2];
  if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair))
    return false;
  posix_spawn_file_actions_t actions;
  int err = posix_spawn_file_actions_init(&actions);
  if (!err) {
    err = posix_spawn_file_actions_adddup2(&actions, pair[1], STDIN_FILENO);
    auto overridePath = getenv("FINPUT_ENGINE");
    std::string path = popup          ? popup
                       : overridePath ? overridePath
                                      : FINPUT_ENGINE_PATH;
    char mode[] = "--worker";
    char *args[] = {path.data(), popup ? nullptr : mode, nullptr};
    if (!err)
      err = posix_spawn(&pid, path.c_str(), &actions, nullptr, args, environ);
    posix_spawn_file_actions_destroy(&actions);
  }
  close(pair[1]);
  if (err) {
    close(pair[0]);
    pid = -1;
    return false;
  }
  fd = pair[0];
  timeval timeout{1, 0};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
  return true;
}
void Channel::closeWorker() {
  if (fd < 0)
    return;
  close(fd);
  fd = -1;
  // Let Rime flush learning data on EOF. Bound waits if a worker hangs.
  for (int i = 0; i < 30; ++i) {
    auto status = waitpid(pid, nullptr, WNOHANG);
    if (status == pid || (status < 0 && errno == ECHILD))
      return;
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  kill(pid, SIGKILL);
  while (waitpid(pid, nullptr, 0) < 0 && errno == EINTR) {
  }
}
Channel::~Channel() { closeWorker(); }
std::optional<Result> Channel::request(Request req) {
  if (fd < 0 && (req.op == Op::Drop || req.op == Op::Reset))
    return Result{};
  if (fd < 0 && !start())
    return {};
  if (transfer(fd, &req, sizeof req, true) == sizeof req) {
    char buf[packetLimit];
    ssize_t n;
    n = transfer(fd, buf, sizeof buf, false);
    if (n > 0 && size_t(n) <= sizeof buf) {
      auto response = decode({buf, size_t(n)});
      if (response)
        return response;
    }
  }
  // Never replay a key after an ambiguous failure.
  closeWorker();
  return {};
}
} // namespace finput
