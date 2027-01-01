#pragma once
#include "candidate_element.hpp"
#include "caps_gesture.hpp"
#include "display_attributes.hpp"
#include "engine_channel.hpp"
#include "immersive_cue.hpp"
#include "language_button.hpp"
#include "mode_indicator.hpp"
#include "popup.hpp"
#include "profile_switcher.hpp"
#include "voice_draft.hpp"
#include <deque>
#include <functional>
inline HMODULE module;
inline std::atomic<long> instances{0};
// MinGW declares GUID_PROP_LANGID but does not provide it in libuuid.
inline const GUID textLanguageProperty = {
    0x3280ce20, 0x8032, 0x11d2, {0xb6, 0x03, 0x00, 0x10, 0x5a, 0x27, 0x99, 0xb5}};
#ifndef __ITfTextInputProcessorEx_INTERFACE_DEFINED__
// MinGW's msctf.h does not yet declare this Windows Vista interface.
struct ITfTextInputProcessorEx : public ITfTextInputProcessor {
  virtual HRESULT STDMETHODCALLTYPE ActivateEx(ITfThreadMgr *tm, TfClientId id,
                                               DWORD flags) = 0;
};
inline const GUID IID_ITfTextInputProcessorEx = {
    0x6e4e2102, 0xf9cd, 0x433d, {0xb4, 0x96, 0x30, 0x3c, 0xe0, 0x3a, 0x65, 0x07}};
#endif
#ifndef __ITfTextLayoutSink_INTERFACE_DEFINED__
enum TfLayoutCode { TF_LC_CREATE = 0, TF_LC_CHANGE = 1, TF_LC_DESTROY = 2 };
struct ITfTextLayoutSink : public IUnknown {
  virtual HRESULT STDMETHODCALLTYPE OnLayoutChange(ITfContext *pic, TfLayoutCode lcode,
                                                   ITfContextView *pView) = 0;
};
inline const GUID IID_ITfTextLayoutSink = {
    0x2af2d06a, 0xdd5b, 0x4927, {0xa0, 0xb4, 0x54, 0xf1, 0x9c, 0x91, 0xfa, 0xde}};
#endif
class Edit final : public ITfEditSession {
  std::atomic<ULONG> refs{1};
  std::function<HRESULT(TfEditCookie)> edit;

public:
  Edit(std::function<HRESULT(TfEditCookie)> f) : edit(std::move(f)) {}
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **p) override {
    *p = nullptr;
    if (id != IID_IUnknown && id != IID_ITfEditSession)
      return E_NOINTERFACE;
    *p = this;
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
  HRESULT STDMETHODCALLTYPE DoEditSession(TfEditCookie ec) override {
    return edit(ec);
  }
};
inline int keySym(WPARAM vk, LPARAM lp, bool ignoreCaps, bool &kanaLock) {
  kanaLock = false;
  switch (vk) {
  case VK_SHIFT:
    return ((lp >> 16) & 0xff) == 0x36 ? 0xffe2 : 0xffe1;
  case VK_LSHIFT:
    return 0xffe1;
  case VK_RSHIFT:
    return 0xffe2;
  case VK_CONTROL:
  case VK_LCONTROL:
  case VK_RCONTROL:
    return 0xffe3;
  case VK_ESCAPE:
    return 0xff1b;
  case VK_BACK:
    return 0xff08;
  case VK_RETURN:
    return 0xff0d;
  case VK_SPACE:
    return 32;
  case VK_TAB:
    return 0xff09;
  case VK_LEFT:
    return 0xff51;
  case VK_UP:
    return 0xff52;
  case VK_RIGHT:
    return 0xff53;
  case VK_DOWN:
    return 0xff54;
  case VK_PRIOR:
    return 0xff55;
  case VK_NEXT:
    return 0xff56;
  case VK_HOME:
    return 0xff50;
  case VK_END:
    return 0xff57;
  case VK_DELETE:
    return 0xffff;
  }
  if (vk >= VK_F1 && vk <= VK_F13)
    return 0xffbe + int(vk - VK_F1);
  BYTE keys[256]{};
  if (!GetKeyboardState(keys))
    return 0;
  HKL layout = GetKeyboardLayout(0);
  // The Japanese layout can return halfwidth kana before any IME handles
  // the key. Both Finput modes need the Latin key from the same layout.
  if (PRIMARYLANGID(LOWORD(reinterpret_cast<ULONG_PTR>(layout))) == LANG_JAPANESE) {
    kanaLock = (keys[VK_KANA] & 0x81) != 0;
    keys[VK_KANA] = 0;
  }
  if (ignoreCaps)
    keys[VK_CAPITAL] = 0;
  keys[VK_CONTROL] = keys[VK_LCONTROL] = keys[VK_RCONTROL] = 0;
  wchar_t text[8];
  int n =
      ToUnicodeEx(vk, (lp >> 16) & 255, keys, text, 8, 4, layout);
  return n == 1 && text[0] >= 32 && text[0] < 127 ? text[0] : 0;
}
// Versioned in-process ABI. Never pass C++ containers or transfer heap
// ownership between independently built (statically linked) DLLs.
struct TipV1 : ITfTextInputProcessorEx {
  using Poll = void (WINAPI *)(IUnknown *);
  virtual BOOL STDMETHODCALLTYPE Watch(IUnknown *, Poll) = 0;
  virtual BOOL STDMETHODCALLTYPE Idle(DWORD *mode) = 0;
  virtual void STDMETHODCALLTYPE Restore(DWORD mode) = 0;
};

