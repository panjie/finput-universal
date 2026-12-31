#pragma once
#include "common.hpp"
#include "state_wire.hpp"
#include "theme_pack.hpp"
#include "zh_lm.hpp"
#include "composition.hpp"
#include <condition_variable>
#include <functional>
#include <iostream>
#include <set>
#include <stdexcept>
#include <thread>

// Rime property, option and candidate comment names defined in lua/. See docs/protocol.md.
constexpr std::string_view modelWordPrefix = "finput_model_word/";
inline const char *gridPage = "finput_grid_page", *gridPaged = "paged",
                  *segmentHit = "finput_segment_hit",
                  *segmentLayout = "finput_segment_layout",
                  *jaPreview = "finput_ja_preview_candidate",
                  *jaDirectSelect = "finput_ja_direct_select",
                  *cancelSeq = "finput_cancel_seq",
                  *rightContext = "finput_right_context", *appContext = "finput_application",
                  *surroundingContext = "finput_surrounding_context",
                  *commitCaretSupported = "finput_commit_caret_supported",
                  *commitPair = "finput_commit_pair",
                  *hideEmoji = "finput_hide_emoji", *userWord = "finput_user_word",
                  *promotedWord = "finput_promoted_word",
                  *userAppearance = "finput_user_appearance";
inline RimeApi *api;
class Engine;
inline std::set<RimeSessionId> sessions;
// Broker STA only. Never return a client session to this slot: it may
// contain text, context, learning state or client-specific options.
inline RimeSessionId preparedSession = 0;
inline std::set<Engine *> liveEngines;
inline uint64_t nextEngineActivitySeq = 0;
inline unsigned generation = 1;
inline std::atomic<bool> lastActiveJapanese{false};
inline std::function<void(const fs::path &)> onReloadJapaneseModel;
inline std::function<void()> onShutdownJapaneseModel;
inline std::function<void(const std::string &, const std::string &, const std::string &)> onApplyAppearance;
inline std::function<void()> onRestoreAppearance;
inline fs::path home = moduleDir();
inline fs::path data = home / L"profile";
inline std::atomic<bool> deploymentSucceeded{false};

using finput::rawModeActive;
inline std::wstring compositionText(const char *value) {
  return wide(finput::compositionText(value).c_str());
}

inline void deploymentNotice(void *, RimeSessionId, const char *type,
                             const char *value) {
  if (strcmp(type, "deploy") == 0)
    deploymentSucceeded = strcmp(value, "success") == 0;
}

inline constexpr const wchar_t *indexFiles[] = {
    L"default.yaml", L"finput_ja.schema.yaml", L"finput_zh.schema.yaml",
    L"finput_ja.prism.bin", L"finput_zh.prism.bin", L"finput_japanese.table.bin",
    L"finput_japanese.reverse.bin", L"finput_zh.table.bin", L"finput_zh.reverse.bin"};

inline fs::path indexStage(DWORD process) {
  return data / (L".finput-index-" + std::to_wstring(process));
}

inline bool initialize(bool build, const fs::path &stage = {}) {
  // Lua's Windows io.open uses a narrow path. Resolve its ASCII data filenames
  // against the broker directory even when the user's profile path is Unicode.
  if (!SetCurrentDirectoryW(home.c_str()))
    return false;
  {
    std::wstring exePath(32768, L'\0');
    DWORD n = GetModuleFileNameW(nullptr, exePath.data(), static_cast<DWORD>(exePath.size()));
    if (n > 0 && n < exePath.size()) {
      exePath.resize(n);
      auto exeName = fs::path(exePath).filename().wstring();
      auto host = L".\\" + exeName;
      SetEnvironmentVariableW(L"FINPUT_ZH_LM_HOST", host.c_str());
      SetEnvironmentVariableW(L"FINPUT_JA_LM_HOST", host.c_str());
    }
  }
  static auto library = LoadLibraryExW((home / L"rime.dll").c_str(), nullptr,
                                       LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                           LOAD_LIBRARY_SEARCH_SYSTEM32);
  if (!library)
    return false;
  auto entry =
      reinterpret_cast<RimeApi *(*)()>(GetProcAddress(library, "rime_get_api"));
  if (!entry)
    return false;
  api = entry();
  static auto shared = (home / L"data").u8string(), user = data.u8string();
  RIME_STRUCT(RimeTraits, traits);
  traits.shared_data_dir = shared.c_str();
  traits.user_data_dir = user.c_str();
  traits.log_dir = user.c_str();
  const auto staging = stage.u8string();
  if (!staging.empty()) traits.staging_dir = staging.c_str();
  traits.min_log_level = 2;
  traits.app_name = "rime.finput";
  api->setup(&traits);
  api->set_notification_handler(deploymentNotice, nullptr);
  api->initialize(&traits);
  api->deployer_initialize(&traits);
  if (!stage.empty()) {
    // Only the --apply client enters here. Compile the two schemas without
    // running maintenance on the broker's live learning databases.
    if (!api->deploy_config_file("default.yaml", "config_version")) return false;
    for (auto name : {"finput_zh.schema.yaml", "finput_ja.schema.yaml"}) {
      auto source = fs::exists(data / name) ? data / name : home / L"data" / name;
      if (!api->deploy_schema(source.u8string().c_str())) return false;
    }
    return true;
  }
  // Register the COM server even with a missing cache, so --apply can repair it.
  if (!build) {
    zhLm::startLoad(home / L"data" / L"finput-zh-v1.safetensors");
    return true;
  }
  deploymentSucceeded = false;
  if (!api->start_maintenance(true))
    return false;
  api->join_maintenance_thread();
  if (!deploymentSucceeded)
    return false;
  for (auto name : {"finput_ja", "finput_zh"})
    if (!fs::exists(data / "build" / (std::string(name) + ".prism.bin")))
      return false;
  return true;
}

struct AppearanceRequest {
  std::string theme, mode, effect;
  bool ephemeral = false;
  bool restore = false;
};

