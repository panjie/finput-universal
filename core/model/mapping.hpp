#pragma once
#include <filesystem>
#ifdef _WIN32
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif
namespace fs = std::filesystem;

// The view retains its mapping after close. Resource updates must replace
// files atomically, never truncate an inode used by a running engine.
template <class Byte>
bool mapResource(const fs::path &path, size_t minSize, size_t maxSize,
                 const Byte *&data, size_t &length) {
  static_assert(sizeof(Byte) == 1);
#ifdef _WIN32
  HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                            OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE)
    return false;
  LARGE_INTEGER bytes{};
  HANDLE mapping = nullptr;
  if (GetFileSizeEx(file, &bytes) && bytes.QuadPart > 0 &&
      uint64_t(bytes.QuadPart) >= minSize &&
      uint64_t(bytes.QuadPart) <= maxSize)
    mapping = CreateFileMappingW(file, nullptr, PAGE_READONLY, 0, 0, nullptr);
  CloseHandle(file);
  if (!mapping)
    return false;
  auto view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
  CloseHandle(mapping);
  if (!view)
    return false;
  data = static_cast<const Byte *>(view);
  length = static_cast<size_t>(bytes.QuadPart);
#else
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
#endif
  return true;
}
template <class Byte> void unmapResource(const Byte *data, size_t size) {
#ifdef _WIN32
  UnmapViewOfFile(data);
#else
  munmap(const_cast<Byte *>(data), size);
#endif
}
