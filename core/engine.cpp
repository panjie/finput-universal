#include "unicode.hpp"
#include "engine.hpp"
#include <algorithm>
#include <iostream>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <rime_api.h>
#include <sstream>
#include <stdexcept>
#include <string_view>
namespace finput {
namespace fs = std::filesystem;
static auto *api = rime_get_api();

namespace {

bool writeFileAtomic(const fs::path &path, const std::string &content) {
  std::error_code ec;
  if (path.has_parent_path())
    fs::create_directories(path.parent_path(), ec);
  auto tmp = path;
  tmp += ".tmp";
  {
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out)
      return false;
    out << content;
    out.flush();
    if (!out)
      return false;
  }
  fs::rename(tmp, path, ec);
  if (ec) {
    fs::remove(tmp, ec);
    return false;
  }
  return true;
}

std::string readFileText(const fs::path &path) {
  std::ifstream in(path, std::ios::binary);
  if (!in)
    return {};
  std::ostringstream buf;
  buf << in.rdbuf();
  return buf.str();
}

// Only these generated files belong to a schema transaction. Keep backups
// until the new signature is installed, including across worker termination.
static const fs::path generated[] = {
    "finput_options.yaml", "build/finput_zh.schema.yaml",
    "build/finput_ja.schema.yaml", "build/finput_zh.prism.bin",
    "build/.finput_schema.sig"};

bool recoverSchema(const fs::path &prof) {
  const auto backup = prof / ".finput-rollback";
  std::error_code ec;
  if (!fs::exists(backup / "ready", ec))
    return !ec;
  for (const auto &file : generated) {
    if (fs::exists(backup / file, ec)) {
      auto tmp = prof / file;
      tmp += ".restore";
      fs::remove(tmp, ec);
      fs::create_hard_link(backup / file, tmp, ec);
      if (ec) return false;
      fs::rename(tmp, prof / file, ec);
      if (!ec) fs::remove(tmp, ec); // rename between identical hard links
    } else if (!ec) {
      fs::remove(prof / file, ec);
    }
    if (ec) return false;
  }
  return fs::remove(backup / "ready", ec);
}

bool installSchema(const fs::path &prof, const fs::path &stage) {
  const auto backup = prof / ".finput-rollback";
  std::error_code ec;
  fs::remove_all(backup, ec);
  if (ec || !fs::create_directories(backup / "build", ec)) return false;
  for (const auto &file : generated) {
    if (fs::exists(prof / file, ec)) {
      if (!fs::is_regular_file(prof / file, ec)) return false;
      fs::create_hard_link(prof / file, backup / file, ec);
    }
    if (ec) return false;
  }
  if (!writeFileAtomic(backup / "ready", "1")) return false;
  for (const auto &file : generated) {
    if (fs::exists(stage / file, ec))
      fs::rename(stage / file, prof / file, ec);
    else if (!ec)
      fs::remove(prof / file, ec);
    if (ec) break;
  }
  if (ec || !fs::remove(backup / "ready", ec)) {
    if (!recoverSchema(prof))
      throw std::runtime_error("Cannot restore previous Finput schemas");
    return false;
  }
  fs::remove_all(backup, ec);
  return true;
}

} // namespace

void Engine::initRime(bool firstTime) {
  RIME_STRUCT(RimeTraits, t);
  t.shared_data_dir = data.c_str();
  t.user_data_dir = profile.c_str();
  t.app_name = "rime.finput";
  t.min_log_level = 2;
  t.log_dir = "";
  if (firstTime) {
    static bool setupDone = false;
    if (!setupDone) {
      api->setup(&t);
      setupDone = true;
    }
  }
  api->initialize(&t);
  if (!api->find_module("lua")) {
    api->finalize();
    throw std::runtime_error("librime-lua not available");
  }
}

Engine::Engine(std::string dir, std::string user)
    : data(std::move(dir)), profile(std::move(user)) {
  if (!fs::exists(fs::path(data) / "build/finput_ja.schema.yaml") ||
      !fs::exists(fs::path(data) / "build/finput_zh.schema.yaml"))
    throw std::runtime_error("Missing Rime schemas in " + data);
  fs::create_directories(profile);
  settingsPath = defaultSettingsPath();
  if (!recoverSchema(profile))
    throw std::runtime_error("Cannot recover interrupted Finput schema update");
  initRime(true);
  refreshSettings(true);
}

