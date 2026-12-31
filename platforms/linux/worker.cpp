#include "channel.hpp"
#include "wire.hpp"
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <poll.h>
#include <sstream>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

namespace finput {
namespace {

std::string fnv1aHex(std::string_view s) {
  uint64_t h = 14695981039346656037ULL;
  for (unsigned char c : s)
    h = (h ^ c) * 1099511628211ULL;
  char hex[17]{};
  for (int i = 15; i >= 0; --i, h >>= 4)
    hex[i] = "0123456789abcdef"[h & 15];
  return std::string(hex, 16);
}

bool readAllBounded(int fd, std::string &out, size_t maxBytes) {
  out.clear();
  char buf[4096];
  for (;;) {
    ssize_t n;
    do {
      n = ::read(fd, buf, sizeof buf);
    } while (n < 0 && errno == EINTR);
    if (n < 0)
      return false;
    if (n == 0)
      return true;
    if (out.size() + size_t(n) > maxBytes)
      return false;
    out.append(buf, size_t(n));
  }
}

bool writeAll(int fd, std::string_view data) {
  size_t pos = 0;
  while (pos < data.size()) {
    ssize_t n;
    do {
      n = ::send(fd, data.data() + pos, data.size() - pos, MSG_NOSIGNAL);
    } while (n < 0 && errno == EINTR);
    if (n <= 0)
      return false;
    pos += size_t(n);
  }
  return true;
}

void setSocketTimeout(int fd, int ms) {
  timeval tv{ms / 1000, (ms % 1000) * 1000};
  setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
  setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
}

int openManageServer(const std::string &path) {
  if (path.empty() || path.size() >= sizeof(sockaddr_un::sun_path))
    return -1;
  ::unlink(path.c_str());
  int s = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
  if (s < 0)
    return -1;
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
  mode_t oldMask = ::umask(0177);
  int rc = ::bind(s, reinterpret_cast<sockaddr *>(&addr), sizeof addr);
  ::umask(oldMask);
  if (rc != 0 || ::chmod(path.c_str(), 0600) != 0 || ::listen(s, 4) != 0) {
    ::close(s);
    ::unlink(path.c_str());
    return -1;
  }
  return s;
}

// One nonblocking management connection. A slow reader or writer must never
// stall the keyboard socket. Each turn handles at most one bounded page.
struct ManageClient {
  int fd = -1;
  std::string input, output;
  size_t sent = 0;
  using Clock = std::chrono::steady_clock;
  Clock::time_point deadline;

  ~ManageClient() { reset(); }
  void reset() {
    if (fd >= 0) ::close(fd);
    fd = -1;
    input.clear();
    output.clear();
    sent = 0;
  }
  void acceptOne(int server) {
    fd = ::accept4(server, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK);
    if (fd < 0) return;
    ucred cred{};
    socklen_t len = sizeof cred;
    if (getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0 ||
        cred.uid != ::getuid())
      return reset();
    deadline = Clock::now() + std::chrono::milliseconds(500);
  }
  void step(Engine &engine) {
    if (!output.empty()) {
      auto n = ::send(fd, output.data() + sent, output.size() - sent, MSG_NOSIGNAL);
      if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
      if (n <= 0 || (sent += size_t(n)) == output.size()) reset();
      return;
    }
    char buf[8192];
    auto n = ::read(fd, buf, sizeof buf);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return;
    if (n < 0 || input.size() + size_t(n) > 128 * 1024) return reset();
    if (n > 0) {
      input.append(buf, size_t(n));
      return;
    }
    output = "err\n";
    if (!input.starts_with("zh\n") && !input.starts_with("ja\n")) return;
    auto req = input.substr(3);
    if (!req.starts_with("list\t") && !req.starts_with("delete")) return;
    try {
      auto result = engine.manageWords(input[0] == 'z' ? Language::Chinese
                                                       : Language::Japanese, req);
      output = "ok " + std::to_string(result.size()) + "\n" + result;
    } catch (const std::runtime_error &e) {
      output += e.what();
    }
    deadline = Clock::now() + std::chrono::milliseconds(500);
  }
};

} // namespace

std::string manageSocketPath(const std::string &profile) {
  const char *runtime = std::getenv("XDG_RUNTIME_DIR");
  std::string dir = (runtime && *runtime) ? std::string(runtime) : "/tmp";
  return dir + "/finput-manage-" + std::to_string(::getuid()) + "-" +
         fnv1aHex(profile) + ".sock";
}

bool requestManageWords(const std::string &profile, const std::string &lang,
                        const std::string &request, std::string &reply) {
  std::string path = manageSocketPath(profile);
  if (path.size() >= sizeof(sockaddr_un::sun_path))
    return false;
  int s = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
  if (s < 0)
    return false;
  setSocketTimeout(s, 1500);
  sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  std::memcpy(addr.sun_path, path.c_str(), path.size() + 1);
  if (::connect(s, reinterpret_cast<sockaddr *>(&addr), sizeof addr) != 0) {
    ::close(s);
    return false;
  }
  std::string payload = lang + "\n" + request;
  bool ok = writeAll(s, payload);
  ::shutdown(s, SHUT_WR);
  std::string resp;
  ok = ok && readAllBounded(s, resp, 16 * 1024 * 1024);
  ::close(s);
  const auto nl = resp.find('\n');
  if (!ok || nl == std::string::npos ||
      resp.substr(0, nl) != "ok " + std::to_string(resp.size() - nl - 1))
    throw std::runtime_error("Word management failed or response incomplete");
  reply = resp.substr(nl + 1);
  return true;
}

int serve(Engine &engine, int fd) {
  const std::string sockPath = manageSocketPath(engine.profileDir());
  int listenFd = openManageServer(sockPath);
  struct SockGuard {
    int fd;
    std::string path;
    ~SockGuard() {
      if (fd >= 0) {
        ::close(fd);
        ::unlink(path.c_str());
      }
    }
  } guard{listenFd, sockPath};

  ManageClient client;
  for (;;) {
    int timeout = -1;
    if (client.fd >= 0) {
      auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
          client.deadline - ManageClient::Clock::now()).count();
      if (remaining <= 0) client.reset();
      else timeout = int(remaining);
    }
    pollfd fds[]{{fd, POLLIN, 0}, {client.fd < 0 ? listenFd : -1, POLLIN, 0},
                 {client.fd, short(client.output.empty() ? POLLIN : POLLOUT), 0}};
    int ready = ::poll(fds, 3, timeout);
    if (ready < 0 && errno == EINTR) continue;
    if (ready < 0) return 1;
    if (fds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
      Request req{};
      auto n = transfer(fd, &req, sizeof req, false);
      if (n == 0)
        return 0;
      if (n != sizeof req)
        return 1;
      auto response = encode(engine.process(req));
      if (response.size() > packetLimit ||
          transfer(fd, response.data(), response.size(), true) !=
              ssize_t(response.size()))
        return 1;
      continue;
    }
    if (fds[1].revents & POLLIN)
      client.acceptOne(listenFd);
    else if (fds[2].revents)
      client.step(engine);
  }
}
} // namespace finput