class Tip final : public TipV1,
                  public ITfDisplayAttributeProvider,
                  public ITfKeyEventSink,
                  public ITfThreadFocusSink,
                  public ITfCompositionSink,
                  public ITfActiveLanguageProfileNotifySink,
                  public ITfThreadMgrEventSink,
                  public ITfMouseSink,
                  public ITfTextLayoutSink {
  friend struct CompositionTest;
  std::atomic<ULONG> refs{1};
  Ptr<ITfThreadMgr> manager;
  EngineChannel channel;
  preedit::Attributes attributes;
  bool uiLess = false;
  Ptr<ITfUIElementMgr> uiManager;
  Ptr<CandidateElement> candidateElement;
  static constexpr DWORD noCandidateElement = DWORD(-1);
  DWORD candidateId = noCandidateElement;
  struct Selection {
    Ptr<ITfRange> range;
    TF_SELECTIONSTYLE style{};
  };
  struct WriteTarget {
    Ptr<ITfComposition> composition;
    std::shared_ptr<Selection> selection;
  };
  struct Document {
    struct Write {
      Snapshot state;
      std::shared_ptr<WriteTarget> target;
      bool commitWritten = false, commitOnly = false, startsPreedit = false;
    };
    Ptr<ITfContext> context;
    Ptr<ITfComposition> composition;
    uint64_t generation = 0;
    HWND pendingCellEditor = nullptr;
    std::wstring reading;
    bool rawPlaceholder = false;
    int candidates = 0, gridIndex = -1;
    bool idleBoundary = false;
    // Only a plain Backspace at the end of our own last commit can start a
    // correction. Compare host text again when typing resumes (probes repeat).
    std::wstring lastWord, beforeDeletion;
    ULONGLONG lastWordAt = 0;
    bool deletingWord = false;
    bool segmented = false, numeric = false, ctrlDigit = false, terminated = false, hasCaret = false, hasSnapshot = false;
    bool layoutQueued = false;
    bool writeQueued = false, writing = false, closeAfterWrites = false;
    unsigned retries = 0, capturingTargets = 0;
    std::deque<Write> writes;
    bool hasPendingCommit() const {
      return std::any_of(writes.begin(), writes.end(),
                         [](const Write &w) { return !w.state.commit.empty(); });
    }
    DWORD layoutCookie = TF_INVALID_COOKIE;
    DWORD mouseCookie = TF_INVALID_COOKIE;
    int pinyinCaret = -1;
    RECT caret{};
    Snapshot lastSnapshot;
  };
  std::shared_ptr<Document> current;
  std::vector<std::shared_ptr<Document>> retiredWrites;
  uint64_t editGeneration = 0;
  unsigned outstandingEdits = 0;
  Ptr<LanguageButton> button;
  CandidateWindow popup;
  ModeIndicator modeIndicator;
  ImmersiveCue immersiveCue;
  static constexpr UINT modeIndicatorMessage = WM_APP + 3;
  static constexpr UINT capsTapMessage = WM_APP + 4;
  static constexpr UINT shiftUpMessage = WM_APP + 5;
  static constexpr UINT immersiveTriggerMessage = WM_APP + 6;
  static constexpr UINT altShiftTapMessage = WM_APP + 7;
  static constexpr UINT_PTR modeClickTimer = 1;
  static constexpr UINT_PTR writeRetryTimer = 2;
  static constexpr UINT_PTR immersiveHoldTimer = 3;
  static constexpr UINT_PTR immersiveCueTimer = 4;
  static constexpr unsigned maxWriteRetries = 3;
  bool writeRetryArmed = false;
  static constexpr UINT defaultModeClickDelayMs = 500;
  static constexpr UINT maxModeClickDelayMs = 1000;
  UINT_PTR modeIndicatorRequest = 0;
  UINT_PTR immersiveCueRequest = 0;
  TfClientId client = 0;
  DWORD focusCookie = TF_INVALID_COOKIE, profileCookie = TF_INVALID_COOKIE;
  DWORD threadFocusCookie = TF_INVALID_COOKIE;
  ProfileSwitcher<Tip> switcher;
  HWND profileWindow = nullptr;
  IUnknown *loader = nullptr; // borrowed until Deactivate
  Poll poll = nullptr;
  static constexpr UINT_PTR updateTimer = 5;
  ULONGLONG lastInput = 0;
  unsigned keyDepth = 0;
  Ptr<ITfComposition> voiceComposition;
  Ptr<ITfContext> voiceContext;
  HWND voiceSender = nullptr;
  DWORD voiceSession = 0;
  std::wstring voiceText;
  bool active = false, english = false, japanese = false, usesDefaultMode = false;
  bool inputDefaultPending = false, hadConfiguredDefault = false;
  bool modeClickPending = false;
  ULONGLONG modeClickAt = 0;
  static const std::wstring &processName() {
    static const std::wstring name = [] {
      std::wstring path(32768, L'\0');
      DWORD size = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
      path.resize(size);
      return size ? fs::path(path).filename().wstring() : std::wstring();
    }();
    return name;
  }
  // A bounded local bucket id, not an application path or window title.
  static const std::wstring &applicationBucket() {
    static const std::wstring id = [] {
      auto name = processName();
      if (name.empty()) return std::wstring();
      CharLowerBuffW(name.data(), static_cast<DWORD>(name.size()));
      uint64_t hash = 14695981039346656037ULL;
      for (auto ch : name) hash = (hash ^ ch) * 1099511628211ULL;
      std::wstring key(16, L'0');
      for (auto i = key.size(); i; --i, hash >>= 4)
        key[i - 1] = L"0123456789abcdef"[hash & 15];
      return key;
    }();
    return id;
  }
  static bool isSecureDesktopName(const wchar_t *name) {
    return name && _wcsicmp(name, L"Winlogon") == 0;
  }
  static bool onSecureDesktop() {
    HDESK desktop = GetThreadDesktop(GetCurrentThreadId());
    if (!desktop)
      return false;
    wchar_t name[64]{};
    DWORD needed = 0;
    return GetUserObjectInformationW(desktop, UOI_NAME, name, sizeof(name), &needed) &&
           isSecureDesktopName(name);
  }
  static bool isCredentialHostName(const wchar_t *name) {
    return name && (!_wcsicmp(name, L"consent.exe") ||
                    !_wcsicmp(name, L"CredentialUIBroker.exe") ||
                    !_wcsicmp(name, L"LogonUI.exe") ||
                    !_wcsicmp(name, L"LockApp.exe"));
  }
  // Terminal emulators forward committed text straight to the shell PTY, so
  // TSF cannot move the shell caret back between an auto-paired bracket.
  static bool isTerminalHostName(const wchar_t *name) {
    return name && (!_wcsicmp(name, L"WindowsTerminal.exe") ||
                    !_wcsicmp(name, L"OpenConsole.exe") ||
                    !_wcsicmp(name, L"conhost.exe") ||
                    !_wcsicmp(name, L"mintty.exe") ||
                    !_wcsicmp(name, L"wezterm-gui.exe") ||
                    !_wcsicmp(name, L"alacritty.exe") ||
                    !_wcsicmp(name, L"ConEmu.exe") ||
                    !_wcsicmp(name, L"ConEmu64.exe"));
  }
  static bool excelProcess() {
    return !_wcsicmp(processName().c_str(), L"EXCEL.EXE");
  }
  bool excel = excelProcess();
  bool powerPoint = !_wcsicmp(processName().c_str(), L"POWERPNT.EXE");
  bool terminal = isTerminalHostName(processName().c_str());
  static bool enteringExcelCellEditor(ITfContext *context, HWND editor) {
    Ptr<ITfContextView> view;
    HWND sheet = nullptr;
    if (!editor || FAILED(context->GetActiveView(view.out())) || !view ||
        FAILED(view->GetWnd(&sheet)) || !sheet || !GetParent(sheet) ||
        GetParent(sheet) != GetParent(editor))
      return false;
    wchar_t sheetClass[16]{}, editorClass[16]{};
    return GetClassNameW(sheet, sheetClass, 16) && !wcscmp(sheetClass, L"EXCEL7") &&
           GetClassNameW(editor, editorClass, 16) && !wcscmp(editorClass, L"EXCEL6");
  }
  // Elevated processes cannot connect to a medium-integrity COM LocalServer32
  // without RPCSS spawning a duplicate broker that exits on its singleton mutex;
  // route them directly over the per-user named pipe instead.
  bool usePipe() const { return channel.usePipe(); }
  bool hasEngine() const { return channel.connected(); }
  HRESULT invokeEngine(Operation op, VARIANT *out, int a, int b) {
    return channel.invoke(op, out, a, b);
  }
  void disconnectEngine() { channel.disconnect(); }
  HRESULT connectEngine() { return channel.connect(module); }
  void invalidateUi() { channel.invalidateUi(); }
  const Appearance &ui() {
    const Appearance &a = channel.ui(module);
    hookCapsSwitch = a.capsSwitch;
    hookAltShiftSwitch = a.altShiftSwitch;
    return a;
  }
  static bool isPasswordControl(HWND hwnd) {
    if (!hwnd)
      return false;
    if (GetWindowLongW(hwnd, GWL_STYLE) & ES_PASSWORD)
      return true;
    return SendMessageW(hwnd, EM_GETPASSWORDCHAR, 0, 0) != 0;
  }
  static std::wstring sanitizeSurrounding(std::wstring_view raw) {
    std::wstring normalized;
    normalized.reserve(raw.size());
    for (size_t i = 0; i < raw.size(); ++i) {
      wchar_t ch = raw[i];
      if (ch == L'\r') {
        normalized.push_back(L'\n');
        if (i + 1 < raw.size() && raw[i + 1] == L'\n')
          ++i;
      } else if (ch == L'\n' || (ch >= 0x20 && ch != 0xFFFC)) {
        normalized.push_back(ch);
      }
    }
    // Stop at a blank-line paragraph break so unrelated prior paragraphs do not bias ranking.
    auto para = normalized.rfind(L"\n\n");
    if (para != std::wstring::npos)
      normalized.erase(0, para + 2);
    if (normalized.size() > inputPipe::maxContextChars) {
      size_t start = normalized.size() - inputPipe::maxContextChars;
      if (start < normalized.size() && normalized[start] >= 0xDC00 && normalized[start] <= 0xDFFF)
        ++start;
      normalized.erase(0, start);
    }
    return normalized;
  }
  bool readSurroundingContext(ITfContext *ctx, std::wstring &out,
                              LONG maxChars = inputPipe::maxContextChars, bool requireCaret = false,
                              std::wstring *after = nullptr) {
    out.clear();
    if (after) after->clear();
    if (!ctx || !active || onSecureDesktop() || isCredentialHostName(processName().c_str()))
      return false;
    HWND focus = GetFocus();
    if (isPasswordControl(focus))
      return !requireCaret; // Confirmed empty: clear any prior context.
    bool readable = false;
    std::wstring captured, suffix;
    auto *job = new Edit([ctx, maxChars, requireCaret, after, &suffix, &readable, &captured](TfEditCookie ec) {
      TF_SELECTION sel{};
      ULONG fetched = 0;
      if (ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched) != S_OK ||
          fetched != 1 || !sel.range)
        return S_FALSE;
      Ptr<ITfRange> range;
      *range.out() = sel.range;
      BOOL empty = FALSE;
      if (requireCaret && (range->IsEmpty(ec, &empty) != S_OK || !empty))
        return S_FALSE;
      Ptr<ITfRange> left;
      if (FAILED(range->Clone(left.out())) || !left || FAILED(left->Collapse(ec, TF_ANCHOR_START)))
        return S_FALSE;
      LONG shifted = 0;
      if (FAILED(left->ShiftStart(ec, -maxChars, &shifted, nullptr)))
        return S_FALSE;
      if (shifted < 0) {
        std::wstring buf(static_cast<size_t>(-shifted), L'\0');
        ULONG count = 0;
        if (FAILED(left->GetText(ec, 0, buf.data(), static_cast<ULONG>(buf.size()), &count)))
          return S_FALSE;
        buf.resize(count);
        captured = sanitizeSurrounding(buf);
      }
      // A failed right-side read must not discard usable left context.
      Ptr<ITfRange> right;
      if (after && SUCCEEDED(range->Clone(right.out())) && right &&
          SUCCEEDED(right->Collapse(ec, TF_ANCHOR_END)) &&
          SUCCEEDED(right->ShiftEnd(ec, maxRightChars, &shifted, nullptr)) && shifted > 0) {
        wchar_t buf[maxRightChars]{};
        ULONG count = 0;
        if (SUCCEEDED(right->GetText(ec, 0, buf, maxRightChars, &count))) {
          for (ULONG i = 0; i < count; ++i) {
            if (buf[i] < 32 || buf[i] == 0xfffc) break;
            suffix += buf[i];
          }
          if (!suffix.empty() && IS_HIGH_SURROGATE(suffix.back())) suffix.pop_back();
        }
      }
      readable = true;
      return S_OK;
    });
    HRESULT done = E_FAIL;
    HRESULT hr = ctx->RequestEditSession(client, job, TF_ES_SYNC | TF_ES_READ, &done);
    job->Release();
    if (FAILED(hr) || !readable)
      return false;
    if (after) *after = std::move(suffix);
    out = std::move(captured);
    return true;
  }
  static bool isProtocolError(HRESULT hr) {
    return hr == E_INVALIDARG || hr == DISP_E_MEMBERNOTFOUND ||
           hr == E_ACCESSDENIED || hr == E_NOTIMPL || hr == E_OUTOFMEMORY ||
           hr == HRESULT_FROM_WIN32(ERROR_BUSY);
  }
  static bool canRetryDisconnected(Operation op, HRESULT hr) {
    if (isProtocolError(hr) || hr == HRESULT_FROM_WIN32(ERROR_TIMEOUT))
      return false;
    return op == Key || op == State || op == Cancel ||
           op == SetLanguage || op == LeaveEnglish;
  }
  HRESULT ensureEngineReady() {
    for (int attempt = 0; attempt < 2; ++attempt) {
      const bool hadConnection = hasEngine();
      HRESULT hr = connectEngine();
      if (FAILED(hr))
        return hr;
      if (!channel.engineModeInitialized && (english || japanese)) {
        VARIANT initial{};
        hr = invokeEngine(SetLanguage, &initial,
                          japanese ? japaneseLanguage : chineseLanguage, english);
        VariantClear(&initial);
        if (FAILED(hr)) {
          disconnectEngine();
          if (attempt == 0 && hadConnection &&
              !isProtocolError(hr) && hr != HRESULT_FROM_WIN32(ERROR_TIMEOUT))
            continue;
          return hr;
        }
      }
      channel.engineModeInitialized = true;
      if (!terminal) {
        hr = channel.offerCommitCaret();
        if (FAILED(hr)) {
          if (attempt == 0 && hadConnection && !hasEngine() &&
              !isProtocolError(hr) && hr != HRESULT_FROM_WIN32(ERROR_TIMEOUT))
            continue;
          return hr;
        }
      }
      hr = channel.offerContext();
      if (FAILED(hr)) {
        if (attempt == 0 && hadConnection && !hasEngine() &&
            !isProtocolError(hr) && hr != HRESULT_FROM_WIN32(ERROR_TIMEOUT))
          continue;
        return hr;
      }
      return S_OK;
    }
    return E_FAIL;
  }
  HRESULT request(Operation op, int a, int b, Snapshot &state, bool *freshSession = nullptr) {
    VARIANT v{};
    for (int attempt = 0; attempt < 2; ++attempt) {
      const bool hadConnection = hasEngine();
      if (freshSession)
        *freshSession = !hadConnection;
      HRESULT hr = ensureEngineReady();
      if (FAILED(hr))
        return hr;
      hr = invokeEngine(op, &v, a, b);
      if (SUCCEEDED(hr))
        break;
      VariantClear(&v);
      if (!isProtocolError(hr))
        disconnectEngine();
      if (attempt == 0 && hadConnection && !hasEngine() && canRetryDisconnected(op, hr))
        continue;
      return hr;
    }
    if (v.vt != (VT_ARRAY | VT_BSTR) || !v.parray || SafeArrayGetDim(v.parray) != 1 ||
        v.parray->rgsabound[0].lLbound != 0) {
      VariantClear(&v);
      return E_FAIL;
    }
    const ULONG count = v.parray->rgsabound[0].cElements;
    BSTR *data = nullptr;
    if (count < 6 || count > 256 || FAILED(SafeArrayAccessData(v.parray, (void **)&data))) {
      VariantClear(&v);
      return E_FAIL;
    }
    if (std::find(data, data + count, nullptr) != data + count) {
      SafeArrayUnaccessData(v.parray);
      VariantClear(&v);
      return E_FAIL;
    }
    bool ateGridKey = op == GridKey && wcscmp(data[0], L"grid") == 0;
    bool keepGrid = ateGridKey || (op == GridKey && wcscmp(data[0], L"grid-pass") == 0);
    state.eaten = ateGridKey || wcscmp(data[0], L"1") == 0;
    state.ja = wcscmp(data[1], L"finput_ja") == 0;
    state.commitLanguage = state.ja ? japaneseLanguage : chineseLanguage;
    if (japanese != state.ja) {
      japanese = state.ja;
      publishInputLanguage();
    }
    state.en = wcscmp(data[2], L"1") == 0;
    english = state.en;
    state.commit = data[3];
    state.reading = data[4];
    state.words.reserve(count - 6);
    for (ULONG i = 6; i < count; i++)
      state.words.emplace_back(data[i]);
    // A legacy broker can still arm a post-commit menu on the caret handshake.
    // Preserve the commit and dismiss that menu before it can intercept keys.
    const bool legacyMenu = state.reading.empty() && wcsstr(data[5], L"\n~\n");
    if (legacyMenu)
      state.words.clear();
    else
      decodeMenuMeta(data[5], [&]() { return useJapaneseUI(ui()); }, state);
    state.grid = (op == Grid || keepGrid) && !state.words.empty();
    SafeArrayUnaccessData(v.parray);
    VariantClear(&v);
    if (legacyMenu) {
      VARIANT ignored{};
      if (FAILED(channel.invoke(Cancel, &ignored)))
        channel.disconnect();
      VariantClear(&ignored);
    }
    if (button)
      button->setMode(state.en, state.ja);
    return S_OK;
  }
  bool changeInputMode(bool targetEnglish, bool targetJapanese) {
    auto a = ui();
    if (!a.japaneseEnabled)
      targetJapanese = false;
    else if (!a.chineseEnabled)
      targetJapanese = true;
    if (english == targetEnglish && japanese == targetJapanese)
      return false;
    leave();
    if (hasEngine()) {
      Snapshot state;
      HRESULT hr = !targetEnglish && japanese == targetJapanese
          ? request(LeaveEnglish, 0, 0, state)
          : request(SetLanguage, targetJapanese ? japaneseLanguage : chineseLanguage, targetEnglish, state);
      if (SUCCEEDED(hr))
        return true;
    }
    japanese = targetJapanese;
    publishInputLanguage();
    english = targetEnglish;
    if (button)
      button->setMode(english, japanese);
    return true;
  }
  void followProfile(LANGID lang) {
    cancelPendingModeClick();
    switcher.pendingLanguage = 0;
    switcher.pendingSince = 0;
    switcher.clearPending();
    switcher.profileLanguage = lang;
    usesDefaultMode = false;
    changeInputMode(false, lang == japaneseLanguage);
  }
  static InputMode displayInputMode(LANGID displayLanguage) {
    LANGID primary = PRIMARYLANGID(displayLanguage);
    if (primary == LANG_CHINESE)
      return InputMode::Chinese;
    if (primary == LANG_JAPANESE)
      return InputMode::Japanese;
    return InputMode::English;
  }
  bool applyInputDefault() {
    if (!inputDefaultPending)
      return false;
    invalidateUi();
    auto appearance = ui();
    // Leave the request pending: the next focus notification retries once the
    // broker can serve the appearance to an AppContainer host.
    if (channel.sandboxed && !channel.sandboxAppearanceLoaded)
      return false;
    inputDefaultPending = false;
    auto configured = appearance.appInputMode(processName());
    if (!configured)
      configured = appearance.defaultInputMode;
    if (!configured && !hadConfiguredDefault)
      return false;
    hadConfiguredDefault = configured.has_value();
    InputMode mode = configured.value_or(displayInputMode(GetUserDefaultUILanguage()));
    usesDefaultMode = true;
    return changeInputMode(mode == InputMode::English,
                           mode == InputMode::Japanese || (mode == InputMode::English && japanese));
  }
  void onProfileLanguage(LANGID lang) {
    if (switcher.pendingLanguage == lang) {
      // The posted switch will finish and replay once edits can be written.
      switcher.lastProfileLanguage = switcher.profileLanguage = lang;
      return;
    }
    // TSF can announce the initial profile after Activate. Record it without
    // resetting the default mode or an existing Shift toggle on focus changes.
    if (switcher.lastProfileLanguage &&
        (lang != switcher.lastProfileLanguage || lang != switcher.profileLanguage ||
         (!usesDefaultMode && japanese != (lang == japaneseLanguage))))
      followProfile(lang);
    switcher.lastProfileLanguage = switcher.profileLanguage = lang;
  }
  static HRESULT getProfiles(ITfInputProcessorProfiles **out) {
    return ProfileSwitcher<Tip>::getProfiles(out);
  }
  static HRESULT activateProfile(LANGID lang, LANGID previous) {
    return ProfileSwitcher<Tip>::activateProfile(lang, previous);
  }
  static void allowAnyForegroundWindow() {
#ifndef ASFW_ANY
    constexpr DWORD ASFW_ANY = static_cast<DWORD>(-1);
#endif
    AllowSetForegroundWindow(ASFW_ANY);
  }
  void openSettingsNow() { channel.openSettingsNow(module); }
  void openSettings() {
    cancelPendingModeClick();
    allowAnyForegroundWindow();
    if (ensureWindow() && PostMessageW(profileWindow, WM_APP + 2, 0, 0))
      return;
    openSettingsNow();
  }
  void toggleLanguage() {
    auto a = ui();
    if (!a.chineseEnabled || !a.japaneseEnabled)
      return;
    queueProfile(japanese ? chineseLanguage : japaneseLanguage);
  }
  // Only replace text still owned by this draft. The application may have
  // edited the range or terminated its composition between recognition passes.
  static bool draftTextMatches(ITfRange *range, TfEditCookie ec, const std::wstring &expected) {
    std::wstring actual(expected.size() + 1, L'\0');
    ULONG count = 0;
    if (range->GetText(ec, 0, actual.data(), actual.size(), &count) != S_OK)
      return false;
    actual.resize(count);
    return actual == expected;
  }

  void discardVoiceDraft() {
    auto composition = voiceComposition.detach();
    auto context = voiceContext.detach();
    if (!composition || !context)
      return;
    auto text = std::exchange(voiceText, {});
    auto job = new Edit([composition, text](TfEditCookie ec) {
      Ptr<ITfRange> range;
      if (composition->GetRange(range.out()) == S_OK && range && draftTextMatches(range, ec, text))
        range->SetText(ec, 0, L"", 0);
      return composition->EndComposition(ec);
    });
    HRESULT done;
    context->RequestEditSession(client, job, TF_ES_ASYNCDONTCARE | TF_ES_READWRITE, &done);
    job->Release();
  }

  voice::DraftReply writeVoiceDraft(TfEditCookie ec, ITfContext *target, HWND sender,
                                   const voice::DraftHeader &header, const std::wstring &text) {
    using namespace voice;
    auto selection = readSelection(target, ec);
    BOOL empty = FALSE;
    if (header.action == DraftAction::EraseSuffix) {
      if (!selection || text.empty() || selection->range->IsEmpty(ec, &empty) != S_OK || !empty)
        return DraftReply::Mismatch;
      // Host text stores represent VK_RETURN as \r\n (Edit/Notepad), \r (RichEdit/Word), or \n.
      auto tryMatch = [&](const std::wstring &candidate, Ptr<ITfRange> &matched) -> bool {
        matched.reset();
        if (selection->range->Clone(matched.out()) != S_OK || !matched)
          return false;
        LONG moved = 0;
        const LONG length = static_cast<LONG>(candidate.size());
        if (matched->ShiftStart(ec, -length, &moved, nullptr) != S_OK || moved != -length ||
            !draftTextMatches(matched, ec, candidate)) {
          matched.reset();
          return false;
        }
        return true;
      };
      Ptr<ITfRange> eraseRange;
      bool matched = tryMatch(text, eraseRange);
      if (!matched && text.find(L'\n') != std::wstring::npos) {
        std::wstring crlf, cr;
        crlf.reserve(text.size() + 8);
        cr.reserve(text.size());
        for (wchar_t ch : text) {
          if (ch == L'\n') {
            crlf += L"\r\n";
            cr.push_back(L'\r');
          } else {
            crlf.push_back(ch);
            cr.push_back(ch);
          }
        }
        matched = tryMatch(crlf, eraseRange) || tryMatch(cr, eraseRange);
      }
      if (!matched || !eraseRange)
        return DraftReply::Mismatch;
      if (eraseRange->SetText(ec, 0, L"", 0) != S_OK || eraseRange->Collapse(ec, TF_ANCHOR_START) != S_OK)
        return DraftReply::Uncertain;
      TF_SELECTION caret{eraseRange, {TF_AE_NONE, FALSE}};
      return target->SetSelection(ec, 1, &caret) == S_OK ? DraftReply::Applied : DraftReply::Uncertain;
    }
    if (!selection || selection->range->IsEmpty(ec, &empty) != S_OK || !empty)
      return DraftReply::Unavailable;
    if (header.action == DraftAction::Begin) {
      Ptr<ITfContextComposition> cc;
      if (voiceComposition || target->QueryInterface(IID_ITfContextComposition,
          (void **)cc.out()) != S_OK || !cc ||
          cc->StartComposition(ec, selection->range, this, voiceComposition.out()) != S_OK ||
          !voiceComposition)
        return DraftReply::Unavailable;
      voiceContext.keep(target);
      voiceSession = header.session;
      voiceSender = sender;
      voiceText.clear();
    }
    Ptr<ITfRange> range;
    LONG offset = -1;
    if (!voiceComposition || voiceComposition->GetRange(range.out()) != S_OK || !range ||
        selection->range->CompareEnd(ec, range, TF_ANCHOR_END, &offset) != S_OK || offset ||
        !draftTextMatches(range, ec, voiceText))
      return DraftReply::Unavailable;
    if (range->SetText(ec, 0, text.c_str(), text.size()) != S_OK)
      return DraftReply::Uncertain;
    if (!voiceComposition)
      return DraftReply::Uncertain;
    voiceText = text;
    if (range->Collapse(ec, TF_ANCHOR_END) != S_OK)
      return DraftReply::Uncertain;
    TF_SELECTION caret{range, {TF_AE_NONE, FALSE}};
    if (target->SetSelection(ec, 1, &caret) != S_OK || !voiceComposition)
      return DraftReply::Uncertain;
    if (header.action == DraftAction::Finish) {
      auto ended = voiceComposition.detach();
      voiceContext.reset();
      voiceText.clear();
      if (ended->EndComposition(ec) != S_OK)
        return DraftReply::Uncertain;
    }
    return DraftReply::Applied;
  }

  voice::DraftReply receiveVoiceDraft(HWND sender, const COPYDATASTRUCT &data) {
    using namespace voice;
    if (!data.lpData || data.cbData < sizeof(DraftHeader) ||
        data.cbData > sizeof(DraftHeader) + maxDraftChars * sizeof(wchar_t) ||
        (data.cbData - sizeof(DraftHeader)) % sizeof(wchar_t))
      return DraftReply::Unavailable;
    DraftHeader header;
    memcpy(&header, data.lpData, sizeof(header));
    if (header.action > DraftAction::EraseSuffix || !header.session || !sender)
      return DraftReply::Unavailable;
    const bool begin = header.action == DraftAction::Begin || header.action == DraftAction::EraseSuffix;
    if (!begin && (!voiceComposition || sender != voiceSender || header.session != voiceSession))
      return DraftReply::Unavailable;
    if (header.action == DraftAction::Discard) {
      discardVoiceDraft();
      return DraftReply::Applied;
    }
    Ptr<ITfDocumentMgr> doc;
    Ptr<ITfContext> ctx;
    auto focused = [&] {
      return active && manager && HandleToULong(GetFocus()) == header.focus &&
             hasForegroundFocus() && manager->GetFocus(doc.out()) == S_OK && doc &&
             doc->GetTop(ctx.out()) == S_OK && ctx && acceptsInput(ctx);
    };
    if (!focused() || outstandingEdits || (current && (current->composition || !current->writes.empty())) ||
        (begin ? bool(voiceComposition) : voiceContext != ctx))
      return DraftReply::Unavailable;
    const auto chars = (data.cbData - sizeof(header)) / sizeof(wchar_t);
    std::wstring text(static_cast<const wchar_t *>(data.lpData) + sizeof(header) / sizeof(wchar_t), chars);
    auto reply = DraftReply::Unavailable;
    Ptr<ITfContext> target;
    target.keep(ctx);
    auto job = new Edit([&](TfEditCookie ec) -> HRESULT {
      if (!focused() || ctx != target)
        return S_FALSE;
      reply = writeVoiceDraft(ec, target, sender, header, text);
      return S_OK;
    });
    HRESULT done = E_FAIL;
    target->RequestEditSession(client, job, TF_ES_SYNC | TF_ES_READWRITE, &done);
    job->Release();
    if (reply != DraftReply::Applied && voiceComposition)
      discardVoiceDraft();
    return reply;
  }

  static LRESULT CALLBACK profileProc(HWND window, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE)
      SetWindowLongPtrW(window, GWLP_USERDATA,
          (LONG_PTR)((CREATESTRUCTW *)lp)->lpCreateParams);
    if (msg == EngineChannel::themeReadyMessage) {
      auto tip = reinterpret_cast<Tip *>(GetWindowLongPtrW(window, GWLP_USERDATA));
      if (tip && tip->active && tip->channel.acceptTheme() && tip->popup.visible())
        tip->popup.refreshThemePack(tip->channel.themePack(module, window));
      return 0;
    }
    if (msg == WM_APP + 8) {
      auto tip = reinterpret_cast<Tip *>(GetWindowLongPtrW(window, GWLP_USERDATA));
      DWORD mode;
      return tip && tip->active && !tip->Idle(&mode);
    }
    if (msg == WM_TIMER && wp == updateTimer) {
      auto tip = reinterpret_cast<Tip *>(GetWindowLongPtrW(window, GWLP_USERDATA));
      if (tip && tip->loader && tip->poll) {
        // Dormant applications check again on the next TSF focus event.
        if (!hasForegroundFocus()) KillTimer(window, updateTimer);
        else SetTimer(window, updateTimer, 3000, nullptr);
        Ptr<Tip> keep;
        keep.keep(tip);
        Ptr<IUnknown> owner;
        owner.keep(tip->loader);
        tip->poll(owner);
      }
      return 0;
    }
    if (msg == WM_COPYDATA && lp) {
      auto data = reinterpret_cast<const COPYDATASTRUCT *>(lp);
      auto tip = reinterpret_cast<Tip *>(GetWindowLongPtrW(window, GWLP_USERDATA));
      if (tip && data->dwData == voice::draftMessage) {
        tip->AddRef();
        auto reply = tip->receiveVoiceDraft(reinterpret_cast<HWND>(wp), *data);
        tip->Release();
        return static_cast<LRESULT>(reply);
      }
    }
    if (msg == WM_TIMER && wp == modeClickTimer) {
      auto tip = (Tip *)GetWindowLongPtrW(window, GWLP_USERDATA);
      if (tip) {
        tip->AddRef();
        tip->commitPendingModeClick();
        tip->Release();
      }
      return 0;
    }
    if (msg == WM_TIMER && wp == writeRetryTimer) {
      auto tip = (Tip *)GetWindowLongPtrW(window, GWLP_USERDATA);
      if (tip) {
        tip->AddRef();
        tip->retryWrite();
        tip->Release();
      }
      return 0;
    }
    if (msg == WM_TIMER && wp == immersiveHoldTimer) {
      KillTimer(window, immersiveHoldTimer);
      auto tip = (Tip *)GetWindowLongPtrW(window, GWLP_USERDATA);
      if (tip) {
        tip->AddRef();
        tip->handleImmersiveHoldTimer();
        tip->Release();
      }
      return 0;
    }
    if (msg == WM_TIMER && wp == immersiveCueTimer) {
      KillTimer(window, immersiveCueTimer);
      auto tip = (Tip *)GetWindowLongPtrW(window, GWLP_USERDATA);
      if (tip) {
        tip->AddRef();
        tip->handleImmersiveCueTimer();
        tip->Release();
      }
      return 0;
    }
    if (msg < WM_APP || msg > altShiftTapMessage)
      return DefWindowProcW(window, msg, wp, lp);
    auto tip = (Tip *)GetWindowLongPtrW(window, GWLP_USERDATA);
    if (!tip)
      return 0;
    if (msg == WM_APP + 1) {
      tip->refreshLayout();
      return 0;
    }
    if (msg == WM_APP + 2) {
      if (tip->active) {
        tip->AddRef();
        tip->openSettingsNow();
        tip->Release();
      }
      return 0;
    }
    if (msg == modeIndicatorMessage) {
      tip->AddRef();
      tip->showModeIndicator(wp);
      tip->Release();
      return 0;
    }
    if (msg == capsTapMessage) {
      tip->AddRef();
      tip->handleCapsTap();
      tip->Release();
      return 0;
    }
    if (msg == shiftUpMessage) {
      tip->AddRef();
      tip->finishShiftUp();
      tip->Release();
      return 0;
    }
    if (msg == immersiveTriggerMessage) {
      tip->AddRef();
      tip->openImmersiveNow();
      tip->Release();
      return 0;
    }
    if (msg == altShiftTapMessage) {
      tip->AddRef();
      tip->handleAltShiftTap();
      tip->Release();
      return 0;
    }
    if (tip->active && tip->switcher.pendingLanguage && !tip->outstandingEdits &&
        (!tip->current || !tip->current->hasPendingCommit())) {
      tip->AddRef();
      tip->switchProfile(activateProfile);
      tip->Release();
    }
    return 0;
  }
  void finishProfileSwitch(LANGID lang, PendingKeys queued) {
    InputMode previousMode = inputModeFor(english, japanese);
    followProfile(lang);
    if (previousMode != inputModeFor(english, japanese))
      queueModeIndicator();
    for (const auto &event : queued.keys) {
      Ptr<ITfDocumentMgr> doc;
      Ptr<ITfContext> context;
      if (!active || switcher.pendingLanguage || !manager || GetFocus() != queued.focus ||
          manager->GetFocus(doc.out()) != S_OK || !doc ||
          doc->GetTop(context.out()) != S_OK || context != queued.context.get() ||
          !acceptsInput(context))
        break;
      BOOL eaten = FALSE;
      dispatchKey(context, event, &eaten, false, false);
      // The original probe consumed these messages. Deliver unhandled edits
      // directly to the original local control, never to global input.
      if (!eaten && (event.vk == VK_RETURN || event.vk == VK_BACK || event.vk == VK_ESCAPE) &&
          active && manager && !switcher.pendingLanguage && queued.focus &&
          GetFocus() == queued.focus && current && current->context == queued.context.get() &&
          manager->GetFocus(doc.out()) == S_OK && doc &&
          doc->GetTop(context.out()) == S_OK && context == queued.context.get() &&
          acceptsInput(context)) {
        if (event.vk == VK_RETURN) {
          Snapshot newline;
          newline.commit = L"\r";
          newline.commitLanguage = japanese ? japaneseLanguage : chineseLanguage;
          apply(current, std::move(newline));
        } else {
          SendMessageW(queued.focus, event.vk == VK_BACK ? WM_CHAR : WM_KEYDOWN, event.vk, event.lp);
        }
      }
    }
  }
  template <class ActivateProfile>
  void switchProfile(ActivateProfile activate) {
    const LANGID previous = switcher.profileLanguage;
    const bool timedOut = GetTickCount64() - switcher.pendingSince > switcher.pendingTimeoutMs;
    const LANGID target = std::exchange(switcher.pendingLanguage, 0);
    switcher.pendingSince = 0;
    auto queued = std::exchange(switcher.pendingKeys, {});
    if (target == previous || timedOut) {
      finishProfileSwitch(previous, std::move(queued));
      return;
    }
    Ptr<ITfThreadMgr> switchingManager;
    switchingManager.keep(manager);
    ProfileHandoff<Tip> handoff{switchingManager, queued, {}};
    auto outer = std::exchange(switcher.handoff, &handoff);
    HRESULT activated = activate(target, previous);
    switcher.handoff = outer;
    Tip *recipient = handoff.replacement ? static_cast<Tip *>(handoff.replacement) : this;
    if (!recipient->active || recipient->manager != switchingManager)
      return;
    LANGID actual = ProfileSwitcher<Tip>::activeProfileLanguage();
    bool selected = activated == S_OK &&
                    (recipient->switcher.profileLanguage == target || !actual || actual == target);
    if (selected)
      switcher.lastProfileLanguage = target;
    // AppContainer may refuse the OS switch while allowing the schema change.
    recipient->finishProfileSwitch((selected || recipient->channel.sandboxed)
                                    ? target : (actual ? actual : previous), std::move(queued));
  }
  void registerProfileHandoff() { switcher.registerHandoff(manager, this); }
  void publishInputLanguage() {
    if (profileWindow)
      SetPropW(profileWindow, voice::inputLanguageProperty,
               ULongToHandle(japanese ? japaneseLanguage : chineseLanguage));
  }
  bool ensureWindow() {
    if (profileWindow)
      return true;
    WNDCLASSW wc{};
    wc.hInstance = module;
    wc.lpfnWndProc = profileProc;
    wc.lpszClassName = L"Finput.ProfileSwitch";
    RegisterClassW(&wc);
    profileWindow = CreateWindowExW(0, wc.lpszClassName, nullptr, 0, 0, 0, 0, 0,
                                    HWND_MESSAGE, nullptr, module, this);
    publishInputLanguage();
    return profileWindow != nullptr;
  }
  static UINT modeClickDelayMs() {
    UINT sys = GetDoubleClickTime();
    return sys ? std::min<UINT>(sys, maxModeClickDelayMs) : defaultModeClickDelayMs;
  }
  static UINT modeDoubleClickWindowMs() {
    return modeClickDelayMs();
  }
  void cancelPendingModeClick() {
    modeClickPending = false;
    modeClickAt = 0;
    if (profileWindow)
      KillTimer(profileWindow, modeClickTimer);
  }
  void commitPendingModeClick() {
    bool pending = modeClickPending;
    cancelPendingModeClick();
    if (pending && active)
      toggleLanguage();
  }
  // Defer single-click language switching by a short timer so a double-click
  // opens settings directly without tearing down the TIP or taskbar button
  // between clicks.
  void modeClick() {
    const ULONGLONG now = GetTickCount64();
    if (modeClickPending && now - modeClickAt <= modeDoubleClickWindowMs()) {
      cancelPendingModeClick();
      openSettings();
      return;
    }
    cancelPendingModeClick();
    if (ensureWindow() &&
        SetTimer(profileWindow, modeClickTimer, modeClickDelayMs(), nullptr)) {
      modeClickPending = true;
      modeClickAt = now;
      return;
    }
    toggleLanguage();
  }
  void queueProfile(LANGID lang) {
    cancelPendingModeClick();
    switcher.pendingLanguage = lang == switcher.profileLanguage ? 0 : lang;
    if (!switcher.pendingLanguage) {
      switcher.pendingSince = 0;
      finishProfileSwitch(lang, std::exchange(switcher.pendingKeys, {}));
      return;
    }
    switcher.pendingSince = GetTickCount64();
    if (!ensureWindow() || !PostMessageW(profileWindow, WM_APP, 0, 0))
      finishProfileSwitch(switcher.profileLanguage, std::exchange(switcher.pendingKeys, {}));
  }
  void markLanguage(Document &doc, TfEditCookie ec, ITfRange *range, LANGID lang) {
    Ptr<ITfProperty> property;
    if (SUCCEEDED(doc.context->GetProperty(textLanguageProperty, property.out())) &&
        property && canEdit(doc)) {
      VARIANT value{};
      value.vt = VT_I4;
      value.lVal = lang;
      property->SetValue(ec, range, &value);
    }
  }
  bool canEdit(const Document &doc) const {
    return active && doc.generation == editGeneration && !doc.terminated;
  }
  static std::shared_ptr<Selection> readSelection(ITfContext *ctx, TfEditCookie ec) {
    TF_SELECTION selection{};
    ULONG fetched = 0;
    HRESULT hr = ctx->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched);
    Ptr<ITfRange> range;
    *range.out() = selection.range;
    if (hr != S_OK || fetched != 1 || !range)
      return {};
    auto result = std::make_shared<Selection>();
    result->style = selection.style;
    if (range->Clone(result->range.out()) != S_OK || !result->range)
      return {};
    return result;
  }
  static bool sameRange(TfEditCookie ec, ITfRange *a, ITfRange *b) {
    LONG start = -1, end = -1;
    return a->CompareStart(ec, b, TF_ANCHOR_START, &start) == S_OK && start == 0 &&
           a->CompareEnd(ec, b, TF_ANCHOR_END, &end) == S_OK && end == 0;
  }
  static bool sameSelection(TfEditCookie ec, const Selection &a, const Selection &b) {
    return a.style.ase == b.style.ase && a.style.fInterimChar == b.style.fInterimChar &&
           sameRange(ec, a.range, b.range);
  }
  void collapse(Document &doc, TfEditCookie ec, ITfRange *range, Ptr<ITfRange> &expectedCaret,
                LONG back = 0) {
    Ptr<ITfRange> end;
    if (range->Clone(end.out()) != S_OK || !end || end->Collapse(ec, TF_ANCHOR_END) != S_OK ||
        !canEdit(doc))
      return;
    if (back > 0) {
      LONG shifted = 0;
      // If the host cannot address the requested position, leave the caret
      // after the commit rather than moving it to a partially shifted range.
      if (end->ShiftStart(ec, -back, &shifted, nullptr) != S_OK || shifted != -back ||
          end->Collapse(ec, TF_ANCHOR_START) != S_OK) {
        if (end->Collapse(ec, TF_ANCHOR_END) != S_OK)
          return;
      }
    }
    if (!canEdit(doc))
      return;
    TF_SELECTION selection{end, {TF_AE_NONE, FALSE}};
    if (doc.context->SetSelection(ec, 1, &selection) == S_OK)
      expectedCaret.keep(end);
  }
  static HWND candidateOwner(ITfContextView *view) {
    HWND owner = nullptr;
    if (view)
      view->GetWnd(&owner);
    if (!owner)
      owner = GetFocus();
    // Stay inside the active process so UWP CoreWindow popups remain owned by
    // the CoreWindow instead of walking up to ApplicationFrameHost.
    DWORD self = GetCurrentProcessId();
    while (owner && (GetWindowLongPtrW(owner, GWL_STYLE) & WS_CHILD)) {
      HWND parent = GetParent(owner);
      DWORD pid = 0;
      if (!parent || !GetWindowThreadProcessId(parent, &pid) || pid != self)
        break;
      owner = parent;
    }
    return owner;
  }
  static bool nonEmptyRect(const RECT &r) {
    return r.left != 0 || r.top != 0 || r.right != 0 || r.bottom != 0;
  }
  void dismissModeIndicator() {
    // A queued edit session can outlive the focus or switch that requested it.
    ++modeIndicatorRequest;
    modeIndicator.hide();
  }
  void queueModeIndicator() {
    dismissModeIndicator();
    if (active && manager && isForegroundThread() && ensureWindow())
      PostMessageW(profileWindow, modeIndicatorMessage, modeIndicatorRequest, 0);
  }
  static bool focusedCaret(HWND focus, RECT &caret) {
    GUITHREADINFO info{sizeof(info)};
    if (!focus || !GetGUIThreadInfo(GetCurrentThreadId(), &info) || info.hwndFocus != focus ||
        !info.hwndCaret || (info.hwndCaret != focus && !IsChild(focus, info.hwndCaret)))
      return false;
    caret = info.rcCaret;
    MapWindowPoints(info.hwndCaret, nullptr, reinterpret_cast<POINT *>(&caret), 2);
    return true;
  }
  void renderModeIndicator(UINT_PTR request, HWND focus, ITfContextView *view, RECT caret) {
    if (request != modeIndicatorRequest || !active || !focus ||
        focus != GetFocus() || !isForegroundThread())
      return;
    if (!nonEmptyRect(caret) && !focusedCaret(focus, caret))
      return;
    modeIndicator.show(module, inputModeFor(english, japanese), caret, candidateOwner(view),
                       uiManager, uiLess);
  }
  void showModeIndicator(UINT_PTR request) {
    if (request != modeIndicatorRequest || !active || !manager)
      return;
    const auto generation = editGeneration;
    Ptr<ITfDocumentMgr> document;
    Ptr<ITfContext> context;
    if (FAILED(manager->GetFocus(document.out())) || !document ||
        FAILED(document->GetTop(context.out())) || !acceptsInput(context))
      return;
    HWND focus = GetFocus();
    AddRef();
    auto owner = std::shared_ptr<Tip>(this, [](Tip *tip) { tip->Release(); });
    auto editContext = context.detach();
    auto job = new Edit([owner, editContext, generation, request, focus](TfEditCookie ec) {
      if (!owner->active || owner->editGeneration != generation)
        return S_OK;
      Ptr<ITfContextView> view;
      editContext->GetActiveView(view.out());
      RECT caret{};
      TF_SELECTION selection{};
      ULONG fetched = 0;
      if (view && editContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched) == S_OK &&
          fetched == 1 && selection.range) {
        Ptr<ITfRange> range;
        *range.out() = selection.range;
        auto anchor = selection.style.ase == TF_AE_START ? TF_ANCHOR_START : TF_ANCHOR_END;
        BOOL clipped = FALSE;
        if (FAILED(range->Collapse(ec, anchor)) ||
            FAILED(view->GetTextExt(ec, range, &caret, &clipped)) || clipped)
          caret = {};
      }
      owner->renderModeIndicator(request, focus, view, caret);
      return S_OK;
    });
    HRESULT done = E_FAIL;
    DWORD timing = outstandingEdits ? TF_ES_ASYNC : TF_ES_ASYNCDONTCARE;
    HRESULT hr = editContext->RequestEditSession(client, job, timing | TF_ES_READ, &done);
    job->Release();
    if (FAILED(hr) || FAILED(done))
      renderModeIndicator(request, focus, nullptr, {});
  }
  bool queryCaret(const Document &doc, ITfContextView *view, TfEditCookie ec,
                  ITfRange *range, RECT &caret) const {
    if (!view)
      return false;
    auto locate = [&](ITfRange *anchor, RECT &bounds) {
      BOOL clipped = FALSE;
      return anchor && SUCCEEDED(view->GetTextExt(ec, anchor, &bounds, &clipped)) &&
             !clipped && nonEmptyRect(bounds);
    };
    if (!powerPoint && locate(range, caret))
      return true;

    // PowerPoint may report the active insertion point even for the entire
    // composition. Compare live bounds against it before replacing the anchor.
    RECT insertion{};
    bool hasInsertion = false;
    if (powerPoint && range) {
      auto selection = readSelection(doc.context, ec);
      hasInsertion = selection && locate(selection->range, insertion);
    }
    auto atInsertion = [&] {
      return hasInsertion && caret.left == insertion.left && caret.top == insertion.top;
    };
    // Embedded editors can expose the insertion point before laying out the preedit.
    if (range) {
      Ptr<ITfRange> start;
      if (SUCCEEDED(range->Clone(start.out())) && start &&
          SUCCEEDED(start->Collapse(ec, TF_ANCHOR_START)) &&
          locate(start, caret) && !atInsertion())
        return true;
      if (powerPoint) {
        if (locate(range, caret) && !atInsertion())
          return true;
        if (doc.hasCaret) {
          caret = doc.caret;
          return true;
        }
        if (hasInsertion) {
          caret = insertion;
          return true;
        }
      }
    }
    TF_SELECTION sel{};
    ULONG fetched = 0;
    if (doc.context && doc.context->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &sel, &fetched) == S_OK && fetched == 1) {
      Ptr<ITfRange> selRange;
      *selRange.out() = sel.range;
      return locate(selRange, caret);
    }
    return false;
  }
  // Some hosts (including RichEdit) terminate the composition on button
  // down before delivering ITfMouseSink. Watch only this UI thread while
  // a pinyin range is active, and leave all clicks outside that range alone.
  static inline thread_local Tip *pinyinOwner = nullptr;
  HHOOK pinyinHook = nullptr;
  HWND pinyinDown = nullptr;
  bool clickPreedit(HWND window, LPARAM point) {
    auto doc = current;
    if (!doc || !doc->composition || doc->pinyinCaret < 0 || !canEdit(*doc) ||
        outstandingEdits || window != GetFocus() || doc->writing || !doc->writes.empty())
      return false;
    POINT pt{(short)LOWORD(point), (short)HIWORD(point)};
    if (!ClientToScreen(window, &pt)) return false;
    int offset = -1;
    auto *job = new Edit([doc, pt, &offset](TfEditCookie ec) {
      Ptr<ITfContextView> view;
      Ptr<ITfRange> range, hit;
      RECT bounds{};
      BOOL clipped = FALSE;
      LONG start = 0, end = 0;
      if (!doc->composition || FAILED(doc->composition->GetRange(range.out())) || !range ||
          FAILED(doc->context->GetActiveView(view.out())) || !view ||
          view->GetTextExt(ec, range, &bounds, &clipped) != S_OK ||
          bounds.right <= bounds.left || bounds.bottom <= bounds.top ||
          pt.x < bounds.left - 2 || pt.x > bounds.right + 2 ||
          pt.y < bounds.top - 2 || pt.y > bounds.bottom + 2 ||
          view->GetRangeFromPoint(ec, &pt, GXFPF_ROUND_NEAREST, hit.out()) != S_OK || !hit ||
          range->CompareStart(ec, hit, TF_ANCHOR_START, &start) != S_OK || start > 0 ||
          range->CompareEnd(ec, hit, TF_ANCHOR_START, &end) != S_OK || end < 0 ||
          range->ShiftEndToRange(ec, hit, TF_ANCHOR_START) != S_OK)
        return S_FALSE;
      std::wstring prefix(doc->reading.size(), L'\0');
      ULONG count = 0;
      if (range->GetText(ec, 0, prefix.data(), ULONG(prefix.size()), &count) != S_OK ||
          doc->reading.compare(0, count, prefix, 0, count) != 0)
        return S_FALSE;
      offset = int(count);
      return S_OK;
    });
    HRESULT done = E_FAIL;
    HRESULT hr = doc->context->RequestEditSession(client, job, TF_ES_SYNC | TF_ES_READ, &done);
    job->Release();
    return SUCCEEDED(hr) && done == S_OK && current == doc && movePinyinCaret(offset);
  }
  static LRESULT CALLBACK pinyinMessage(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && wp == PM_REMOVE && pinyinOwner) {
      auto *msg = reinterpret_cast<MSG *>(lp);
      auto *owner = pinyinOwner;
      if (msg->message == WM_LBUTTONDOWN) {
        owner->pinyinDown = nullptr;
        owner->AddRef();
        if (msg->wParam == MK_LBUTTON && owner->clickPreedit(msg->hwnd, msg->lParam)) {
          owner->pinyinDown = msg->hwnd;
          msg->message = WM_NULL;
        }
        owner->Release();
      } else if (msg->message == WM_LBUTTONUP && owner->pinyinDown &&
                 msg->hwnd == std::exchange(owner->pinyinDown, nullptr)) {
        msg->message = WM_NULL;
      }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
  }
  void unadviseMouse(Document &doc, bool keepHook = false) {
    if (pinyinHook && !keepHook) {
      if (pinyinOwner == this) pinyinOwner = nullptr;
      UnhookWindowsHookEx(std::exchange(pinyinHook, nullptr));
      pinyinDown = nullptr;
    }
    DWORD cookie = std::exchange(doc.mouseCookie, TF_INVALID_COOKIE);
    Ptr<ITfMouseTracker> tracker;
    if (cookie != TF_INVALID_COOKIE && doc.context &&
        SUCCEEDED(doc.context->QueryInterface(__uuidof(ITfMouseTracker), (void **)tracker.out())))
      tracker->UnadviseMouseSink(cookie);
  }
  void unadviseLayout(Document &doc) {
    unadviseMouse(doc);
    if (doc.layoutCookie != TF_INVALID_COOKIE && doc.context) {
      Ptr<ITfSource> source;
      if (SUCCEEDED(doc.context->QueryInterface(IID_ITfSource, (void **)source.out())))
        source->UnadviseSink(doc.layoutCookie);
      doc.layoutCookie = TF_INVALID_COOKIE;
    }
  }
  void hideCandidates() {
    popup.hide();
    if (!candidateElement)
      return;
    auto ended = candidateElement.detach();
    ended->detach();
    DWORD id = std::exchange(candidateId, noCandidateElement);
    if (id != noCandidateElement)
      uiManager->EndUIElement(id);
  }
  bool showCandidates(ITfContext *ctx, const Snapshot &s, RECT caret, HWND owner) {
    auto shared = std::make_shared<Snapshot>(s);
    auto render = [this, shared, caret, owner](bool show) {
      if (show) {
        popup.setThemePack(channel.themePack(module, profileWindow));
        popup.show(module, ui(),
                   shared->reading, shared->words, shared->wordMarks, shared->index, caret,
                   shared->grid, shared->parts, owner, shared->gridPages, shared->pinyinCaret,
                   shared->studio, shared->ja);
      } else
        popup.hide();
      return popup.visible();
    };
    if (!uiManager)
      return render(!uiLess);
    Ptr<ITfUIElementMgr> uiElements;
    uiElements.keep(uiManager);
    int offset = 0;
    if (s.grid) {
      const int pageSize = candidateGridLayout(ui()).size();
      offset = s.index - s.index % pageSize;
    }
    bool begin = !candidateElement;
    if (begin)
      *candidateElement.out() = new CandidateElement;
    Ptr<CandidateElement> element;
    element.keep(candidateElement);
    element->update(ctx, s.words, s.index - offset);
    element->numbers = !s.ctrlDigit || (!s.parts.empty() && s.parts.front().kind != L'?');
    element->visibility = render;
    element->choose = [this, offset, grid = s.grid](int i) { popup.choose(offset + i, grid); };
    element->cancel = [this]() {
      if (auto doc = current) {
        Snapshot s;
        if (SUCCEEDED(request(Cancel, 0, 0, s)))
          apply(doc, std::move(s));
      }
    };
    element->probeKey = [this](WPARAM vk, LPARAM lp, BOOL *eaten) {
      return key(current ? current->context : nullptr, vk, lp, eaten, false, true);
    };
    if (begin) {
      // BeginUIElement takes TRUE by default; only a host sink that actually
      // renders candidates itself sets show to FALSE.
      BOOL show = TRUE;
      DWORD id = noCandidateElement;
      HRESULT hr = uiElements->BeginUIElement(element, &show, &id);
      if (candidateElement != element) {
        if (SUCCEEDED(hr))
          uiElements->EndUIElement(id);
        return true;
      }
      if (FAILED(hr)) {
        element->detach();
        candidateElement.reset();
        return render(!uiLess);
      }
      candidateId = id;
      element->Show(show);
    } else
      element->refreshPopup();
    if (candidateElement == element)
      uiElements->UpdateUIElement(candidateId);
    return true;
  }
  HRESULT write(Document &doc, TfEditCookie ec, Document::Write &work, Ptr<ITfRange> &expectedCaret,
                bool initialFallback = false) {
    const Snapshot &s = work.state;
    const bool commit = !s.commit.empty();
    if (work.commitOnly && !commit)
      return S_OK;
    ITfContext *ctx = doc.context;
    auto &composition = doc.composition;
    HRESULT hr;
    // Some rich editors reanchor an empty composition to the preceding
    // list item. Keep empty vv in the popup only and start the next real
    // preedit at the host's current selection.
    const bool hasPreedit = !s.reading.empty() && !s.rawPlaceholder;
    if (composition && (commit || !hasPreedit)) {
      unadviseMouse(doc);
      if (!work.commitWritten) {
        Ptr<ITfRange> range;
        hr = composition->GetRange(range.out());
        if (commit && (FAILED(hr) || !range))
          return FAILED(hr) ? hr : E_FAIL;
        if (range) {
          if (!canEdit(doc))
            return S_OK;
          preedit::clear(ctx, ec, range);
          if (!canEdit(doc)) return S_OK;
          hr = range->SetText(ec, 0, s.commit.c_str(), s.commit.size());
          if (hr != S_OK)
            return FAILED(hr) ? hr : E_FAIL;
          // A later failure (e.g. ending the composition) must not cause
          // this text mutation to be replayed.
          work.commitWritten = commit;
          if (!canEdit(doc))
            return S_OK;
          if (commit)
            markLanguage(doc, ec, range, s.commitLanguage);
          collapse(doc, ec, range, expectedCaret, s.commitBack);
        }
      }
      if (!canEdit(doc))
        return S_OK;
      if (auto ended = composition.detach()) {
        hr = ended->EndComposition(ec);
        if (FAILED(hr) && commit && canEdit(doc)) {
          composition.keep(ended.get());
          return hr;
        }
      }
    } else if (commit && !work.commitWritten) {
      Ptr<ITfInsertAtSelection> insert;
      hr = ctx->QueryInterface(IID_ITfInsertAtSelection, (void **)insert.out());
      if (FAILED(hr) || !insert)
        return FAILED(hr) ? hr : E_NOINTERFACE;
      auto selection = readSelection(ctx, ec);
      if (!canEdit(doc) || !selection || !work.target->selection ||
          !sameSelection(ec, *work.target->selection, *selection) || !canEdit(doc))
        return S_FALSE;
      Ptr<ITfRange> inserted;
      hr = insert->InsertTextAtSelection(ec, 0, s.commit.c_str(),
                                         s.commit.size(), inserted.out());
      if (hr != S_OK)
        return FAILED(hr) ? hr : E_FAIL;
      work.commitWritten = true;
      if (inserted && canEdit(doc)) {
        markLanguage(doc, ec, inserted, s.commitLanguage);
        collapse(doc, ec, inserted, expectedCaret, s.commitBack);
      }
    }
    if (work.commitOnly || !canEdit(doc))
      return S_OK;
    auto canWritePreedit = [&] {
      return canEdit(doc) && (!initialFallback || current.get() == &doc);
    };
    if (s.reading.empty()) {
      doc.hasSnapshot = false;
      if (current.get() == &doc)
        hideCandidates();
      return S_OK;
    }
    if (hasPreedit && !composition) {
      Ptr<ITfInsertAtSelection> insert;
      Ptr<ITfRange> range;
      hr = ctx->QueryInterface(IID_ITfInsertAtSelection, (void **)insert.out());
      if (SUCCEEDED(hr) && insert)
        hr = insert->InsertTextAtSelection(ec, TF_IAS_QUERYONLY, nullptr, 0, range.out());
      if (powerPoint) {
        Ptr<ITfContextView> view;
        BOOL clipped = FALSE;
        doc.hasCaret = range && ctx->GetActiveView(view.out()) == S_OK && view &&
                       view->GetTextExt(ec, range, &doc.caret, &clipped) == S_OK &&
                       !clipped && nonEmptyRect(doc.caret);
        if (!doc.hasCaret && current.get() == &doc)
          doc.hasCaret = focusedCaret(GetFocus(), doc.caret) && nonEmptyRect(doc.caret);
      }
      Ptr<ITfContextComposition> cc;
      if (SUCCEEDED(hr) && range &&
           SUCCEEDED(ctx->QueryInterface(IID_ITfContextComposition,
                                         (void **)cc.out())) && cc && canWritePreedit())
        cc->StartComposition(ec, range, this, composition.out());
    }
    Ptr<ITfRange> range;
    if (doc.composition) doc.composition->GetRange(range.out());
    if (range && hasPreedit && canWritePreedit()) {
      const bool sameReading = s.pinyinCaret >= 0 && doc.hasSnapshot && !commit &&
          doc.lastSnapshot.pinyinCaret >= 0 && doc.lastSnapshot.reading == s.reading;
      bool written = sameReading;
      if (!sameReading) {
        unadviseMouse(doc, s.pinyinCaret >= 0);
        written = range->SetText(ec, 0, s.reading.c_str(), s.reading.size()) == S_OK;
        if (written && canEdit(doc))
          markLanguage(doc, ec, range, s.ja ? japaneseLanguage : chineseLanguage);
      }
      if (written && canEdit(doc))
        attributes.apply(ctx, ec, range, s);
      collapse(doc, ec, range, expectedCaret,
               s.pinyinCaret >= 0 ? static_cast<LONG>(s.reading.size()) - s.pinyinCaret : 0);
      if (s.pinyinCaret >= 0 && !sameReading && current.get() == &doc && canEdit(doc)) {
        if (!pinyinOwner && (pinyinHook = SetWindowsHookExW(WH_GETMESSAGE, pinyinMessage, nullptr, GetCurrentThreadId())))
          pinyinOwner = this;
        Ptr<ITfMouseTracker> tracker;
        if (SUCCEEDED(ctx->QueryInterface(__uuidof(ITfMouseTracker), (void **)tracker.out())))
          tracker->AdviseMouseSink(range, this, &doc.mouseCookie);
      }
    }
    if (current.get() != &doc)
      return S_OK;
    RECT caret{};
    Ptr<ITfContextView> view;
    ctx->GetActiveView(view.out());
    HWND owner = candidateOwner(view);
    if (queryCaret(doc, view, ec, range, caret)) {
      doc.caret = caret;
      doc.hasCaret = true;
    } else if (doc.hasCaret) {
      caret = doc.caret;
    } else {
      GUITHREADINFO info{sizeof(info)};
      GetGUIThreadInfo(GetCurrentThreadId(), &info);
      caret = info.rcCaret;
      if (info.hwndCaret)
        MapWindowPoints(info.hwndCaret, nullptr, (POINT *)&caret, 2);
      else {
        GetCursorPos((POINT *)&caret);
        caret.bottom = caret.top + 16;
      }
    }
    if (current.get() != &doc)
      return S_OK;
    doc.lastSnapshot = s;
    doc.hasSnapshot = true;
    showCandidates(ctx, s, caret, owner);
    return S_OK;
  }
  void schedule(ITfContext *ctx, std::function<HRESULT(TfEditCookie)> action,
                std::function<void()> finished = {}) {
    if (!active)
      return;
    // A synchronous request can overtake queued asynchronous requests.
    const DWORD timing = outstandingEdits ? TF_ES_ASYNC : TF_ES_ASYNCDONTCARE;
    const auto generation = editGeneration;
    ++outstandingEdits;
    AddRef();
    auto owner = std::shared_ptr<Tip>(this, [generation, finished = std::move(finished)](Tip *p) {
      if (p->editGeneration == generation) {
        --p->outstandingEdits;
        if (finished)
          finished();
        if (p->editGeneration == generation && !p->outstandingEdits &&
            p->switcher.pendingLanguage && p->profileWindow)
          PostMessageW(p->profileWindow, WM_APP, 0, 0);
      }
      p->Release();
    });
    auto job = new Edit([owner, generation, action = std::move(action)](TfEditCookie ec) {
      return owner->active && owner->editGeneration == generation ? action(ec) : S_OK;
    });
    HRESULT done = E_FAIL;
    ctx->RequestEditSession(client, job, timing | TF_ES_READWRITE, &done);
    job->Release();
  }
  void cancelWriteRetry() {
    if (writeRetryArmed && profileWindow)
      KillTimer(profileWindow, writeRetryTimer);
    writeRetryArmed = false;
  }
  void retryWrite() {
    if (!writeRetryArmed)
      return;
    cancelWriteRetry();
    auto doc = current;
    if (!active || !doc || !doc->hasPendingCommit() || doc->writeQueued)
      return;
    if (manager) {
      BOOL focused = FALSE;
      Ptr<ITfDocumentMgr> focusedDoc;
      Ptr<ITfContext> focusedContext;
      if (manager->IsThreadFocus(&focused) != S_OK || !focused ||
          manager->GetFocus(focusedDoc.out()) != S_OK || !focusedDoc ||
          focusedDoc->GetTop(focusedContext.out()) != S_OK || focusedContext != doc->context)
        return;
    }
    ++doc->retries;
    submitWrites(doc);
  }
  void rememberWrites(const std::shared_ptr<Document> &doc) {
    if (active && doc->generation == editGeneration && doc->hasPendingCommit() &&
        std::find(retiredWrites.begin(), retiredWrites.end(), doc) == retiredWrites.end())
      retiredWrites.push_back(doc);
  }
  void queueWrite(const std::shared_ptr<Document> &doc, Snapshot s, bool commitOnly = false,
                  bool startsPreedit = false) {
    auto target = std::make_shared<WriteTarget>();
    target->composition.keep(doc->composition);
    // An existing composition can pin an otherwise synchronous edit. With a
    // backlog, also capture the selection so verified earlier writes can move
    // it forward. A commit without a composition always needs this proof.
    bool capture = current == doc && canEdit(*doc) &&
                   (!doc->writes.empty() ||
                    (!doc->composition && (!s.commit.empty() || !s.reading.empty())));
    doc->writes.push_back({std::move(s), target, false, commitOnly, startsPreedit});
    if (!capture)
      return;
    ++doc->capturingTargets;
    auto observed = std::make_shared<std::shared_ptr<Selection>>();
    AddRef();
    auto owner = std::shared_ptr<Tip>(this, [](Tip *tip) { tip->Release(); });
    auto read = new Edit([owner, doc, observed](TfEditCookie ec) {
      if (owner->canEdit(*doc) && owner->current == doc)
        *observed = readSelection(doc->context, ec);
      return S_OK;
    });
    HRESULT done = E_FAIL;
    HRESULT hr = doc->context->RequestEditSession(client, read, TF_ES_SYNC | TF_ES_READ, &done);
    read->Release();
    if (hr == S_OK && done == S_OK && canEdit(*doc) && current == doc)
      target->selection = std::move(*observed);
    --doc->capturingTargets;
  }
  HRESULT writeInOrder(Document &doc, TfEditCookie ec) {
    auto &work = doc.writes.front();
    auto &target = *work.target;
    const bool commit = !work.state.commit.empty();
    if (work.commitOnly && !commit)
      return S_OK;
    auto before = target.selection || doc.writes.size() > 1 ? readSelection(doc.context, ec) : nullptr;
    if (!canEdit(doc))
      return S_OK;
    if (work.startsPreedit && !commit && !target.selection && !target.composition &&
        !doc.composition && current.get() == &doc && !doc.reading.empty() && !doc.hasPendingCommit()) {
      // Some hosts defer all edit locks while notifying. Start only live
      // preedit in the granted write session; don't rebase any queued target.
      Ptr<ITfRange> ignored;
      return write(doc, ec, work, ignored, true);
    }
    const bool atOrigin = target.selection ? before && sameSelection(ec, *target.selection, *before)
                                           : bool(target.composition);
    const bool changesText = commit || !work.state.reading.empty();
    if (target.composition != doc.composition || (changesText && !work.commitWritten && !atOrigin)) {
      // The old commit cannot be placed safely. Never adopt the host's new
      // selection or allow the stale snapshot's preedit to write there either.
      if (current.get() == &doc && doc.writes.size() == 1) {
        doc.hasSnapshot = false;
        doc.candidates = 0;
        doc.gridIndex = -1;
        hideCandidates();
      }
      return S_FALSE;
    }

    // Only advance later work that was independently pinned to the same
    // selection before this edit. Save the targets, not references into the
    // queue: a host can reenter while setting selection or publishing UI.
    std::vector<std::shared_ptr<WriteTarget>> following;
    if (before) {
      for (size_t i = 1; i < doc.writes.size(); ++i) {
        auto next = doc.writes[i].target;
        if (next->selection && next->composition == doc.composition &&
            sameSelection(ec, *next->selection, *before))
          following.push_back(std::move(next));
      }
    }
    if (!canEdit(doc))
      return S_OK;
    Ptr<ITfRange> expectedCaret;
    auto hr = write(doc, ec, work, expectedCaret);
    if (canEdit(doc) && !following.empty() && (SUCCEEDED(hr) || work.commitWritten)) {
      auto after = readSelection(doc.context, ec);
      if (after && (expectedCaret ? sameRange(ec, expectedCaret, after->range)
                                  : sameSelection(ec, *before, *after)) && canEdit(doc)) {
        for (auto &next : following) {
          next->selection = after;
          next->composition.keep(doc.composition);
        }
      }
    }
    return hr;
  }
  void submitWrites(const std::shared_ptr<Document> &doc) {
    if (!canEdit(*doc) || doc->writeQueued || doc->writes.empty() || doc->capturingTargets)
      return;
    doc->writeQueued = true;
    schedule(doc->context, [this, doc](TfEditCookie ec) {
      doc->writing = true;
      HRESULT hr = S_OK;
      while (canEdit(*doc) && !doc->writes.empty()) {
        auto &work = doc->writes.front();
        hr = writeInOrder(*doc, ec);
        if (FAILED(hr) && !work.state.commit.empty())
          break;
        doc->writes.pop_front();
      }
      if (doc->closeAfterWrites && canEdit(*doc) && doc->writes.empty()) {
        if (auto composition = doc->composition.detach())
          preedit::finish(doc->context, ec, composition.get());
      }
      doc->writing = false;
      return hr;
    }, [this, doc]() {
      // TSF may deny the request (either HRESULT), or accept it asynchronously
      // without ever calling DoEditSession. Keep the original target in
      // either case; an unverified/moved target is invalidated in writeInOrder.
      doc->writeQueued = false;
      if (!doc->hasPendingCommit()) {
        doc->retries = 0;
        auto retired = std::find(retiredWrites.begin(), retiredWrites.end(), doc);
        if (retired != retiredWrites.end())
          retiredWrites.erase(retired);
      } else if (active && current == doc && !doc->terminated && !writeRetryArmed &&
                 doc->retries < maxWriteRetries && ensureWindow()) {
        writeRetryArmed = SetTimer(profileWindow, writeRetryTimer, 50, nullptr) != 0;
      }
    });
  }
  void bindDocument(ITfContext *ctx) {
    auto old = std::find_if(retiredWrites.begin(), retiredWrites.end(),
                            [ctx](const auto &doc) { return doc->context == ctx; });
    if (old != retiredWrites.end()) {
      current = *old;
      retiredWrites.erase(old);
      current->retries = 0;
      current->terminated = false;
      current->closeAfterWrites = false;
      for (auto &work : current->writes)
        work.commitOnly = true; // do not restore preedit from a previous focus
    } else {
      current = std::make_shared<Document>();
      current->context.keep(ctx);
      current->generation = editGeneration;
    }
    auto doc = current;
    Ptr<ITfSource> source;
    if (SUCCEEDED(ctx->QueryInterface(IID_ITfSource, (void **)source.out())))
      source->AdviseSink(IID_ITfTextLayoutSink, (ITfTextLayoutSink *)this, &doc->layoutCookie);
  }
  void resumeFocusedWrites(ITfDocumentMgr *focused) {
    Ptr<ITfContext> ctx;
    if (!active || !focused || focused->GetTop(ctx.out()) != S_OK || !ctx)
      return;
    if (!current && std::any_of(retiredWrites.begin(), retiredWrites.end(),
                                [&](const auto &doc) { return doc->context == ctx; }))
      bindDocument(ctx);
    if (current && current->context == ctx && current->hasPendingCommit()) {
      auto doc = current;
      doc->retries = 0;
      submitWrites(doc);
    }
  }
  void apply(std::shared_ptr<Document> doc, Snapshot s) {
    if (!active || doc->generation != editGeneration)
      return;
    if (current != doc) {
      if (!s.commit.empty()) {
        queueWrite(doc, std::move(s), true);
        rememberWrites(doc);
        submitWrites(doc);
      }
      return;
    }
    if (!s.commit.empty() || !s.reading.empty()) {
      doc->lastWord.clear();
      doc->beforeDeletion.clear();
      doc->deletingWord = false;
      if (!doc->reading.empty() && !s.commit.empty() && s.reading.empty() &&
          !s.commitBack && s.commit.size() <= 32) {
        doc->lastWord = s.commit;
        doc->lastWordAt = GetTickCount64();
      }
    }
    if (!s.eaten && s.commit.empty() && doc->reading == s.reading)
      return;
    const bool livePreedit = s.commit.empty() && !s.reading.empty() && !doc->composition;
    bool startsPreedit = livePreedit && (doc->reading.empty() || doc->rawPlaceholder);
    bool hasText = !doc->reading.empty() || !s.reading.empty() || !s.commit.empty();
    doc->candidates = static_cast<int>(s.words.size());
    doc->segmented = !s.parts.empty() && s.parts.front().kind != L'?';
    doc->numeric = s.numeric;
    doc->pinyinCaret = s.pinyinCaret;
    doc->ctrlDigit = s.ctrlDigit;
    doc->gridIndex = s.grid ? s.index : -1;
    doc->reading = s.reading;
    doc->rawPlaceholder = s.rawPlaceholder;
    if (hasText) {
      if (doc->writes.size() > size_t(doc->writing) && doc->writes.back().state.commit.empty()) {
        const auto &pending = doc->writes.back();
        // The latest live reading replaces the first snapshot while its lock
        // is pending. Transfer only permission to start preedit, never a target.
        startsPreedit |= livePreedit && pending.startsPreedit && !pending.commitOnly &&
                         !pending.target->composition && !pending.target->selection;
        doc->writes.pop_back();
      }
      queueWrite(doc, std::move(s), false, startsPreedit);
      submitWrites(doc);
    }
  }
  void retireWrites(const std::shared_ptr<Document> &doc, bool commitOnly = false) {
    if (commitOnly)
      for (auto &work : doc->writes)
        work.commitOnly = true;
    doc->closeAfterWrites = true;
    doc->reading.clear();
    doc->rawPlaceholder = false;
    doc->pinyinCaret = -1;
    doc->candidates = 0;
    doc->gridIndex = -1;
    doc->segmented = doc->numeric = doc->ctrlDigit = false;
    doc->hasCaret = doc->hasSnapshot = doc->layoutQueued = false;
    rememberWrites(doc);
  }
  void retireForContextMigration(const std::shared_ptr<Document> &edited) {
    cancelWriteRetry();
    unadviseLayout(*edited);
    retireWrites(edited, true);
    // The replacement document's apply() only drives writes on itself.
    // A commit queued for the retired context still needs its own edit session.
    if (edited->hasPendingCommit()) submitWrites(edited);
    if (!edited->hasPendingCommit() && edited->composition) {
      auto composition = edited->composition.detach();
      schedule(edited->context, [this, edited, composition](TfEditCookie ec) {
        Ptr<ITfRange> range;
        if (SUCCEEDED(composition->GetRange(range.out())) && range && canEdit(*edited))
          range->SetText(ec, 0, L"", 0);
        return canEdit(*edited) ? composition->EndComposition(ec) : S_OK;
      });
    }
  }
  void leave() {
    discardVoiceDraft();
    switcher.clearPending();
    auto old = std::move(current);
    if (!old)
      return;
    cancelWriteRetry();
    unadviseLayout(*old);
    hideCandidates();
    if (hasEngine()) {
      Snapshot s;
      if (SUCCEEDED(request(Cancel, 0, 0, s)) && !s.commit.empty())
        apply(old, std::move(s));
    }
    retireWrites(old);
    if (!old->writeQueued && !old->hasPendingCommit() && old->composition) {
      schedule(old->context, [old](TfEditCookie ec) {
        auto composition = old->composition.detach();
        return composition ? preedit::finish(old->context, ec, composition.get()) : S_OK;
      });
    }
    if (switcher.pendingLanguage && !outstandingEdits && profileWindow)
      PostMessageW(profileWindow, WM_APP, 0, 0);
  }
  bool acceptsInput(ITfContext *ctx) {
    if (!active || !ctx)
      return false;
    TF_STATUS status{};
    if (SUCCEEDED(ctx->GetStatus(&status)) &&
        (status.dwDynamicFlags & TF_SD_READONLY))
      return false;
    Ptr<ITfCompartmentMgr> compartments;
    if (SUCCEEDED(ctx->QueryInterface(IID_ITfCompartmentMgr,
                                      (void **)compartments.out()))) {
      for (auto id : {GUID_COMPARTMENT_KEYBOARD_DISABLED,
                      GUID_COMPARTMENT_EMPTYCONTEXT}) {
        Ptr<ITfCompartment> compartment;
        VARIANT value{};
        if (SUCCEEDED(compartments->GetCompartment(id, compartment.out())) &&
            SUCCEEDED(compartment->GetValue(&value))) {
          bool disabled = value.vt == VT_I4 && value.lVal;
          VariantClear(&value);
          if (disabled)
            return false;
        }
      }
    }
    HWND focus = GetFocus();
    wchar_t cls[64]{};
    if (focus && GetClassNameW(focus, cls, 64) &&
        (!_wcsicmp(cls, L"Edit") || !_wcsnicmp(cls, L"RichEdit", 8)) &&
        (GetWindowLongPtrW(focus, GWL_STYLE) & ES_PASSWORD))
      return false;
    return true;
  }
  bool capsFocused() {
    Ptr<ITfDocumentMgr> doc;
    Ptr<ITfContext> ctx;
    return manager && manager->GetFocus(doc.out()) == S_OK && doc &&
           doc->GetTop(ctx.out()) == S_OK && acceptsInput(ctx);
  }

  // The configured switch key decides whether Caps Lock is captured at all.
  // The hook runs for every Caps and Shift event and must not read the
  // profile there, so it uses the copy the TSF callbacks and focus changes
  // refresh from the appearance snapshot of the current key event.
  bool hookCapsSwitch = true;
  bool hookAltShiftSwitch = false;
  bool hookImmersiveEnabled = true;
  void refreshCapsSwitch() {
    const auto settings = ui();
    hookCapsSwitch = settings.capsSwitch;
    hookAltShiftSwitch = settings.altShiftSwitch;
    hookImmersiveEnabled = settings.immersive.enabled;
  }
  bool capsTapEnabled(bool fromHook = false) {
    return fromHook ? hookCapsSwitch : ui().capsSwitch;
  }
  bool altShiftEnabled(bool fromHook = false) {
    return fromHook ? hookAltShiftSwitch : ui().altShiftSwitch;
  }
  bool immersiveLongHoldEnabled(bool fromHook = false) {
    if (channel.sandboxed || isInsideImmersiveEditor())
      return false;
    return fromHook ? hookImmersiveEnabled : ui().immersive.enabled;
  }
  static bool isInsideImmersiveEditor() {
    HWND fg = GetForegroundWindow();
    if (fg && GetPropW(fg, L"Finput.ImmersiveEditor"))
      return true;
    HWND focus = GetFocus();
    if (focus) {
      HWND root = GetAncestor(focus, GA_ROOT);
      if (root && GetPropW(root, L"Finput.ImmersiveEditor"))
        return true;
    }
    return false;
  }
  void armImmersiveHoldTimer() {
    if (ensureWindow()) {
      SetTimer(profileWindow, immersiveHoldTimer,
               static_cast<UINT>(CapsLockGesture::longHoldThresholdMs), nullptr);
      SetTimer(profileWindow, immersiveCueTimer,
               static_cast<UINT>(ImmersiveCue::showDelayMs), nullptr);
    }
  }
  void cancelImmersiveHoldTimer() {
    if (profileWindow) {
      KillTimer(profileWindow, immersiveHoldTimer);
      KillTimer(profileWindow, immersiveCueTimer);
    }
    ++immersiveCueRequest;
    immersiveCue.cancelHold();
  }
  void renderImmersiveCue(UINT_PTR request, HWND focus, ITfContextView *view, RECT caret,
                          ULONGLONG holdStartMs) {
    if (request != immersiveCueRequest || !active || uiLess || channel.sandboxed ||
        !caps.held || !caps.longHoldArmed || !isForegroundThread() ||
        isInsideImmersiveEditor() || (focus && focus != GetFocus()))
      return;
    if (!nonEmptyRect(caret)) {
      GUITHREADINFO info{sizeof(info)};
      if (GetGUIThreadInfo(GetCurrentThreadId(), &info) && info.hwndCaret) {
        caret = info.rcCaret;
        MapWindowPoints(info.hwndCaret, nullptr, reinterpret_cast<POINT *>(&caret), 2);
      }
    }
    HWND owner = candidateOwner(view);
    if (!owner)
      owner = GetForegroundWindow();
    immersiveCue.showHolding(module, caret, owner, useJapaneseUI(ui()), holdStartMs);
  }
  void handleImmersiveCueTimer() {
    if (!active || uiLess || channel.sandboxed || !caps.held || !caps.longHoldArmed ||
        !isForegroundThread() || !capsFocused() || isInsideImmersiveEditor())
      return;
    const UINT_PTR request = ++immersiveCueRequest;
    const ULONGLONG holdStartMs = caps.holdStartMs ? caps.holdStartMs : GetTickCount64();
    const auto generation = editGeneration;
    Ptr<ITfDocumentMgr> document;
    Ptr<ITfContext> context;
    if (!manager || FAILED(manager->GetFocus(document.out())) || !document ||
        FAILED(document->GetTop(context.out())) || !acceptsInput(context)) {
      renderImmersiveCue(request, GetFocus(), nullptr, {}, holdStartMs);
      return;
    }
    HWND focus = GetFocus();
    AddRef();
    auto owner = std::shared_ptr<Tip>(this, [](Tip *tip) { tip->Release(); });
    auto editContext = context.detach();
    auto job = new Edit([owner, editContext, generation, request, focus, holdStartMs](TfEditCookie ec) {
      if (!owner->active || owner->editGeneration != generation)
        return S_OK;
      Ptr<ITfContextView> view;
      editContext->GetActiveView(view.out());
      RECT caret{};
      TF_SELECTION selection{};
      ULONG fetched = 0;
      if (view && editContext->GetSelection(ec, TF_DEFAULT_SELECTION, 1, &selection, &fetched) == S_OK &&
          fetched == 1 && selection.range) {
        Ptr<ITfRange> range;
        *range.out() = selection.range;
        auto anchor = selection.style.ase == TF_AE_START ? TF_ANCHOR_START : TF_ANCHOR_END;
        BOOL clipped = FALSE;
        if (FAILED(range->Collapse(ec, anchor)) ||
            FAILED(view->GetTextExt(ec, range, &caret, &clipped)) || clipped)
          caret = {};
      }
      owner->renderImmersiveCue(request, focus, view, caret, holdStartMs);
      return S_OK;
    });
    HRESULT done = E_FAIL;
    DWORD timing = outstandingEdits ? TF_ES_ASYNC : TF_ES_ASYNCDONTCARE;
    HRESULT hr = editContext->RequestEditSession(client, job, timing | TF_ES_READ, &done);
    job->Release();
    if (FAILED(hr) || FAILED(done))
      renderImmersiveCue(request, focus, nullptr, {}, holdStartMs);
  }
  void beginImmersiveLaunchCue(HWND fg) {
    if (uiLess || channel.sandboxed)
      return;
    ++immersiveCueRequest;
    RECT caret{};
    GUITHREADINFO info{sizeof(info)};
    if (GetGUIThreadInfo(GetCurrentThreadId(), &info) && info.hwndCaret) {
      caret = info.rcCaret;
      MapWindowPoints(info.hwndCaret, nullptr, reinterpret_cast<POINT *>(&caret), 2);
    }
    immersiveCue.beginLaunching(module, caret, fg, useJapaneseUI(ui()));
  }
  void openImmersiveNow() {
    if (!active || channel.sandboxed || isInsideImmersiveEditor() ||
        onSecureDesktop() || isCredentialHostName(processName().c_str()))
      return;
    hideCandidates();
    dismissModeIndicator();
    allowAnyForegroundWindow();
    HWND fg = GetForegroundWindow();
    HWND focus = GetFocus();
    if (!focus) {
      GUITHREADINFO info{sizeof(info)};
      if (GetGUIThreadInfo(0, &info))
        focus = info.hwndFocus;
    }
    beginImmersiveLaunchCue(fg);
    channel.openImmersiveNow(module, fg, focus);
  }
  static constexpr wchar_t immersiveCapsHoldEventName[] = L"Local\\Finput.ImmersiveCapsHold";
  HANDLE immersiveCapsHoldEvent = nullptr;
  bool deferredCapsUnhook = false;

  void setImmersiveCapsHold(bool heldNow) {
    if (heldNow) {
      if (!immersiveCapsHoldEvent)
        immersiveCapsHoldEvent = CreateEventW(nullptr, TRUE, FALSE, immersiveCapsHoldEventName);
      if (immersiveCapsHoldEvent)
        SetEvent(immersiveCapsHoldEvent);
    } else {
      if (immersiveCapsHoldEvent) {
        ResetEvent(immersiveCapsHoldEvent);
      } else if (HANDLE existing = OpenEventW(EVENT_MODIFY_STATE, FALSE, immersiveCapsHoldEventName)) {
        ResetEvent(existing);
        CloseHandle(existing);
      }
    }
  }

  bool isImmersiveCapsHoldSignaled() const {
    if (immersiveCapsHoldEvent)
      return WaitForSingleObject(immersiveCapsHoldEvent, 0) == WAIT_OBJECT_0;
    HANDLE existing = OpenEventW(SYNCHRONIZE, FALSE, immersiveCapsHoldEventName);
    if (!existing)
      return false;
    bool signaled = WaitForSingleObject(existing, 0) == WAIT_OBJECT_0;
    CloseHandle(existing);
    return signaled;
  }

  void closeImmersiveCapsHoldEvent() {
    if (immersiveCapsHoldEvent) {
      CloseHandle(immersiveCapsHoldEvent);
      immersiveCapsHoldEvent = nullptr;
    }
  }

  void handleImmersiveHoldTimer() {
    if (!active || !isForegroundThread() || !capsFocused() || isInsideImmersiveEditor()) {
      caps.cancelLongHold();
      cancelImmersiveHoldTimer();
      return;
    }
    invalidateUi();
    refreshCapsSwitch();
    if (!hookCapsSwitch || !hookImmersiveEnabled) {
      caps.cancelLongHold();
      cancelImmersiveHoldTimer();
      return;
    }
    const ULONGLONG now = GetTickCount64();
    if (!caps.onLongHoldTimer(now)) {
      if (caps.held && caps.longHoldArmed && profileWindow) {
        const ULONGLONG elapsed = now >= caps.holdStartMs ? (now - caps.holdStartMs) : 0;
        if (elapsed < CapsLockGesture::longHoldThresholdMs) {
          SetTimer(profileWindow, immersiveHoldTimer,
                   std::max<UINT>(USER_TIMER_MINIMUM,
                                  static_cast<UINT>(CapsLockGesture::longHoldThresholdMs - elapsed)),
                   nullptr);
        }
      }
      return;
    }
    setImmersiveCapsHold(true);
    if (caps.restoreNeeded)
      caps.restore();
    openImmersiveNow();
  }

  // Windows updates the toggle bit before TSF receives a Caps Lock key.
  // Suppress the physical tap and deliver it to TSF on release.
  // TSF probes may run before GetMessageExtraInfo reflects the new event.
  // The scan code travels in the key callback's own LPARAM.
  // Caps Lock held with Shift is swallowed too: key() marks printable keys
  // as fullwidth until the chord ends.
  CapsLockGesture caps;
  AltShiftGesture altShift;
  bool shiftChord = false;
  static constexpr DWORD shiftReleaseMaxAge = 250;
  struct ShiftRelease {
    DWORD scan, observedAt;
  };
  std::optional<ShiftRelease> observedShiftUp;
  struct PendingShiftUp {
    std::shared_ptr<ITfContext> context;
    HWND focus;
    WPARAM vk;
    LPARAM lp;
  };
  std::optional<PendingShiftUp> pendingShiftUp;
  static DWORD scanCode(LPARAM lp) { return (lp >> 16) & 0xff; }
  void resetShiftUp() {
    observedShiftUp.reset();
    pendingShiftUp.reset();
  }
  void queueShiftUp(ITfContext *ctx, WPARAM vk, LPARAM lp) {
    // IMM hosts such as Emacs can probe WM_KEYUP without dispatching
    // OnKeyUp. Only recover a release verified by the low-level hook, and
    // wait until the host has had a chance to dispatch it normally.
    if (!observedShiftUp || observedShiftUp->scan != scanCode(lp))
      return;
    // At probe time GetMessageTime() can still describe a previous message.
    // Match the key and consume the hook observation once while it is fresh.
    auto release = std::exchange(observedShiftUp, std::nullopt);
    if (GetTickCount() - release->observedAt > shiftReleaseMaxAge)
      return;
    if (profileWindow && !pendingShiftUp && PostMessageW(profileWindow, shiftUpMessage, 0, 0)) {
      Ptr<ITfContext> origin;
      origin.keep(ctx);
      pendingShiftUp = PendingShiftUp{origin.detach(), GetFocus(), vk, lp};
    }
  }
  void finishShiftUp() {
    auto pending = std::exchange(pendingShiftUp, std::nullopt);
    Ptr<ITfDocumentMgr> doc;
    Ptr<ITfContext> ctx;
    if (!pending || !active || !manager || GetFocus() != pending->focus ||
        manager->GetFocus(doc.out()) != S_OK || !doc ||
        doc->GetTop(ctx.out()) != S_OK || ctx != pending->context.get())
      return;
    BOOL eaten = FALSE;
    key(ctx, pending->vk, pending->lp, &eaten, true, false);
  }
  static inline thread_local Tip *hookOwner = nullptr;
  HHOOK capsHook = nullptr;
  DWORD lastHookTick = 0;
  DWORD hookInstalledTick = 0;
  DWORD lastHookReinstallTick = 0;
  CapsKey capsKey(bool isCaps, bool up, bool held, bool shift, bool other, bool accepts,
                  bool fromHook = false, ULONGLONG nowMs = 0) {
    return caps.onKey(isCaps, up, held, shift, other, accepts, english,
                      capsTapEnabled(fromHook), immersiveLongHoldEnabled(fromHook),
                      nowMs);
  }
  static bool pressed(int vk) { return GetAsyncKeyState(vk) & 0x8000; }
  static bool hasForegroundFocus() {
    // Notepad's top-level window and focused RichEdit run on different threads.
    GUITHREADINFO foreground{sizeof(foreground)};
    if (!GetGUIThreadInfo(0, &foreground))
      return false;
    HWND target = foreground.hwndFocus ? foreground.hwndFocus : foreground.hwndActive;
    return target && GetWindowThreadProcessId(target, nullptr) == GetCurrentThreadId();
  }
  bool isForegroundThread() const {
    if (hasForegroundFocus())
      return true;
    if (manager) {
      BOOL focused = FALSE;
      if (manager->IsThreadFocus(&focused) == S_OK && focused) {
        HWND fg = GetForegroundWindow();
        DWORD pid = 0;
        if (fg && GetWindowThreadProcessId(fg, &pid) && pid == GetCurrentProcessId())
          return true;
      }
    }
    return false;
  }
  bool isCapsHookStale() const {
    if (!capsHook || channel.sandboxed || !manager)
      return false;
    DWORD now = GetTickCount();
    return now - lastHookTick > 1500 && now - hookInstalledTick > 1500;
  }
  void ensureCapsHook(bool verifyAlive = false) {
    if (!active || !manager || channel.sandboxed || !isForegroundThread())
      return;
    if (!capsHook) {
      focusCapsHook(true);
      return;
    }
    if (hookOwner != this)
      hookOwner = this;
    if (verifyAlive && isCapsHookStale()) {
      DWORD now = GetTickCount();
      if (now - lastHookReinstallTick > 2000) {
        lastHookReinstallTick = now;
        UnhookWindowsHookEx(capsHook);
        capsHook = nullptr;
        focusCapsHook(true);
      }
    }
  }
  void handleCapsTap(ITfContext *explicitContext = nullptr) {
    if (!active || (!explicitContext && (!manager || !isForegroundThread())))
      return;
    const bool staleHook = !explicitContext && hookCapsSwitch;
    if (channel.sandboxed)
      channel.resetSandboxUi();
    invalidateUi();
    if (!capsTapEnabled()) {
      // The hook swallowed this tap with a stale cache before seeing caps_switch=0.
      // Forward the Caps Lock toggle so even this first press is not lost.
      if (staleHook)
        caps.restore();
      return;
    }
    Ptr<ITfDocumentMgr> doc;
    Ptr<ITfContext> focused;
    ITfContext *ctx = explicitContext;
    if (!ctx) {
      if (manager->GetFocus(doc.out()) != S_OK || !doc ||
          doc->GetTop(focused.out()) != S_OK)
        return;
      ctx = focused;
    }
    if (!acceptsInput(ctx))
      return;
    BOOL eaten = FALSE;
    InputKey event{VK_F13, static_cast<LPARAM>(CapsLockGesture::switchScan) << 16,
                    0xffca, 0};
    dispatchKey(ctx, event, &eaten, true, false);
  }
  void handleAltShiftTap(ITfContext *explicitContext = nullptr) {
    if (!active || (!explicitContext && (!manager || !isForegroundThread())))
      return;
    if (channel.sandboxed)
      channel.resetSandboxUi();
    invalidateUi();
    if (!altShiftEnabled())
      return;
    Ptr<ITfDocumentMgr> doc;
    Ptr<ITfContext> focused;
    ITfContext *ctx = explicitContext;
    if (!ctx) {
      if (manager->GetFocus(doc.out()) != S_OK || !doc ||
          doc->GetTop(focused.out()) != S_OK)
        return;
      ctx = focused;
    }
    if (!acceptsInput(ctx))
      return;
    BOOL eaten = FALSE;
    InputKey event{VK_F13, static_cast<LPARAM>(AltShiftGesture::switchScan) << 16,
                    0xffca, 0};
    dispatchKey(ctx, event, &eaten, true, false);
  }
  static LRESULT CALLBACK capsProc(int code, WPARAM msg, LPARAM param) {
    auto tip = hookOwner;
    if (code == HC_ACTION && tip) {
      tip->lastHookTick = GetTickCount();
      auto key = reinterpret_cast<KBDLLHOOKSTRUCT *>(param);
      if ((key->flags & LLKHF_INJECTED) &&
          key->dwExtraInfo == AltShiftGesture::maskMarker)
        return CallNextHookEx(nullptr, code, msg, param);
      bool up = msg == WM_KEYUP || msg == WM_SYSKEYUP;
      bool isCaps = CapsLockGesture::isCapsLockKey(*key);
      bool isShift = CapsLockGesture::isShiftKey(key->vkCode);
      bool isAlt = AltShiftGesture::isAltKey(key->vkCode);
      if (tip->isForegroundThread()) {
        if (tip->hookAltShiftSwitch) {
          const bool lAlt = key->vkCode == VK_LMENU ? !up : pressed(VK_LMENU);
          const bool rAlt = key->vkCode == VK_RMENU ? !up : pressed(VK_RMENU);
          const bool lShift = key->vkCode == VK_LSHIFT ? !up : pressed(VK_LSHIFT);
          const bool rShift = key->vkCode == VK_RSHIFT ? !up : pressed(VK_RSHIFT);
          const bool altAfter = lAlt || rAlt;
          const bool shiftAfter = lShift || rShift;
          const bool otherMod = pressed(VK_CONTROL) || pressed(VK_LWIN) || pressed(VK_RWIN);
          const bool needsAccepts = !up && (isAlt || isShift) && altAfter && shiftAfter &&
                                    !otherMod && !tip->altShift.dirty && !tip->altShift.armed;
          const bool accepts = needsAccepts && tip->capsFocused();
          if (tip->altShift.onKey(isAlt, isShift, up, altAfter, shiftAfter,
                                  otherMod, accepts, true) == AltShiftAction::Trigger) {
            tip->shiftChord = true;
            tip->observedShiftUp.reset();
            if (!tip->profileWindow || !PostMessageW(tip->profileWindow, altShiftTapMessage, 0, 0)) {
              INPUT keys[2]{};
              for (auto &k : keys) {
                k.type = INPUT_KEYBOARD;
                k.ki.wVk = VK_F13;
                k.ki.wScan = AltShiftGesture::switchScan;
              }
              keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
              SendInput(2, keys, sizeof(INPUT));
            }
            if (tip->altShift.injectMaskAndRelease(*key))
              return 1;
          }
        } else if (tip->altShift.armed || tip->altShift.dirty) {
          tip->altShift.reset();
        }
      } else if (tip->altShift.armed || tip->altShift.dirty) {
        tip->altShift.reset();
      }
      if (isCaps || isShift) {
        // A down delivered to TSF must also finish there if the hook recovers
        // mid-gesture. Windows needs the injected restore pair to update the
        // lock bit before TSF consumes it.
        if (tip->caps.restoreNeeded ||
            (isCaps && (key->flags & LLKHF_INJECTED) &&
             key->dwExtraInfo == CapsLockGesture::restoreMarker))
          return CallNextHookEx(nullptr, code, msg, param);
        if (tip->isForegroundThread()) {
          const bool capsChord = tip->caps.held || tip->caps.wideHeld;
          const bool wasHeld = tip->caps.held;
          const bool wasLongHoldConsumed = tip->caps.longHoldConsumed;
          auto action = tip->capsKey(
              isCaps, up, key->vkCode == VK_CAPITAL && pressed(VK_CAPITAL),
              pressed(VK_SHIFT),
              pressed(VK_CONTROL) || pressed(VK_MENU) ||
                  pressed(VK_LWIN) || pressed(VK_RWIN),
              tip->hookCapsSwitch && !up &&
                  (isCaps ? !tip->caps.held && !tip->caps.wideHeld
                          : tip->caps.held) &&
                  tip->capsFocused(),
              true, GetTickCount64());
          if (!wasHeld && tip->caps.held && tip->caps.longHoldArmed)
            tip->armImmersiveHoldTimer();
          else if (wasHeld && !tip->caps.held)
            tip->cancelImmersiveHoldTimer();
          if (action != CapsKey::Pass) {
            if (action == CapsKey::LongHold) {
              tip->cancelImmersiveHoldTimer();
              tip->setImmersiveCapsHold(true);
              allowAnyForegroundWindow();
              if (tip->profileWindow)
                PostMessageW(tip->profileWindow, immersiveTriggerMessage, 0, 0);
            } else if (action == CapsKey::Tap) {
              if (!tip->profileWindow || !PostMessageW(tip->profileWindow, capsTapMessage, 0, 0)) {
                INPUT keys[2]{};
                for (auto &k : keys) {
                  k.type = INPUT_KEYBOARD;
                  k.ki.wVk = VK_F13;
                  k.ki.wScan = CapsLockGesture::switchScan;
                }
                keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
                SendInput(2, keys, sizeof(INPUT));
              }
            } else if (wasLongHoldConsumed && !tip->caps.longHoldConsumed &&
                       isCaps && up) {
              tip->setImmersiveCapsHold(false);
              allowAnyForegroundWindow();
            }
            return 1;
          }
          if (wasLongHoldConsumed && !tip->caps.longHoldConsumed)
            tip->setImmersiveCapsHold(false);
          if (!isCaps) {
            if (up && !capsChord && !pressed(VK_MENU))
              tip->observedShiftUp = ShiftRelease{key->scanCode, GetTickCount()};
            else if (tip->observedShiftUp && tip->observedShiftUp->scan == key->scanCode)
              tip->observedShiftUp.reset();
          }
        } else {
          const ULONGLONG nowMs = GetTickCount64();
          if (tip->deferredCapsUnhook && tip->caps.longHoldConsumed &&
              !tip->isImmersiveCapsHoldSignaled()) {
            // The newly focused immersive editor already consumed the release.
            tip->focusCapsHook(false, true);
          } else {
            const bool wasLongHold = tip->caps.longHoldConsumed;
            if (tip->caps.onFocusLostKey(isCaps, up, nowMs)) {
              tip->cancelImmersiveHoldTimer();
              if (wasLongHold && !tip->caps.longHoldConsumed) {
                tip->setImmersiveCapsHold(false);
                if (tip->deferredCapsUnhook)
                  tip->focusCapsHook(false, true);
              }
              return 1;
            }
            if (tip->deferredCapsUnhook && !tip->caps.longHoldActive(nowMs)) {
              tip->setImmersiveCapsHold(false);
              tip->focusCapsHook(false, true);
            }
          }
        }
      } else if ((msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN) &&
                 tip->caps.held && tip->caps.longHoldArmed) {
        tip->caps.cancelLongHold();
        tip->cancelImmersiveHoldTimer();
      } else if (tip->deferredCapsUnhook && !tip->isForegroundThread() &&
                 (!tip->caps.longHoldActive(GetTickCount64()) ||
                  !tip->isImmersiveCapsHoldSignaled())) {
        if (!tip->caps.longHoldActive(GetTickCount64()))
          tip->setImmersiveCapsHold(false);
        tip->focusCapsHook(false, true);
      }
    }
    return CallNextHookEx(nullptr, code, msg, param);
  }
  void focusCapsHook(bool foreground, bool force = false) {
    if (foreground) {
      deferredCapsUnhook = false;
      ensureWindow();
      if (channel.sandboxed)
        channel.resetSandboxUi();
      invalidateUi();
      refreshCapsSwitch();
      if (isInsideImmersiveEditor() && isImmersiveCapsHoldSignaled())
        caps.beginConsumedLongHold(GetTickCount64());
    }
    if (!channel.sandboxed) {
      if (foreground) {
        if (!capsHook) {
          capsHook = SetWindowsHookExW(WH_KEYBOARD_LL, capsProc, module, 0);
          if (capsHook) {
            hookOwner = this;
            hookInstalledTick = lastHookTick = GetTickCount();
          }
        } else {
          hookOwner = this;
        }
      } else if (capsHook) {
        // Keep the LL hook alive across the brief focus handoff to the immersive
        // editor while Caps Lock is still physically held from the long-hold
        // trigger, so auto-repeats cannot slip through and toggle Caps Lock on.
        if (!force && caps.longHoldActive(GetTickCount64())) {
          deferredCapsUnhook = true;
          cancelImmersiveHoldTimer();
          caps.resetExceptLongHold();
          altShift.reset();
          resetShiftUp();
          return;
        }
        deferredCapsUnhook = false;
        UnhookWindowsHookEx(capsHook);
        capsHook = nullptr;
        if (hookOwner == this)
          hookOwner = nullptr;
      }
    }
    if (!foreground) {
      deferredCapsUnhook = false;
      cancelImmersiveHoldTimer();
      caps.resetFocusState();
      altShift.reset();
      resetShiftUp();
    }
  }
  static bool printableKey(int sym, int mask) {
    return !(mask & ((1 << 30) | 4)) && sym >= 32 && sym < 127;
  }
  wchar_t englishPairCloser(int sym, int mask) {
    if (!printableKey(sym, mask))
      return 0;
    wchar_t closer;
    switch (sym) {
    case '(': closer = L')'; break;
    case '[': closer = L']'; break;
    case '{': closer = L'}'; break;
    case '<': closer = L'>'; break;
    case '"': closer = L'"'; break;
    case '\'': closer = L'\''; break;
    default: return 0;
    }
    return ui().autoPairSymbols && !terminal && !isPasswordControl(GetFocus()) ? closer : 0;
  }
  void completeEnglishPair(ITfContext *ctx, int sym, int mask, Snapshot &s) {
    if (s.commit.size() != 1 || s.commit.front() != sym || !s.reading.empty())
      return;
    const wchar_t closer = englishPairCloser(sym, mask);
    if (!closer)
      return;
    if (sym == '\'') {
      // An apostrophe immediately after a word is usually a contraction or a
      // possessive. If the host won't let us check, type only the apostrophe.
      std::wstring left;
      if (!readSurroundingContext(ctx, left, 1))
        return;
      if (!left.empty()) {
        WORD type = 0;
        if (left.back() == L'_' ||
            (GetStringTypeW(CT_CTYPE1, &left.back(), 1, &type) && (type & (C1_ALPHA | C1_DIGIT))))
          return;
      }
    }
    s.commit.push_back(closer);
    s.commitBack = 1;
  }
  bool claimsShortcut(int sym, int mask, const Document *doc) {
    return claimsShortcut(ui(), sym, mask, doc);
  }
  bool claimsShortcut(const Appearance &bindings, int sym, int mask, const Document *doc) {
    if (bindings.languageKey.matches(sym, mask))
      return true;
    if (!english)
      for (const auto &chord : bindings.luaKeys)
        if (chord.matches(sym, mask)) return true;
    // The Chinese schema imports Rime's numbered_mode_switch bindings.
    if (!japanese && mask == 5 && sym < 127 &&
        std::string_view("12345!@#$%").find(char(sym)) != std::string_view::npos)
      return true;
    if (!doc)
      return false;
    if (english || doc->reading.empty())
      return false;
    if (doc->candidates && (bindings.prevPageKey.matches(sym, mask) ||
                            bindings.nextPageKey.matches(sym, mask)))
      return true;
    if (mask != 4)
      return false;
    if (doc->candidates && doc->ctrlDigit && !doc->segmented &&
        sym >= '0' && sym <= '9')
      return true;
    if (doc->segmented && japanese && sym >= '0' && sym <= '9')
      return true;
    if (doc->segmented && (sym == 'z' || sym == 0xff0d))
      return true;
    if (sym == 'd' && doc->candidates)
      return true;
    if (sym == 0xff51 || sym == 0xff53)
      return doc->pinyinCaret >= 0;
    if (japanese)
      return sym == 'k';
    if (sym == 0xff08) // Ctrl+Backspace
      return !doc->numeric && doc->reading.find_first_of(L"abcdefghijklmnopqrstuvwxyz") != std::wstring::npos;
    // Preserve the Chinese schema's composing-only emacs_editing bindings.
    return sym < 127 && std::string_view("pnbfaedkhg[yv").find(char(sym)) != std::string_view::npos;
  }
  bool uiRefreshedOnTestDown = false;
  HRESULT key(ITfContext *ctx, WPARAM vk, LPARAM lp, BOOL *eaten, bool up,
              bool test) {
    struct KeyScope {
      Tip &tip;
      explicit KeyScope(Tip &t) : tip(t) { ++tip.keyDepth; }
      ~KeyScope() { --tip.keyDepth; tip.lastInput = GetTickCount64(); }
    } guard(*this);
    *eaten = FALSE;
    if (!up) {
      if (test) {
        invalidateUi();
        uiRefreshedOnTestDown = true;
      } else if (!std::exchange(uiRefreshedOnTestDown, false)) {
        invalidateUi();
      }
    }
    if (!acceptsInput(ctx))
      return S_OK;
    const bool shiftKey = CapsLockGesture::isShiftKey(vk);
    const bool altKey = AltShiftGesture::isAltKey(vk);
    if (shiftKey && up && !test) {
      if (observedShiftUp && observedShiftUp->scan == scanCode(lp))
        observedShiftUp.reset();
      if (pendingShiftUp && pendingShiftUp->context.get() == ctx &&
          scanCode(pendingShiftUp->lp) == scanCode(lp))
        pendingShiftUp.reset();
    }
    const bool shiftHeld = GetKeyState(VK_SHIFT) < 0;
    const bool ctrlHeld = GetKeyState(VK_CONTROL) < 0;
    const bool altHeld = GetKeyState(VK_MENU) < 0;
    const bool winHeld = GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0;
    if (!test && !up && shiftKey && !(lp & (1L << 30)))
      shiftChord = ctrlHeld;
    int sym = 0;
    bool kanaLock = false;
    // With Shift held the Japanese layout reports Caps Lock as VK 0xF0 rather
    // than VK_CAPITAL, the same as the hook. The scan code identifies it.
    const bool capsEvent = vk == VK_CAPITAL ||
                           (vk == 0xF0 && ((lp >> 16) & 0xff) == CapsLockGesture::switchScan);
    if (channel.sandboxed && !up && !(lp & (1L << 30)) &&
        (capsEvent || (ctrlHeld && vk == 'J') ||
         (vk >= VK_F1 && vk <= VK_F12) ||
         (channel.sandboxAppearanceLoaded && channel.sandboxAppearance.languageKey.sym != 0 &&
          ctrlHeld && !altHeld && !winHeld &&
          vk != VK_CONTROL && vk != VK_LCONTROL && vk != VK_RCONTROL) ||
         (altKey && shiftHeld) || (shiftKey && altHeld)) &&
        (test || !caps.held))
      channel.resetSandboxUi();
    // Sync hookCapsSwitch / hookAltShiftSwitch on every key event so a changed
    // setting takes effect even if focus never left the host while settings were saving.
    const bool capsEnabled = capsTapEnabled();
    const bool altShiftOn = altShiftEnabled();
    bool capsTap = false;
    if (altShiftOn && !capsHook) {
      const bool altAfter = altKey ? !up : altHeld;
      const bool shiftAfter = shiftKey ? !up : shiftHeld;
      const bool otherMod = ctrlHeld || winHeld;
      if (test) {
        if (!up) {
          altShift.onKey(altKey, shiftKey, false, altAfter, shiftAfter, otherMod, true, true);
        } else {
          auto probe = altShift;
          if (probe.onKey(altKey, shiftKey, true, altAfter, shiftAfter, otherMod, true, true) ==
              AltShiftAction::Trigger) {
            *eaten = TRUE;
            return S_OK;
          }
          if (!altAfter && !shiftAfter)
            altShift.reset();
        }
      } else if (altShift.onKey(altKey, shiftKey, up, altAfter, shiftAfter, otherMod, true, true) ==
                 AltShiftAction::Trigger) {
        shiftChord = true;
        up = false;
        capsTap = true;
        sym = 0xffca; // XK_F13, bound to the other Finput schema.
      }
    } else if (!altShiftOn) {
      altShift.reset();
    }
    if (!capsTap && (winHeld || altHeld || (altKey && !up))) {
      if (!up && shiftHeld)
        shiftChord = true;
      return S_OK;
    }
    if (!test && !capsEvent && !capsTap)
      ensureCapsHook(!up && !(lp & (1L << 30)));
    // A Caps press swallowed by the hook never reaches TSF. Excel can deliver
    // it here even with a freshly installed hook; its probe must claim the
    // press for OnKeyDown and OnKeyUp to receive the gesture.
    const bool shiftEvent = (!capsHook || caps.restoreNeeded) && shiftKey;
    if (!capsEnabled && !caps.held && !caps.wideHeld && !caps.wideAwaitingUp)
      caps.restoreNeeded = false;
    if (capsEvent && CapsLockGesture::restoreRecent()) {
      if (test) {
        *eaten = TRUE;
        return S_OK;
      }
      if (up)
        CapsLockGesture::restorePending = false;
      *eaten = TRUE;
      return S_OK;
    }
    if ((capsEvent || shiftEvent) && !test) {
      bool shift = GetKeyState(VK_SHIFT) < 0;
      bool other = GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_MENU) < 0 ||
                   GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0;
      bool wasHeld = caps.held, wasWide = caps.wideHeld;
      bool wasLongHoldConsumed = caps.longHoldConsumed;
      CapsKey action = capsKey(capsEvent, up, capsEvent && !up && (lp & (1L << 30)),
                               shift, other, true, false, GetTickCount64());
      if (!wasHeld && caps.held && caps.longHoldArmed)
        armImmersiveHoldTimer();
      else if (wasHeld && !caps.held)
        cancelImmersiveHoldTimer();
      if (capsEvent && !up && action == CapsKey::Swallow && !wasHeld && !wasWide)
        caps.restoreNeeded = true;
      if (action == CapsKey::LongHold) {
        cancelImmersiveHoldTimer();
        setImmersiveCapsHold(true);
        if (caps.restoreNeeded)
          caps.restore();
        openImmersiveNow();
        *eaten = TRUE;
        return S_OK;
      }
      if (action == CapsKey::Tap) {
        up = false; // Handle a captured tap as a key-down.
        capsTap = true;
        sym = 0xffca; // XK_F13, bound to the other Finput schema.
      } else if (action != CapsKey::Pass) {
        if (wasLongHoldConsumed && !caps.longHoldConsumed && capsEvent && up) {
          setImmersiveCapsHold(false);
          allowAnyForegroundWindow();
        }
        // Wait for Shift to be released before injecting Shift+Caps: some
        // layouts treat that chord differently from a bare Caps Lock tap.
        if (capsEvent && up && caps.restoreNeeded && !caps.held && !caps.wideHeld &&
            !caps.wideAwaitingUp && !caps.longHoldConsumed && !pressed(VK_SHIFT))
          caps.restore();
        *eaten = TRUE;
        return S_OK;
      } else if (!capsEvent && up && caps.restoreNeeded && !pressed(VK_CAPITAL)) {
        // A chord may end on either key first. The Japanese layout can also
        // omit the Caps Lock release; restore once both keys are up.
        caps.restore();
      }
    } else if (!capsEvent && !shiftEvent && !up && !test &&
               caps.held && caps.longHoldArmed) {
      caps.cancelLongHold();
      cancelImmersiveHoldTimer();
    } else if (capsEvent && test) {
      bool other = GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_MENU) < 0 ||
                   GetKeyState(VK_LWIN) < 0 || GetKeyState(VK_RWIN) < 0;
      bool shift = GetKeyState(VK_SHIFT) < 0;
      auto probe = caps;
      if (probe.onKey(true, up, !up && (lp & (1L << 30)), shift, other,
                      true, english, capsEnabled,
                      immersiveLongHoldEnabled(), GetTickCount64()) != CapsKey::Pass) {
        *eaten = TRUE;
        return S_OK;
      }
    }
    const auto doc = current && current->context == ctx ? current : nullptr;
    const bool composing = doc && !doc->reading.empty();
    // When Caps Lock belongs to the system (another switch key is configured)
    // and Caps Lock is toggled on while idle, pass printable keys straight to
    // Windows so Caps Lock types uppercase letters instead of pinyin/romaji.
    const bool capsLockPassthrough =
        !capsEnabled && !english && !composing && (GetKeyState(VK_CAPITAL) & 1) != 0;
    if (!capsTap) {
      const DWORD scan = (lp >> 16) & 0xff;
      if (vk == VK_F13 &&
          (scan == CapsLockGesture::switchScan || scan == AltShiftGesture::switchScan)) {
        const bool allowed = scan == CapsLockGesture::switchScan ? capsEnabled : altShiftOn;
        if (!allowed)
          return S_OK;
        if (up || (lp & (1L << 30))) {
          *eaten = TRUE;
          return S_OK;
        }
        if (scan == CapsLockGesture::switchScan &&
            (GetKeyState(VK_SHIFT) < 0 || GetKeyState(VK_CONTROL) < 0))
          return S_OK;
        if (test) {
          *eaten = TRUE;
          return S_OK;
        }
        capsTap = true;
        sym = 0xffca; // XK_F13, bound to the other Finput schema.
      } else {
        sym = keySym(vk, lp, (!english && !capsLockPassthrough) || ctrlHeld, kanaLock);
      }
    }
    if (!sym) {
      if (!up && shiftHeld)
        shiftChord = true;
      return S_OK;
    }
    int mask = capsTap ? 0 : ((up ? 1 << 30 : 0) | (shiftHeld ? 1 : 0) | (ctrlHeld ? 4 : 0));
    if (shiftKey && !capsTap) {
      // An application shortcut never reaches Rime to disarm its Shift tap.
      // Ctrl+Shift tells the composer to reset its modifier state, not toggle.
      mask = (mask & (1 << 30)) | (shiftChord || ctrlHeld ? 5 : 0);
      if (up && !test)
        shiftChord = false;
    }
    // The Caps Lock chord marks printable keys with librime's lock bit, which
    // finput_words.lua turns into fullwidth characters. Keys with Ctrl keep
    // their shortcuts and stay unmarked, so librime sees them as before.
    if (caps.wideHeld && !english && !(mask & 4) && !up && sym >= 33 && sym <= 126) {
      if (mask & 1)
        mask |= 2;
      else {
        caps.wideHeld = false;
        if (caps.restoreNeeded && !pressed(VK_CAPITAL))
          caps.restore();
      }
    }
    const bool printable = printableKey(sym, mask);
    // With Kana Lock, Windows would translate the passed-through key to
    // kana. Use the Latin mapping from keySym, preserving Caps and Shift.
    if (capsLockPassthrough && kanaLock && printable && sym != ' ') {
      if (shiftHeld)
        shiftChord = true;
      *eaten = TRUE;
      if (!test) {
        if (!current || current->context != ctx) {
          leave();
          bindDocument(ctx);
        }
        Snapshot literal;
        literal.eaten = true;
        literal.ja = japanese;
        literal.commitLanguage = japanese ? japaneseLanguage : chineseLanguage;
        literal.commit.assign(1, static_cast<wchar_t>(sym));
        apply(current, std::move(literal));
      }
      return S_OK;
    }
    const bool compositionKey = !up && !(mask & 4) &&
                                (vk == VK_BACK || vk == VK_RETURN || vk == VK_ESCAPE);
    const bool defer = switcher.pendingLanguage && !capsTap &&
                       (!current || !current->hasPendingCommit()) &&
                       ((!capsLockPassthrough && printable) || shiftKey ||
                        (compositionKey && switcher.pendingKeys.context.get() == ctx));
    if (doc && !up && !doc->lastWord.empty()) {
      if (vk == VK_BACK && !mask && !english && doc->context == ctx &&
          GetTickCount64() - doc->lastWordAt <= 5000) {
        if (!doc->deletingWord) {
          std::wstring left;
          if (!outstandingEdits && !doc->hasPendingCommit() &&
              readSurroundingContext(ctx, left, inputPipe::maxContextChars, true) &&
              left.size() >= doc->lastWord.size() &&
              left.compare(left.size() - doc->lastWord.size(), doc->lastWord.size(), doc->lastWord) == 0) {
            doc->beforeDeletion = left.substr(0, left.size() - doc->lastWord.size());
            doc->deletingWord = true;
          } else {
            doc->lastWord.clear();
          }
        }
      } else if (!printable || mask || capsTap) {
        doc->lastWord.clear();
        doc->deletingWord = false;
      }
    }
    bool claim = defer || capsTap || shiftKey;
    if (!claim && !up && sym != 0xffe3) {
      if ((mask & 4) || (vk >= VK_F1 && vk <= VK_F13))
        claim = claimsShortcut(sym, mask, doc.get());
      else
        // Dispatch editing keys while a list is up, including ones that only
        // dismiss it (for example Left moving the application's caret).
        claim = composing ||
                (printable && ((!english && !capsLockPassthrough) ||
                               (english && ((mask & 1) || (kanaLock && sym != ' ') ||
                                            englishPairCloser(sym, mask)))));
    }
    if (!claim) {
      // Hosts can handle navigation and newlines after just a probe.
      // Break learning and numeric punctuation before the next dispatched key.
      if (doc && !up && !english && !composing &&
          (vk == VK_BACK || vk == VK_RETURN || vk == VK_TAB || vk == VK_DELETE ||
           (vk >= VK_PRIOR && vk <= VK_DOWN)))
        doc->idleBoundary = true;
      if (!up && shiftHeld)
        shiftChord = true;
      return S_OK;
    }
    // Probes may be repeated or abandoned. Only dispatch may advance Rime.
    if (test) {
      if (shiftKey && up)
        queueShiftUp(ctx, vk, lp);
      *eaten = TRUE;
      return S_OK;
    }
    InputKey event{vk, lp, sym, mask};
    if (defer) {
      // Keep the symbol and modifiers from the original event. The layout
      // and the physical modifier state can change before we replay it.
      HWND focus = GetFocus();
      if (switcher.pendingKeys.context.get() != ctx || switcher.pendingKeys.focus != focus) {
        Ptr<ITfContext> origin;
        origin.keep(ctx);
        switcher.pendingKeys = {origin.detach(), focus, {}};
      }
      switcher.pendingKeys.keys.push_back(event);
      *eaten = TRUE;
      return S_OK;
    }
    return dispatchKey(ctx, event, eaten, capsTap, capsEvent);
  }
  HRESULT dispatchKey(ITfContext *ctx, const InputKey &event, BOOL *eaten,
                      bool capsTap, bool capsEvent) {
    const auto [vk, lp, sym, mask] = event;
    const bool up = (mask & (1 << 30)) != 0;
    if (!current || current->context != ctx) {
      leave();
      bindDocument(ctx);
    }
    auto doc = current;
    if (!up && doc->hasPendingCommit())
      submitWrites(doc);
    if (current != doc) {
      *eaten = capsTap;
      if (capsTap && capsEvent)
        caps.restore();
      return S_OK;
    }
    bool wasJapanese = japanese;
    if (std::exchange(doc->idleBoundary, false) && doc->reading.empty() && !english) {
      bool replacing = false;
      if (std::exchange(doc->deletingWord, false) && !up && printableKey(sym, mask) &&
          GetTickCount64() - doc->lastWordAt <= 5000) {
        std::wstring left;
        // The first read may have been truncated by the context window.
        const auto &before = doc->beforeDeletion;
        const bool clipped = before.size() + doc->lastWord.size() == inputPipe::maxContextChars;
        replacing = readSurroundingContext(ctx, left, inputPipe::maxContextChars, true) &&
                    (clipped ? left.size() >= before.size() &&
                               left.compare(left.size() - before.size(), before.size(), before) == 0
                             : left == before);
      }
      doc->lastWord.clear();
      doc->beforeDeletion.clear();
      Snapshot ignored;
      request(Cancel, replacing ? 1 : 0, 0, ignored);
    }
    InputMode previousMode = inputModeFor(english, japanese);
    Snapshot s;
    Operation op = doc->gridIndex >= 0 && !up ? GridKey : Key;
    int a = sym, b = mask;
    // Resolve explicit mode changes before grid handling, editing and Lua.
    if (!up && ui().languageKey.matches(sym, mask)) {
      op = english ? LeaveEnglish : SetLanguage;
      a = english ? 0 : (japanese ? chineseLanguage : japaneseLanguage);
      b = 0;
    } else if (english && capsTap) {
      op = LeaveEnglish;
      a = b = 0;
    } else if (mask == 4 && sym == 'd' && (lp & (1L << 30))) {
      if (op == GridKey) {
        op = Grid;
        a = -1; // Keep the highlight on a Ctrl+D auto-repeat.
        b = 0;
      } else if (doc->candidates) {
        const auto bindings = ui();
        if (!bindings.prevPageKey.matches(sym, mask) && !bindings.nextPageKey.matches(sym, mask)) {
          *eaten = TRUE; // Do not clear the next highlighted word on repeat.
          return S_OK;
        }
      }
    } else if (!mask && !channel.sandboxed && popup.visible() && doc->candidates &&
               !doc->segmented && vk == VK_DOWN && doc->gridIndex < 0) {
      op = Grid;
      a = -1; // Expand around the current Rime highlight.
      b = 0;
    } else if (!mask && doc->gridIndex >= 0) {
      int index = doc->gridIndex;
      const auto grid = candidateGridLayout(ui());
      int page = index - index % grid.size();
      const auto slot = candidateDigits.find(static_cast<wchar_t>(vk));
      if (vk >= VK_LEFT && vk <= VK_DOWN) {
        op = Grid;
        int step = vk == VK_LEFT ? -1 : vk == VK_RIGHT ? 1 :
                   vk == VK_UP ? -grid.columns : grid.columns;
        a = std::max(0, index + step);
        if (vk == VK_UP && index < grid.columns)
          a = index;
        b = 0;
        if (vk == VK_DOWN) {
          if (doc->candidates < grid.size()) {
            int last = page + doc->candidates - 1;
            a = index / grid.columns == last / grid.columns ? index : std::min(a, last);
          } else if (a >= page + grid.size())
            b = a % grid.columns;
        }
      } else if ((!doc->ctrlDigit || doc->segmented) &&
                 slot < static_cast<size_t>(doc->candidates)) {
        op = ChooseAbsolute;
        a = page + static_cast<int>(slot);
      } else if (!doc->segmented && (vk == VK_SPACE || (vk == VK_RETURN && !japanese))) {
        // Japanese Return goes through GridKey to confirm the inline text.
        op = ChooseAbsolute;
        a = index;
      } else if (vk == VK_ESCAPE) {
        op = State;
      }
    }
    HRESULT preparation = S_OK;
    bool luaKey = false;
    if (op == Key && !up && !capsTap && !english && doc->reading.empty()) {
      for (const auto &chord : ui().luaKeys) {
        if (chord.matches(sym, mask)) { luaKey = true; break; }
      }
    }
    if (op == Key && !up && !capsTap && !english && doc->reading.empty() &&
        (printableKey(sym, mask) || luaKey) && !outstandingEdits &&
        !doc->hasPendingCommit()) {
      std::wstring surrounding, right;
      preparation = ensureEngineReady();
      if (SUCCEEDED(preparation) && channel.contextSupported) {
        bool readable = readSurroundingContext(ctx, surrounding, maxLeftChars, false,
                                             channel.editorContext ? &right : nullptr);
        if (readable && surrounding.empty()) surrounding = L"\x01";
        if (readable || channel.editorContext) {
          const bool safe = !onSecureDesktop() && !isCredentialHostName(processName().c_str()) &&
                            !isPasswordControl(GetFocus());
          const auto app = safe ? std::wstring_view(applicationBucket()) : std::wstring_view{};
          preparation = channel.setContext(surrounding, right, app);
          if (FAILED(preparation) && preparation != HRESULT_FROM_WIN32(ERROR_TIMEOUT) && !hasEngine()) {
            preparation = ensureEngineReady();
            if (SUCCEEDED(preparation) && channel.contextSupported)
              preparation = channel.setContext(surrounding, right, app);
          }
        }
      }
    }
    // A failed handshake or timed-out context call has already consumed
    // this key's connection attempt. Don't block again in request().
    bool freshSession = false;
    if (FAILED(preparation) || FAILED(request(op, a, b, s, &freshSession))) {
      // OnTestKeyDown already claimed printable keys; commit the literal so
      // hosts that skip WM_CHAR after a claimed probe do not swallow typing
      // while the engine is starting or unavailable.
      if ((op == Key || op == GridKey) && !up && !capsTap && printableKey(sym, mask)) {
        // Applying a literal replaces the entire TSF composition. Keep the
        // visible preedit even when the timed-out key cannot safely be retried.
        if (doc == current && !doc->reading.empty()) {
          if (!doc->rawPlaceholder) s.commit = doc->reading;
          s.commitLanguage = wasJapanese ? japaneseLanguage : chineseLanguage;
          disconnectEngine();
        }
        s.commit.push_back(static_cast<wchar_t>(sym));
        if (previousMode == InputMode::English)
          completeEnglishPair(ctx, sym, mask, s);
        s.eaten = true;
        *eaten = TRUE;
        apply(doc, std::move(s));
        return S_OK;
      }
      *eaten = capsTap;
      if (capsTap && capsEvent)
        caps.restore();
      return S_OK;
    }
    if (op == SetLanguage) s.eaten = true;
    if (doc != current) {
      *eaten = s.eaten || capsTap || !s.commit.empty();
      apply(doc, std::move(s));
      if (capsTap && capsEvent)
        caps.restore();
      return S_OK;
    }
    if (!up && vk == VK_BACK && !s.eaten && doc->deletingWord)
      doc->idleBoundary = true;
    if (op == State)
      s.eaten = true;
    // Hosts may skip WM_CHAR once the probe claims a printable key. Give Rime
    // first refusal, then write the literal if it neither handled nor used it.
    if (printableKey(sym, mask) && !s.eaten && s.reading.empty() && s.commit.empty()) {
      s.commit.assign(1, static_cast<wchar_t>(sym));
      s.eaten = true;
    }
    if (op == Key && previousMode == InputMode::English && s.en)
      completeEnglishPair(ctx, sym, mask, s);
    // A replacement engine only saw this key. Finish the interrupted
    // preedit before starting its new reading in the same edit session.
    if (freshSession && (op == Key || op == GridKey) && !doc->reading.empty()) {
      if (!doc->rawPlaceholder) s.commit.insert(0, doc->reading);
      s.commitLanguage = wasJapanese ? japaneseLanguage : chineseLanguage;
    }
    *eaten = s.eaten || capsTap;
    // A schema switch clears Rime's composition without emitting a commit.
    bool switched = s.ja != wasJapanese;
    if (switched) {
      s.commitLanguage = wasJapanese ? japaneseLanguage : chineseLanguage;
      if (s.commit.empty() && !doc->rawPlaceholder)
        s.commit = doc->reading;
    }
    LANGID lang = s.ja ? japaneseLanguage : chineseLanguage;
    apply(doc, std::move(s));
    if (capsTap && capsEvent)
      caps.restore();
    if (switched && manager)
      queueProfile(lang);
    if (previousMode != inputModeFor(english, japanese))
      queueModeIndicator();
    return S_OK;
  }

  bool movePinyinCaret(int offset) {
    auto doc = current;
    if (!doc || doc->pinyinCaret < 0 || offset < 0 || size_t(offset) > doc->reading.size() ||
        !canEdit(*doc) || !doc->composition || doc->hasPendingCommit())
      return false;
    if (offset == doc->pinyinCaret && !doc->segmented) return true;
    Snapshot s;
    if (FAILED(request(MovePinyinCaret, offset, 0, s)) || !s.eaten) return false;
    apply(doc, std::move(s));
    return true;
  }