bool Engine::syncSchemaBuild() {
  const fs::path prof(profile);
  const fs::path stage = prof / ".finput-stage";
  const fs::path stageDir = stage / "build";
  std::error_code ec;
  fs::remove_all(stage, ec);
  if (ec || !fs::create_directories(stageDir, ec))
    return false;
  fs::create_directories(prof / "build", ec);
  if (ec) return false;
  if (!settingsStamp) {
    bool ok = installSchema(prof, stage);
    fs::remove_all(stage, ec);
    return ok;
  }
  if (!writeFileAtomic(stage / "finput_options.yaml", buildOptionsYaml(settings)))
    return false;
  const std::string userDir = stage.string();
  const std::string stageStr = stageDir.string();
  RIME_STRUCT(RimeTraits, t);
  t.shared_data_dir = data.c_str();
  t.user_data_dir = userDir.c_str();
  t.staging_dir = stageStr.c_str();
  t.app_name = "rime.finput";
  t.min_log_level = 3;
  t.log_dir = "";
  api->deployer_initialize(&t);

  bool ok = true;
  if (hasChineseFuzzy(settings)) {
    const fs::path tableSrc = fs::path(data) / "build" / "finput_zh.table.bin";
    if (fs::exists(tableSrc))
      fs::create_symlink(tableSrc, stageDir / "finput_zh.table.bin", ec);
    const std::string zhSchema = (fs::path(data) / "finput_zh.schema.yaml").string();
    ok = api->deploy_schema(zhSchema.c_str()) &&
         fs::exists(stageDir / "finput_zh.schema.yaml") &&
         fs::exists(stageDir / "finput_zh.prism.bin");
  } else {
    ok = api->deploy_config_file("finput_zh.schema.yaml", "schema/version") &&
         fs::exists(stageDir / "finput_zh.schema.yaml");
  }

  if (ok) {
    ok = api->deploy_config_file("finput_ja.schema.yaml", "schema/version") &&
         fs::exists(stageDir / "finput_ja.schema.yaml");
  }

  api->finalize();
  if (ok) {
    ok = writeFileAtomic(stageDir / ".finput_schema.sig",
                         schemaSettingsSignature(settings)) &&
         installSchema(prof, stage);
  }
  fs::remove_all(stage, ec);
  return ok;
}

void Engine::applySettings(uintptr_t id, Language lang) const {
  if (settingsStamp == 0)
    return;
  api->set_option(id, "finput_rerank", settings.candidateRerank);
  api->set_option(id, "finput_learning", settings.personalLearning);
  api->set_option(id, "finput_associate", settings.association);
  api->set_option(id, "finput_completion", settings.completion);
  api->set_option(id, "finput_english_mixed", settings.englishMixed);
  api->set_option(id, "finput_uppercase_conversion",
                  settings.uppercaseConversion);
  api->set_option(id, "finput_numeric", settings.numericAssociation);
  api->set_option(id, "finput_hide_emoji", !settings.emoji);
  api->set_option(id, "finput_vv_raw_mode", settings.vvRawMode);
  api->set_option(id, "finput_continuous_punctuation",
                  settings.continuousPunctuation);
  api->set_option(id, "finput_auto_pair_symbols", settings.autoPairSymbols);
  api->set_option(id, "full_shape", settings.fullShape);
  if (lang == Language::Chinese) {
    api->set_option(id, "simplification", settings.simplification);
    api->set_option(id, "finput_zh_correction", settings.chineseCorrection);
    api->set_option(id, "finput_direct_symbols", settings.chineseDirectSymbols);
  } else if (lang == Language::Japanese) {
    api->set_option(id, "finput_ja_direct_select",
                    settings.japaneseDirectSelect);
    api->set_option(id, "finput_ja_correction", settings.japaneseCorrection);
    api->set_option(id, "finput_direct_symbols",
                    settings.japaneseDirectSymbols);
    api->set_option(id, "finput_ja_fuzzy_voicing",
                    settings.japaneseFuzzyVoicing);
    api->set_option(id, "finput_ja_fuzzy_long_vowel",
                    settings.japaneseFuzzyLongVowel);
    api->set_option(id, "finput_ja_fuzzy_geminate",
                    settings.japaneseFuzzyGeminate);
    api->set_option(id, "finput_ja_fuzzy_yoon", settings.japaneseFuzzyYoon);
  }
}
void Engine::refreshSettings(bool force) {
  auto now = std::chrono::steady_clock::now();
  if (force || now - lastSettingsCheck >= std::chrono::milliseconds(250)) {
    lastSettingsCheck = now;
    auto stamp = settingsFileStamp(settingsPath);
    if (force || stamp != settingsStamp) {
      settingsStamp = stamp;
      settings = stamp ? loadSettings(settingsPath) : Settings{};
      const fs::path prof(profile);
      const auto schemaSig = stamp ? schemaSettingsSignature(settings) : "";
      schemaPending = false;
      for (const auto &file : generated) {
        const bool required = stamp &&
            (file.extension() != ".bin" || hasChineseFuzzy(settings));
        std::error_code ec;
        bool exists = fs::exists(prof / file, ec);
        if (ec || exists != required ||
            (required && (!fs::is_regular_file(prof / file, ec) ||
                          fs::file_size(prof / file, ec) == 0 || ec)))
          schemaPending = true;
      }
      if (stamp && !schemaPending && (readFileText(prof / "build/.finput_schema.sig") != schemaSig ||
                    readFileText(prof / "finput_options.yaml") != buildOptionsYaml(settings)))
        schemaPending = true;
      retryAfter = {};
      for (const auto &[_, session] : sessions)
        applySettings(session.handle, session.language);
    }
  }
  if (!schemaPending || now < retryAfter)
    return;
  // Recheck on every request, even during the stat throttle interval.
  for (const auto &[_, session] : sessions) {
    const char *input = api->get_input(session.handle);
    if (input && *input)
      return;
  }
  api->cleanup_all_sessions();
  sessions.clear();
  api->finalize();
  schemaPending = !syncSchemaBuild();
  if (schemaPending) {
    std::cerr << "Finput: schema update failed, retrying after 2 seconds\n";
    retryAfter = std::chrono::steady_clock::now() + std::chrono::seconds(2);
  }
  initRime(false);
}
Engine::~Engine() {
  api->cleanup_all_sessions();
  api->finalize();
}
static std::string display(const char *value) {
  std::string s = value ? value : "";
  std::erase(s, '\x1e');
  std::erase(s, '\x1f');
  return s;
}

