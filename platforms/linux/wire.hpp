#pragma once
#include "engine.hpp"
#include <cerrno>
#include <cstring>
#include <optional>
#include <string_view>
#include <sys/socket.h>

namespace finput {
// Packets use fixed-width words and bounded byte arrays. All text is UTF-8 C
// strings.
inline ssize_t transfer(int fd, void *buf, size_t n, bool sending,
                        int flags = 0) {
  iovec vec{buf, n};
  msghdr msg{};
  msg.msg_iov = &vec;
  msg.msg_iovlen = 1;
  ssize_t count;
  do {
    count = sending ? sendmsg(fd, &msg, MSG_NOSIGNAL | flags)
                    : recvmsg(fd, &msg, MSG_TRUNC | flags);
  } while (count < 0 && errno == EINTR);
  return count;
}
enum ResultFlag : uint32_t {
  FlagHandled = 1u << 0,
  FlagGrid = 1u << 1,
  FlagSegmented = 1u << 2,
  FlagNumeric = 1u << 3,
  FlagCtrlDigit = 1u << 4,
  FlagRawPlaceholder = 1u << 5,
  FlagJapanese = 1u << 6,
};
struct Header {
  uint32_t flags;
  int32_t cursor, selected, commitBack, gridPages, pinyinCaret;
  uint32_t hint;
  uint32_t candidateCount;
};
static_assert(sizeof(Request) == 344 && std::is_trivially_copyable_v<Request> &&
              sizeof(Header) == 32);
constexpr size_t packetLimit = 65536;
inline std::string encode(const Result &r) {
  uint32_t flags = 0;
  if (r.handled)
    flags |= FlagHandled;
  if (r.grid)
    flags |= FlagGrid;
  if (r.segmented)
    flags |= FlagSegmented;
  if (r.numeric)
    flags |= FlagNumeric;
  if (r.ctrlDigit)
    flags |= FlagCtrlDigit;
  if (r.rawPlaceholder)
    flags |= FlagRawPlaceholder;
  if (r.japanese)
    flags |= FlagJapanese;
  Header h{flags,
           r.cursor,
           r.selected,
           r.commitBack,
           r.gridPages,
           r.pinyinCaret,
           static_cast<uint32_t>(r.hint),
           static_cast<uint32_t>(r.candidates.size())};
  std::string s(reinterpret_cast<const char *>(&h), sizeof h);
  auto add = [&](const std::string &v) {
    s.append(v);
    s.push_back(0);
  };
  add(r.preedit);
  add(r.commit);
  add(r.layout);
  for (auto &v : r.candidates)
    add(v);
  for (size_t i = 0; i < r.candidates.size(); ++i)
    s.push_back(static_cast<char>(i < r.marks.size() ? r.marks[i] : 0));
  return s;
}
inline std::optional<Result> decode(std::string_view s) {
  Header h;
  if (s.size() < sizeof h || s.size() > packetLimit)
    return {};
  memcpy(&h, s.data(), sizeof h);
  s.remove_prefix(sizeof h);
  Result r;
  r.handled = (h.flags & FlagHandled) != 0;
  r.grid = (h.flags & FlagGrid) != 0;
  r.segmented = (h.flags & FlagSegmented) != 0;
  r.numeric = (h.flags & FlagNumeric) != 0;
  r.ctrlDigit = (h.flags & FlagCtrlDigit) != 0;
  r.rawPlaceholder = (h.flags & FlagRawPlaceholder) != 0;
  r.japanese = (h.flags & FlagJapanese) != 0;
  r.cursor = h.cursor;
  r.selected = h.selected;
  r.commitBack = h.commitBack;
  r.gridPages = h.gridPages;
  r.pinyinCaret = h.pinyinCaret;
  r.hint = static_cast<MenuHint>(h.hint);
  auto read = [&](std::string &v) {
    auto end = s.find('\0');
    if (end == s.npos)
      return false;
    v = s.substr(0, end);
    s.remove_prefix(end + 1);
    return true;
  };
  if (!read(r.preedit) || !read(r.commit) || !read(r.layout))
    return {};
  if (h.candidateCount > 256)
    return {};
  r.candidates.reserve(h.candidateCount);
  for (uint32_t i = 0; i < h.candidateCount; ++i)
    if (!read(r.candidates.emplace_back()))
      return {};
  if (s.size() != h.candidateCount)
    return {};
  r.marks.resize(h.candidateCount);
  for (uint32_t i = 0; i < h.candidateCount; ++i)
    r.marks[i] = static_cast<uint8_t>(s[i]);
  return r;
}
} // namespace finput
