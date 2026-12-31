#pragma once
#include <fcntl.h>
#include <filesystem>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
namespace fs = std::filesystem;

// The view retains its mapping after close. Resource updates must replace
// files atomically, never truncate an inode used by a running engine.
template <class Byte>
bool mapResource(const fs::path &path, size_t minSize, size_t maxSize,
                 const Byte *&data, size_t &length) {
  static_assert(sizeof(Byte) == 1);
  int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NONBLOCK);
  if (fd < 0)
    return false;
  struct stat st{};
  void *p = MAP_FAILED;
  if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 &&
      uint64_t(st.st_size) >= minSize && uint64_t(st.st_size) <= maxSize)
    p = mmap(nullptr, st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
  close(fd);
  if (p == MAP_FAILED)
    return false;
  data = static_cast<const Byte *>(p);
  length = st.st_size;
  return true;
}
template <class Byte> void unmapResource(const Byte *data, size_t size) {
  munmap(const_cast<Byte *>(data), size);
}
