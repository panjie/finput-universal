#pragma once
#include "common.hpp"
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <vector>

// Compact binary container ("FPTK" v1) for the active theme + effect bundle.
// Written by Finput.Settings.exe to profile/active_theme.fpack, read directly
// by desktop TIP / FinputEngine and transferred in base64 chunks over Operation::UiTheme
// to AppContainer TIPs.
namespace finputTheme {

constexpr uint32_t kPackMagic = 0x4B545046u; // "FPTK" little-endian
constexpr uint32_t kPackVersion = 1u;
constexpr size_t kMaxPackBytes = 1024u * 1024u;     // 1 MB total pack limit
constexpr size_t kMaxAssetBytes = 128u * 1024u;     // 128 KB per asset
constexpr uint32_t kMaxPackEntries = 256u;
constexpr size_t kUiThemeChunkBinaryBytes = 36u * 1024u; // ~48 KB base64 per pipe reply

enum class EntryKind : uint32_t {
  MetaKV = 1,
  SurfaceShader = 2,
  ThemeOverlayLua = 3,
  EffectOverlayLua = 4,
  ThemeAsset = 5,
  EffectAsset = 6,
  HourColorPack = 7,
  HourEffectPack = 8,
};

struct ThemePack {
  bool valid = false;
  uint64_t stamp = 0; // FNV-1a content hash for change detection
  std::map<std::string, std::string> meta;
  std::string surfaceShader;
  std::string themeOverlayLua;
  std::string effectOverlayLua;
  std::map<std::string, std::vector<uint8_t>> themeAssets;
  std::map<std::string, std::vector<uint8_t>> effectAssets;
  std::map<int, std::vector<uint8_t>> hourColorPacks;
  std::map<int, std::vector<uint8_t>> hourEffectPacks;

  std::string getMeta(const std::string &key, const std::string &fallback = {}) const {
    auto it = meta.find(key);
    return it == meta.end() ? fallback : it->second;
  }

  float getFloat(const std::string &key, float fallback) const {
    auto it = meta.find(key);
    if (it == meta.end() || it->second.empty())
      return fallback;
    char *end = nullptr;
    float v = std::strtof(it->second.c_str(), &end);
    return (end && end != it->second.c_str() && std::isfinite(v)) ? v : fallback;
  }

  int getInt(const std::string &key, int fallback) const {
    auto it = meta.find(key);
    if (it == meta.end() || it->second.empty())
      return fallback;
    char *end = nullptr;
    long v = std::strtol(it->second.c_str(), &end, 10);
    return (end && end != it->second.c_str()) ? static_cast<int>(v) : fallback;
  }

  bool getBool(const std::string &key, bool fallback = false) const {
    auto it = meta.find(key);
    if (it == meta.end() || it->second.empty())
      return fallback;
    const auto &s = it->second;
    if (s == "1" || s == "true" || s == "True") return true;
    if (s == "0" || s == "false" || s == "False") return false;
    return fallback;
  }