public:
  HRESULT STDMETHODCALLTYPE OnMouseEvent(ULONG edge, ULONG, DWORD buttons, BOOL *eaten) override {
    if (!eaten) return E_POINTER;
    *eaten = buttons == MK_LBUTTON && edge <= 65535 && movePinyinCaret(static_cast<int>(edge));
    return S_OK;
  }
  Tip() {
    ++instances;
    popup.moveCaret = [this](int offset) { movePinyinCaret(offset); };
    popup.segment = [this](int unit) {
      if (auto doc = current) {
        Snapshot s;
        if (SUCCEEDED(request(SegmentHit, unit, 0, s)))
          apply(doc, std::move(s));
      }
    };
    popup.choose = [this](int i, bool absolute) {
      if (auto doc = current) {
        Snapshot s;
        auto op = absolute ? ChooseAbsolute : Choose;
        if (SUCCEEDED(request(op, i, 0, s)))
          apply(doc, std::move(s));
      }
    };
    popup.themeGesture = [this](const std::string &id, bool right) {
      return channel.startThemeGesture(module, id, right);
    };
    popup.reloadTheme = [this]() {
      channel.invalidateUi();
      popup.setThemePack(channel.themePack(module, profileWindow));
      return ui();
    };
  }
  ~Tip() { --instances; }
  BOOL STDMETHODCALLTYPE Watch(IUnknown *owner, Poll callback) override {
    if (!active || !ensureWindow() || !SetTimer(profileWindow, updateTimer, 3000, nullptr))
      return FALSE;
    loader = owner;
    poll = callback;
    return TRUE;
  }
  BOOL STDMETHODCALLTYPE Idle(DWORD *mode) override {
    if (!active || keyDepth || (lastInput && GetTickCount64() - lastInput < 800) ||
        outstandingEdits || !retiredWrites.empty() || writeRetryArmed ||
        switcher.pendingLanguage || !switcher.pendingKeys.keys.empty() ||
        switcher.handoff || voiceComposition || voiceContext || modeClickPending ||
        pendingShiftUp || altShift.armed ||
        caps.held || caps.wideHeld || caps.wideAwaitingUp ||
        (current && (current->composition || !current->reading.empty() ||
                     current->candidates || current->writing || current->writeQueued ||
                     current->capturingTargets || !current->writes.empty() ||
                     current->layoutQueued || current->pendingCellEditor)))
      return FALSE;
    *mode = (english ? 1 : 0) | (japanese ? 2 : 0) | (usesDefaultMode ? 4 : 0);
    return TRUE;
  }
  void STDMETHODCALLTYPE Restore(DWORD mode) override {
    usesDefaultMode = (mode & 4) != 0;
    inputDefaultPending = false;
    dismissModeIndicator();
    changeInputMode(mode & 1, mode & 2);
  }
  HRESULT STDMETHODCALLTYPE EnumDisplayAttributeInfo(IEnumTfDisplayAttributeInfo **out) override {
    if (!out) return E_POINTER;
    *out = new (std::nothrow) preedit::Enumerator;
    return *out ? S_OK : E_OUTOFMEMORY;
  }
  HRESULT STDMETHODCALLTYPE GetDisplayAttributeInfo(REFGUID id, ITfDisplayAttributeInfo **out) override {
    if (!out) return E_POINTER;
    *out = nullptr;
    if (id != preedit::inputId && id != preedit::targetId) return E_INVALIDARG;
    *out = new (std::nothrow) preedit::Info(id == preedit::targetId);
    return *out ? S_OK : E_OUTOFMEMORY;
  }
  HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override {
    *out = nullptr;
    if (id == IID_IUnknown || id == IID_ITfTextInputProcessor)
      *out = (ITfTextInputProcessor *)this;
    else if (id == IID_ITfTextInputProcessorEx)
      *out = (ITfTextInputProcessorEx *)this;
    else if (id == IID_ITfDisplayAttributeProvider)
      *out = (ITfDisplayAttributeProvider *)this;
    else if (id == IID_ITfKeyEventSink)
      *out = (ITfKeyEventSink *)this;
    else if (id == IID_ITfThreadFocusSink)
      *out = (ITfThreadFocusSink *)this;
    else if (id == IID_ITfCompositionSink)
      *out = (ITfCompositionSink *)this;
    else if (id == IID_ITfThreadMgrEventSink)
      *out = (ITfThreadMgrEventSink *)this;
    else if (id == IID_ITfActiveLanguageProfileNotifySink)
      *out = (ITfActiveLanguageProfileNotifySink *)this;
    else if (id == IID_ITfTextLayoutSink)
      *out = (ITfTextLayoutSink *)this;
    else if (id == __uuidof(ITfMouseSink))
      *out = (ITfMouseSink *)this;
    else
      return E_NOINTERFACE;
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
  HRESULT STDMETHODCALLTYPE ActivateEx(ITfThreadMgr *tm, TfClientId id,
                                       DWORD flags) override {
    return activate(tm, id, flags);
  }
  HRESULT STDMETHODCALLTYPE Activate(ITfThreadMgr *tm, TfClientId id) override {
    return activate(tm, id, 0);
  }
  static LANGID activeProfileLanguage() {
    Ptr<ITfInputProcessorProfiles> legacyProfiles;
    Ptr<ITfInputProcessorProfileMgr> profiles;
    TF_INPUTPROCESSORPROFILE profile{};
    if (SUCCEEDED(getProfiles(legacyProfiles.out())) &&
        SUCCEEDED(legacyProfiles->QueryInterface(IID_ITfInputProcessorProfileMgr, (void **)profiles.out())) &&
        profiles->GetActiveProfile(GUID_TFCAT_TIP_KEYBOARD, &profile) == S_OK &&
        profile.clsid == tipId)
      return profile.guidProfile == japaneseProfileId ? japaneseLanguage : chineseLanguage;
    return 0;
  }
  void initializeMode(LANGID displayLanguage, LANGID activeLanguage) {
    switcher.profileLanguage = activeLanguage;
    if (!switcher.profileLanguage) {
      auto layout = LOWORD(reinterpret_cast<ULONG_PTR>(GetKeyboardLayout(0)));
      switcher.profileLanguage = layout == japaneseLanguage ? japaneseLanguage : chineseLanguage;
    }
    // TSF can recreate the TIP when switching between Finput profiles.
    usesDefaultMode = !activeLanguage || !switcher.lastProfileLanguage ||
                      activeLanguage == switcher.lastProfileLanguage;
    if (!usesDefaultMode) {
      english = false;
      japanese = activeLanguage == japaneseLanguage;
    } else {
      InputMode mode = displayInputMode(displayLanguage);
      english = mode == InputMode::English;
      japanese = mode == InputMode::Japanese ||
                 (english && switcher.profileLanguage == japaneseLanguage);
    }
    if (activeLanguage)
      switcher.lastProfileLanguage = activeLanguage;
  }
  HRESULT activate(ITfThreadMgr *tm, TfClientId id, DWORD flags) {
    // UAC and lock-screen credentials are plain English. Returning early keeps
    // COM/pipe IPC, candidate UI and the keyboard hook off the secure desktop
    // even when a credential host omits TF_TMAE_SECUREMODE from ActivateEx.
    if ((flags & TF_TMAE_SECUREMODE) || onSecureDesktop() ||
        isCredentialHostName(processName().c_str()))
      return S_OK;
    Ptr<ITfThreadMgrEx> extended;
    DWORD activeFlags = 0;
    if (SUCCEEDED(tm->QueryInterface(IID_ITfThreadMgrEx, (void **)extended.out())))
      extended->GetActiveFlags(&activeFlags);
    if (activeFlags & TF_TMAE_SECUREMODE)
      return S_OK;
    uiLess = ((flags | activeFlags) & TF_TMAE_UIELEMENTENABLEDONLY) != 0;
    channel.comless = ((flags | activeFlags) & TF_TMAE_COMLESS) != 0;
    channel.pipeFallback = false;
    tm->QueryInterface(IID_ITfUIElementMgr, (void **)uiManager.out());
    manager.keep(tm);
    client = id;
    Ptr<ITfKeystrokeMgr> keys;
    HRESULT hr = tm->QueryInterface(IID_ITfKeystrokeMgr, (void **)keys.out());
    if (FAILED(hr) || FAILED(hr = keys->AdviseKeyEventSink(client, this, TRUE)))
      return hr;
    initializeMode(GetUserDefaultUILanguage(), ProfileSwitcher<Tip>::activeProfileLanguage());
    active = true;
    Ptr<ITfCompartmentMgr> compartments;
    if (SUCCEEDED(tm->QueryInterface(IID_ITfCompartmentMgr, (void **)compartments.out()))) {
      Ptr<ITfCompartment> openClose;
      VARIANT val{};
      if (SUCCEEDED(compartments->GetCompartment(GUID_COMPARTMENT_KEYBOARD_OPENCLOSE, openClose.out()))) {
        bool open = SUCCEEDED(openClose->GetValue(&val)) && val.vt == VT_I4 && val.lVal != 0;
        VariantClear(&val);
        if (!open) {
          val.vt = VT_I4;
          val.lVal = 1;
          openClose->SetValue(client, &val);
        }
      }
    }
    hadConfiguredDefault = false;
    inputDefaultPending = usesDefaultMode;
    Ptr<ITfSource> source;
    if (SUCCEEDED(tm->QueryInterface(IID_ITfSource, (void **)source.out()))) {
      source->AdviseSink(IID_ITfThreadFocusSink,
                         (ITfThreadFocusSink *)this, &threadFocusCookie);
      source->AdviseSink(IID_ITfThreadMgrEventSink,
                         (ITfThreadMgrEventSink *)this, &focusCookie);
      source->AdviseSink(IID_ITfActiveLanguageProfileNotifySink,
                         (ITfActiveLanguageProfileNotifySink *)this, &profileCookie);
    }
    const bool foreground = isForegroundThread();
    focusCapsHook(foreground);
    if (foreground || !channel.sandboxed)
      applyInputDefault();
    // The mode button is TSF UI, independent of how the engine is reached.
    // AppContainer and UI-less hosts still report it to the Windows input
    // indicator; omitting the item makes the F中/F日/FA icon disappear there.
    // If a host has no language bar item manager, QueryInterface/AddItem fail
    // harmlessly and the engine keeps working over COM or the pipe.
    auto item = new LanguageButton(module);
    button.keep(item);
    item->Release();
    item->settings = [this]() { openSettings(); };
    item->leftClick = [this]() { modeClick(); };
    item->isJapaneseUI = [this]() {
      if (!channel.sandboxed)
        invalidateUi();
      return useJapaneseUI(ui());
    };
    // Set the initial icon before AddItem: the input indicator may query it
    // immediately, while the item sink is advised asynchronously.
    item->setMode(english, japanese);
    Ptr<ITfLangBarItemMgr> bar;
    if (SUCCEEDED(tm->QueryInterface(IID_ITfLangBarItemMgr, (void **)bar.out())))
      bar->AddItem(item);
    registerProfileHandoff();
    queueModeIndicator();
    channel.wakeEngineAsync(module);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE Deactivate() override {
    loader = nullptr;
    poll = nullptr;
    if (profileWindow) KillTimer(profileWindow, updateTimer);
    // End any active TSF composition while edit sessions are still permitted,
    // then fence off queued callbacks and completion accounting before teardown.
    leave();
    active = false;
    ++editGeneration;
    outstandingEdits = 0;
    focusCapsHook(false, true);
    closeImmersiveCapsHoldEvent();
    cancelPendingModeClick();
    cancelWriteRetry();
    dismissModeIndicator();
    ++immersiveCueRequest;
    immersiveCue.hide();
    switcher.pendingLanguage = 0;
    switcher.pendingSince = 0;
    if (profileWindow) {
      RemovePropW(profileWindow, voice::inputLanguageProperty);
      DestroyWindow(profileWindow);
      profileWindow = nullptr;
    }
    retiredWrites.clear();
    hideCandidates();
    uiManager.reset();
    if (manager) {
      Ptr<ITfKeystrokeMgr> keys;
      if (SUCCEEDED(manager->QueryInterface(IID_ITfKeystrokeMgr,
                                            (void **)keys.out())))
        keys->UnadviseKeyEventSink(client);
      Ptr<ITfLangBarItemMgr> bar;
      if (button && SUCCEEDED(manager->QueryInterface(IID_ITfLangBarItemMgr,
                                                      (void **)bar.out())))
        bar->RemoveItem(button);
      Ptr<ITfSource> src;
      if (SUCCEEDED(manager->QueryInterface(IID_ITfSource, (void **)src.out()))) {
        if (threadFocusCookie != TF_INVALID_COOKIE)
          src->UnadviseSink(threadFocusCookie);
        if (focusCookie != TF_INVALID_COOKIE)
          src->UnadviseSink(focusCookie);
        if (profileCookie != TF_INVALID_COOKIE)
          src->UnadviseSink(profileCookie);
      }
    }
    threadFocusCookie = focusCookie = TF_INVALID_COOKIE;
    profileCookie = TF_INVALID_COOKIE;
    if (button) {
      button->settings = {};
      button->leftClick = {};
      button->isJapaneseUI = {};
    }
    button.reset();
    disconnectEngine();
    manager.reset();
    uiLess = false;
    channel.comless = false;
    channel.pipeFallback = false;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnActivated(REFCLSID service, REFGUID profile, BOOL enabled) override {
    if (active && enabled && service == tipId) {
      InputMode previousMode = inputModeFor(english, japanese);
      if (profile == japaneseProfileId)
        onProfileLanguage(japaneseLanguage);
      else if (profile == profileId)
        onProfileLanguage(chineseLanguage);
      if (previousMode != inputModeFor(english, japanese))
        queueModeIndicator();
    }
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnSetThreadFocus() override {
    if (loader && profileWindow) SetTimer(profileWindow, updateTimer, 1000, nullptr);
    if (active && usePipe()) {
      if (LANGID lang = activeProfileLanguage())
        onProfileLanguage(lang);
    }
    focusCapsHook(active);
    if (active && applyInputDefault())
      queueModeIndicator();
    Ptr<ITfDocumentMgr> focused;
    if (manager && manager->GetFocus(focused.out()) == S_OK)
      resumeFocusedWrites(focused);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnKillThreadFocus() override {
    if (loader && profileWindow) KillTimer(profileWindow, updateTimer);
    focusCapsHook(false);
    dismissModeIndicator();
    ++immersiveCueRequest;
    immersiveCue.onFocusLost();
    cancelWriteRetry();
    switcher.clearPending();
    if (switcher.handoff && switcher.handoff->manager == manager)
      switcher.handoff->queued.context.reset();
    inputDefaultPending = true;
    leave();
    if (usePipe())
      disconnectEngine();
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnSetFocus(BOOL fg) override {
    if (fg) {
      if (channel.sandboxed)
        channel.resetSandboxUi();
      else {
        invalidateUi();
        refreshCapsSwitch();
        ensureCapsHook();
      }
    } else {
      resetShiftUp();
      dismissModeIndicator();
      ++immersiveCueRequest;
      immersiveCue.onFocusLost();
      leave();
    }
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnSetFocus(ITfDocumentMgr *doc,
                                       ITfDocumentMgr *previous) override {
    if (doc) {
      if (doc != previous) {
        if (channel.sandboxed)
          channel.resetSandboxUi();
        else {
          invalidateUi();
          refreshCapsSwitch();
        }
      }
      ensureCapsHook();
    }
    if (doc != previous) {
      resetShiftUp();
      switcher.clearPending();
      if (switcher.handoff && switcher.handoff->manager == manager) {
        Ptr<ITfContext> top;
        if (!doc || doc->GetTop(top.out()) != S_OK ||
            top != switcher.handoff->queued.context.get())
          switcher.handoff->queued.context.reset();
      }
      dismissModeIndicator();
      // Excel briefly reports no TSF document while moving Win32 focus from
      // the sheet to its cell editor. Both can use the same TSF context.
      if (excel && current) {
        auto edited = current;
        HWND focus = GetFocus();
        if (!doc && !edited->reading.empty() && enteringExcelCellEditor(edited->context, focus)) {
          edited->pendingCellEditor = focus;
          return S_OK;
        }
        HWND expected = std::exchange(edited->pendingCellEditor, nullptr);
        if (expected && focus != expected) {
          leave();
          return S_OK;
        }
      }
      Ptr<ITfContext> context;
      // Excel replaces the cell document with its editor after the first key.
      // Move the active reading instead of cancelling that first key.
      if (excel && current && !current->reading.empty() && doc &&
          SUCCEEDED(doc->GetTop(context.out())) && context) {
        auto edited = current;
        if (edited->context == context) {
          resumeFocusedWrites(doc);
          return S_OK;
        }
        Snapshot s;
        if (FAILED(request(State, 0, 0, s))) {
          leave();
          return S_OK;
        }
        s.grid = edited->gridIndex >= 0;
        if (!s.commit.empty()) {
          Snapshot commit;
          commit.commit = std::exchange(s.commit, {});
          commit.commitBack = std::exchange(s.commitBack, 0);
          commit.commitLanguage = s.commitLanguage;
          queueWrite(edited, std::move(commit), true);
        }
        retireForContextMigration(edited);
        bindDocument(context);
        apply(current, std::move(s));
      } else {
        leave();
        resumeFocusedWrites(doc);
      }
    }
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnInitDocumentMgr(ITfDocumentMgr *) override {
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnUninitDocumentMgr(ITfDocumentMgr *) override {
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnPushContext(ITfContext *ctx) override {
    switcher.onPushContext(ctx);
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnPopContext(ITfContext *ctx) override {
    if (voiceContext == ctx)
      discardVoiceDraft();
    switcher.onPopContext(ctx);
    if (current && current->context == ctx)
      leave();
    for (auto it = retiredWrites.begin(); it != retiredWrites.end();) {
      if ((*it)->context == ctx) {
        (*it)->terminated = true;
        (*it)->composition.reset();
        it = retiredWrites.erase(it);
      } else {
        ++it;
      }
    }
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnCompositionTerminated(TfEditCookie ec,
                                                    ITfComposition *ended) override {
    if (ended && ended == voiceComposition) {
      voiceComposition.reset();
      voiceContext.reset();
      voiceText.clear();
      return S_OK;
    }
    if (current && ended == current->composition) {
      auto doc = std::move(current);
      Ptr<ITfRange> range;
      if (ended && ended->GetRange(range.out()) == S_OK && range)
        preedit::clear(doc->context, ec, range);
      cancelWriteRetry();
      unadviseLayout(*doc);
      doc->terminated = true;
      doc->composition.reset();
      retireWrites(doc, true);
      hideCandidates();
      if (hasEngine()) {
        Snapshot s;
        if (SUCCEEDED(request(Cancel, 0, 0, s)) && !s.commit.empty())
          apply(doc, std::move(s));
      }
    } else {
      for (const auto &doc : retiredWrites)
        if (ended == doc->composition) {
          doc->composition.reset();
          break;
        }
    }
    return S_OK;
  }
  void refreshLayout() {
    auto doc = current;
    if (!doc)
      return;
    doc->layoutQueued = false;
    // A pending write session will already read the latest caret and refresh UI.
    if (!active || outstandingEdits || doc->terminated || !doc->hasSnapshot ||
        doc->reading.empty())
      return;
    struct PendingMove {
      RECT caret{};
      HWND owner = nullptr;
      bool moved = false;
    };
    auto move = std::make_shared<PendingMove>();
    const auto generation = editGeneration;
    ++outstandingEdits;
    AddRef();
    auto guard = std::shared_ptr<Tip>(this, [doc, generation, move](Tip *p) {
      if (p->editGeneration == generation) {
        bool ready = !--p->outstandingEdits;
        if (move->moved && p->canEdit(*doc) && p->current == doc &&
            doc->hasSnapshot && !doc->reading.empty())
          p->showCandidates(doc->context, doc->lastSnapshot, move->caret, move->owner);
        if (p->editGeneration == generation && ready && p->switcher.pendingLanguage && p->profileWindow)
          PostMessageW(p->profileWindow, WM_APP, 0, 0);
      }
      p->Release();
    });
    auto job = new Edit([this, guard, doc, move](TfEditCookie ec) {
      if (!canEdit(*doc) || current != doc || !doc->hasSnapshot ||
          doc->reading.empty())
        return S_OK;
      Ptr<ITfContextView> view;
      doc->context->GetActiveView(view.out());
      Ptr<ITfRange> range;
      if (doc->composition) doc->composition->GetRange(range.out());
      RECT caret{};
      if (queryCaret(*doc, view, ec, range, caret) &&
          (caret.left != doc->caret.left || caret.top != doc->caret.top ||
           caret.right != doc->caret.right || caret.bottom != doc->caret.bottom)) {
        doc->caret = caret;
        doc->hasCaret = true;
        move->caret = caret;
        move->owner = candidateOwner(view);
        move->moved = true;
      }
      return S_OK;
    });
    HRESULT done = E_FAIL;
    doc->context->RequestEditSession(client, job, TF_ES_ASYNCDONTCARE | TF_ES_READ, &done);
    job->Release();
  }
  HRESULT STDMETHODCALLTYPE OnLayoutChange(ITfContext *ctx, TfLayoutCode code,
                                           ITfContextView *) override {
    if (!active || outstandingEdits || code != TF_LC_CHANGE || !current ||
        current->context != ctx || current->terminated || current->reading.empty() ||
        !current->hasSnapshot || current->layoutQueued)
      return S_OK;
    if (ensureWindow() && PostMessageW(profileWindow, WM_APP + 1, 0, 0))
      current->layoutQueued = true;
    return S_OK;
  }
  HRESULT STDMETHODCALLTYPE OnTestKeyDown(ITfContext *c, WPARAM w, LPARAM l,
                                          BOOL *e) override {
    return key(c, w, l, e, false, true);
  }
  HRESULT STDMETHODCALLTYPE OnTestKeyUp(ITfContext *c, WPARAM w, LPARAM l,
                                        BOOL *e) override {
    return key(c, w, l, e, true, true);
  }
  HRESULT STDMETHODCALLTYPE OnKeyDown(ITfContext *c, WPARAM w, LPARAM l,
                                      BOOL *e) override {
    return key(c, w, l, e, false, false);
  }
  HRESULT STDMETHODCALLTYPE OnKeyUp(ITfContext *c, WPARAM w, LPARAM l,
                                    BOOL *e) override {
    return key(c, w, l, e, true, false);
  }
  HRESULT STDMETHODCALLTYPE OnPreservedKey(ITfContext *, REFGUID,
                                           BOOL *e) override {
    *e = FALSE;
    return S_OK;
  }
};