namespace {
constexpr size_t kMaxStudioInputBytes = 240;
constexpr std::string_view kModelWordPrefix = "finput_model_word/";

bool rawModeActive(const char *raw) {
  if (!raw)
    return false;
  const char *open = std::strrchr(raw, '\x1e');
  if (!open)
    return false;
  const char *close = std::strrchr(raw, '\x1f');
  return !close || open > close;
}

size_t utf8CodePoints(std::string_view s) {
  size_t count = 0;
  for (unsigned char c : s)
    if ((c & 0xc0) != 0x80)
      ++count;
  return count;
}

size_t utf16Length(std::string_view s) {
  size_t units = 0;
  for (size_t i = 0; i < s.size();)
    units += nextCodePoint(s, i) > 0xffff ? 2 : 1;
  return units;
}

// The popup uses UTF-16 units while Fcitx expects a UTF-8 byte offset.
// Rime's byte position can refer to a marker replaced in the display text.
int displayCursor(std::string_view text, int caret, int rimeBytes) {
  size_t i = 0;
  while (i < text.size()) {
    size_t end = i;
    int units = nextCodePoint(text, end) > 0xffff ? 2 : 1;
    if (caret >= 0) {
      if (caret < units)
        break;
      caret -= units;
    } else if (static_cast<int>(i) >= rimeBytes) {
      break;
    }
    i = end;
  }
  return static_cast<int>(i);
}

bool setPinyinCompletionEditing(RimeSessionId session, bool editing) {
  char current[8]{};
  const bool active =
      api->get_property(session, "finput_zh_completion_editing", current,
                        sizeof(current)) &&
      std::strcmp(current, "1") == 0;
  if (active == editing)
    return false;
  api->set_property(session, "finput_zh_completion_editing",
                    editing ? "1" : "");
  return true;
}

int updatePinyinStops(RimeSessionId session, std::vector<int> &pinyinStops,
                      size_t &pinyinCursor, const char *raw,
                      const std::string &preedit, bool editable) {
  pinyinStops.clear();
  if (!editable || !raw || !*raw || preedit.empty() ||
      !RIME_API_AVAILABLE(api, set_caret_pos) ||
      !RIME_API_AVAILABLE(api, get_caret_pos))
    return -1;
  size_t i = 0;
  int utf16Pos = 0;
  pinyinStops.push_back(0);
  for (size_t j = 0; j < preedit.size();) {
    unsigned char c = static_cast<unsigned char>(preedit[j]);
    char ch = 0;
    if (c < 0x80) {
      ch = static_cast<char>(c);
      ++j;
      ++utf16Pos;
    } else if (c == 0xc3 && j + 1 < preedit.size() &&
               static_cast<unsigned char>(preedit[j + 1]) == 0xbc) {
      // UTF-8 'ü' maps back to raw 'v' and occupies 1 UTF-16 code unit.
      ch = 'v';
      j += 2;
      ++utf16Pos;
    } else {
      pinyinStops.clear();
      return -1;
    }
    if (utf16Pos > 65535) {
      pinyinStops.clear();
      return -1;
    }
    if (ch == ' ' && raw[i] != '\'')
      continue;
    if (ch == ' ')
      ch = '\'';
    if ((ch != '\'' && (ch < 'a' || ch > 'z')) || raw[i] != ch) {
      pinyinStops.clear();
      return -1;
    }
    ++i;
    pinyinStops.push_back(utf16Pos);
  }
  if (!i || raw[i] || api->get_caret_pos(session) != i) {
    pinyinStops.clear();
    return -1;
  }
  pinyinCursor = std::min(pinyinCursor, i);
  return pinyinStops[pinyinCursor];
}

bool editPinyin(RimeSessionId session, std::vector<int> &pinyinStops,
                size_t &pinyinCursor, uint32_t sym, uint32_t mask) {
  if (pinyinStops.empty())
    return false;
  const size_t length = pinyinStops.size() - 1;
  if (mask == 4 && (sym == 0xff51 || sym == 0xff53)) {
    const bool wasAtEnd = pinyinCursor == length;
    if (sym == 0xff51 && pinyinCursor)
      --pinyinCursor;
    if (sym == 0xff53 && pinyinCursor < length)
      ++pinyinCursor;
    if (wasAtEnd != (pinyinCursor == length))
      setPinyinCompletionEditing(session, pinyinCursor < length);
    return true;
  }
  if (pinyinCursor == length)
    return false;
  const bool back = sym == 0xff08 && (mask == 0 || mask == 4);
  const bool del = sym == 0xffff && !mask;
  const bool insert = !mask && ((sym >= 'a' && sym <= 'z') || sym == '\'');
  if (!back && !del && !insert)
    return false;
  if (back && !pinyinCursor)
    return true;
  api->set_caret_pos(session, pinyinCursor);
  api->process_key(session, static_cast<int>(sym), static_cast<int>(mask));
  pinyinCursor = api->get_caret_pos(session);
  const char *input = api->get_input(session);
  const size_t newLength = input ? std::strlen(input) : 0;
  if (newLength)
    api->set_caret_pos(session, newLength);
  if (pinyinCursor >= newLength)
    setPinyinCompletionEditing(session, false);
  return true;
}
} // namespace