  bool hasSurfaceShader() const { return !surfaceShader.empty(); }
  bool hasThemeOverlay() const { return !themeOverlayLua.empty(); }
  bool hasEffectOverlay() const { return !effectOverlayLua.empty(); }
  bool hasAnyOverlay() const { return hasThemeOverlay() || hasEffectOverlay(); }
};

inline uint64_t fnv1a64(const uint8_t *data, size_t len) {
  uint64_t h = 14695981039346656037ULL;
  for (size_t i = 0; i < len; ++i) {
    h ^= static_cast<uint64_t>(data[i]);
    h *= 1099511628211ULL;
  }
  return h;
}

inline ThemePack parseThemePack(const uint8_t *bytes, size_t len, int depth = 0) {
  ThemePack pack;
  if (!bytes || len < 16 || len > kMaxPackBytes || depth > 2)
    return pack;
  auto readU32 = [&](size_t off) -> uint32_t {
    uint32_t v = 0;
    memcpy(&v, bytes + off, sizeof(v));
    return v;
  };
  const uint32_t magic = readU32(0);
  const uint32_t version = readU32(4);
  const uint32_t entryCount = readU32(12);
  if (magic != kPackMagic || version != kPackVersion || entryCount > kMaxPackEntries)
    return pack;

  size_t pos = 16;
  for (uint32_t i = 0; i < entryCount; ++i) {
    if (pos + 12 > len)
      return ThemePack{};
    const uint32_t kind = readU32(pos);
    const uint32_t nameLen = readU32(pos + 4);
    const uint32_t dataLen = readU32(pos + 8);
    pos += 12;
    if (nameLen > 256 || dataLen > kMaxPackBytes || pos + nameLen + dataLen > len)
      return ThemePack{};
    std::string name(reinterpret_cast<const char *>(bytes + pos), nameLen);
    pos += nameLen;
    const uint8_t *data = bytes + pos;
    pos += dataLen;

    switch (static_cast<EntryKind>(kind)) {
    case EntryKind::MetaKV:
      pack.meta[std::move(name)] = std::string(reinterpret_cast<const char *>(data), dataLen);
      break;
    case EntryKind::SurfaceShader:
      if (dataLen <= kMaxAssetBytes)
        pack.surfaceShader.assign(reinterpret_cast<const char *>(data), dataLen);
      break;
    case EntryKind::ThemeOverlayLua:
      if (dataLen <= kMaxAssetBytes)
        pack.themeOverlayLua.assign(reinterpret_cast<const char *>(data), dataLen);
      break;
    case EntryKind::EffectOverlayLua:
      if (dataLen <= kMaxAssetBytes)
        pack.effectOverlayLua.assign(reinterpret_cast<const char *>(data), dataLen);
      break;
    case EntryKind::ThemeAsset:
      if (dataLen <= kMaxAssetBytes && !name.empty())
        pack.themeAssets[std::move(name)].assign(data, data + dataLen);
      break;
    case EntryKind::EffectAsset:
      if (dataLen <= kMaxAssetBytes && !name.empty())
        pack.effectAssets[std::move(name)].assign(data, data + dataLen);
      break;
    case EntryKind::HourColorPack: {
      char *end = nullptr;
      long idx = std::strtol(name.c_str(), &end, 10);
      if (end && end != name.c_str() && idx >= 0 && idx < 128)
        pack.hourColorPacks[static_cast<int>(idx)].assign(data, data + dataLen);
      break;
    }
    case EntryKind::HourEffectPack: {
      char *end = nullptr;
      long idx = std::strtol(name.c_str(), &end, 10);
      if (end && end != name.c_str() && idx >= 0 && idx < 128)
        pack.hourEffectPacks[static_cast<int>(idx)].assign(data, data + dataLen);
      break;
    }
    default:
      break;
    }
  }
  pack.stamp = fnv1a64(bytes, len);
  pack.valid = true;
  return pack;
}

// Resolve hourly random rotation slots if the pack carries hourColorPacks or hourEffectPacks.
inline ThemePack resolveHourlyThemePack(const ThemePack &base, UINT hour) {
  if (!base.valid)
    return base;
  const int colorSeed = base.getInt("color_seed", 0);
  const int effectSeed = base.getInt("effect_seed", 0);
  if ((colorSeed <= 0 || base.hourColorPacks.empty()) &&
      (effectSeed <= 0 || base.hourEffectPacks.empty()))
    return base;

  ThemePack out = base;
  if (colorSeed > 0 && !base.hourColorPacks.empty()) {
    const int count = static_cast<int>(base.hourColorPacks.size());
    const int slot = hourlyIndex(static_cast<UINT>(colorSeed), hour, count);
    auto it = base.hourColorPacks.find(slot);
    if (it != base.hourColorPacks.end()) {
      ThemePack sub = parseThemePack(it->second.data(), it->second.size(), 1);
      if (sub.valid) {
        for (const auto &kv : sub.meta)
          out.meta[kv.first] = kv.second;
        out.surfaceShader = std::move(sub.surfaceShader);
        out.themeOverlayLua = std::move(sub.themeOverlayLua);
        out.themeAssets = std::move(sub.themeAssets);
        out.stamp ^= sub.stamp * 0x9e3779b97f4a7c15ULL;
      }
    }
  }
  if (effectSeed > 0 && !base.hourEffectPacks.empty()) {
    const int count = static_cast<int>(base.hourEffectPacks.size());
    const int slot = hourlyIndex(static_cast<UINT>(effectSeed), hour, count);
    auto it = base.hourEffectPacks.find(slot);
    if (it != base.hourEffectPacks.end()) {
      ThemePack sub = parseThemePack(it->second.data(), it->second.size(), 1);
      if (sub.valid) {
        for (const auto &kv : sub.meta)
          out.meta[kv.first] = kv.second;
        out.effectOverlayLua = std::move(sub.effectOverlayLua);
        out.effectAssets = std::move(sub.effectAssets);
        out.stamp ^= sub.stamp * 0xbf58476d1ce4e5b9ULL;
      }
    }
  }
  return out;
}

inline std::vector<uint8_t> readThemePackBytes(const fs::path &path) {
  std::vector<uint8_t> raw;
  HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (file == INVALID_HANDLE_VALUE)
    return raw;
  LARGE_INTEGER size{};
  if (GetFileSizeEx(file, &size) && size.QuadPart > 0 &&
      static_cast<size_t>(size.QuadPart) <= kMaxPackBytes) {
    raw.resize(static_cast<size_t>(size.QuadPart));
    DWORD read = 0;
    if (!ReadFile(file, raw.data(), static_cast<DWORD>(raw.size()), &read, nullptr))
      raw.clear();
    else
      raw.resize(read);
  }
  CloseHandle(file);
  return raw;
}

inline std::shared_ptr<const ThemePack> readThemePackPtr(const fs::path &path) {
  struct Cache {
    std::mutex mutex;
    fs::path path;
    bool valid = false;
    bool exists = false;
    FILETIME mtime{};
    DWORD sizeLow = 0, sizeHigh = 0;
    UINT hour = 0;
    std::shared_ptr<const ThemePack> base;
    std::shared_ptr<const ThemePack> resolved;
  };
  static Cache cache;
  WIN32_FILE_ATTRIBUTE_DATA attr{};
  const bool exists = GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attr) != FALSE;
  const UINT nowHour = appearanceHour();
  {
    std::lock_guard<std::mutex> lock(cache.mutex);
    if (cache.valid && cache.path == path && cache.exists == exists &&
        (!exists || (cache.mtime.dwLowDateTime == attr.ftLastWriteTime.dwLowDateTime &&
                     cache.mtime.dwHighDateTime == attr.ftLastWriteTime.dwHighDateTime &&
                     cache.sizeLow == attr.nFileSizeLow &&
                     cache.sizeHigh == attr.nFileSizeHigh))) {
      if (cache.base && cache.hour != nowHour) {
        cache.resolved = std::make_shared<ThemePack>(resolveHourlyThemePack(*cache.base, nowHour));
        cache.hour = nowHour;
      }
      return cache.resolved;
    }
  }
  auto base = std::make_shared<ThemePack>();
  if (exists) {
    auto bytes = readThemePackBytes(path);
    *base = parseThemePack(bytes.data(), bytes.size());
  }
  auto resolved = std::make_shared<ThemePack>(resolveHourlyThemePack(*base, nowHour));
  {
    std::lock_guard<std::mutex> lock(cache.mutex);
    cache.path = path;
    cache.exists = exists;
    if (exists) {
      cache.mtime = attr.ftLastWriteTime;
      cache.sizeLow = attr.nFileSizeLow;
      cache.sizeHigh = attr.nFileSizeHigh;
    } else {
      cache.mtime = {};
      cache.sizeLow = cache.sizeHigh = 0;
    }
    cache.hour = nowHour;
    cache.base = std::move(base);
    cache.resolved = resolved;
    cache.valid = true;
  }
  return resolved;
}