class AppearanceQueue {
  std::mutex mutex;
  std::condition_variable cv;
  std::optional<AppearanceRequest> pending;
  bool stopping = false;
  std::thread worker;

  static void runSettingsCli(const AppearanceRequest &req) {
    auto settings = home / L"Finput.Settings.exe";
    std::error_code ec;
    if (!fs::exists(settings, ec))
      return;
    std::wstring cmd = L"\"" + settings.wstring() + L"\"";
    if (req.restore) {
      cmd += L" --restore-appearance";
    } else {
      if (req.ephemeral)
        cmd += L" --ephemeral";
      if (!req.theme.empty())
        cmd += L" --set-theme " + wide(req.theme.c_str());
      if (!req.mode.empty())
        cmd += L" --set-mode " + wide(req.mode.c_str());
      if (!req.effect.empty())
        cmd += L" --set-effect " + wide(req.effect.c_str());
    }
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(settings.c_str(), cmd.data(), nullptr, nullptr, FALSE,
                       CREATE_NO_WINDOW, nullptr, home.c_str(), &si, &pi)) {
      CloseHandle(pi.hThread);
      WaitForSingleObject(pi.hProcess, 15000);
      CloseHandle(pi.hProcess);
    }
  }

  void loop() {
    for (;;) {
      AppearanceRequest next;
      {
        std::unique_lock<std::mutex> lock(mutex);
        cv.wait(lock, [&] { return stopping || pending.has_value(); });
        if (stopping && !pending.has_value())
          return;
        next = std::move(*pending);
        pending.reset();
      }
      runSettingsCli(next);
    }
  }

public:
  void enqueue(AppearanceRequest req) {
    std::lock_guard<std::mutex> lock(mutex);
    if (stopping)
      return;
    pending = std::move(req);
    if (!worker.joinable())
      worker = std::thread([this] { loop(); });
    cv.notify_one();
  }

  void stop() {
    std::thread toJoin;
    {
      std::lock_guard<std::mutex> lock(mutex);
      stopping = true;
      pending.reset();
      toJoin = std::move(worker);
    }
    cv.notify_all();
    if (toJoin.joinable())
      toJoin.join();
    std::lock_guard<std::mutex> lock(mutex);
    stopping = false;
  }

  ~AppearanceQueue() { stop(); }
};

inline AppearanceQueue appearanceQueue;

inline void shutdownRime(bool unloadModels = true) {
  if (preparedSession)
    api->destroy_session(std::exchange(preparedSession, 0));
  for (auto s : sessions)
    api->destroy_session(s);
  sessions.clear();
  ++generation;
  api->finalize();
  if (unloadModels) {
    appearanceQueue.stop();
    zhLm::reset();
    if (onShutdownJapaneseModel)
      onShutdownJapaneseModel();
  }
}

inline void warmDefaultSession() {
  if (!api || preparedSession || !sessions.empty())
    return;
  std::error_code ec;
  if (!fs::exists(data / L"build" / L"finput_zh.prism.bin", ec))
    return;
  // Rime opens the last selected schema itself. Wait for the client's
  // language before switching, especially when the first client is Japanese.
  preparedSession = api->create_session();
}

inline bool isSafeThemeToken(const std::string &value) {
  return !value.empty() && value.size() <= 64 &&
         value.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") ==
             std::string::npos;
}

inline void launchApplyAppearance(const std::string &theme,
                                  const std::string &mode,
                                  const std::string &effect,
                                  bool ephemeral = false) {
  if (onApplyAppearance) {
    onApplyAppearance(theme, mode, effect);
    return;
  }
  appearanceQueue.enqueue(AppearanceRequest{theme, mode, effect, ephemeral, false});
}

inline void launchRestoreAppearance() {
  if (onRestoreAppearance) {
    onRestoreAppearance();
    return;
  }
  if (onApplyAppearance)
    return;
  appearanceQueue.enqueue(AppearanceRequest{{}, {}, {}, true, true});
}

inline void flushUserAppearance(RimeSessionId session) {
  char raw[256]{};
  if (!api->get_property(session, userAppearance, raw, sizeof(raw)) || !*raw)
    return;
  api->set_property(session, userAppearance, "");
  std::string theme, mode, effect;
  bool ephemeral = false, restore = false;
  std::string_view view(raw);
  while (!view.empty()) {
    auto tab = view.find('\t');
    auto part = tab == std::string_view::npos ? view : view.substr(0, tab);
    view = tab == std::string_view::npos ? std::string_view{} : view.substr(tab + 1);
    auto eq = part.find('=');
    if (eq == std::string_view::npos) continue;
    auto key = part.substr(0, eq);
    std::string val(part.substr(eq + 1));
    if (key == "ephemeral") { ephemeral = (val == "1"); continue; }
    if (key == "restore") { restore = (val == "1"); continue; }
    if (!isSafeThemeToken(val)) continue;
    if (key == "theme") theme = std::move(val);
    else if (key == "mode") mode = std::move(val);
    else if (key == "effect") effect = std::move(val);
  }
  if (restore)
    launchRestoreAppearance();
  else if (!theme.empty() || !mode.empty() || !effect.empty())
    launchApplyAppearance(theme, mode, effect, ephemeral);
}

inline bool redeploy(bool full) {
  shutdownRime(false);
  if (full) {
    if (!initialize(true))
      return false;
    zhLm::startLoad(home / L"data" / L"finput-zh-v1.safetensors");
    if (onReloadJapaneseModel)
      onReloadJapaneseModel(home / L"data");
    return true;
  }
  if (!initialize(false))
    return false;
  if (onReloadJapaneseModel)
    onReloadJapaneseModel(home / L"data");
  // librime's deploy_config_file checks timestamps at 1-second resolution and
  // can skip recompiling when finput_options.yaml changes twice in one second.
  std::error_code ec;
  fs::remove(data / L"build" / L"finput_zh.schema.yaml", ec);
  fs::remove(data / L"build" / L"finput_ja.schema.yaml", ec);
  return api->deploy_config_file("finput_zh.schema.yaml", "schema/version") &&
         api->deploy_config_file("finput_ja.schema.yaml", "schema/version");
}