Result Engine::process(Request req) {
  Result result;
  if (req.op == Op::Ping) {
    result.handled = true;
    return result;
  }
  refreshSettings(false);
  auto it = sessions.find(req.id);
  if (it != sessions.end() &&
      (req.op == Op::Drop || it->second.language != req.language)) {
    api->destroy_session(it->second.handle);
    sessions.erase(it);
    it = sessions.end();
  }
  if (req.op == Op::Drop || req.language == Language::English)
    return result;
  if (it == sessions.end()) {
    if (req.op == Op::Reset || req.op == Op::Select ||
        req.op == Op::SelectAbsolute || req.op == Op::State ||
        req.op == Op::Grid || req.op == Op::SegmentHit ||
        req.op == Op::MoveCaret)
      return result;
    auto id = api->create_session();
    if (!id || !api->select_schema(id, req.language == Language::Japanese
                                           ? "finput_ja"
                                           : "finput_zh")) {
      if (id)
        api->destroy_session(id);
      throw std::runtime_error("Unable to open Finput schema");
    }
    api->set_option(id, "ascii_mode", false);
    applySettings(id, req.language);
    it = sessions.emplace(req.id, Session{id, req.language}).first;
  }
  auto &session = it->second;
  auto id = session.handle;
  const bool japanese = session.language == Language::Japanese;
  result.japanese = japanese;

  if (req.op == Op::Reset) {
    api->clear_composition(id);
    api->set_property(id, "finput_surrounding_context", "");
    api->set_property(id, "finput_right_context", "");
    api->set_property(id, "finput_application", "");
    api->set_property(id, "finput_application_legacy", "");
    ++session.cancelCount;
    const std::string seq = std::to_string(session.cancelCount);
    api->set_property(id, "finput_replace_seq", req.key == 1 ? seq.c_str() : "");
    api->set_property(id, "finput_cancel_seq", seq.c_str());
    session.pinyinStops.clear();
    session.pinyinCursor = std::string::npos;
    return result;
  }

  char layoutBuf[8192]{};
  auto readLayout = [&]() {
    layoutBuf[0] = 0;
    api->get_property(id, "finput_segment_layout", layoutBuf,
                      sizeof(layoutBuf));
  };
  readLayout();

  bool grid = req.op == Op::Grid;
  int cachedGridPageSize = 0;

  if (req.snapshot && (req.op == Op::Key || req.op == Op::GridKey)) {
    if (req.snapshot & 1u) {
      req.application[16] = req.legacyApplication[16] = req.left[256] =
          req.right[24] = 0;
      api->set_property(id, "finput_application",
                        settings.personalLearning ? req.application : "");
      api->set_property(id, "finput_application_legacy",
                        settings.personalLearning ? req.legacyApplication : "");
      api->set_property(id, "finput_surrounding_context", req.left);
      api->set_property(id, "finput_right_context", req.right);
    }
    api->set_property(id, "finput_commit_caret_supported",
                      (req.snapshot & 2u) ? "1" : "");
  }

  switch (req.op) {
  case Op::State:
    result.handled = true;
    break;
  case Op::MoveCaret: {
    const int32_t pos = static_cast<int32_t>(req.key);
    if (pos < 0 || pos > 65535)
      break;
    if (*layoutBuf) {
      api->set_property(id, "finput_segment_click",
                        std::to_string(pos).c_str());
      result.handled = api->process_key(id, 0xffd4, 0); // F23
      api->set_property(id, "finput_segment_click", "");
    } else if (const char *input = api->get_input(id);
               input && std::strchr(input, '\x1e')) {
      api->set_property(id, "finput_raw_click", std::to_string(pos).c_str());
      result.handled = api->process_key(id, 0xffd4, 0); // F23
      api->set_property(id, "finput_raw_click", "");
    } else if (japanese) {
      api->set_property(id, "finput_ja_click", std::to_string(pos).c_str());
      result.handled = api->process_key(id, 0xffd4, 0); // F23
      api->set_property(id, "finput_ja_click", "");
    } else if (!session.pinyinStops.empty() &&
               pos <= session.pinyinStops.back()) {
      const bool wasAtEnd =
          session.pinyinCursor + 1 == session.pinyinStops.size();
      session.pinyinCursor =
          static_cast<size_t>(std::upper_bound(session.pinyinStops.begin(),
                                               session.pinyinStops.end(), pos) -
                              session.pinyinStops.begin()) -
          1;
      const bool atEnd =
          session.pinyinCursor + 1 == session.pinyinStops.size();
      if (wasAtEnd != atEnd)
        setPinyinCompletionEditing(id, !atEnd);
      result.handled = true;
    }
    break;
  }
  case Op::SegmentHit: {
    const int32_t target = static_cast<int32_t>(req.key);
    if (*layoutBuf) {
      api->set_property(id, "finput_segment_hit",
                        std::to_string(target).c_str());
      result.handled = api->process_key(id, 0xffd5, 0); // F24
      api->set_property(id, "finput_segment_hit", "");
    } else {
      result.handled = api->process_key(id, 0xff09, 0); // Tab
    }
    break;
  }
  case Op::Select:
  case Op::SelectAbsolute: {
    if (*layoutBuf) {
      const int idx = static_cast<int>(req.key);
      RIME_STRUCT(RimeContext, menu);
      if (!api->get_context(id, &menu))
        break;
      int current = menu.menu.highlighted_candidate_index;
      if (req.op == Op::SelectAbsolute)
        current += menu.menu.page_no * menu.menu.page_size;
      bool selected = menu.menu.num_candidates && current == idx;
      api->free_context(&menu);
      if (!selected) {
        if (req.op == Op::Select &&
            RIME_API_AVAILABLE(api, highlight_candidate_on_current_page))
          selected = api->highlight_candidate_on_current_page(id, idx);
        else if (req.op == Op::SelectAbsolute &&
                 RIME_API_AVAILABLE(api, highlight_candidate))
          selected = api->highlight_candidate(id, idx);
      }
      if (selected) {
        api->set_property(id, "finput_segment_hit",
                          std::to_string(StudioAction::AcceptPick).c_str());
        result.handled = api->process_key(id, 0xffd5, 0); // F24
        api->set_property(id, "finput_segment_hit", "");
      }
      break;
    }
    if (req.op == Op::SelectAbsolute) {
      result.handled = RIME_API_AVAILABLE(api, select_candidate) &&
                       api->select_candidate(id, req.key);
    } else {
      result.handled = api->select_candidate_on_current_page(id, req.key);
    }
    break;
  }
  case Op::Grid: {
    if (!RIME_API_AVAILABLE(api, highlight_candidate))
      break;
    int32_t target = static_cast<int32_t>(req.key);
    int32_t fallback = static_cast<int32_t>(req.modifiers);
    for (int32_t i = 0; i <= fallback && target >= 0; ++i, --target) {
      if (api->highlight_candidate(id, static_cast<size_t>(target))) {
        if (japanese && !*layoutBuf)
          api->set_property(id, "finput_ja_preview_candidate", "1");
        break;
      }
    }
    result.handled = true;
    break;
  }
  case Op::Key:
  case Op::GridKey: {
    if (editPinyin(id, session.pinyinStops, session.pinyinCursor, req.key,
                   req.modifiers)) {
      result.handled = true;
      grid = req.op == Op::GridKey && req.modifiers == 4 && req.key != 0xff08;
      break;
    }
    const char *currentInput = api->get_input(id);
    if (!japanese && (!currentInput || !*currentInput))
      setPinyinCompletionEditing(id, false);
    if (req.op == Op::GridKey) {
      cachedGridPageSize = candidateGridLayout(settings).size();
      api->set_property(id, "finput_grid_page",
                        std::to_string(cachedGridPageSize).c_str());
    }
    if (!session.pinyinStops.empty() &&
        session.pinyinCursor + 1 == session.pinyinStops.size())
      session.pinyinCursor = std::string::npos;
    result.handled = api->process_key(id, static_cast<int>(req.key),
                                      static_cast<int>(req.modifiers));
    if (req.op == Op::GridKey) {
      char prop[16]{};
      grid = req.key == 0xffe3 ||
             (result.handled && req.modifiers == 4 &&
              (req.key == 0xff51 || req.key == 0xff53)) ||
             (api->get_property(id, "finput_grid_page", prop, sizeof(prop)) &&
              std::strcmp(prop, "paged") == 0);
      api->set_property(id, "finput_grid_page", "");
    }
    break;
  }
  default:
    break;
  }

  RIME_STRUCT(RimeCommit, commit);
  const bool hasCommit = api->get_commit(id, &commit);
  if (hasCommit) {
    result.commit = display(commit.text);
    api->free_commit(&commit);
  }
  char pairBuf[64]{};
  if (api->get_property(id, "finput_commit_pair", pairBuf, sizeof(pairBuf)) &&
      *pairBuf) {
    api->set_property(id, "finput_commit_pair", "");
    std::string_view pair(pairBuf);
    const auto tab = pair.find('\t');
    if (hasCommit && tab != std::string_view::npos && tab > 0 &&
        tab + 1 < pair.size()) {
      const auto opener = pair.substr(0, tab);
      const auto closer = pair.substr(tab + 1);
      if (result.commit.size() >= opener.size() &&
          result.commit.compare(result.commit.size() - opener.size(),
                                opener.size(), opener) == 0) {
        result.commit.append(closer);
        result.commitBack = static_cast<int>(utf8CodePoints(closer));
      }
    }
  }

  RIME_STRUCT(RimeContext, ctx);
  bool hasContext = api->get_context(id, &ctx);
  readLayout();
  const char *raw = api->get_input(id);
  const bool composing = raw && *raw;
  const bool hasRaw = raw && std::strchr(raw, '\x1e');
  const bool rawActive = hasRaw && rawModeActive(raw);
  std::string preedit = hasContext ? display(ctx.composition.preedit) : "";
  if (rawActive && preedit.empty()) {
    preedit = "\xC2\xB7"; // U+00B7 middle dot placeholder
    result.rawPlaceholder = true;
  }
  if (session.pinyinStops.empty() || hasCommit)
    session.pinyinCursor = std::string::npos;

  const bool editablePinyin = !japanese && !*layoutBuf && !hasRaw;
  if (editablePinyin && composing && session.pinyinStops.empty()) {
    char saved[2048]{};
    if (api->get_property(id, "finput_raw_cursor", saved, sizeof(saved)) &&
        *saved) {
      if (const char *sep = std::strchr(saved, ':');
          sep && std::strcmp(sep + 1, raw) == 0)
        session.pinyinCursor = static_cast<size_t>(std::atoi(saved));
      api->set_property(id, "finput_raw_cursor", "");
    }
  }
  int pinyinCaret = updatePinyinStops(id, session.pinyinStops,
                                      session.pinyinCursor, raw, preedit,
                                      editablePinyin);
  const bool midPinyinEdit =
      editablePinyin && !session.pinyinStops.empty() &&
      session.pinyinCursor + 1 < session.pinyinStops.size();
  if (!midPinyinEdit && setPinyinCompletionEditing(id, false)) {
    if (hasContext)
      api->free_context(&ctx);
    RIME_STRUCT_CLEAR(ctx);
    hasContext = api->get_context(id, &ctx);
    preedit = hasContext ? display(ctx.composition.preedit) : "";
    pinyinCaret = updatePinyinStops(id, session.pinyinStops,
                                    session.pinyinCursor, raw, preedit,
                                    editablePinyin);
  }

  result.preedit = preedit;

  bool numericMenu = false;
  auto appendCandidate = [&](const RimeCandidate &candidate) {
    result.candidates.push_back(display(candidate.text));
    std::string_view comment = candidate.comment ? candidate.comment : "";
    const bool model = comment.starts_with(kModelWordPrefix);
    if (model)
      comment.remove_prefix(kModelWordPrefix.size());
    numericMenu |= comment == "finput_numeric";
    CandidateMark mark =
        comment == "finput_user_word"     ? UserWordMark
        : comment == "finput_promoted_word" ? LearnedWordMark
        : comment == "finput_completion"  ? CompletionMark
                                          : NoMark;
    if (model)
      mark = ModelWordMark;
    result.marks.push_back(static_cast<uint8_t>(mark));
  };

  int selectedIndex = hasContext ? ctx.menu.highlighted_candidate_index : 0;
  if (grid && hasContext && ctx.menu.num_candidates > 0) {
    selectedIndex =
        ctx.menu.page_no * ctx.menu.page_size +
        ctx.menu.highlighted_candidate_index;
    const int gridPageSize = cachedGridPageSize
                                 ? cachedGridPageSize
                                 : candidateGridLayout(settings).size();
    RimeCandidateListIterator iter{};
    if (RIME_API_AVAILABLE(api, candidate_list_from_index) &&
        api->candidate_list_from_index(
            id, &iter,
            static_cast<int>(selectedIndex - selectedIndex % gridPageSize))) {
      for (int i = 0; i < gridPageSize && api->candidate_list_next(&iter); ++i)
        appendCandidate(iter.candidate);
      result.gridPages = selectedIndex / gridPageSize + 1;
      if (static_cast<int>(result.candidates.size()) == gridPageSize &&
          api->candidate_list_next(&iter))
        ++result.gridPages;
      api->candidate_list_end(&iter);
    }
  } else if (hasContext) {
    for (int n = 0; n < ctx.menu.num_candidates; ++n)
      appendCandidate(ctx.menu.candidates[n]);
  }
  result.selected = selectedIndex;
  result.grid = grid && !result.candidates.empty();

  const size_t preeditUtf16Len = utf16Length(result.preedit);
  if (*layoutBuf) {
    char caret[16]{};
    if (api->get_property(id, "finput_segment_caret", caret, sizeof(caret)) &&
        *caret)
      pinyinCaret = std::atoi(caret);
  } else if (hasRaw && !rawActive) {
    char caret[16]{};
    if (api->get_property(id, "finput_raw_caret", caret, sizeof(caret)) &&
        *caret) {
      const int pos = std::atoi(caret);
      if (pos >= 0 && static_cast<size_t>(pos) <= preeditUtf16Len)
        pinyinCaret = pos;
    }
  } else if (japanese && !hasRaw && !numericMenu && composing) {
    char caret[2048]{};
    if (api->get_property(id, "finput_ja_caret", caret, sizeof(caret)) &&
        *caret) {
      if (const char *tab = std::strchr(caret, '\t');
          tab && result.preedit == std::string_view(tab + 1)) {
        char *end = nullptr;
        const long pos = std::strtol(caret, &end, 10);
        if (end == tab && pos >= 0 &&
            static_cast<size_t>(pos) <= preeditUtf16Len)
          pinyinCaret = static_cast<int>(pos);
      }
    }
  }
  result.pinyinCaret =
      (pinyinCaret >= 0 && static_cast<size_t>(pinyinCaret) <= preeditUtf16Len)
          ? pinyinCaret
          : -1;

  result.cursor = displayCursor(result.preedit, result.pinyinCaret,
                                hasContext ? ctx.composition.cursor_pos : 0);

  if (hasCommit || (!composing && (req.op == Op::Key || req.op == Op::GridKey)))
    api->set_property(id, "finput_right_context", "");

  if (*layoutBuf) {
    result.segmented = true;
    result.layout = layoutBuf;
    if (!result.grid && hasContext && ctx.menu.num_candidates > 0 &&
        ctx.menu.page_size > 0) {
      const int knownPages = ctx.menu.page_no + (ctx.menu.is_last_page ? 1 : 2);
      if (knownPages > 1)
        result.layout += "\nP:" + std::to_string(ctx.menu.page_no) + ":" +
                         std::to_string(knownPages);
    }
  } else {
    const size_t rawLen = raw ? std::strlen(raw) : 0;
    const bool hasLower =
        raw && std::strpbrk(raw, "abcdefghijklmnopqrstuvwxyz") != nullptr;
    bool jaKanaUpper = false;
    if (japanese && raw && rawLen > 0 && rawLen <= kMaxStudioInputBytes &&
        !hasLower &&
        std::strspn(raw,
                    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ'_-") ==
            rawLen) {
      char propBuf[kMaxStudioInputBytes + 8]{};
      jaKanaUpper =
          (api->get_property(id, "finput_ja_hiragana", propBuf,
                             sizeof(propBuf)) &&
           std::strcmp(propBuf, raw) == 0) ||
          (api->get_property(id, "finput_ja_katakana", propBuf,
                             sizeof(propBuf)) &&
           std::strcmp(propBuf, raw) == 0);
    }
    const bool hasNumCands = hasContext && ctx.menu.num_candidates > 0;
    bool hasHint =
        raw && rawLen > 0 && rawLen <= kMaxStudioInputBytes &&
        (hasLower || jaKanaUpper) &&
        std::strspn(raw,
                    "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ"
                    "0123456789'_-, .!?;:()") == rawLen &&
        std::strchr(raw, ' ') == nullptr && hasNumCands;
    if (hasRaw && !rawActive && rawLen <= kMaxStudioInputBytes && hasNumCands) {
      bool literal = false;
      for (const char *p = raw; *p; ++p) {
        if (*p == '\x1e')
          literal = true;
        else if (*p == '\x1f')
          literal = false;
        else if (!literal && *p >= 'a' && *p <= 'z') {
          hasHint = true;
          break;
        }
      }
    }
    const bool directSelect =
        japanese && api->get_option(id, "finput_ja_direct_select");
    if (rawActive)
      result.hint = MenuHint::RawMode;
    else if (numericMenu)
      result.hint = MenuHint::Numeric;
    else if (hasHint)
      result.hint = (japanese && !directSelect)
                        ? MenuHint::SegmentAndCtrlDigit
                        : MenuHint::SegmentOnly;
    else if (japanese && !directSelect && hasNumCands)
      result.hint = MenuHint::CtrlDigitOnly;
    else
      result.hint = MenuHint::None;

    result.numeric = result.hint == MenuHint::Numeric;
    result.ctrlDigit = result.hint == MenuHint::Numeric ||
                       result.hint == MenuHint::CtrlDigitOnly ||
                       result.hint == MenuHint::RawMode ||
                       result.hint == MenuHint::SegmentAndCtrlDigit;
  }

  if (hasContext)
    api->free_context(&ctx);
  return result;
}

std::string Engine::manageWords(Language language, const std::string &request) {
  if (language == Language::English || request.empty() ||
      request.size() > 128 * 1024 - 3 || request.find(char(0)) != std::string::npos)
    throw std::runtime_error("Invalid word management request");
  refreshSettings(false);
  struct Guard {
    RimeSessionId id = api->create_session();
    ~Guard() {
      if (id)
        api->destroy_session(id);
    }
  } temp;
  if (!temp.id ||
      !api->select_schema(temp.id, language == Language::Japanese ? "finput_ja"
                                                                  : "finput_zh"))
    throw std::runtime_error("Cannot open word management session");
  api->set_property(temp.id, "finput_manage_words", request.c_str());
  for (size_t cap = 4096; cap <= 16 * 1024 * 1024; cap *= 2) {
    std::vector<char> buf(cap, '\0');
    if (!api->get_property(temp.id, "finput_managed_words", buf.data(), cap) ||
        std::strncmp(buf.data(), "ok\n", 3) != 0)
      throw std::runtime_error("Word management request failed");
    if (buf.back() != '\0')
      continue;
    std::string result(buf.data() + 3);
    if (request.starts_with("delete") &&
        (result.empty() || result.find_first_not_of("0123456789") != std::string::npos))
      throw std::runtime_error("Missing deletion count, check finput_words.lua");
    return result;
  }
  throw std::runtime_error("Word management response too large");
}
} // namespace finput