inline std::wstring base64EncodeW(const uint8_t *data, size_t len) {
  static constexpr wchar_t kTable[] =
      L"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::wstring out;
  out.reserve(((len + 2) / 3) * 4);
  for (size_t i = 0; i < len; i += 3) {
    const uint32_t b0 = data[i];
    const uint32_t b1 = (i + 1 < len) ? data[i + 1] : 0;
    const uint32_t b2 = (i + 2 < len) ? data[i + 2] : 0;
    const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;
    out.push_back(kTable[(triple >> 18) & 63]);
    out.push_back(kTable[(triple >> 12) & 63]);
    out.push_back((i + 1 < len) ? kTable[(triple >> 6) & 63] : L'=');
    out.push_back((i + 2 < len) ? kTable[triple & 63] : L'=');
  }
  return out;
}

inline bool base64DecodeW(std::wstring_view text, std::vector<uint8_t> &out) {
  auto val = [](wchar_t c) -> int {
    if (c >= L'A' && c <= L'Z') return c - L'A';
    if (c >= L'a' && c <= L'z') return c - L'a' + 26;
    if (c >= L'0' && c <= L'9') return c - L'0' + 52;
    if (c == L'+') return 62;
    if (c == L'/') return 63;
    return -1;
  };
  if (text.size() % 4 != 0)
    return false;
  out.reserve(out.size() + (text.size() / 4) * 3);
  for (size_t i = 0; i < text.size(); i += 4) {
    int a = val(text[i]), b = val(text[i + 1]);
    int c = text[i + 2] == L'=' ? -2 : val(text[i + 2]);
    int d = text[i + 3] == L'=' ? -2 : val(text[i + 3]);
    if (a < 0 || b < 0 || c == -1 || d == -1)
      return false;
    out.push_back(static_cast<uint8_t>((a << 2) | (b >> 4)));
    if (c != -2) {
      out.push_back(static_cast<uint8_t>(((b & 15) << 4) | (c >> 2)));
      if (d != -2)
        out.push_back(static_cast<uint8_t>(((c & 3) << 6) | d));
    }
  }
  return true;
}

} // namespace finputTheme