// Only replace the generated index files. Leave other profile/build files alone.
// Staging, compilation and disposal of old files happen in the caller process.
inline bool publishIndexes(const fs::path &stage) {
  const auto build = data / L"build";
  const auto backup = stage / L"previous";
  std::error_code ec;
  for (auto name : indexFiles) {
    auto file = stage / name;
    if (!fs::is_regular_file(fs::symlink_status(file, ec)) || !fs::file_size(file, ec) || ec) return false;
    // Never move a directory or a junction into a disposable backup.
    auto live = fs::symlink_status(build / name, ec);
    if (live.type() != fs::file_type::not_found && !fs::is_regular_file(live)) return false;
  }
  fs::create_directories(build, ec);
  if (ec || !fs::create_directory(backup, ec)) return false;
  struct Change { fs::path live, old, next; bool saved = false, installed = false; };
  std::vector<Change> changes;
  for (auto name : indexFiles)
    changes.push_back({build / name, backup / name, stage / name});

  shutdownRime(false);
  for (auto &change : changes) {
    if (fs::exists(change.live, ec)) {
      fs::rename(change.live, change.old, ec);
      if (ec) break;
      change.saved = true;
    }
    if (ec) break;
    fs::rename(change.next, change.live, ec);
    if (ec) break;
    change.installed = true;
  }
  if (!ec && initialize(false)) {
    if (onReloadJapaneseModel) onReloadJapaneseModel(home / L"data");
    return true;
  }
  // A locked file can still prevent the handoff. Reopen the previous set.
  for (auto &change : changes) {
    if (change.installed) fs::rename(change.live, change.next, ec);
    if (change.saved) fs::rename(change.old, change.live, ec);
  }
  initialize(false);
  return false;
}

class Engine final : public IDispatch {
  static HRESULT snapshotResult(const std::vector<std::wstring> &fields, VARIANT *out) {
    auto arr = SafeArrayCreateVector(VT_BSTR, 0, fields.size());
    if (!arr)
      return E_OUTOFMEMORY;
    // Fill the zero-initialized BSTR slots directly. SafeArrayPutElement
    // would allocate and copy every string a second time.
    BSTR *strings = nullptr;
    HRESULT hr = SafeArrayAccessData(arr, reinterpret_cast<void **>(&strings));
    if (SUCCEEDED(hr)) {
      for (size_t i = 0; i < fields.size(); ++i) {
        strings[i] = SysAllocStringLen(fields[i].data(), static_cast<UINT>(fields[i].size()));
        if (!strings[i]) {
          hr = E_OUTOFMEMORY;
          break;
        }
      }
      SafeArrayUnaccessData(arr);
    }
    if (FAILED(hr)) {
      SafeArrayDestroy(arr);
      return hr;
    }
    out->vt = VT_ARRAY | VT_BSTR;
    out->parray = arr;
    return S_OK;
  }

