#include "ThemePlugin.hpp"
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainterPath>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <zip.h>

namespace finput::ui {
namespace fs = std::filesystem;

namespace {

constexpr size_t kMaxAssetBytes = 128 * 1024;
constexpr size_t kMaxTotalAssetBytes = 512 * 1024;
constexpr size_t kMaxPackageBytes = 1024 * 1024;
constexpr int kMaxZipEntries = 64;

bool isValidHexColor(const std::string &s) {
  if (s.size() != 7 || s[0] != '#')
    return false;
  for (size_t i = 1; i < 7; ++i)
    if (!std::isxdigit(static_cast<unsigned char>(s[i])))
      return false;
  return true;
}

bool isValidOptionKey(const std::string &s) {
  if (s.empty() || s.size() > 32)
    return false;
  if (!(std::isalpha(static_cast<unsigned char>(s[0])) || s[0] == '_'))
    return false;
  for (unsigned char c : s)
    if (!(std::isalnum(c) || c == '_'))
      return false;
  return true;
}

bool safeRelativePath(const fs::path &base, const std::string &rel,
                      fs::path &out) {
  if (rel.empty() || rel.find('\0') != std::string::npos)
    return false;
  fs::path p = QString::fromStdString(rel).toStdU16String();
  if (p.has_root_path())
    return false;
  for (const auto &part : p) {
    if (part == "..")
      return false;
  }
  std::error_code ec;
  fs::path combined = fs::weakly_canonical(base / p, ec);
  fs::path canonBase = fs::weakly_canonical(base, ec);
  if (ec)
    return false;
  auto baseStr = canonBase.generic_u8string();
  auto combStr = combined.generic_u8string();
  if (combStr.size() <= baseStr.size() ||
      combStr.compare(0, baseStr.size(), baseStr) != 0 ||
      combStr[baseStr.size()] != '/')
    return false;
  out = combined;
  return true;
}

std::string readTextFile(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  if (!in)
    return {};
  std::ostringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

std::vector<uint8_t> readBinaryFile(const fs::path &p) {
  std::ifstream in(p, std::ios::binary);
  if (!in)
    return {};
  return std::vector<uint8_t>(std::istreambuf_iterator<char>(in), {});
}

std::map<std::string, std::string> readLocalizedMap(const QJsonObject &obj,
                                                    const char *key) {
  std::map<std::string, std::string> out;
  auto v = obj.value(key);
  if (v.isString()) {
    out["en"] = v.toString().toStdString();
  } else if (v.isObject()) {
    auto mo = v.toObject();
    for (auto it = mo.begin(); it != mo.end(); ++it) {
      if (it.value().isString())
        out[it.key().toStdString()] = it.value().toString().toStdString();
    }
  }
  return out;
}

std::vector<std::string> readHexArray(const QJsonObject &obj, const char *key) {
  std::vector<std::string> out;
  auto arr = obj.value(key).toArray();
  for (const auto &v : arr) {
    if (v.isString()) {
      auto s = v.toString().trimmed().toStdString();
      if (isValidHexColor(s))
        out.push_back(s);
    }
  }
  return out;
}

bool parsePaletteObject(const QJsonObject &parent, const char *key,
                        std::map<std::string, std::string> &out,
                        std::string &error) {
  if (!parent.contains(key))
    return true;
  auto val = parent.value(key);
  if (!val.isObject()) {
    error = std::string("Palette '") + key + "' must be an object.";
    return false;
  }
  auto obj = val.toObject();
  for (auto it = obj.begin(); it != obj.end(); ++it) {
    if (!it.value().isString())
      continue;
    std::string hex = it.value().toString().trimmed().toStdString();
    if (!isValidHexColor(hex)) {
      error = "Invalid hex color '" + hex + "' in palette.";
      return false;
    }
    out[it.key().toStdString()] = hex;
  }
  return true;
}

finputTheme::Vec4 hexToVec4(const QColor &c) {
  return finputTheme::Vec4(c.redF(), c.greenF(), c.blueF(), c.alphaF());
}

QColor lookupColor(const std::map<std::string, std::string> &raw,
                   const char *key, const QColor &fallback) {
  auto it = raw.find(key);
  if (it != raw.end() && isValidHexColor(it->second))
    return QColor(QString::fromStdString(it->second));
  return fallback;
}

Palette buildPaletteFromRaw(const std::map<std::string, std::string> &raw,
                            bool dark) {
  Palette p = buildPalette("Green", dark);
  p.canvas = lookupColor(raw, "canvas", p.canvas);
  p.ink = lookupColor(raw, "ink", p.ink);
  p.card = lookupColor(raw, "card", p.card);
  p.soft = lookupColor(raw, "soft", p.soft);
  p.accent = lookupColor(raw, "accent", p.accent);
  p.onAccent = lookupColor(raw, "onAccent", p.onAccent);
  p.line = lookupColor(raw, "line", p.line);
  p.tint = lookupColor(raw, "tint", p.tint);
  p.stage = lookupColor(raw, "stage", p.stage);
  p.gridDot = lookupColor(raw, "gridDot", p.gridDot);
  p.rail = lookupColor(raw, "rail", p.rail);
  p.railOn = lookupColor(raw, "railOn", p.railOn);
  p.railSoft = lookupColor(raw, "railSoft", p.railSoft);
  p.railActive = lookupColor(raw, "railActive", p.railActive);
  p.railMark = lookupColor(raw, "railMark", p.railMark);
  p.candidateEdge = lookupColor(raw, "candidateEdge", p.candidateEdge);
  p.mark = lookupColor(raw, "mark", p.mark);

  p.pillTrack = p.canvas;
  p.pillActive = p.card;
  p.pillHover = p.tint;
  p.pillActiveBorder = p.line;
  p.dark = dark;
  return p;
}

std::map<std::string, std::string> paletteToMap(const Palette &p) {
  return {
      {"canvas", p.canvas.name().toStdString()},
      {"ink", p.ink.name().toStdString()},
      {"card", p.card.name().toStdString()},
      {"soft", p.soft.name().toStdString()},
      {"accent", p.accent.name().toStdString()},
      {"onAccent", p.onAccent.name().toStdString()},
      {"line", p.line.name().toStdString()},
      {"tint", p.tint.name().toStdString()},
      {"stage", p.stage.name().toStdString()},
      {"gridDot", p.gridDot.name().toStdString()},
      {"rail", p.rail.name().toStdString()},
      {"railOn", p.railOn.name().toStdString()},
      {"railSoft", p.railSoft.name().toStdString()},
      {"railActive", p.railActive.name().toStdString()},
      {"railMark", p.railMark.name().toStdString()},
      {"candidateEdge", p.candidateEdge.name().toStdString()},
      {"mark", p.mark.name().toStdString()},
  };
}

std::map<std::string, std::vector<uint8_t>>
loadPluginAssets(const ThemePlugin &plugin) {
  std::map<std::string, std::vector<uint8_t>> out;
  for (const auto &rel : plugin.assetFiles) {
    fs::path full;
    if (safeRelativePath(plugin.directory, rel, full)) {
      auto bytes = readBinaryFile(full);
      if (!bytes.empty()) {
        out[rel] = bytes;
        // Also expose by basename under assets/ (e.g. "logo.png" and "assets/logo.png")
        auto fname = fs::path(rel).filename().string();
        if (!out.count(fname))
          out[fname] = std::move(bytes);
      }
    }
  }
  return out;
}

std::string zipFileName(const fs::path &path) {
  auto bytes = path.generic_u8string();
  return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
}

bool extractZipSafely(const fs::path &zipPath, const fs::path &destDir,
                      std::string &error) {
  int zerr = 0;
  zip_t *za = zip_open(zipFileName(zipPath).c_str(), ZIP_RDONLY, &zerr);
  if (!za) {
    error = "Cannot open theme archive as ZIP.";
    return false;
  }
  struct Guard {
    zip_t *z;
    ~Guard() { zip_close(z); }
  } guard{za};

  zip_int64_t num = zip_get_num_entries(za, 0);
  if (num <= 0 || num > kMaxZipEntries) {
    error = "Theme archive entry count out of bounds.";
    return false;
  }

  // Detect optional single top-level wrapper folder (e.g. mytheme/theme.json).
  std::string prefix;
  bool hasRootManifest = false;
  for (zip_int64_t i = 0; i < num; ++i) {
    const char *name = zip_get_name(za, i, 0);
    if (!name)
      continue;
    std::string s(name);
    if (s == "theme.json") {
      hasRootManifest = true;
      break;
    }
  }
  if (!hasRootManifest) {
    for (zip_int64_t i = 0; i < num; ++i) {
      const char *name = zip_get_name(za, i, 0);
      if (!name)
        continue;
      std::string s(name);
      auto slash = s.find('/');
      if (slash != std::string::npos && s.substr(slash + 1) == "theme.json") {
        prefix = s.substr(0, slash + 1);
        break;
      }
    }
  }

  size_t totalBytes = 0;
  std::error_code ec;
  fs::create_directories(destDir, ec);

  for (zip_int64_t i = 0; i < num; ++i) {
    zip_stat_t st{};
    if (zip_stat_index(za, i, 0, &st) != 0 || !st.name)
      continue;
    std::string entry(st.name);
    if (!prefix.empty()) {
      if (entry.rfind(prefix, 0) != 0)
        continue;
      entry.erase(0, prefix.size());
    }
    if (entry.empty() || entry.back() == '/')
      continue;
    if (entry[0] == '/' || entry.find("..") != std::string::npos ||
        entry.find('\\') != std::string::npos) {
      error = "Unsafe path inside theme archive: " + entry;
      return false;
    }
    if (st.size > kMaxAssetBytes || totalBytes + st.size > kMaxPackageBytes) {
      error = "Theme archive exceeds size limit (1 MB).";
      return false;
    }
    fs::path outPath;
    if (!safeRelativePath(destDir, entry, outPath)) {
      error = "Invalid entry path: " + entry;
      return false;
    }
    fs::create_directories(outPath.parent_path(), ec);
    zip_file_t *zf = zip_fopen_index(za, i, 0);
    if (!zf) {
      error = "Failed reading archive entry: " + entry;
      return false;
    }
    std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
    char buf[8192];
    zip_int64_t n = 0;
    size_t written = 0;
    while ((n = zip_fread(zf, buf, sizeof buf)) > 0) {
      written += size_t(n);
      totalBytes += size_t(n);
      if (written > kMaxAssetBytes || totalBytes > kMaxPackageBytes) {
        zip_fclose(zf);
        error = "Theme archive decompressed size exceeds limit.";
        return false;
      }
      out.write(buf, n);
    }
    zip_fclose(zf);
    if (!out) {
      error = "Failed writing extracted file: " + entry;
      return false;
    }
  }
  return true;
}

bool copyDirSafely(const fs::path &src, const fs::path &dst,
                   std::string &error) {
  std::error_code ec;
  fs::create_directories(dst, ec);
  size_t totalBytes = 0;
  int count = 0;
  for (const auto &it : fs::recursive_directory_iterator(src, ec)) {
    if (ec) {
      error = ec.message();
      return false;
    }
    if (it.is_symlink()) {
      error = "Symlinks are not allowed inside theme plugins.";
      return false;
    }
    if (!it.is_regular_file())
      continue;
    if (++count > kMaxZipEntries) {
      error = "Too many files in theme directory.";
      return false;
    }
    auto sz = it.file_size(ec);
    if (sz > kMaxAssetBytes || totalBytes + sz > kMaxPackageBytes) {
      error = "Theme directory exceeds 1 MB limit.";
      return false;
    }
    totalBytes += sz;
    auto rel = fs::relative(it.path(), src, ec);
    fs::path target;
    if (!safeRelativePath(dst, zipFileName(rel), target)) {
      error = "Invalid relative path in theme directory.";
      return false;
    }
    fs::create_directories(target.parent_path(), ec);
    fs::copy_file(it.path(), target, fs::copy_options::overwrite_existing, ec);
    if (ec) {
      error = ec.message();
      return false;
    }
  }
  return true;
}

} // namespace

QString pickLocalized(const std::map<std::string, std::string> &m, bool ja,
                      const QString &fallback) {
  const char *order[3] = {ja ? "ja" : "zh", "en", ja ? "zh" : "ja"};
  for (const char *k : order) {
    auto it = m.find(k);
    if (it != m.end() && !it->second.empty())
      return QString::fromStdString(it->second);
  }
  if (!m.empty())
    return QString::fromStdString(m.begin()->second);
  return fallback;
}

QString ThemeOptionDef::localizedLabel(bool ja) const {
  return pickLocalized(label, ja, QString::fromStdString(key));
}

std::string ThemeOptionDef::nextValue(const std::string &current) const {
  if (type == "bool") {
    bool on = (current == "1" || current == "true" || current == "True");
    return on ? "0" : "1";
  }
  if (type == "select" && !choices.empty()) {
    for (size_t i = 0; i < choices.size(); ++i) {
      if (choices[i].value == current)
        return choices[(i + 1) % choices.size()].value;
    }
    return choices[0].value;
  }
  return current;
}

QString ThemePlugin::localizedName(bool ja) const {
  return pickLocalized(names, ja, QString::fromStdString(id));
}

QString ThemePlugin::localizedDescription(bool ja) const {
  return pickLocalized(descriptions, ja, {});
}

std::vector<QColor> ThemePlugin::swatchColors(bool dark) const {
  const auto &primary = dark ? swatchDark : swatchLight;
  const auto &fallback = dark ? swatchLight : swatchDark;
  const auto &src = primary.empty() ? fallback : primary;
  std::vector<QColor> out;
  for (const auto &hex : src) {
    if (isValidHexColor(hex))
      out.emplace_back(QString::fromStdString(hex));
  }
  if (out.empty()) {
    auto pal = resolvePalette(dark, nullptr);
    out.push_back(pal.accent);
  }
  return out;
}

QColor ThemePlugin::swatchColor(bool dark) const {
  auto cols = swatchColors(dark);
  return cols.back();
}

const ThemeOptionDef *ThemePlugin::gestureOption(bool right) const {
  const char *want = right ? "right" : "left";
  for (const auto &o : options)
    if (o.doubleClick == want)
      return &o;
  return nullptr;
}

std::string ThemePlugin::optionValue(
    const std::string &key,
    const std::map<std::string, std::string> *saved) const {
  if (saved) {
    if (auto it = saved->find(key); it != saved->end())
      return it->second;
  }
  for (const auto &o : options)
    if (o.key == key)
      return o.defaultValue;
  return {};
}

int ThemePlugin::boundSelection(
    const std::string &binding,
    const std::map<std::string, std::string> *saved) const {
  for (const auto &o : options) {
    if (o.binding == binding) {
      int idx = std::atoi(optionValue(o.key, saved).c_str());
      int maxN = binding == "variant" ? int(variants.size()) : int(shaders.size());
      if (maxN > 0)
        return std::clamp(idx, 0, maxN - 1);
    }
  }
  return 0;
}

std::map<std::string, std::string> ThemePlugin::resolvedRawPalette(
    bool dark, const std::map<std::string, std::string> *saved) const {
  auto base = dark ? darkPalette : lightPalette;
  if (!variants.empty()) {
    int idx = boundSelection("variant", saved);
    const auto &v = variants[size_t(idx)];
    const auto &vp = dark ? v.darkPalette : v.lightPalette;
    for (const auto &[k, val] : vp)
      base[k] = val;
  }
  return base;
}

Palette ThemePlugin::resolvePalette(
    bool dark, const std::map<std::string, std::string> *saved) const {
  return buildPaletteFromRaw(resolvedRawPalette(dark, saved), dark);
}

std::string ThemePlugin::resolveShaderFile(
    const std::map<std::string, std::string> *saved) const {
  if (!shaders.empty()) {
    int idx = boundSelection("shader", saved);
    return shaders[size_t(idx)].file;
  }
  return surfaceShaderFile;
}

bool ThemePlugin::overlayEnabled(
    const std::map<std::string, std::string> *saved) const {
  if (overlayScriptFile.empty())
    return false;
  if (overlayEnabledBy.empty())
    return true;
  auto v = optionValue(overlayEnabledBy, saved);
  return v == "1" || v == "true" || v == "True";
}

bool isOmarchyLinux() {
#if defined(__linux__)
  std::error_code ec;
  if (const char *omarchyPath = std::getenv("OMARCHY_PATH");
      omarchyPath && *omarchyPath && fs::is_directory(omarchyPath, ec))
    return true;
  if (fs::is_directory("/usr/share/omarchy", ec))
    return true;
  {
    std::ifstream osRelease("/etc/os-release");
    std::string line;
    while (std::getline(osRelease, line)) {
      if (line == "ID=omarchy" || line == "ID=\"omarchy\"")
        return true;
    }
  }
  const char *xdgState = std::getenv("XDG_STATE_HOME");
  const char *home = std::getenv("HOME");
  fs::path stateBase;
  if (xdgState && *xdgState)
    stateBase = xdgState;
  else if (home && *home)
    stateBase = fs::path(home) / ".local" / "state";
  if (!stateBase.empty() &&
      fs::is_regular_file(stateBase / "omarchy" / "current" / "theme" /
                              "colors.toml",
                          ec))
    return true;
#endif
  return false;
}

bool isPlatformSupported(const std::vector<std::string> &platforms,
                         bool onOmarchy) {
  if (platforms.empty())
    return true;
  for (const auto &raw : platforms) {
#if defined(_WIN32)
    if (raw == "windows")
      return true;
#elif defined(__APPLE__)
    if (raw == "macos")
      return true;
#elif defined(__linux__)
    if (raw == "linux")
      return true;
    if (raw == "omarchy" && onOmarchy)
      return true;
#endif
  }
  return false;
}

bool ThemePlugin::isSupportedOnCurrentPlatform() const {
  return isPlatformSupported(platforms, isOmarchyLinux());
}

ThemeValidationResult loadThemePluginFromDir(const fs::path &dir,
                                             bool validateScripts) {
  ThemeValidationResult res;
  std::error_code ec;
  if (!fs::is_directory(dir, ec)) {
    res.error = "Theme directory not found.";
    return res;
  }
  fs::path manifest = dir / "theme.json";
  if (!fs::is_regular_file(manifest, ec)) {
    res.error = "Missing theme.json.";
    return res;
  }
  std::string text = readTextFile(manifest);
  QJsonParseError jerr{};
  auto doc = QJsonDocument::fromJson(QByteArray::fromStdString(text), &jerr);
  if (jerr.error != QJsonParseError::NoError || !doc.isObject()) {
    res.error = "Invalid theme.json: " + jerr.errorString().toStdString();
    return res;
  }
  const QJsonObject root = doc.object();

  ThemePlugin p;
  p.directory = fs::weakly_canonical(dir, ec);
  p.apiVersion = root.value("apiVersion").toInt(1);
  if (p.apiVersion < 1 || p.apiVersion > 1) {
    res.error = "Unsupported apiVersion: " + std::to_string(p.apiVersion);
    return res;
  }
  p.id = root.value("id").toString().trimmed().toStdString();
  if (!isValidThemeId(p.id)) {
    res.error = "Invalid plugin id '" + p.id + "'.";
    return res;
  }
  p.kind = root.value("kind").toString("theme").trimmed().toLower().toStdString();
  if (p.kind != "theme" && p.kind != "effect" && p.kind != "bundle") {
    res.error = "Invalid kind '" + p.kind + "'.";
    return res;
  }
  p.version = root.value("version").toString("1.0.0").trimmed().toStdString();
  p.author = root.value("author").toString().trimmed().toStdString();
  p.order = root.value("order").toInt(1000);
  p.names = readLocalizedMap(root, "name");
  p.descriptions = readLocalizedMap(root, "description");

  if (root.value("platforms").isArray()) {
    for (const auto &pv : root.value("platforms").toArray()) {
      auto ps = pv.toString().trimmed().toLower().toStdString();
      if (!ps.empty())
        p.platforms.push_back(std::move(ps));
    }
  }

  if (root.value("swatch").isObject()) {
    auto sw = root.value("swatch").toObject();
    p.swatchLight = readHexArray(sw, "light");
    p.swatchDark = readHexArray(sw, "dark");
  }
  if (root.value("schedule").isObject()) {
    auto sc = root.value("schedule").toObject();
    p.scheduleFrom = sc.value("from").toString().trimmed().toStdString();
    p.scheduleTo = sc.value("to").toString().trimmed().toStdString();
  }
  if (root.value("chrome").isObject()) {
    auto ch = root.value("chrome").toObject();
    p.chrome.cornerRadius = std::clamp(ch.value("cornerRadius").toDouble(14.0), 0.0, 28.0);
    p.chrome.borderThickness = std::clamp(ch.value("borderThickness").toDouble(1.0), 0.0, 6.0);
    p.chrome.panelBorderThickness =
        std::clamp(ch.value("panelBorderThickness").toDouble(1.0), 0.0, 4.0);
    p.chrome.frostedPanelAlpha =
        std::clamp(ch.value("frostedPanelAlpha").toDouble(0.0), 0.0, 1.0);
    p.chrome.prompt = ch.value("prompt").toString().toStdString();
    if (p.chrome.prompt.size() > 16) {
      res.error = "chrome.prompt is too long.";
      return res;
    }
    p.chrome.lightShadow = ch.value("lightShadow").toString().toStdString();
    p.chrome.darkShadow = ch.value("darkShadow").toString().toStdString();
    p.chrome.accentSelection = ch.value("accentSelection").toBool(false);
  }

  if (root.value("palettes").isObject()) {
    auto pals = root.value("palettes").toObject();
    if (!parsePaletteObject(pals, "dark", p.darkPalette, res.error) ||
        !parsePaletteObject(pals, "light", p.lightPalette, res.error))
      return res;
  }

  if (root.value("variants").isArray()) {
    for (const auto &vval : root.value("variants").toArray()) {
      if (!vval.isObject())
        continue;
      auto vo = vval.toObject();
      ThemeVariantDef v;
      v.key = vo.value("key").toString().toStdString();
      v.label = readLocalizedMap(vo, "label");
      if (!parsePaletteObject(vo, "dark", v.darkPalette, res.error) ||
          !parsePaletteObject(vo, "light", v.lightPalette, res.error))
        return res;
      p.variants.push_back(std::move(v));
    }
  }

  if (p.isTheme()) {
    if (p.darkPalette.empty() && !p.variants.empty())
      p.darkPalette = p.variants[0].darkPalette;
    if (p.lightPalette.empty() && !p.variants.empty())
      p.lightPalette = p.variants[0].lightPalette;
    if (p.darkPalette.empty() && p.lightPalette.empty()) {
      res.error = "Theme must define palettes.dark and/or palettes.light.";
      return res;
    }
    if (p.darkPalette.empty())
      p.darkPalette = p.lightPalette;
    if (p.lightPalette.empty())
      p.lightPalette = p.darkPalette;
  }

  if (root.value("surface").isObject()) {
    auto sf = root.value("surface").toObject();
    p.surfaceShaderFile = sf.value("shader").toString().trimmed().toStdString();
    p.surfaceFps = std::clamp(sf.value("fps").toInt(30), 1, 60);
    if (!p.surfaceShaderFile.empty()) {
      fs::path full;
      if (!safeRelativePath(p.directory, p.surfaceShaderFile, full) ||
          !fs::is_regular_file(full, ec)) {
        res.error = "Surface shader not found: " + p.surfaceShaderFile;
        return res;
      }
      if (fs::file_size(full, ec) > kMaxAssetBytes) {
        res.error = "Surface shader exceeds 128 KB limit.";
        return res;
      }
    }
    if (sf.value("shaders").isArray()) {
      for (const auto &sv : sf.value("shaders").toArray()) {
        if (!sv.isObject())
          continue;
        auto so = sv.toObject();
        ThemeShaderDef sd;
        sd.key = so.value("key").toString().toStdString();
        sd.file = so.value("file").toString().trimmed().toStdString();
        sd.label = readLocalizedMap(so, "label");
        fs::path full;
        if (!safeRelativePath(p.directory, sd.file, full) ||
            !fs::is_regular_file(full, ec)) {
          res.error = "Shader file not found: " + sd.file;
          return res;
        }
        p.shaders.push_back(std::move(sd));
      }
    }
  }

  if (root.value("overlay").isObject()) {
    auto ov = root.value("overlay").toObject();
    p.overlayScriptFile = ov.value("script").toString().trimmed().toStdString();
    p.overlayFps = std::clamp(ov.value("fps").toInt(30), 1, 60);
    p.overhangHeight =
        std::clamp(ov.value("overhangHeight").toDouble(0.0), 0.0, 32.0);
    p.overlayEnabledBy = ov.value("enabledBy").toString().trimmed().toStdString();
    if (ov.value("layers").isArray()) {
      for (const auto &lv : ov.value("layers").toArray()) {
        auto ls = lv.toString().trimmed().toLower().toStdString();
        if (ls == "background" || ls == "foreground" || ls == "overhang" ||
            ls == "ambient" || ls == "window")
          p.overlayLayers.push_back(ls);
      }
    }
    if (p.overlayLayers.empty() && !p.overlayScriptFile.empty())
      p.overlayLayers.push_back("foreground");
    if (!p.overlayScriptFile.empty()) {
      fs::path full;
      if (!safeRelativePath(p.directory, p.overlayScriptFile, full) ||
          !fs::is_regular_file(full, ec)) {
        res.error = "Overlay script not found: " + p.overlayScriptFile;
        return res;
      }
      if (fs::file_size(full, ec) > kMaxAssetBytes) {
        res.error = "Overlay script exceeds 128 KB limit.";
        return res;
      }
    }
  }

  if (root.value("options").isArray()) {
    for (const auto &ov : root.value("options").toArray()) {
      if (!ov.isObject())
        continue;
      auto oo = ov.toObject();
      ThemeOptionDef opt;
      opt.key = oo.value("key").toString().trimmed().toStdString();
      if (!isValidOptionKey(opt.key))
        continue;
      opt.type = oo.value("type").toString("bool").trimmed().toLower().toStdString();
      opt.min = oo.value("min").toDouble(0.0);
      opt.max = oo.value("max").toDouble(1.0);
      opt.step = oo.value("step").toDouble(0.1);
      opt.label = readLocalizedMap(oo, "label");
      opt.doubleClick = oo.value("doubleClick").toString().trimmed().toStdString();
      opt.windowScope = oo.value("scope").toString("preview") == "window";
      auto defVal = oo.value("default");
      if (defVal.isBool())
        opt.defaultValue = defVal.toBool() ? "1" : "0";
      else if (defVal.isDouble())
        opt.defaultValue = QString::number(defVal.toDouble()).toStdString();
      else if (defVal.isString())
        opt.defaultValue = defVal.toString().toStdString();

      if (oo.value("choices").isArray()) {
        for (const auto &cv : oo.value("choices").toArray()) {
          if (!cv.isObject())
            continue;
          auto co = cv.toObject();
          ThemeOptionChoice ch;
          ch.value = co.value("value").toString().toStdString();
          ch.label = readLocalizedMap(co, "label");
          opt.choices.push_back(std::move(ch));
        }
      }

      if (opt.type == "variant" || opt.type == "shader") {
        opt.binding = opt.type;
        opt.type = "select";
        opt.choices.clear();
        size_t count =
            opt.binding == "variant" ? p.variants.size() : p.shaders.size();
        for (size_t i = 0; i < count; ++i) {
          ThemeOptionChoice ch;
          ch.value = std::to_string(i);
          ch.label = opt.binding == "variant" ? p.variants[i].label
                                              : p.shaders[i].label;
          opt.choices.push_back(std::move(ch));
        }
        if (opt.defaultValue.empty())
          opt.defaultValue = "0";
      }
      if (opt.type == "bool" && opt.defaultValue.empty())
        opt.defaultValue = "0";
      p.options.push_back(std::move(opt));
    }
  }

  fs::path assetsDir = p.directory / "assets";
  if (fs::is_directory(assetsDir, ec)) {
    size_t totalAssetBytes = 0;
    for (const auto &it : fs::recursive_directory_iterator(assetsDir, ec)) {
      if (!it.is_regular_file())
        continue;
      if (it.path().extension() != ".png")
        continue;
      auto sz = it.file_size(ec);
      if (sz > kMaxAssetBytes || totalAssetBytes + sz > kMaxTotalAssetBytes) {
        res.error = "Assets exceed size limit.";
        return res;
      }
      totalAssetBytes += sz;
      auto rel = fs::relative(it.path(), p.directory, ec).generic_string();
      p.assetFiles.push_back(std::move(rel));
    }
  }

  if (validateScripts) {
    // Compile-check every referenced .fshader
    auto checkShader = [&](const std::string &file) -> bool {
      if (file.empty())
        return true;
      fs::path full;
      if (!safeRelativePath(p.directory, file, full))
        return false;
      finputTheme::ShaderProgram prog;
      if (!prog.compile(readTextFile(full))) {
        res.error = "Shader compile error (" + file + "): " + prog.error();
        return false;
      }
      return true;
    };
    if (!checkShader(p.surfaceShaderFile))
      return res;
    for (const auto &sd : p.shaders)
      if (!checkShader(sd.file))
        return res;

    // Sandbox dry-run check overlay.lua
    if (!p.overlayScriptFile.empty()) {
      fs::path full;
      if (safeRelativePath(p.directory, p.overlayScriptFile, full)) {
        finputTheme::LuaOverlayScript lua;
        auto dk = paletteToMap(p.resolvePalette(true, nullptr));
        auto lt = paletteToMap(p.resolvePalette(false, nullptr));
        std::map<std::string, std::string> defOpts;
        for (const auto &o : p.options)
          defOpts[o.key] = o.defaultValue;
        auto assets = loadPluginAssets(p);
        if (!lua.load(readTextFile(full), p.overlayLayers, dk, lt, defOpts,
                      assets)) {
          res.error = "Overlay Lua load error: " + lua.error();
          return res;
        }
        std::vector<std::string> testLayers =
            p.overlayLayers.empty() ? std::vector<std::string>{"foreground"}
                                    : p.overlayLayers;
        for (const auto &lyr : testLayers) {
          if (!lua.validateDryRun(lyr)) {
            res.error = "Overlay Lua dry-run error (" + lyr + "): " + lua.error();
            return res;
          }
        }
      }
    }
  }

  res.valid = true;
  res.plugin = std::move(p);
  return res;
}

std::vector<ThemePlugin> loadUserThemes(const fs::path &themesDir) {
  std::vector<ThemePlugin> plugins;
  std::error_code ec;
  if (!fs::is_directory(themesDir, ec))
    return plugins;
  for (const auto &entry : fs::directory_iterator(themesDir, ec)) {
    if (!entry.is_directory())
      continue;
    auto r = loadThemePluginFromDir(entry.path(), false);
    if (r.valid && r.plugin && r.plugin->isSupportedOnCurrentPlatform())
      plugins.push_back(std::move(*r.plugin));
  }
  std::sort(plugins.begin(), plugins.end(),
            [](const ThemePlugin &a, const ThemePlugin &b) {
              if (a.order != b.order)
                return a.order < b.order;
              return a.id < b.id;
            });
  return plugins;
}

const ThemePlugin *findThemePlugin(const std::vector<ThemePlugin> &plugins,
                                   const std::string &id, bool wantTheme) {
  for (const auto &p : plugins) {
    if (p.id == id && (wantTheme ? p.isTheme() : p.isEffect()))
      return &p;
  }
  return nullptr;
}

uint64_t themesDirStamp(const fs::path &themesDir) {
  std::error_code ec;
  if (!fs::is_directory(themesDir, ec))
    return 0;
  uint64_t hash = 14695981039346656037ULL;
  auto mix = [&](uint64_t v) {
    hash = (hash ^ v) * 1099511628211ULL;
  };
  // Changes to scripts, shaders and nested assets need not touch theme.json.
  fs::recursive_directory_iterator it(themesDir, fs::directory_options::skip_permission_denied, ec);
  for (; !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
    if (it->is_symlink(ec) || !it->is_regular_file(ec))
      continue;
    for (unsigned char c : it->path().generic_string())
      mix(c);
    mix(settingsFileStamp(it->path()));
  }
  return hash;
}

bool installThemePackage(const fs::path &packageOrDir, const fs::path &themesDir,
                         std::string *installedId, std::string *error) {
  std::error_code ec;
  fs::create_directories(themesDir, ec);
  fs::path stage = themesDir / (".stage-" + std::to_string(std::rand()));
  fs::remove_all(stage, ec);
  struct StageGuard {
    fs::path p;
    ~StageGuard() {
      std::error_code e;
      fs::remove_all(p, e);
    }
  } guard{stage};

  std::string err;
  bool extracted = fs::is_directory(packageOrDir, ec)
                       ? copyDirSafely(packageOrDir, stage, err)
                       : extractZipSafely(packageOrDir, stage, err);
  if (!extracted) {
    if (error)
      *error = err;
    return false;
  }

  auto validated = loadThemePluginFromDir(stage, true);
  if (!validated.valid || !validated.plugin) {
    if (error)
      *error = validated.error;
    return false;
  }
  if (!validated.plugin->isSupportedOnCurrentPlatform()) {
    if (error)
      *error = "This theme is not supported on the current platform.";
    return false;
  }

  const std::string id = validated.plugin->id;
  fs::path dest = themesDir / id;
  fs::remove_all(dest, ec);
  fs::rename(stage, dest, ec);
  if (ec) {
    if (error)
      *error = "Failed installing theme: " + ec.message();
    return false;
  }
  if (installedId)
    *installedId = id;
  return true;
}

bool exportThemePackage(const ThemePlugin &plugin, const fs::path &outZipPath,
                        std::string *error) {
  int zerr = 0;
  zip_t *za = zip_open(zipFileName(outZipPath).c_str(), ZIP_CREATE | ZIP_TRUNCATE, &zerr);
  if (!za) {
    if (error)
      *error = "Cannot create output .finput-theme archive.";
    return false;
  }
  std::error_code ec;
  bool ok = true;
  for (const auto &it : fs::recursive_directory_iterator(plugin.directory, ec)) {
    if (!it.is_regular_file())
      continue;
    auto rel = zipFileName(fs::relative(it.path(), plugin.directory, ec));
    zip_source_t *src = zip_source_file(za, zipFileName(it.path()).c_str(), 0, 0);
    if (!src || zip_file_add(za, rel.c_str(), src, ZIP_FL_OVERWRITE | ZIP_FL_ENC_UTF_8) < 0) {
      if (src)
        zip_source_free(src);
      ok = false;
      break;
    }
  }
  if (!ok) {
    zip_discard(za);
    if (error)
      *error = "Failed writing files into .finput-theme archive.";
    return false;
  }
  if (zip_close(za) != 0) {
    if (error)
      *error = "Failed finalizing .finput-theme archive.";
    return false;
  }
  return true;
}

bool uninstallThemePlugin(const std::string &pluginId, const fs::path &themesDir,
                          std::string *error) {
  if (!isValidThemeId(pluginId)) {
    if (error)
      *error = "Invalid plugin id.";
    return false;
  }
  std::error_code ec;
  fs::path dest = themesDir / pluginId;
  if (!fs::is_directory(dest, ec)) {
    if (error)
      *error = "Theme plugin not found.";
    return false;
  }
  fs::remove_all(dest, ec);
  if (ec) {
    if (error)
      *error = ec.message();
    return false;
  }
  return true;
}

void ThemeRuntime::sync(const Settings &settings, const fs::path &themesDir,
                        bool dark, std::optional<uint64_t> knownStamp) {
  uint64_t stamp = knownStamp ? *knownStamp : themesDirStamp(themesDir);
  if (themesDir != cachedThemesDir || stamp != cachedDirStamp) {
    cachedThemesDir = themesDir;
    cachedDirStamp = stamp;
    catalog = loadUserThemes(themesDir);
    activeKey.clear();
  }

  std::ostringstream key;
  key << settings.colorScheme << '|' << settings.colorSeed << '|'
      << settings.effectId << '|' << settings.effectSeed << '|' << dark << '|'
      << stamp << '|' << settings.reduceMotion;
  for (const auto &[pid, om] : settings.themeOptions) {
    key << ';' << pid << ':';
    for (const auto &[ok, ov] : om)
      key << ok << '=' << ov << ',';
  }
  std::string nextKey = key.str();
  if (nextKey == activeKey)
    return;
  activeKey = std::move(nextKey);
  activeDark = dark;
  reduced = settings.reduceMotion;
  rebuildRuntime(settings, dark);
}

void ThemeRuntime::rebuildRuntime(const Settings &settings, bool dark) {
  activeTheme.reset();
  activeEffectPlugin.reset();
  shader.reset();
  themeOverlay.reset();
  effectOverlay.reset();
  activeThemeOpts.clear();
  activeEffectOpts.clear();
  lastSurfaceTime = -1.0;

  if (settings.colorSeed == 0) {
    if (const auto *tp = findThemePlugin(catalog, settings.colorScheme, true))
      activeTheme = *tp;
  }
  if (settings.effectSeed == 0 && !settings.effectId.empty() &&
      settings.effectId != "None") {
    if (const auto *ep = findThemePlugin(catalog, settings.effectId, false))
      activeEffectPlugin = *ep;
  }

  if (activeTheme) {
    const auto it = settings.themeOptions.find(activeTheme->id);
    const auto *saved = it != settings.themeOptions.end() ? &it->second : nullptr;
    for (const auto &o : activeTheme->options)
      activeThemeOpts[o.key] = activeTheme->optionValue(o.key, saved);
    resolvedPal = activeTheme->resolvePalette(dark, saved);

    // Compile surface shader if configured
    std::string shaderFile = activeTheme->resolveShaderFile(saved);
    if (!shaderFile.empty()) {
      fs::path full;
      if (safeRelativePath(activeTheme->directory, shaderFile, full)) {
        auto prog = std::make_unique<finputTheme::ShaderProgram>();
        if (prog->compile(readTextFile(full))) {
          std::map<std::string, float> numOpts;
          for (const auto &[k, v] : activeThemeOpts)
            numOpts[k] = std::strtof(v.c_str(), nullptr);
          prog->bindOptions(numOpts);
          shader = std::move(prog);
        }
      }
    }

    // Load theme Lua overlay if enabled
    if (!reduced && activeTheme->overlayEnabled(saved)) {
      fs::path full;
      if (safeRelativePath(activeTheme->directory,
                           activeTheme->overlayScriptFile, full)) {
        auto lua = std::make_unique<finputTheme::LuaOverlayScript>();
        auto dk = paletteToMap(activeTheme->resolvePalette(true, saved));
        auto lt = paletteToMap(activeTheme->resolvePalette(false, saved));
        if (lua->load(readTextFile(full), activeTheme->overlayLayers, dk, lt,
                      activeThemeOpts, loadPluginAssets(*activeTheme)))
          themeOverlay = std::move(lua);
      }
    }
  } else {
    QString effScheme =
        effectiveColorScheme(settings.colorScheme, settings.colorSeed);
    resolvedPal = buildPalette(effScheme, dark);
  }

  if (reduced) {
    builtInEffect = SeasonalEffect::None;
    return;
  }
  if (activeEffectPlugin) {
    builtInEffect = SeasonalEffect::None;
    const auto it = settings.themeOptions.find(activeEffectPlugin->id);
    const auto *saved =
        it != settings.themeOptions.end() ? &it->second : nullptr;
    for (const auto &o : activeEffectPlugin->options)
      activeEffectOpts[o.key] = activeEffectPlugin->optionValue(o.key, saved);
    if (activeEffectPlugin->overlayEnabled(saved)) {
      fs::path full;
      if (safeRelativePath(activeEffectPlugin->directory,
                           activeEffectPlugin->overlayScriptFile, full)) {
        auto lua = std::make_unique<finputTheme::LuaOverlayScript>();
        auto palMap = paletteToMap(resolvedPal);
        if (lua->load(readTextFile(full), activeEffectPlugin->overlayLayers,
                      palMap, palMap, activeEffectOpts,
                      loadPluginAssets(*activeEffectPlugin)))
          effectOverlay = std::move(lua);
      }
    }
  } else {
    builtInEffect =
        resolveSeasonalEffect(settings.effectId, settings.effectSeed);
  }
}

bool ThemeRuntime::hasWindowEffect() const {
  return hasLuaOverlay("window") ||
         (effectOverlay && effectOverlay->isLoaded()) ||
         builtInEffect != SeasonalEffect::None;
}

int ThemeRuntime::animationIntervalMs() const {
  // Slow surfaces have their own cache. Do not slow every overlay to
  // the refresh rate of the most expensive shader.
  int fps = builtInEffect == SeasonalEffect::None ? 0 : 30;
  if (shader && activeTheme)
    fps = std::max(fps, activeTheme->surfaceFps);
  if (themeOverlay && activeTheme)
    fps = std::max(fps, activeTheme->overlayFps);
  if (effectOverlay && activeEffectPlugin)
    fps = std::max(fps, activeEffectPlugin->overlayFps);
  return std::clamp(int(std::lround(1000.0 / std::clamp(fps, 1, 60))), 16, 1000);
}

int ThemeRuntime::windowAnimationIntervalMs() const {
  int fps = 0;
  if (themeOverlay && activeTheme && themeOverlay->isActiveForLayer("window"))
    fps = std::max(fps, activeTheme->overlayFps);
  if (effectOverlay && activeEffectPlugin && effectOverlay->isLoaded())
    fps = std::max(fps, activeEffectPlugin->overlayFps);
  if (builtInEffect != SeasonalEffect::None)
    fps = std::max(fps, 30);
  if (fps <= 0)
    fps = 30;
  return std::clamp(int(std::lround(1000.0 / std::clamp(fps, 1, 60))), 16, 200);
}

double ThemeRuntime::overhangHeight() const {
  double a = (activeTheme && themeOverlay &&
              themeOverlay->isActiveForLayer("overhang"))
                 ? activeTheme->overhangHeight
                 : 0.0;
  double b = (activeEffectPlugin && effectOverlay &&
              effectOverlay->isActiveForLayer("overhang"))
                 ? activeEffectPlugin->overhangHeight
                 : 0.0;
  return std::clamp(std::max(a, b), 0.0, 32.0);
}

bool ThemeRuntime::hasShadow(bool dark) const {
  if (!activeTheme)
    return false;
  const auto &sh = dark ? activeTheme->chrome.darkShadow
                        : activeTheme->chrome.lightShadow;
  return !sh.empty();
}

QMargins ThemeRuntime::outerMargins(bool dark) const {
  const int oh = static_cast<int>(std::ceil(overhangHeight()));
  const bool ambient = hasLuaOverlay("ambient");
  const bool shadow = hasShadow(dark);
  if (oh <= 0 && !ambient && !shadow)
    return {};
  const bool overlayMargins = ambient || oh > 0 || hasLuaOverlay();
  const int side = overlayMargins ? 12 : 10;
  const int top = std::max(overlayMargins ? 18 : 8, 8 + oh);
  const int bottom = overlayMargins ? 16 : 12;
  return QMargins(side, top, side, bottom);
}

bool ThemeRuntime::applyDoubleClick(bool right, Settings &settings) const {
  auto *plugin = themePlugin();
  if (!plugin || !plugin->gestureOption(right))
    plugin = effectPlugin();
  if (!plugin)
    return false;
  const auto *opt = plugin->gestureOption(right);
  if (!opt)
    return false;
  auto it = settings.themeOptions.find(plugin->id);
  const auto *saved = it != settings.themeOptions.end() ? &it->second : nullptr;
  std::string cur = plugin->optionValue(opt->key, saved);
  std::string next = opt->nextValue(cur);
  if (next == cur)
    return false;
  settings.themeOptions[plugin->id][opt->key] = next;
  return true;
}

bool ThemeRuntime::renderSurface(QPainter &p, const QRectF &cardRect,
                                 qreal cornerRadius, bool dark,
                                 double timeSec) {
  if (!shader || !shader->valid())
    return false;
  if (reduced)
    timeSec = 0;
  constexpr int kSurfW = 144, kSurfH = 64;
  if (shaderImage.isNull() || lastSurfaceTime < 0.0 ||
      std::abs(timeSec - lastSurfaceTime) >= 0.95 / std::clamp(activeTheme->surfaceFps, 1, 60)) {
    finputTheme::ShaderUniforms u;
    u.width = float(kSurfW);
    u.height = float(kSurfH);
    u.time = float(timeSec);
    u.dark = dark ? 1.f : 0.f;
    u.sheen = 0.72f;
    u.card = hexToVec4(resolvedPal.card);
    u.ink = hexToVec4(resolvedPal.ink);
    u.soft = hexToVec4(resolvedPal.soft);
    u.accent = hexToVec4(resolvedPal.accent);
    u.tint = hexToVec4(resolvedPal.tint);
    u.line = hexToVec4(resolvedPal.line);
    u.mark = hexToVec4(resolvedPal.mark);
    u.palette[0] = u.card;
    u.palette[1] = u.tint;
    u.palette[2] = u.accent;
    u.palette[3] = u.mark;
    u.palette[4] = u.line;
    u.palette[5] = u.soft;
    for (const auto &[k, v] : activeThemeOpts)
      u.options[k] = std::strtof(v.c_str(), nullptr);

    shaderPixels.resize(size_t(kSurfW * kSurfH));
    shader->render(shaderPixels.data(), kSurfW, kSurfH, u, nullptr);
    shaderImage = QImage(reinterpret_cast<const uchar *>(shaderPixels.data()),
                         kSurfW, kSurfH, QImage::Format_ARGB32_Premultiplied)
                      .copy();
    lastSurfaceTime = timeSec;
  }

  p.save();
  const qreal b = std::max<qreal>(1.0, chrome().borderThickness);
  QPainterPath clip;
  clip.addRoundedRect(cardRect.adjusted(b, b, -b, -b),
                      std::max<qreal>(0.0, cornerRadius - b),
                      std::max<qreal>(0.0, cornerRadius - b));
  p.setClipPath(clip);
  p.setRenderHint(QPainter::SmoothPixmapTransform);
  p.drawImage(cardRect, shaderImage);
  p.restore();
  return true;
}

void ThemeRuntime::renderOverlay(QPainter &p, const QRectF &layerRect,
                                 const QRectF &cardRectInLayer,
                                 qreal cornerRadius, const std::string &layer,
                                 bool dark, bool japaneseUi, double timeSec,
                                 bool clipToCard, float voiceRms) {
  auto runLua = [&](finputTheme::LuaOverlayScript *script,
                    const std::string &targetLayer) -> bool {
    if (!script || !script->isActiveForLayer(targetLayer))
      return false;
    finputTheme::OverlayDrawContext ctx;
    ctx.width = float(layerRect.width());
    ctx.height = float(layerRect.height());
    ctx.cardX = float(cardRectInLayer.left());
    ctx.cardY = float(cardRectInLayer.top());
    ctx.cardWidth = float(cardRectInLayer.width());
    ctx.cardHeight = float(cardRectInLayer.height());
    ctx.cornerRadius = float(cornerRadius);
    ctx.time = float(timeSec);
    ctx.dark = dark;
    ctx.layer = targetLayer;
    ctx.lang = japaneseUi ? "ja" : "zh";
    ctx.voiceRms = voiceRms;
    p.save();
    if (clipToCard) {
      const qreal b = std::max<qreal>(1.0, chrome().borderThickness);
      QPainterPath clip;
      clip.addRoundedRect(layerRect.adjusted(b, b, -b, -b),
                          std::max<qreal>(0.0, cornerRadius - b),
                          std::max<qreal>(0.0, cornerRadius - b));
      p.setClipPath(clip);
    }
    p.translate(layerRect.topLeft());
    script->draw(p, ctx);
    p.restore();
    return true;
  };

  if (themeOverlay)
    runLua(themeOverlay.get(), layer);
  if (effectOverlay) {
    if (!runLua(effectOverlay.get(), layer) && layer == "window") {
      if (!runLua(effectOverlay.get(), "background"))
        runLua(effectOverlay.get(), "foreground");
    }
  } else if (builtInEffect != SeasonalEffect::None &&
             (layer == "background" || layer == "window"))
    paintSeasonalEffect(p, layerRect, cornerRadius, builtInEffect, dark,
                        timeSec);
}

} // namespace finput::ui
