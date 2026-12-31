#pragma once
#include "popup.hpp"
#include <unistd.h>
namespace finput {
struct HitTarget {
  int32_t x, y, w, h;
  Action action;
  int32_t index;
};
constexpr int maxPaintTargets = 128;
struct Paint {
  Feedback feedback;
  int32_t width, height, count;
  HitTarget targets[maxPaintTargets];
};
constexpr int pixelScale = 2;
// Pixel storage travels as a separate shared memory file. Only metadata crosses
// the packet socket, even with 27 long phrases on a high-DPI screen.
inline ssize_t paintMessage(int socket, Paint &paint, int &file, bool sending) {
  alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int))]{};
  iovec iov{&paint, sizeof paint};
  msghdr msg{};
  msg.msg_iov = &iov;
  msg.msg_iovlen = 1;
  msg.msg_control = control;
  msg.msg_controllen = sizeof control;
  if (sending) {
    auto *c = CMSG_FIRSTHDR(&msg);
    c->cmsg_level = SOL_SOCKET;
    c->cmsg_type = SCM_RIGHTS;
    c->cmsg_len = CMSG_LEN(sizeof file);
    memcpy(CMSG_DATA(c), &file, sizeof file);
    return sendmsg(socket, &msg, MSG_DONTWAIT | MSG_NOSIGNAL);
  }
  auto n = recvmsg(socket, &msg, MSG_DONTWAIT | MSG_CMSG_CLOEXEC | MSG_TRUNC);
  if (n > 0) {
    auto *c = CMSG_FIRSTHDR(&msg);
    if (c && c->cmsg_level == SOL_SOCKET && c->cmsg_type == SCM_RIGHTS &&
        c->cmsg_len == CMSG_LEN(sizeof file))
      memcpy(&file, CMSG_DATA(c), sizeof file);
  }
  return n;
}
} // namespace finput