  static constexpr ULONGLONG kSessionIdleTimeoutMs = 65000;
  static constexpr size_t kKeepWarmSessions = 2;
  static constexpr size_t kMaxLiveSessions = 6;
  std::atomic<ULONG> refs{1};
  RimeSessionId session = 0;
  unsigned version = 0;
  unsigned cancelCount = 0;
  // Pin the file for the duration of a single client's chunked transfer.
  std::vector<uint8_t> themeTransfer;
  std::wstring themeTransferStamp;
  ULONGLONG lastActivityTick = 0;
  uint64_t lastActivitySeq = 0;
  bool japanese = false, english = false;
  bool hasSavedOptions = false, savedFullShape = false, savedSimplification = true;
  bool commitCaretEnabled = false;
  // Keep Rime at the end between edits so candidate generation
  // and selection still see the whole reading. Stops map typed keys to
  // displayed UTF-16 positions, omitting automatic syllable separators.
  std::vector<int> pinyinStops;
  size_t pinyinCursor = 0;
  bool setPinyinCompletionEditing(bool editing) {
    return finput::setPinyinCompletionEditing(api, session, editing);
  }
  int updatePinyinStops(const char *raw, const std::wstring &display, bool editable) {
    return finput::updatePinyinStops(api, session, pinyinStops, pinyinCursor, raw, display, editable);
  }
  bool editPinyin(int sym, int mask) {
    return finput::editPinyin(api, session, pinyinStops, pinyinCursor, sym, mask);
  }
  bool hasLiveSession() const { return session != 0 && version == generation; }
  bool detachIfIdle() {
    if (!hasLiveSession())
      return false;
    const char *raw = api->get_input(session);
    if (raw && *raw)
      return false;
    char lay[16]{};
    api->get_property(session, segmentLayout, lay, sizeof(lay));
    if (lay[0])
      return false;
    english = api->get_option(session, "ascii_mode");
    savedFullShape = api->get_option(session, "full_shape");
    if (!japanese)
      savedSimplification = api->get_option(session, "simplification");
    hasSavedOptions = true;
    api->destroy_session(session);
    sessions.erase(session);
    session = 0;
    return true;
  }
  void connect(LANGID initialLanguage = 0) {
    lastActivityTick = GetTickCount64();
    lastActivitySeq = ++nextEngineActivitySeq;
    if (session && version == generation)
      return;
    const bool restoreOptions = hasSavedOptions && version == generation;
    const bool wantJapanese = !version && initialLanguage ? initialLanguage == japaneseLanguage : japanese;
    session = preparedSession ? std::exchange(preparedSession, 0) : api->create_session();
    pinyinStops.clear();
    if (!session)
      throw std::runtime_error("session");
    const char *wanted = wantJapanese ? "finput_ja" : "finput_zh";
    char current[128]{};
    if ((!api->get_current_schema(session, current, sizeof(current)) || strcmp(current, wanted)) &&
        !api->select_schema(session, wanted)) {
      api->destroy_session(std::exchange(session, 0));
      throw std::runtime_error("select input schema");
    }
    sessions.insert(session);
    version = generation;
    japanese = wantJapanese;
    hasSavedOptions = false;
    if (english)
      api->set_option(session, "ascii_mode", true);
    if (restoreOptions) {
      api->set_option(session, "full_shape", savedFullShape);
      if (!japanese)
        api->set_option(session, "simplification", savedSimplification);
    }
    api->set_option(session, "soft_cursor", false);
    if (commitCaretEnabled)
      api->set_property(session, commitCaretSupported, "1");
    if (sessions.size() > kMaxLiveSessions)
      reapIdleSessions(this);
  }

public:
  static DWORD reapIdleSessions(const Engine *exclude = nullptr) {
    if (!api || sessions.size() <= kKeepWarmSessions)
      return INFINITE;
    std::vector<Engine *> active;
    active.reserve(liveEngines.size());
    for (Engine *e : liveEngines)
      if (e->hasLiveSession())
        active.push_back(e);
    if (active.size() <= kKeepWarmSessions)
      return INFINITE;
    std::sort(active.begin(), active.end(), [](const Engine *a, const Engine *b) {
      return a->lastActivitySeq > b->lastActivitySeq;
    });
    const ULONGLONG now = GetTickCount64();
    DWORD nextDelay = INFINITE;
    for (size_t i = kKeepWarmSessions; i < active.size(); ++i) {
      if (active[i] == exclude)
        continue;
      const ULONGLONG elapsed = now >= active[i]->lastActivityTick ? now - active[i]->lastActivityTick : 0;
      if (i >= kMaxLiveSessions || elapsed >= kSessionIdleTimeoutMs) {
        active[i]->detachIfIdle();
      } else {
        const DWORD remaining = static_cast<DWORD>(kSessionIdleTimeoutMs - elapsed);
        if (nextDelay == INFINITE || remaining < nextDelay)
          nextDelay = remaining;
      }
    }
    return nextDelay;
  }
  Engine() : lastActivityTick(GetTickCount64()), lastActivitySeq(++nextEngineActivitySeq) {
    liveEngines.insert(this);
    CoAddRefServerProcess();
  }
  ~Engine() {
    liveEngines.erase(this);
    if (version == generation && session) {
      api->destroy_session(session);
      sessions.erase(session);
    }
    if (!CoReleaseServerProcess())
      PostQuitMessage(0);
  }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
    *out = nullptr;
    if (id != IID_IUnknown && id != IID_IDispatch)
      return E_NOINTERFACE;
    *out = this;
    AddRef();
    return S_OK;
  }
  ULONG STDMETHODCALLTYPE AddRef() override { return ++refs; }
  ULONG STDMETHODCALLTYPE Release() override {
    auto n = --refs;
    if (!n)
      delete this;
    return n;
  }
  HRESULT STDMETHODCALLTYPE GetTypeInfoCount(UINT *n) override {
    *n = 0;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE GetTypeInfo(UINT, LCID, ITypeInfo **) override {
    return E_NOTIMPL;
  }
  HRESULT STDMETHODCALLTYPE GetIDsOfNames(REFIID, LPOLESTR *, UINT, LCID,
                                          DISPID *) override {
    return DISP_E_UNKNOWNNAME;
  }
  HRESULT STDMETHODCALLTYPE Invoke(DISPID op, REFIID, LCID, WORD,
                                   DISPPARAMS *params, VARIANT *out,
                                   EXCEPINFO *, UINT *) override {
    if (!out || !params)
      return E_INVALIDARG;
    try {
      if (op == ManageWords) {
        if (params->cArgs != 3) return E_INVALIDARG;
        auto args = params->rgvarg;
        for (int i = 0; i < 3; ++i)
          if (args[i].vt != VT_BSTR || !args[i].bstrVal) return E_INVALIDARG;
        // A portable or test settings window must never edit the registered
        // installation's database by accident.
        std::error_code ec;
        if (!fs::equivalent(data, args[2].bstrVal, ec)) return E_INVALIDARG;
        std::wstring_view lang(args[1].bstrVal);
        if (lang != L"zh" && lang != L"ja") return E_INVALIDARG;
        struct PrivateSession {
          RimeSessionId id = api->create_session();
          ~PrivateSession() { if (id) api->destroy_session(id); }
        } temp;
        if (!temp.id || !api->select_schema(temp.id, lang == L"zh" ? "finput_zh" : "finput_ja"))
          return E_FAIL;
        api->set_property(temp.id, "finput_manage_words", narrow(args[0].bstrVal).c_str());
        for (int capacity = 4096; capacity <= 64 * 1024 * 1024; capacity *= 2) {
          std::vector<char> reply(capacity);
          if (!api->get_property(temp.id, "finput_managed_words", reply.data(), capacity) ||
              strncmp(reply.data(), "ok\n", 3)) return E_FAIL;
          if (reply.back() != '\0') continue; // librime uses strncpy
          out->bstrVal = SysAllocString(wide(reply.data() + 3).c_str());
          if (!out->bstrVal) return E_OUTOFMEMORY;
          out->vt = VT_BSTR;
          return S_OK;
        }
        return E_OUTOFMEMORY;
      }
      if (op == SetContext || op == SetEditorContext) {
        if (params->cArgs != 1 || params->rgvarg[0].vt != VT_BSTR)
          return E_INVALIDARG;
        connect();
        std::wstring_view text = params->rgvarg[0].bstrVal
            ? std::wstring_view(params->rgvarg[0].bstrVal, SysStringLen(params->rgvarg[0].bstrVal))
            : std::wstring_view{};
        std::wstring_view app, right;
        if (op == SetEditorContext && !text.empty()) {
          if (text.size() > maxEditorChars || text.find(wchar_t{}) != text.npos) return E_INVALIDARG;
          auto first = text.find(contextSeparator);
          if (first != 0 && first != 16) return E_INVALIDARG;
          app = text.substr(0, first);
          if (app.find_first_not_of(L"0123456789abcdef") != app.npos) return E_INVALIDARG;
          text.remove_prefix(first + 1);
          auto split = text.find(contextSeparator);
          if (split > maxLeftChars) return E_INVALIDARG;
          right = text.substr(split + 1);
          if (right.size() > maxRightChars || right.find(contextSeparator) != right.npos) return E_INVALIDARG;
          text = text.substr(0, split);
        }
        if (text.size() > maxLeftChars)
          text = text.substr(text.size() - maxLeftChars);
        api->set_property(session, appContext, narrow(app).c_str());
        api->set_property(session, rightContext, narrow(right).c_str());
        api->set_property(session, surroundingContext, narrow(text).c_str());
        return S_OK;
      }
      if (params->cArgs != 2 ||
          params->rgvarg[0].vt != VT_I4 || params->rgvarg[1].vt != VT_I4)
        return E_INVALIDARG;
      if (op == OpenSettings) {
        auto settings = home / L"Finput.Settings.exe";
        STARTUPINFOW si{sizeof(si)};
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_SHOWNORMAL;
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(settings.c_str(), nullptr, nullptr, nullptr,
                            FALSE, 0, nullptr, home.c_str(), &si,
                            &pi))
          return HRESULT_FROM_WIN32(GetLastError());
        AllowSetForegroundWindow(pi.dwProcessId);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return S_OK;
      }
      if (op == OpenImmersive) {
        auto settings = home / L"Finput.Settings.exe";
        std::wstring cmd = L"\"" + settings.wstring() + L"\" --immersive";
        if (params->rgvarg[1].lVal != 0) {
          cmd += L" --target ";
          cmd += std::to_wstring(static_cast<unsigned long>(static_cast<DWORD>(params->rgvarg[1].lVal)));
        }
        if (params->rgvarg[0].lVal != 0) {
          cmd += L" --focus ";
          cmd += std::to_wstring(static_cast<unsigned long>(static_cast<DWORD>(params->rgvarg[0].lVal)));
        }
        STARTUPINFOW si{sizeof(si)};
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_SHOWNORMAL;
        PROCESS_INFORMATION pi{};
        if (!CreateProcessW(settings.c_str(), cmd.data(), nullptr, nullptr,
                            FALSE, 0, nullptr, home.c_str(), &si,
                            &pi))
          return HRESULT_FROM_WIN32(GetLastError());
        AllowSetForegroundWindow(pi.dwProcessId);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return S_OK;
      }
      if (op == Rebuild || op == PrepareRebuild || op == PublishRebuild) {
        // TSF still owns each live preedit range. Resetting Rime while any of
        // those readings is active lets the next key erase the old text.
        for (auto id : sessions) {
          auto input = api->get_input(id);
          if (input && *input)
            return HRESULT_FROM_WIN32(ERROR_BUSY);
        }
        if (op == PrepareRebuild) {
          out->vt = VT_I4;
          out->lVal = static_cast<LONG>(generation);
          return S_OK;
        }
        if (op == PublishRebuild) {
          if (static_cast<unsigned>(params->rgvarg[0].lVal) != generation)
            return HRESULT_FROM_WIN32(ERROR_BUSY);
          return publishIndexes(indexStage(params->rgvarg[1].lVal)) ? S_OK : E_FAIL;
        }
        return redeploy(params->rgvarg[1].lVal != 0) ? S_OK : E_FAIL;
      }
      if (op == UiSettings) {
        if (params->rgvarg[0].lVal || params->rgvarg[1].lVal)
          return E_INVALIDARG;
        // AppContainer hosts cannot read the user's profile. Return the UI
        // preferences over the authenticated pipe, padded to the usual six
        // strings so the v1 reply format stays unchanged.
        std::vector<std::wstring> fields = {readAppearanceText(data / L"appearance.ini")};
        fields.resize(6);
        // A package may be replaced independently of appearance.ini.
        WIN32_FILE_ATTRIBUTE_DATA attr{};
        if (GetFileAttributesExW((data / L"active_theme.fpack").c_str(), GetFileExInfoStandard, &attr))
          fields[1] = std::to_wstring(attr.ftLastWriteTime.dwHighDateTime) + L"." +
                      std::to_wstring(attr.ftLastWriteTime.dwLowDateTime) + L"." +
                      std::to_wstring(attr.nFileSizeLow);
        else
          fields[1] = L"0";
        return snapshotResult(fields, out);
      }
      if (op == UiTheme) {
        const LONG chunk = params->rgvarg[1].lVal;
        if (params->rgvarg[0].lVal || chunk < 0 || chunk > 64)
          return E_INVALIDARG;
        if (!chunk || themeTransfer.empty()) {
          themeTransfer = finputTheme::readThemePackBytes(data / L"active_theme.fpack");
          themeTransferStamp = std::to_wstring(finputTheme::fnv1a64(themeTransfer.data(), themeTransfer.size()));
        }
        const auto &bytes = themeTransfer;
        std::vector<std::wstring> fields(6);
        if (!bytes.empty()) {
          const size_t chunkSize = finputTheme::kUiThemeChunkBinaryBytes;
          const size_t totalChunks = (bytes.size() + chunkSize - 1) / chunkSize;
          fields[1] = std::to_wstring(totalChunks);
          fields[2] = std::to_wstring(bytes.size());
          fields[3] = themeTransferStamp;
          if (static_cast<size_t>(chunk) < totalChunks) {
            const size_t offset = static_cast<size_t>(chunk) * chunkSize;
            const size_t count = std::min(chunkSize, bytes.size() - offset);
            fields[0] = finputTheme::base64EncodeW(bytes.data() + offset, count);
          }
          if (static_cast<size_t>(chunk + 1) >= totalChunks)
            std::vector<uint8_t>().swap(themeTransfer);
        } else {
          fields[1] = L"0";
          fields[2] = L"0";
          fields[3] = L"0";
        }
        return snapshotResult(fields, out);
      }
      // For a new Japanese client SetLanguage is the first handshake.
      // Avoid constructing the Chinese schema just to replace it immediately.
      if (op == SetLanguage) {
        LONG lang = params->rgvarg[1].lVal, ascii = params->rgvarg[0].lVal;
        if ((lang != japaneseLanguage && lang != chineseLanguage) || (ascii != 0 && ascii != 1))
          return E_INVALIDARG;
        connect(static_cast<LANGID>(lang));
      } else {
        connect();
      }
      bool eaten = false;
      bool grid = op == Grid;
      int cachedGridPageSize = 0;
      char layout[8192]{};
      auto readLayout = [&]() {
        layout[0] = 0;
        api->get_property(session, segmentLayout, layout, sizeof(layout));
      };
      readLayout();
      switch (op) {
      case State:
        break;
      case MovePinyinCaret: {
        const LONG pos = params->rgvarg[1].lVal;
        if (params->rgvarg[0].lVal || pos < 0 || pos > 65535) return E_INVALIDARG;
        if (*layout && !english) {
          api->set_property(session, "finput_segment_click", std::to_string(pos).c_str());
          eaten = api->process_key(session, 0xffd4, 0); // F23
          api->set_property(session, "finput_segment_click", "");
        } else if (const char *input = api->get_input(session);
                   !english && input && strchr(input, '\x1e')) {
          api->set_property(session, "finput_raw_click", std::to_string(pos).c_str());
          eaten = api->process_key(session, 0xffd4, 0);
          api->set_property(session, "finput_raw_click", "");
        } else if (japanese && !english) {
          api->set_property(session, "finput_ja_click", std::to_string(pos).c_str());
          eaten = api->process_key(session, 0xffd4, 0); // F23
          api->set_property(session, "finput_ja_click", "");
        } else if (!pinyinStops.empty() && pos <= pinyinStops.back()) {
          const bool wasAtEnd = pinyinCursor + 1 == pinyinStops.size();
          pinyinCursor = std::upper_bound(pinyinStops.begin(), pinyinStops.end(), pos) - pinyinStops.begin() - 1;
          const bool atEnd = pinyinCursor + 1 == pinyinStops.size();
          if (wasAtEnd != atEnd) setPinyinCompletionEditing(!atEnd);
          eaten = true;
        }
        break;
      }
      case EnableCommitCaret:
        if (params->rgvarg[1].lVal != 1 || (params->rgvarg[0].lVal & ~supportsCommitCaret))
          return E_INVALIDARG;
        if (params->rgvarg[0].lVal & supportsCommitCaret) {
          commitCaretEnabled = true;
          api->set_property(session, commitCaretSupported, "1");
        }
        eaten = true;
        break;
      case LeaveEnglish:
        if (params->rgvarg[0].lVal || params->rgvarg[1].lVal)
          return E_INVALIDARG;
        api->set_option(session, "ascii_mode", false);
        eaten = true;
        break;
      case SetLanguage: {
        LONG lang = params->rgvarg[1].lVal, ascii = params->rgvarg[0].lVal;
        if ((lang == japaneseLanguage) != japanese) {
          api->set_property(session, surroundingContext, "");
          api->set_property(session, rightContext, "");
          api->set_property(session, appContext, "");
        }
        if ((lang == japaneseLanguage) != japanese &&
            !api->select_schema(session, lang == japaneseLanguage ? "finput_ja" : "finput_zh"))
          return E_FAIL;
        if (ascii)
          api->set_option(session, "ascii_mode", true);
        break;
      }
      case Key:
      case GridKey: {
        if (editPinyin(params->rgvarg[1].lVal, params->rgvarg[0].lVal)) {
          eaten = true;
          grid = op == GridKey && params->rgvarg[0].lVal == 4 && params->rgvarg[1].lVal != 0xff08;
          break;
        }
        // Sample the preference at the start of a reading so a settings change
        // cannot shift the candidates under an ongoing selection.
        const char *currentInput = api->get_input(session);
        if (!japanese && (!currentInput || !*currentInput)) setPinyinCompletionEditing(false);
        if (op == Key && !(params->rgvarg[0].lVal & (1 << 30)) &&
            (!currentInput || !*currentInput)) {
          bool hide = !readAppearancePtr(data / L"appearance.ini")->emoji;
          if (hide != bool(api->get_option(session, hideEmoji)))
            api->set_option(session, hideEmoji, hide);
        }
        if (op == GridKey) {
          cachedGridPageSize = candidateGridLayout(*readAppearancePtr(data / L"appearance.ini")).size();
          api->set_property(session, gridPage, std::to_string(cachedGridPageSize).c_str());
        }
        if (!pinyinStops.empty() && pinyinCursor + 1 == pinyinStops.size())
          pinyinCursor = std::string::npos;
        eaten = api->process_key(session, params->rgvarg[1].lVal,
                                 params->rgvarg[0].lVal);
        if (op == GridKey) {
          char result[16]{};
          // Keep the menu expanded while Ctrl is pressed or released on its own,
          // or while moving the preedit caret with Ctrl+Left/Right.
          grid = params->rgvarg[1].lVal == 0xffe3 ||
                 (eaten && params->rgvarg[0].lVal == 4 &&
                  (params->rgvarg[1].lVal == 0xff51 || params->rgvarg[1].lVal == 0xff53)) ||
                 (api->get_property(session, gridPage, result, sizeof(result)) &&
                  strcmp(result, gridPaged) == 0);
          api->set_property(session, gridPage, "");
        }
        break;
      }
      case Cancel:
        api->clear_composition(session);
        api->set_property(session, surroundingContext, "");
        api->set_property(session, rightContext, "");
        api->set_property(session, appContext, "");
        ++cancelCount;
        api->set_property(session, "finput_replace_seq",
                          params->rgvarg[1].lVal == 1 ? std::to_string(cancelCount).c_str() : "");
        api->set_property(session, cancelSeq, std::to_string(cancelCount).c_str());
        break;
      case SegmentHit:
        if (*layout) {
          api->set_property(session, segmentHit, std::to_string(params->rgvarg[1].lVal).c_str());
          eaten = api->process_key(session, 0xffd5, 0); // F24
          api->set_property(session, segmentHit, "");
        } else
          eaten = api->process_key(session, 0xff09, 0);
        break;
      case Choose:
      case ChooseAbsolute:
        if (*layout) {
          int i = params->rgvarg[1].lVal;
          RIME_STRUCT(RimeContext, menu);
          if (!api->get_context(session, &menu))
            break;
          int current = menu.menu.highlighted_candidate_index;
          if (op == ChooseAbsolute)
            current += menu.menu.page_no * menu.menu.page_size;
          bool selected = menu.menu.num_candidates && current == i;
          api->free_context(&menu);
          if (!selected)
            selected = op == Choose ? api->highlight_candidate_on_current_page(session, i)
                                    : api->highlight_candidate(session, i);
          if (selected) {
            api->set_property(session, segmentHit, std::to_string(StudioAction::AcceptPick).c_str());
            eaten = api->process_key(session, 0xffd5, 0); // F24
            api->set_property(session, segmentHit, "");
          } else {
            eaten = false;
          }
          break;
        }
        if (op == ChooseAbsolute) {
          eaten = api->select_candidate(session, params->rgvarg[1].lVal);
          break;
        }
        eaten = api->select_candidate_on_current_page(session,
                                                      params->rgvarg[1].lVal);
        break;
      case Grid: {
        if (!RIME_API_AVAILABLE(api, highlight_candidate))
          return E_NOTIMPL;
        int target = params->rgvarg[1].lVal;
        // Down into a short final row lands on its last candidate.
        for (int i = 0; i <= params->rgvarg[0].lVal && target >= 0; ++i, --target)
          if (api->highlight_candidate(session, target)) {
            if (japanese && !english && !*layout)
              api->set_property(session, jaPreview, "1");
            break;
          }
        eaten = true;
        break;
      }
      default:
        return DISP_E_MEMBERNOTFOUND;
      }
      flushUserAppearance(session);
      char schema[128]{};
      api->get_current_schema(session, schema, sizeof(schema));
      japanese = strcmp(schema, "finput_ja") == 0;
      english = api->get_option(session, "ascii_mode");
      lastActiveJapanese.store(japanese, std::memory_order_relaxed);
      RIME_STRUCT(RimeContext, c);
      RIME_STRUCT(RimeCommit, commit);
      bool hasContext = api->get_context(session, &c),
           hasCommit = api->get_commit(session, &commit);
      readLayout();
      const char *raw = api->get_input(session);
      const bool composing = raw && *raw;
      const bool hasRaw = !english && raw && strchr(raw, '\x1e');
      const bool rawActive = hasRaw && rawModeActive(raw);
      std::wstring preedit = compositionText(c.composition.preedit);
      if (rawActive && preedit.empty())
        preedit = L"\u00b7";
      if (pinyinStops.empty() || hasCommit || op == Cancel || op == SetLanguage)
        pinyinCursor = std::string::npos;
      const bool editablePinyin = !japanese && !english && !*layout && !hasRaw;
      // Removing the last literal can hand an in-progress edit back to the
      // regular pinyin editor. Only accept a cursor for this exact reading.
      if (editablePinyin && composing && pinyinStops.empty()) {
        char saved[2048]{};
        if (api->get_property(session, "finput_raw_cursor", saved, sizeof(saved)) && *saved) {
          if (const char *sep = strchr(saved, ':'); sep && strcmp(sep + 1, raw) == 0)
            pinyinCursor = static_cast<size_t>(atoi(saved));
          api->set_property(session, "finput_raw_cursor", "");
        }
      }
      int pinyinCaret = updatePinyinStops(raw, preedit, editablePinyin);
      const bool midPinyinEdit =
          editablePinyin && !pinyinStops.empty() && pinyinCursor + 1 < pinyinStops.size();
      if (!midPinyinEdit && setPinyinCompletionEditing(false)) {
        if (hasContext)
          api->free_context(&c);
        RIME_STRUCT_CLEAR(c);
        hasContext = api->get_context(session, &c);
        preedit = compositionText(c.composition.preedit);
        pinyinCaret = updatePinyinStops(raw, preedit, editablePinyin);
      }
      std::vector<std::wstring> fields;
      fields.reserve(6 + c.menu.num_candidates);
      fields.emplace_back(op == GridKey && grid ? (eaten ? L"grid" : L"grid-pass") : eaten ? L"1" : L"0");
      fields.push_back(wide(schema));
      fields.emplace_back(english ? L"1" : L"0");
      fields.push_back(compositionText(commit.text));
      fields.push_back(std::move(preedit));
      fields.emplace_back(); // Encoded menu metadata follows candidate collection.
      std::wstring customFlags, modelFlags;
      bool numericMenu = false;
      auto appendCandidate = [&](const RimeCandidate &candidate) {
        fields.push_back(compositionText(candidate.text));
        std::string_view comment = candidate.comment ? candidate.comment : "";
        const bool model = comment.substr(0, modelWordPrefix.size()) == modelWordPrefix;
        if (model)
          comment.remove_prefix(modelWordPrefix.size());
        numericMenu |= comment == "finput_numeric";
        const CandidateMark mark = comment == userWord ? UserWordMark :
                                    comment == promotedWord ? LearnedWordMark :
                                    comment == "finput_completion" ? CompletionMark : NoMark;
        customFlags += wchar_t(L'0' + mark);
        modelFlags += model ? L'1' : L'0';
      };
      int selectedIndex = c.menu.highlighted_candidate_index;
      MenuMetaWire meta;
      if (grid && c.menu.num_candidates) {
        selectedIndex = c.menu.page_no * c.menu.page_size + c.menu.highlighted_candidate_index;
        const int gridPageSize = cachedGridPageSize
                                     ? cachedGridPageSize
                                     : candidateGridLayout(*readAppearancePtr(data / L"appearance.ini")).size();
        RimeCandidateListIterator it{};
        if (api->candidate_list_from_index(session, &it, selectedIndex - selectedIndex % gridPageSize)) {
          for (int i = 0; i < gridPageSize && api->candidate_list_next(&it); ++i)
            appendCandidate(it.candidate);
          meta.gridPages = selectedIndex / gridPageSize + 1;
          // Seeking to a distant page forces Rime to generate every candidate
          // before it. Show the current page and one known successor.
          if (customFlags.size() == static_cast<size_t>(gridPageSize) && api->candidate_list_next(&it))
            ++meta.gridPages;
          api->candidate_list_end(&it);
        }
      } else {
        for (int i = 0; i < c.menu.num_candidates; i++)
          appendCandidate(c.menu.candidates[i]);
      }
      meta.pinyinCaret = pinyinCaret;
      if (*layout && !english) {
        char caret[16]{};
        if (api->get_property(session, "finput_segment_caret", caret, sizeof(caret)) && *caret)
          meta.pinyinCaret = atoi(caret);
      } else if (hasRaw && !rawActive) {
        char caret[16]{};
        if (api->get_property(session, "finput_raw_caret", caret, sizeof(caret)) && *caret) {
          const int pos = atoi(caret);
          if (pos >= 0 && static_cast<size_t>(pos) <= fields[4].size())
            meta.pinyinCaret = pos;
        }
      } else if (japanese && !english && !hasRaw && !numericMenu && composing) {
        char caret[2048]{};
        if (api->get_property(session, "finput_ja_caret", caret, sizeof(caret)) && *caret) {
          if (const char *tab = strchr(caret, '\t'); tab && wide(tab + 1) == fields[4]) {
            char *end = nullptr;
            const long pos = strtol(caret, &end, 10);
            if (end == tab && pos >= 0 && pos <= static_cast<long>(fields[4].size()))
              meta.pinyinCaret = static_cast<int>(pos);
          }
        }
      }
      if (hasCommit || (!composing && (op == Key || op == GridKey)))
        api->set_property(session, rightContext, "");
      char pairBuffer[64]{};
      if (commitCaretEnabled && api->get_property(session, commitPair, pairBuffer, sizeof(pairBuffer)) &&
          *pairBuffer) {
        api->set_property(session, commitPair, "");
        const auto pair = wide(pairBuffer);
        const auto tab = pair.find(L'\t');
        auto &text = fields[3];
        if (hasCommit && tab != std::wstring::npos && tab && tab < pair.size() - 1 &&
            text.size() >= tab && text.compare(text.size() - tab, tab, pair, 0, tab) == 0) {
          text.append(pair, tab + 1, std::wstring::npos);
          meta.commitBack = static_cast<LONG>(pair.size() - tab - 1);
        }
      }
      meta.index = selectedIndex;
      meta.customFlags = std::move(customFlags);
      meta.modelFlags = std::move(modelFlags);
      if (*layout) {
        meta.layout = wide(layout);
        if (!grid && c.menu.num_candidates > 0 && c.menu.page_size > 0) {
          const int knownPages = c.menu.page_no + (c.menu.is_last_page ? 1 : 2);
          if (knownPages > 1)
            meta.layout += L"\nP:" + std::to_wstring(c.menu.page_no) + L":" + std::to_wstring(knownPages);
        }
      } else {
        const size_t rawLen = raw ? strlen(raw) : 0;
        const bool hasLower = raw && strpbrk(raw, "abcdefghijklmnopqrstuvwxyz") != nullptr;
        bool jaKanaUpper = false;
        if (japanese && raw && rawLen > 0 && rawLen <= kMaxStudioInputBytes && !hasLower &&
            strspn(raw, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ'_-") == rawLen) {
          char propBuf[kMaxStudioInputBytes + 8]{};
          jaKanaUpper =
              (api->get_property(session, "finput_ja_hiragana", propBuf, sizeof(propBuf)) && strcmp(propBuf, raw) == 0) ||
              (api->get_property(session, "finput_ja_katakana", propBuf, sizeof(propBuf)) && strcmp(propBuf, raw) == 0);
        }
        bool hasHint = raw && rawLen > 0 && rawLen <= kMaxStudioInputBytes && (hasLower || jaKanaUpper) &&
                       strspn(raw, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789'_-, .!?;:()") == rawLen &&
                       strchr(raw, ' ') == nullptr &&
                       c.menu.num_candidates;
        if (hasRaw && !rawActive && rawLen <= kMaxStudioInputBytes && c.menu.num_candidates) {
          bool literal = false;
          for (const char *p = raw; *p; ++p) {
            if (*p == '\x1e') literal = true;
            else if (*p == '\x1f') literal = false;
            else if (!literal && *p >= 'a' && *p <= 'z') { hasHint = true; break; }
          }
        }
        const bool directSelect = japanese && api->get_option(session, jaDirectSelect);
        if (rawActive)
          meta.hint = MenuHint::RawMode;
        else if (numericMenu)
          meta.hint = MenuHint::Numeric;
        else if (hasHint)
          meta.hint = (japanese && !directSelect) ? MenuHint::SegmentAndCtrlDigit : MenuHint::SegmentOnly;
        else if (japanese && !directSelect && c.menu.num_candidates > 0)
          meta.hint = MenuHint::CtrlDigitOnly;
      }
      fields[5] = encodeMenuMeta(meta);
      if (hasContext)
        api->free_context(&c);
      if (hasCommit)
        api->free_commit(&commit);
      return snapshotResult(fields, out);
    } catch (...) {
      return E_FAIL;
    }
  }
};
