#pragma once
#include "common.hpp"
#include "voice_asr.hpp"
#include "voice_audio.hpp"
#include "voice_commit.hpp"
#include "voice_draft.hpp"
#include "voice_overlay.hpp"
#include "voice_postprocess.hpp"
#include "voice_sound.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace voice {

inline constexpr ULONG_PTR kVoiceInjectMarker = 0x4649564FULL;

struct ToggleShortcut {
  UINT vk = 0;
  bool ctrl = false;
  bool alt = false;
  bool shift = false;
};

inline UINT parseHoldVirtualKey(std::wstring_view name) {
  if (name == L"Right Alt")
    return VK_RMENU;
  if (name == L"Left Alt")
    return VK_LMENU;
  if (name == L"Right Ctrl")
    return VK_RCONTROL;
  if (name == L"Left Ctrl")
    return VK_LCONTROL;
  if (name == L"Scroll Lock")
    return VK_SCROLL;
  if (name == L"Pause")
    return VK_PAUSE;
  if (name == L"Insert")
    return VK_INSERT;
  if (name.size() == 2 && name[0] == L'F' && name[1] >= L'1' && name[1] <= L'9')
    return VK_F1 + static_cast<UINT>(name[1] - L'1');
  if (name.size() == 3 && name[0] == L'F' && name[1] == L'1' && name[2] >= L'0' && name[2] <= L'2')
    return VK_F10 + static_cast<UINT>(name[2] - L'0');
  return 0;
}

inline ToggleShortcut parseToggleShortcut(std::wstring_view name) {
  if (name.empty() || name == L"None")
    return {};
  bool ctrl = false, alt = false, shift = false;
  std::wstring_view rest = name;
  for (;;) {
    if (rest.size() > 5 && rest.substr(0, 5) == L"Ctrl+") {
      ctrl = true;
      rest.remove_prefix(5);
    } else if (rest.size() > 8 && rest.substr(0, 8) == L"Control+") {
      ctrl = true;
      rest.remove_prefix(8);
    } else if (rest.size() > 4 && rest.substr(0, 4) == L"Alt+") {
      alt = true;
      rest.remove_prefix(4);
    } else if (rest.size() > 6 && rest.substr(0, 6) == L"Shift+") {
      shift = true;
      rest.remove_prefix(6);
    } else {
      break;
    }
  }
  UINT vk = 0;
  if (rest.size() == 2 && rest[0] == L'F' && rest[1] >= L'1' && rest[1] <= L'9') {
    vk = VK_F1 + static_cast<UINT>(rest[1] - L'1');
  } else if (rest.size() == 3 && rest[0] == L'F' && rest[1] == L'1' && rest[2] >= L'0' && rest[2] <= L'2') {
    vk = VK_F10 + static_cast<UINT>(rest[2] - L'0');
  } else if (ctrl || alt) {
    if (rest == L"Space") vk = VK_SPACE;
    else if (rest.size() == 1 && rest[0] >= L'A' && rest[0] <= L'Z') vk = static_cast<UINT>(rest[0]);
    else if (rest.size() == 1 && rest[0] >= L'a' && rest[0] <= L'z') vk = static_cast<UINT>(rest[0] - L'a' + L'A');
    else if (rest.size() == 1 && rest[0] >= L'0' && rest[0] <= L'9') vk = static_cast<UINT>(rest[0]);
  }
  if (!vk)
    return {};
  if (!ctrl && !alt && shift)
    return {};
  return {vk, ctrl, alt, shift};
}

struct KeyModifiers {
  bool lCtrl = false;
  bool rCtrl = false;
  bool lAlt = false;
  bool rAlt = false;
  bool shift = false;
  bool win = false;
  bool holdKeyOsDown = false; // (GetAsyncKeyState(holdVk) & 0x8000) != 0 before this event
  bool keyOsDown = false;
};

struct HotkeyDecision {
  bool swallow = false;
  bool startHoldArmTimer = false;
  bool cancelHoldArmTimer = false;
  bool reinjectHoldKey = false;
  bool startHoldRecording = false;
  bool stopHoldRecording = false;
  bool startToggleRecording = false;
  bool stopToggleRecording = false;
  bool cancelRecording = false;
  uint32_t sessionSeq = 0;
};

class VoiceHotkeyMachine {
public:
  enum class State { Idle, HoldPending, RecordingHold, RecordingToggle };

private:
  static constexpr ULONGLONG kConsumedRepeatTimeoutMs = 1500;

  bool enabled = false;
  UINT holdVk = VK_RMENU;
  UINT holdGestureVk = 0; // The key that started the current hold gesture.
  bool observedHold = false;
  ToggleShortcut toggle = {VK_SPACE, true, true, false};
  State state = State::Idle;
  bool busy = false;
  bool holdPassedThrough = false;
  std::array<ULONGLONG, 256> consumedHoldKeys{};
  struct TogglePress {
    bool down = false;
    bool consumed = false;
  };
  std::array<TogglePress, 256> togglePresses{};
  uint32_t sessionSeq = 0;

  static bool isModifierVk(UINT vk) {
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT ||
           vk == VK_CONTROL || vk == VK_LCONTROL || vk == VK_RCONTROL ||
           vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU ||
           vk == VK_LWIN || vk == VK_RWIN;
  }

  bool matchesToggle(UINT vk, bool ctrl, bool alt, bool shift, bool win) const {
    if (!toggle.vk || vk != toggle.vk || win)
      return false;
    return ctrl == toggle.ctrl && alt == toggle.alt && shift == toggle.shift;
  }

  uint32_t nextSessionSeq() {
    ++sessionSeq;
    if (sessionSeq == 0)
      ++sessionSeq;
    return sessionSeq;
  }

  void consumeHoldGesture(ULONGLONG nowMs) {
    if (holdGestureVk != 0 && !observedHold)
      consumedHoldKeys[holdGestureVk] = nowMs ? nowMs : 1;
  }

public:
  void configure(bool isEnabled, std::wstring_view holdName, std::wstring_view toggleName) {
    enabled = isEnabled;
    holdVk = parseHoldVirtualKey(holdName);
    toggle = parseToggleShortcut(toggleName);
    if (!enabled) {
      holdGestureVk = 0;
      state = State::Idle;
      busy = false;
      holdPassedThrough = false;
      consumedHoldKeys.fill(0);
      togglePresses.fill({});
    }
  }

  void setBusy(bool isBusy) { busy = isBusy; }
  void clearBusy(uint32_t seq = 0) {
    if (seq == 0 || seq == sessionSeq)
      busy = false;
  }
  void clearHoldPassedThrough() { holdPassedThrough = false; }
  State currentState() const { return state; }
  bool isEnabled() const { return enabled; }
  UINT holdKey() const {
    // A settings reload must not orphan the matching key-up or make Esc
    // stop cancelling a recording that is already in progress.
    return state == State::HoldPending || state == State::RecordingHold
               ? holdGestureVk : holdVk;
  }
  uint32_t currentSessionSeq() const { return sessionSeq; }
  UINT toggleKey() const { return toggle.vk; }

  HotkeyDecision toggleRecording(UINT vk, bool ctrl, bool alt, bool shift, bool win) {
    HotkeyDecision d{};
    if (!enabled || !matchesToggle(vk, ctrl, alt, shift, win))
      return d;
    if (state == State::RecordingToggle) {
      state = State::Idle;
      busy = true;
      d.stopToggleRecording = true;
      d.sessionSeq = sessionSeq;
    } else if (state == State::Idle && !busy) {
      state = State::RecordingToggle;
      d.startToggleRecording = true;
      d.sessionSeq = nextSessionSeq();
    }
    return d;
  }

  // Office has already received this press. Never suppress or replay it.
  HotkeyDecision startObservedHold() {
    if (!enabled || busy || state != State::Idle || !holdVk || consumedHoldKeys[holdVk])
      return {};
    holdGestureVk = holdVk;
    observedHold = true;
    state = State::RecordingHold;
    HotkeyDecision d{};
    d.startHoldRecording = true;
    d.sessionSeq = nextSessionSeq();
    return d;
  }

  void resetSession(uint32_t seq = 0, ULONGLONG nowMs = 0) {
    if (seq != 0 && seq != sessionSeq)
      return;
    if (state == State::HoldPending || state == State::RecordingHold)
      consumeHoldGesture(nowMs);
    state = State::Idle;
    busy = false;
  }

  void reset(ULONGLONG nowMs = 0) { resetSession(0, nowMs); }

  HotkeyDecision onKey(UINT vk, bool down, const KeyModifiers &mods, ULONGLONG nowMs = 0) {
    HotkeyDecision d{};
    if (!enabled)
      return d;

    auto *press = (vk < togglePresses.size() &&
                   (vk == toggle.vk || togglePresses[vk].down || togglePresses[vk].consumed))
                      ? &togglePresses[vk]
                      : nullptr;
    const bool freshToggleDown = press && down && !press->down && !mods.keyOsDown;
    if (press) {
      const bool consumed = press->consumed;
      press->down = down;
      if (!down) press->consumed = false;
      if (consumed) {
        d.swallow = true; // Consume both repeat and release of an accepted toggle.
        return d;
      }
    }

    const bool isHoldKey = vk != 0 && vk == holdKey();
    const bool ctrl = mods.lCtrl || mods.rCtrl;
    const bool alt = mods.lAlt || mods.rAlt;

    // Keep an old canceled gesture's key-up paired with its down, but do
    // not let a missed key-up lock out a newly configured, different key.
    if (vk < consumedHoldKeys.size() && consumedHoldKeys[vk] != 0) {
      auto &last = consumedHoldKeys[vk];
      const bool keyOsDown = mods.keyOsDown || (isHoldKey && mods.holdKeyOsDown);
      if (!down || keyOsDown) {
        last = 0;
        d.swallow = !down && !keyOsDown;
        return d;
      }
      if (nowMs > last && nowMs - last > kConsumedRepeatTimeoutMs) {
        last = 0;
      } else {
        last = nowMs ? nowMs : 1;
        d.swallow = true;
        return d;
      }
    }

    if (state == State::HoldPending) {
      if (isHoldKey) {
        if (down) {
          if (mods.holdKeyOsDown) {
            // OS already considers the hold key down; abort pending arm without touching UP.
            state = State::Idle;
            holdPassedThrough = true;
            d.cancelHoldArmTimer = true;
            d.swallow = false;
            return d;
          }
          d.swallow = true; // Ignore key auto-repeat while waiting for 150ms arm.
          return d;
        }
        // Released before 150ms: swallow quick tap only if OS did not see the press.
        state = State::Idle;
        holdPassedThrough = false;
        d.cancelHoldArmTimer = true;
        d.swallow = !mods.holdKeyOsDown;
        return d;
      }
      // Ignore key-up rollover from a previously pressed key so typing doesn't abort HoldPending.
      if (!down)
        return d;

      // Another key pressed while HoldPending: treat as a normal shortcut chord.
      state = State::Idle;
      holdPassedThrough = true;
      d.cancelHoldArmTimer = true;
      d.reinjectHoldKey = !mods.holdKeyOsDown;
      d.swallow = false;
      return d;
    }

    if (state == State::RecordingHold) {
      if (isHoldKey) {
        if (down) {
          d.swallow = !observedHold;
          return d;
        }
        state = State::Idle;
        busy = true;
        holdPassedThrough = false;
        d.swallow = !observedHold && !mods.holdKeyOsDown;
        d.stopHoldRecording = true;
        d.sessionSeq = sessionSeq;
        return d;
      }
      if (down && vk == VK_ESCAPE) {
        state = State::Idle;
        consumeHoldGesture(nowMs);
        d.swallow = true;
        d.cancelRecording = true;
        d.sessionSeq = sessionSeq;
        return d;
      }
      return d;
    }

    if (state == State::RecordingToggle) {
      if (isHoldKey) {
        if (down) {
          holdPassedThrough = true;
        } else {
          holdPassedThrough = false;
        }
      }
      if (down && vk == VK_ESCAPE) {
        state = State::Idle;
        d.swallow = true;
        d.cancelRecording = true;
        d.sessionSeq = sessionSeq;
        return d;
      }
      if (freshToggleDown) {
        d = toggleRecording(vk, ctrl, alt, mods.shift, mods.win);
        press->consumed = d.swallow = d.stopToggleRecording;
      }
      return d;
    }

    // State::Idle
    if (isHoldKey && !down) {
      holdPassedThrough = false;
      return d;
    }

    if (isHoldKey && down) {
      if (mods.holdKeyOsDown) {
        holdPassedThrough = true;
        d.swallow = false;
        return d;
      }
      if (holdPassedThrough)
        holdPassedThrough = false;
    }

    if (down && vk == VK_ESCAPE && busy) {
      d.swallow = true;
      d.cancelRecording = true;
      d.sessionSeq = sessionSeq;
      return d;
    }

    if (busy) {
      if (isHoldKey && down)
        holdPassedThrough = true;
      return d;
    }

    if (freshToggleDown) {
      d = toggleRecording(vk, ctrl, alt, mods.shift, mods.win);
      if (d.startToggleRecording) {
        press->consumed = d.swallow = true;
        return d;
      }
    }

    if (down && isHoldKey && vk == holdVk) {
      // Only treat as Push-to-Talk when no unrelated modifiers are already held.
      const bool otherAlt = (holdVk == VK_RMENU) ? mods.lAlt : (holdVk == VK_LMENU) ? mods.rAlt : alt;
      const bool otherCtrl = (holdVk == VK_RCONTROL) ? mods.lCtrl : (holdVk == VK_LCONTROL) ? mods.rCtrl : ctrl;
      if (!otherAlt && !otherCtrl && !mods.shift && !mods.win) {
        holdGestureVk = vk;
        observedHold = false;
        state = State::HoldPending;
        d.swallow = true;
        d.startHoldArmTimer = true;
        return d;
      }
      holdPassedThrough = true;
      return d;
    }

    // Let unrelated keys pass untouched.
    if (isModifierVk(vk))
      return d;
    return d;
  }

  HotkeyDecision onHoldTimer(bool holdKeyOsDown = false, ULONGLONG nowMs = 0) {
    HotkeyDecision d{};
    if (!enabled || state != State::HoldPending || busy) {
      if (state == State::HoldPending) {
        state = State::Idle;
        if (holdKeyOsDown) {
          holdPassedThrough = true;
        } else {
          consumeHoldGesture(nowMs);
        }
      }
      return d;
    }
    if (holdKeyOsDown) {
      state = State::Idle;
      holdPassedThrough = true;
      return d;
    }
    state = State::RecordingHold;
    d.startHoldRecording = true;
    d.sessionSeq = nextSessionSeq();
    return d;
  }
};

class VoiceController {
  friend struct VoiceControllerTest;
  static constexpr UINT_PTR kHoldArmTimerId = 101;
  static constexpr UINT_PTR kConfigPollTimerId = 102;
  static constexpr UINT_PTR kAudioPumpTimerId = 103;
  static constexpr UINT_PTR kOfficeHotkeysTimerId = 104;
  static constexpr UINT kHoldArmDelayMs = 150;
  static constexpr UINT kConfigPollMs = 1000;
  static constexpr UINT kAudioPumpMs = 33;

  static constexpr UINT kMsgHotkeyAction = WM_APP + 21;
  static constexpr UINT kMsgWorkerEvent = WM_APP + 22;

  static constexpr UINT kMsgHookConfigure = WM_APP + 31;
  static constexpr UINT kMsgHookClearBusy = WM_APP + 32;
  static constexpr UINT kMsgHookResetSession = WM_APP + 33;
  static constexpr UINT kMsgHookStop = WM_APP + 34;

  enum class HotkeyAction : WPARAM {
    StartHoldRecording = 1,
    StopHoldRecording = 2,
    StartToggleRecording = 3,
    StopToggleRecording = 4,
    CancelRecording = 5
  };

  struct HotkeyEvent {
    HotkeyAction action;
    uint32_t seq;
    VoiceFocus target;
  };

  struct HookConfig {
    bool enabled = false;
    std::wstring holdKey = L"Right Alt";
    std::wstring toggleKey = L"Ctrl+Alt+Space";
  };

  struct WorkerTask {
    enum class Kind { StartCapture, StartSession, FeedAudio, FinishSession, CancelSession, IdleCheck, Shutdown };
    Kind kind = Kind::IdleCheck;
    uint64_t token = 0;
    std::string language = "auto";
    int idleMinutes = 10;
    bool japaneseUi = false;
    bool activeJapanese = false;
    bool postProcess = true;
    bool commands = true;
    VoiceOutputMode outputMode = VoiceOutputMode::Segment;
    std::vector<float> samples;
  };

  struct WorkerEvent {
    enum class Kind { CaptureReady, ModelReady, DraftText, SegmentText, Command, SessionDone, SessionError };
    Kind kind = Kind::SessionDone;
    uint64_t token = 0;
    std::wstring text;
    std::string lang;
    VoiceCommand command = VoiceCommand::None;
  };

  const fs::path homeDir;
  const fs::path profileDir;
  const std::function<bool()> isJapaneseActive;
  const LmScorer lmScorer;

  HWND msgWindow = nullptr;
  VoiceAudioCapture audio;
  VoiceOverlayWindow overlay;
  VoiceSoundCue soundCue;
  Appearance ui{};
  bool hasAppearanceStamp = false;
  FILETIME lastAppearanceWrite{};

  // The broker signals stop immediately; only the worker starts and joins
  // capture. A release ends capture but still allows the final transcript.
  std::atomic<uint64_t> captureRequested{0};
  std::atomic<uint64_t> activeToken{0};
  enum class CapturePhase { Idle, Starting, Recording, Finishing };
  CapturePhase phase = CapturePhase::Idle;
  uint64_t recordingToken = 0;
  uint32_t recordingSeq = 0;
  bool recordingIsToggle = false;
  HWND draftHost = nullptr;
  bool inlineDraft = false, overlayDraft = false;
  VoiceFocus recordingTarget;
  bool recordingJapanese = false;
  bool commitBlocked = false;
  bool uncertainCommit = false;
  bool eraseFailed = false;
  std::wstring lastCommittedInSession;
  std::wstring uncommittedInSession;
  std::vector<std::wstring> committedSegments;
  VoiceInjectionGuard injectionGuard;

  // Dedicated hook thread keeps WH_KEYBOARD_LL completely isolated from audio,
  // D2D overlay rendering, and IPC so Windows LowLevelHooksTimeout never fires.
  std::thread hookThread;
  std::atomic<HWND> hookWindow{nullptr};
  std::atomic<DWORD> hookThreadId{0};
  std::atomic<bool> hookStopRequested{false};
  std::atomic<bool> hookInstalled{false};
  std::atomic<bool> workerHasRuntime{false};
  UINT officePollIntervalMs = 0;
  std::mutex hookConfigMutex;
  HookConfig hookConfig{};
  std::mutex hotkeyEventMutex;
  std::deque<HotkeyEvent> hotkeyEvents;

  // Hook-thread-only state (accessed solely from hookThread).
  HHOOK keyboardHook = nullptr;
  VoiceHotkeyMachine machine;
  VoiceFocus holdArmTarget;
  bool officeHoldDown = false;
  bool officeToggleDown = false;
  UINT officeHoldVk = 0;
  ULONGLONG officePendingSince = 0;
  VoiceFocus officeTarget;
  uint32_t observedHoldSeq = 0;
  WORD savedHoldScanCode = 0;
  bool savedHoldExtended = false;
  UINT reinjectVk = 0;
  bool reinjectExpected = false;
  bool holdReleasedBeforeReinject = false;
  ULONGLONG reinjectSentAtMs = 0;

  std::thread workerThread;
  std::mutex queueMutex;
  std::condition_variable queueCv;
  std::deque<WorkerTask> taskQueue;
  // Limit outstanding work, not the length of a recording that keeps up.
  static constexpr size_t maxQueuedSamples = 30 * kTargetSampleRate;
  size_t queuedSamples = 0; // protected by queueMutex
  std::mutex eventMutex;
  std::deque<WorkerEvent> eventQueue;

  static inline VoiceController *hookInstance = nullptr;

  bool isJapaneseUi() const {
    return ui.japaneseUI == 1 ||
           (ui.japaneseUI == 2 && (GetUserDefaultUILanguage() & 0x3ff) == 0x11);
  }

  void postHotkeyAction(HotkeyAction action, uint32_t seq, VoiceFocus target = {}) {
    {
      std::lock_guard<std::mutex> lock(hotkeyEventMutex);
      hotkeyEvents.push_back({action, seq, target});
    }
    if (msgWindow)
      PostMessageW(msgWindow, kMsgHotkeyAction, 0, 0);
  }

  void postHookMessage(UINT msg, LPARAM extra = 0) {
    if (HWND hw = hookWindow.load(std::memory_order_acquire))
      PostMessageW(hw, msg, 0, extra);
  }

  void postHookClearBusy(uint32_t seq) {
    postHookMessage(kMsgHookClearBusy, static_cast<LPARAM>(seq));
  }

  void postHookResetSession(uint32_t seq) {
    postHookMessage(kMsgHookResetSession, static_cast<LPARAM>(seq));
  }

  bool pushTask(WorkerTask task) {
    bool full = false;
    {
      std::lock_guard<std::mutex> lock(queueMutex);
      using Kind = WorkerTask::Kind;
      if (task.kind == Kind::CancelSession || task.kind == Kind::Shutdown) {
        taskQueue.erase(std::remove_if(taskQueue.begin(), taskQueue.end(), [&](const WorkerTask &item) {
          if (item.kind != Kind::FeedAudio || (task.kind != Kind::Shutdown && item.token != task.token))
            return false;
          queuedSamples -= item.samples.size();
          return true;
        }), taskQueue.end());
      }
      if (task.kind == Kind::FeedAudio) {
        queuedSamples += task.samples.size();
        full = queuedSamples >= maxQueuedSamples;
        if (!taskQueue.empty()) {
          auto &tail = taskQueue.back();
          if (tail.kind == Kind::FeedAudio && tail.token == task.token &&
              tail.samples.size() + task.samples.size() <= kTargetSampleRate / 10) {
            tail.samples.insert(tail.samples.end(), task.samples.begin(), task.samples.end());
            return full;
          }
        }
      }
      taskQueue.push_back(std::move(task));
    }
    queueCv.notify_one();
    return full;
  }

  void postEvent(WorkerEvent ev) {
    {
      std::lock_guard<std::mutex> lock(eventMutex);
      eventQueue.push_back(std::move(ev));
    }
    if (msgWindow)
      PostMessageW(msgWindow, kMsgWorkerEvent, 0, 0);
  }

  void applyHookConfig() {
    HookConfig cfg;
    {
      std::lock_guard<std::mutex> lock(hookConfigMutex);
      cfg = hookConfig;
    }
    const auto oldToggle = machine.toggleKey();
    machine.configure(cfg.enabled, cfg.holdKey, cfg.toggleKey);
    if (oldToggle != machine.toggleKey() || !keyboardHook)
      officeToggleDown = machine.toggleKey() && GetAsyncKeyState(machine.toggleKey()) < 0;
    if (officeHoldVk != machine.holdKey()) {
      officePendingSince = 0;
      officeHoldVk = machine.holdKey();
      officeHoldDown = officeHoldVk && GetAsyncKeyState(officeHoldVk) < 0;
    }
    if (HWND hw = hookWindow.load()) {
      if (cfg.enabled && (officeHoldVk || machine.toggleKey())) {
        const UINT interval = (!keyboardHook || officeForeground(GetForegroundWindow()) ||
                               observedHoldSeq || officePendingSince)
                                  ? 30
                                  : 250;
        if (officePollIntervalMs != interval) {
          SetTimer(hw, kOfficeHotkeysTimerId, interval, nullptr);
          officePollIntervalMs = interval;
        }
      } else {
        KillTimer(hw, kOfficeHotkeysTimerId);
        officePollIntervalMs = 0;
      }
    }
  }

  static bool officeForeground(HWND window) {
    wchar_t cls[64]{};
    if (!window || !GetClassNameW(window, cls, 64))
      return false;
    return !_wcsicmp(cls, L"OpusApp") || !_wcsicmp(cls, L"XLMAIN") ||
           !_wcsicmp(cls, L"PPTFrameClass") || !_wcsicmp(cls, L"rctrl_renwnd32");
  }

  // Some Office windows get the physical press without WH_KEYBOARD_LL
  // seeing it. Only arm on a new, unhandled press in the same focused control.
  template <typename KeyDown, typename Capture, typename IsOffice>
  void pollOfficeHotkeys(ULONGLONG now, KeyDown keyDown, Capture capture, IsOffice isOffice) {
    const UINT hold = machine.holdKey();
    const UINT toggle = machine.toggleKey();
    const bool down = hold && keyDown(hold);
    if (officeHoldVk != hold) {
      // A binding changed while the previous gesture was in progress.
      officeHoldVk = hold;
      officeHoldDown = down;
      officePendingSince = 0;
    }
    const bool fresh = down && !officeHoldDown;
    officeHoldDown = down;
    const bool toggleDown = toggle && keyDown(toggle);
    const bool freshToggle = toggleDown && !officeToggleDown;
    officeToggleDown = toggleDown;
    if (observedHoldSeq) {
      if (machine.currentState() != VoiceHotkeyMachine::State::RecordingHold ||
          machine.currentSessionSeq() != observedHoldSeq) {
        observedHoldSeq = 0;
      } else if (!down || keyDown(VK_ESCAPE)) {
        const auto d = machine.onKey(down ? VK_ESCAPE : hold, down, {}, now);
        postHotkeyAction(d.cancelRecording ? HotkeyAction::CancelRecording :
                         HotkeyAction::StopHoldRecording, d.sessionSeq);
        observedHoldSeq = 0;
      }
      return;
    }
    if (machine.currentState() == VoiceHotkeyMachine::State::RecordingToggle &&
        keyDown(VK_ESCAPE) && isOffice(capture().foreground.window)) {
      auto d = machine.onKey(VK_ESCAPE, true, {}, now);
      if (d.cancelRecording)
        postHotkeyAction(HotkeyAction::CancelRecording, d.sessionSeq);
      return;
    }
    if (freshToggle) {
      officePendingSince = 0;
      // A polled press already reached Office. Share the state transition
      // with the hook, but leave repeats and the matching key-up untouched.
      const auto target = capture();
      if (target.focus.window && isOffice(target.foreground.window)) {
        const auto d = machine.toggleRecording(toggle, keyDown(VK_CONTROL), keyDown(VK_MENU),
                                                keyDown(VK_SHIFT), keyDown(VK_LWIN) || keyDown(VK_RWIN));
        if (d.startToggleRecording)
          postHotkeyAction(HotkeyAction::StartToggleRecording, d.sessionSeq, target);
        if (d.stopToggleRecording)
          postHotkeyAction(HotkeyAction::StopToggleRecording, d.sessionSeq);
      }
      return;
    }
    if (!down || machine.currentState() != VoiceHotkeyMachine::State::Idle) {
      officePendingSince = 0;
      return;
    }
    if (fresh) {
      officeTarget = capture();
      if (!officeTarget.focus.window || !isOffice(officeTarget.foreground.window))
        return;
      officePendingSince = now;
    } else if (!officePendingSince) {
      return;
    } else if (!(officeTarget == capture())) {
      officePendingSince = 0;
      return;
    }
    for (UINT vk = 1; vk < 256; ++vk) {
      if (vk == hold ||
          ((hold == VK_RCONTROL || hold == VK_LCONTROL) && vk == VK_CONTROL) ||
          ((hold == VK_RMENU || hold == VK_LMENU) && vk == VK_MENU))
        continue;
      if (keyDown(vk)) {
        officePendingSince = 0;
        return;
      }
    }
    if (now - officePendingSince >= kHoldArmDelayMs) {
      officePendingSince = 0;
      const auto d = machine.startObservedHold();
      if (d.startHoldRecording) {
        observedHoldSeq = d.sessionSeq;
        postHotkeyAction(HotkeyAction::StartHoldRecording, d.sessionSeq, officeTarget);
      }
    }
  }

  void reinjectHoldKeySync(UINT vk, ULONGLONG nowMs) {
    if (!vk)
      return;
    INPUT in{};
    in.type = INPUT_KEYBOARD;
    in.ki.wVk = static_cast<WORD>(vk);
    in.ki.wScan = savedHoldScanCode
                      ? savedHoldScanCode
                      : static_cast<WORD>(MapVirtualKeyW(vk, MAPVK_VK_TO_VSC));
    const bool extended = savedHoldScanCode
                              ? savedHoldExtended
                              : (vk == VK_RMENU || vk == VK_RCONTROL || vk == VK_INSERT);
    in.ki.dwFlags = extended ? KEYEVENTF_EXTENDEDKEY : 0;
    in.ki.dwExtraInfo = kVoiceInjectMarker;

    reinjectVk = vk;
    reinjectExpected = true;
    holdReleasedBeforeReinject = false;
    reinjectSentAtMs = nowMs;
    if (SendInput(1, &in, sizeof(in)) != 1) {
      reinjectExpected = false;
      reinjectVk = 0;
      holdReleasedBeforeReinject = false;
      machine.clearHoldPassedThrough();
    }
  }

  static LRESULT CALLBACK lowLevelKeyboardProc(int code, WPARAM msg, LPARAM lp) {
    auto *self = hookInstance;
    if (code != HC_ACTION || !self)
      return CallNextHookEx(nullptr, code, msg, lp);

    const auto *kb = reinterpret_cast<const KBDLLHOOKSTRUCT *>(lp);
    const bool down = (msg == WM_KEYDOWN || msg == WM_SYSKEYDOWN);
    const bool up = (msg == WM_KEYUP || msg == WM_SYSKEYUP);
    if (!down && !up)
      return CallNextHookEx(nullptr, code, msg, lp);

    const ULONGLONG nowMs = GetTickCount64();
    if ((kb->flags & LLKHF_INJECTED) && VoiceInjectionGuard::owns(kb->dwExtraInfo)) {
      if (!self->injectionGuard.accept(kb->dwExtraInfo, [](const VoiceFocus &target) {
            return target.matches();
          }))
        return 1;
      return CallNextHookEx(nullptr, code, msg, lp);
    }
    if ((kb->flags & LLKHF_INJECTED) && kb->dwExtraInfo == kVoiceInjectMarker) {
      if (kb->vkCode == self->machine.holdKey() && down)
        self->officeHoldDown = true;
      if (self->reinjectExpected && down && kb->vkCode == self->reinjectVk) {
        self->reinjectExpected = false;
        self->reinjectVk = 0;
        if (self->holdReleasedBeforeReinject) {
          self->holdReleasedBeforeReinject = false;
          return 1; // Drop stale injected DOWN after the user already released the key.
        }
      }
      return CallNextHookEx(nullptr, code, msg, lp);
    }

    if (self->reinjectExpected && nowMs - self->reinjectSentAtMs > 500) {
      self->reinjectExpected = false;
      self->reinjectVk = 0;
      self->holdReleasedBeforeReinject = false;
    }

    const UINT vk = kb->vkCode;
    const UINT holdVk = self->machine.holdKey();
    if (vk == self->machine.toggleKey())
      self->officeToggleDown = down;
    if (vk == holdVk)
      self->officeHoldDown = down;
    if (down || vk == holdVk)
      self->officePendingSince = 0;
    if (up && self->reinjectExpected && vk == self->reinjectVk)
      self->holdReleasedBeforeReinject = true;

    KeyModifiers mods;
    mods.lCtrl = (GetAsyncKeyState(VK_LCONTROL) & 0x8000) != 0;
    mods.rCtrl = (GetAsyncKeyState(VK_RCONTROL) & 0x8000) != 0;
    mods.lAlt = (GetAsyncKeyState(VK_LMENU) & 0x8000) != 0;
    mods.rAlt = (GetAsyncKeyState(VK_RMENU) & 0x8000) != 0;
    mods.shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
    mods.win =
        ((GetAsyncKeyState(VK_LWIN) & 0x8000) != 0) ||
        ((GetAsyncKeyState(VK_RWIN) & 0x8000) != 0);
    mods.holdKeyOsDown =
        holdVk ? ((GetAsyncKeyState(static_cast<int>(holdVk)) & 0x8000) != 0) : false;
    const UINT toggleVk = self->machine.toggleKey();
    if (vk == holdVk || (toggleVk && vk == toggleVk))
      mods.keyOsDown = vk == holdVk ? mods.holdKeyOsDown : (GetAsyncKeyState(static_cast<int>(vk)) & 0x8000) != 0;

    const HotkeyDecision d = self->machine.onKey(vk, down, mods, nowMs);
    HWND hw = self->hookWindow.load(std::memory_order_acquire);
    if (d.cancelHoldArmTimer && hw)
      KillTimer(hw, kHoldArmTimerId);
    if (d.startHoldArmTimer && hw) {
      self->holdArmTarget = VoiceFocus::capture();
      self->savedHoldScanCode = static_cast<WORD>(kb->scanCode);
      self->savedHoldExtended = (kb->flags & LLKHF_EXTENDED) != 0;
      SetTimer(hw, kHoldArmTimerId, kHoldArmDelayMs, nullptr);
    }
    if (d.reinjectHoldKey)
      self->reinjectHoldKeySync(holdVk, nowMs);
    if (d.stopHoldRecording)
      self->postHotkeyAction(HotkeyAction::StopHoldRecording, d.sessionSeq);
    if (d.startToggleRecording)
      self->postHotkeyAction(HotkeyAction::StartToggleRecording, d.sessionSeq, VoiceFocus::capture());
    if (d.stopToggleRecording)
      self->postHotkeyAction(HotkeyAction::StopToggleRecording, d.sessionSeq);
    if (d.cancelRecording)
      self->postHotkeyAction(HotkeyAction::CancelRecording, d.sessionSeq);

    return d.swallow ? 1 : CallNextHookEx(nullptr, code, msg, lp);
  }

  static LRESULT CALLBACK hookProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto *self = reinterpret_cast<VoiceController *>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
      self = reinterpret_cast<VoiceController *>(
          reinterpret_cast<CREATESTRUCTW *>(lp)->lpCreateParams);
      SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self)
      return DefWindowProcW(w, msg, wp, lp);
    if (msg == kMsgHookConfigure) {
      self->applyHookConfig();
      return 0;
    }
    if (msg == kMsgHookClearBusy) {
      self->machine.clearBusy(static_cast<uint32_t>(lp));
      return 0;
    }
    if (msg == kMsgHookResetSession) {
      self->machine.resetSession(static_cast<uint32_t>(lp), GetTickCount64());
      return 0;
    }
    if (msg == kMsgHookStop) {
      KillTimer(w, kHoldArmTimerId);
      KillTimer(w, kOfficeHotkeysTimerId);
      self->officePollIntervalMs = 0;
      if (self->keyboardHook) {
        UnhookWindowsHookEx(self->keyboardHook);
        self->keyboardHook = nullptr;
      }
      self->hookInstalled.store(false, std::memory_order_release);
      if (hookInstance == self)
        hookInstance = nullptr;
      self->hookWindow.store(nullptr, std::memory_order_release);
      DestroyWindow(w);
      PostQuitMessage(0);
      return 0;
    }
    if (msg == WM_TIMER && wp == kOfficeHotkeysTimerId) {
      const bool needFast = !self->keyboardHook || officeForeground(GetForegroundWindow()) ||
                            self->observedHoldSeq || self->officePendingSince;
      const UINT desired = needFast ? 30 : 250;
      if (self->officePollIntervalMs != desired) {
        SetTimer(w, kOfficeHotkeysTimerId, desired, nullptr);
        self->officePollIntervalMs = desired;
      }
      if (needFast) {
        self->pollOfficeHotkeys(GetTickCount64(), [](int vk) { return GetAsyncKeyState(vk) < 0; },
                                VoiceFocus::capture, officeForeground);
      }
      return 0;
    }
    if (msg == WM_TIMER && wp == kHoldArmTimerId) {
      KillTimer(w, kHoldArmTimerId);
      const UINT holdVk = self->machine.holdKey();
      const bool holdOsDown =
          holdVk ? ((GetAsyncKeyState(static_cast<int>(holdVk)) & 0x8000) != 0) : false;
      const HotkeyDecision d = self->machine.onHoldTimer(holdOsDown, GetTickCount64());
      if (d.startHoldRecording)
        self->postHotkeyAction(HotkeyAction::StartHoldRecording, d.sessionSeq, self->holdArmTarget);
      return 0;
    }
    return DefWindowProcW(w, msg, wp, lp);
  }

  void hookThreadMain() {
    MSG initMsg;
    PeekMessageW(&initMsg, nullptr, 0, 0, PM_NOREMOVE);
    hookThreadId.store(GetCurrentThreadId(), std::memory_order_seq_cst);

    const wchar_t *cls = L"Finput.VoiceHook";
    WNDCLASSW wc{};
    if (!GetClassInfoW(GetModuleHandleW(nullptr), cls, &wc)) {
      wc.hInstance = GetModuleHandleW(nullptr);
      wc.lpfnWndProc = hookProc;
      wc.lpszClassName = cls;
      RegisterClassW(&wc);
    }
    HWND hw = CreateWindowExW(0, cls, nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                              GetModuleHandleW(nullptr), this);
    if (!hw) {
      hookThreadId.store(0, std::memory_order_seq_cst);
      return;
    }
    hookWindow.store(hw, std::memory_order_seq_cst);
    officePollIntervalMs = 0;
    if (!hookStopRequested.load(std::memory_order_seq_cst)) {
      applyHookConfig();
      hookInstance = this;
      keyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, lowLevelKeyboardProc,
                                       GetModuleHandleW(nullptr), 0);
      hookInstalled.store(keyboardHook != nullptr, std::memory_order_release);
      MSG msg;
      while (!hookStopRequested.load(std::memory_order_acquire) &&
             GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
      }
    }

    if (IsWindow(hw)) {
      KillTimer(hw, kHoldArmTimerId);
      KillTimer(hw, kOfficeHotkeysTimerId);
      DestroyWindow(hw);
    }
    if (keyboardHook) {
      UnhookWindowsHookEx(keyboardHook);
      keyboardHook = nullptr;
    }
    if (hookInstance == this)
      hookInstance = nullptr;
    machine.configure(false, L"", L"");
    officeHoldDown = officeToggleDown = false;
    officeHoldVk = 0;
    officePollIntervalMs = 0;
    officePendingSince = observedHoldSeq = 0;
    reinjectExpected = false;
    reinjectVk = 0;
    holdReleasedBeforeReinject = false;
    hookWindow.store(nullptr, std::memory_order_seq_cst);
    hookThreadId.store(0, std::memory_order_seq_cst);
  }

  void startHookThread() {
    if (hookThread.joinable()) {
      if (hookWindow.load(std::memory_order_acquire))
        return;
      stopHookThread();
    }
    hookStopRequested.store(false, std::memory_order_seq_cst);
    hookThread = std::thread([this]() { hookThreadMain(); });
  }

  void stopHookThread() {
    if (!hookThread.joinable())
      return;
    hookStopRequested.store(true, std::memory_order_seq_cst);
    if (HWND hw = hookWindow.load(std::memory_order_seq_cst))
      PostMessageW(hw, kMsgHookStop, 0, 0);
    if (DWORD tid = hookThreadId.load(std::memory_order_seq_cst))
      PostThreadMessageW(tid, WM_QUIT, 0, 0);
    hookThread.join();
    hookWindow.store(nullptr, std::memory_order_release);
    hookThreadId.store(0, std::memory_order_release);
  }

  void updateHook() {
    {
      std::lock_guard<std::mutex> lock(hookConfigMutex);
      hookConfig.enabled = ui.voice.enabled;
      hookConfig.holdKey = ui.voice.holdKey;
      hookConfig.toggleKey = ui.voice.toggleKey;
    }
    if (ui.voice.enabled) {
      if (!hookThread.joinable() || !hookWindow.load(std::memory_order_acquire))
        startHookThread();
      else
        postHookMessage(kMsgHookConfigure);
    } else {
      stopHookThread();
    }
  }

  void reloadAppearanceIfChanged(bool force = false) {
    const fs::path ini = profileDir / L"appearance.ini";
    WIN32_FILE_ATTRIBUTE_DATA attrs{};
    if (!GetFileAttributesExW(ini.c_str(), GetFileExInfoStandard, &attrs)) {
      if (!force)
        return;
      ui = Appearance{};
    } else {
      if (!force && hasAppearanceStamp &&
          attrs.ftLastWriteTime.dwLowDateTime == lastAppearanceWrite.dwLowDateTime &&
          attrs.ftLastWriteTime.dwHighDateTime == lastAppearanceWrite.dwHighDateTime) {
        if (refreshHourly(ui)) {
          overlay.setThemePack(finputTheme::readThemePackPtr(profileDir / L"active_theme.fpack"));
          overlay.applyAppearance(ui);
        }
        return;
      }
      lastAppearanceWrite = attrs.ftLastWriteTime;
      hasAppearanceStamp = true;
      ui = readAppearance(ini);
    }
    overlay.setThemePack(finputTheme::readThemePackPtr(profileDir / L"active_theme.fpack"));
    overlay.applyAppearance(ui);
    updateHook();
    if (!ui.voice.enabled && phase != CapturePhase::Idle)
      cancelSession(0, false);
  }

  void beginSession(bool toggleMode, uint32_t seq, const VoiceFocus &target) {
    if (phase != CapturePhase::Idle) {
      if (seq != recordingSeq)
        postHookResetSession(seq);
      return;
    }
    reloadAppearanceIfChanged(false);
    if (!ui.voice.enabled)
      return; // A queued hotkey action can outlive disabling the hook.
    const auto package = activeVoicePackage(homeDir / L"voice");
    const bool jpUi = isJapaneseUi();
    if (!package || !VoiceAsrEngine::isInstalled(*package)) {
      postHookResetSession(seq);
      overlay.showNotice(jpUi ? L"設定の「音声入力」からモデルをダウンロードしてください"
                              : L"请先在「Finput 设置 → 语音输入」下载离线语音模型",
                         2600);
      return;
    }
    const uint64_t token = activeToken.fetch_add(1, std::memory_order_acq_rel) + 1;
    recordingToken = token;
    recordingSeq = seq;
    recordingIsToggle = toggleMode;
    phase = CapturePhase::Starting;
    recordingTarget = target;
    const HWND host = ui.voice.outputMode == VoiceOutputMode::Live || ui.voice.language == L"follow" ||
                      ui.voice.language == L"auto"
        ? draftWindow(target.focus.thread, target.focus.process) : nullptr;
    draftHost = ui.voice.outputMode == VoiceOutputMode::Live ? host : nullptr;
    inlineDraft = overlayDraft = false;
    commitBlocked = !target.matches();
    uncertainCommit = false;
    eraseFailed = false;
    lastCommittedInSession.clear();
    uncommittedInSession.clear();
    committedSegments.clear();

    const LANGID focused = host ? inputLanguage(host) : 0;
    const bool activeJa = focused ? focused == japaneseLanguage : isJapaneseActive && isJapaneseActive();
    const std::string lang = normalizeLanguageHint(ui.voice.language, activeJa);

    WorkerTask task;
    captureRequested.store(token);
    task.kind = WorkerTask::Kind::StartCapture;
    task.token = token;
    task.language = lang;
    task.activeJapanese = recordingJapanese = activeJa;
    task.outputMode = ui.voice.outputMode;
    task.japaneseUi = jpUi;
    task.postProcess = ui.voice.postProcess;
    task.commands = ui.voice.commands;
    pushTask(std::move(task));

    overlay.setState(VoiceOverlayState::Loading);
  }

  void finishSession(uint32_t seq) {
    if ((phase != CapturePhase::Starting && phase != CapturePhase::Recording) || seq != recordingSeq)
      return;
    if (msgWindow)
      KillTimer(msgWindow, kAudioPumpTimerId);
    captureRequested.store(0);
    audio.requestStop();
    if (ui.voice.soundCue)
      soundCue.playStop();

    phase = CapturePhase::Finishing;
    overlay.setState(VoiceOverlayState::Transcribing);

    WorkerTask fin;
    fin.kind = WorkerTask::Kind::FinishSession;
    fin.token = recordingToken;
    pushTask(std::move(fin));
  }

  void cancelSession(uint32_t seq = 0, bool fromHook = false) {
    if (phase == CapturePhase::Idle || (seq && seq != recordingSeq))
      return;
    activeToken.fetch_add(1, std::memory_order_acq_rel);
    captureRequested.store(0);
    audio.requestStop();
    discardDraft();
    WorkerTask cancel;
    cancel.kind = WorkerTask::Kind::CancelSession;
    cancel.token = recordingToken;
    pushTask(std::move(cancel));
    if (msgWindow)
      KillTimer(msgWindow, kAudioPumpTimerId);
    soundCue.stop();
    phase = CapturePhase::Idle;
    const uint32_t targetSeq = recordingSeq;
    recordingSeq = 0;
    if (fromHook)
      postHookClearBusy(targetSeq);
    else
      postHookResetSession(targetSeq);
    overlay.hide();
  }

  void handleHotkeyEvents() {
    std::deque<HotkeyEvent> events;
    {
      std::lock_guard<std::mutex> lock(hotkeyEventMutex);
      events.swap(hotkeyEvents);
    }
    for (const auto &ev : events) {
      switch (ev.action) {
      case HotkeyAction::StartHoldRecording:
      case HotkeyAction::StartToggleRecording:
        beginSession(ev.action == HotkeyAction::StartToggleRecording, ev.seq, ev.target);
        break;
      case HotkeyAction::StopHoldRecording:
      case HotkeyAction::StopToggleRecording:
        finishSession(ev.seq);
        break;
      case HotkeyAction::CancelRecording:
        cancelSession(ev.seq, true);
        break;
      }
    }
  }

  bool sessionFocusMatches() {
    if (!commitBlocked && !recordingTarget.matches()) {
      commitBlocked = true;
      discardDraft();
    }
    return !commitBlocked;
  }

  void showUncommitted() {
    const wchar_t *prefix = isJapaneseUi()
        ? (uncertainCommit ? L"一部未入力: " : L"未入力: ")
        : (uncertainCommit ? L"可能未完整输入：" : L"未输入：");
    overlay.showNotice(prefix + uncommittedInSession, 6000);
  }

  DraftReply editDraft(DraftAction action, const std::wstring &text) {
    DWORD owner = 0;
    if (!draftHost || GetWindowThreadProcessId(draftHost, &owner) != recordingTarget.focus.thread ||
        owner != recordingTarget.focus.process)
      return DraftReply::Unavailable;
    return sendDraft(draftHost, msgWindow, action, recordingSeq, recordingTarget.focus.window, text);
  }

  void discardDraft() {
    if (inlineDraft)
      editDraft(DraftAction::Discard, {});
    inlineDraft = false;
  }

  void updateDraft(const std::wstring &text) {
    if (text.empty() || phase != CapturePhase::Recording || !sessionFocusMatches())
      return;
    if (draftHost) {
      auto reply = editDraft(inlineDraft ? DraftAction::Revise : DraftAction::Begin, text);
      if (reply == DraftReply::Applied) {
        inlineDraft = true;
        return;
      }
      if (inlineDraft || reply == DraftReply::Uncertain) {
        uncertainCommit = commitBlocked = true;
        editDraft(DraftAction::Discard, {});
        inlineDraft = false;
        return;
      }
      draftHost = nullptr;
    }
    overlayDraft = true;
    overlay.setState(recordingIsToggle ? VoiceOverlayState::RecordingToggle : VoiceOverlayState::RecordingHold,
                     text);
  }

  void commitSessionText(const std::wstring &text, const std::string &lang) {
    if (overlayDraft) {
      overlayDraft = false;
      overlay.setState(phase == CapturePhase::Finishing ? VoiceOverlayState::Transcribing :
                       recordingIsToggle ? VoiceOverlayState::RecordingToggle : VoiceOverlayState::RecordingHold);
    }
    if (text.empty()) {
      discardDraft();
      return;
    }
    if (inlineDraft && sessionFocusMatches()) {
      if (editDraft(DraftAction::Finish, text) == DraftReply::Applied) {
        inlineDraft = false;
        lastCommittedInSession = text;
        committedSegments.push_back(text);
        return;
      }
      discardDraft();
      uncertainCommit = commitBlocked = true;
    }
    auto stillFocused = [&]() { return sessionFocusMatches(); };
    const auto result = commitVoiceText(text, stillFocused, [&]() {
      alignInputLanguage(recordingTarget, detectTargetLangId(text, lang, recordingJapanese), stillFocused);
    }, [&](std::vector<INPUT> &inputs) {
      return injectionGuard.send(recordingTarget, inputs, [&](UINT count, INPUT *batch, int size) {
        return stillFocused() ? SendInput(count, batch, size) : 0U;
      }, hookInstalled.load(std::memory_order_acquire));
    });
    if (result == VoiceCommitResult::Sent) {
      lastCommittedInSession = text;
      committedSegments.push_back(text);
      return;
    }
    commitBlocked = true; // Never send later parts of a failed utterance.
    uncertainCommit |= result == VoiceCommitResult::Uncertain;
    if (!uncommittedInSession.empty())
      uncommittedInSession += L' ';
    uncommittedInSession += text;
    showUncommitted();
  }

  void showEraseFailure() {
    overlay.showNotice(isJapaneseUi() ? L"削除を完了できませんでした。入力内容を確認してください"
                                      : L"未能完成撤回，请检查已输入的文字", 4000);
  }

  void executeVoiceCommand(VoiceCommand command) {
    if (overlayDraft) {
      overlayDraft = false;
      overlay.setState(phase == CapturePhase::Finishing ? VoiceOverlayState::Transcribing :
                       recordingIsToggle ? VoiceOverlayState::RecordingToggle : VoiceOverlayState::RecordingHold);
    }
    discardDraft();
    if (commitBlocked || !sessionFocusMatches())
      return;
    auto stillFocused = [&]() { return sessionFocusMatches(); };
    auto sendBatch = [&](std::vector<INPUT> &inputs) {
      return injectionGuard.send(recordingTarget, inputs, [&](UINT count, INPUT *batch, int size) {
        return stillFocused() ? SendInput(count, batch, size) : 0U;
      }, hookInstalled.load(std::memory_order_acquire));
    };
    if (command == VoiceCommand::Newline) {
      const auto result = commitVoiceKey(VK_RETURN, 1, stillFocused, sendBatch);
      if (result == VoiceCommitResult::Sent) {
        committedSegments.push_back(L"\n");
      } else {
        commitBlocked = true;
        uncertainCommit |= result == VoiceCommitResult::Uncertain;
        if (!uncommittedInSession.empty())
          uncommittedInSession += L' ';
        uncommittedInSession += isJapaneseUi() ? L"[改行]" : L"[换行]";
        showUncommitted();
      }
    } else if (command == VoiceCommand::UndoLast || command == VoiceCommand::ClearSession) {
      if (committedSegments.empty())
        return;
      const size_t keep = command == VoiceCommand::UndoLast ? committedSegments.size() - 1 : 0;
      std::wstring suffix;
      for (size_t i = keep; i < committedSegments.size(); ++i)
        suffix += committedSegments[i];
      HWND host = draftWindow(recordingTarget.focus.thread, recordingTarget.focus.process);
      if (host && stillFocused() && eraseVerifiedSuffix(host, msgWindow, recordingSeq,
                                                        recordingTarget.focus.window, suffix)) {
        committedSegments.resize(keep);
        lastCommittedInSession = keep ? committedSegments.back() : std::wstring{};
      } else {
        eraseFailed = true;
        committedSegments.clear();
        showEraseFailure();
      }
    }
  }

  void handleWorkerEvents() {
    std::deque<WorkerEvent> events;
    {
      std::lock_guard<std::mutex> lock(eventMutex);
      events.swap(eventQueue);
    }
    const uint64_t current = activeToken.load(std::memory_order_acquire);
    for (auto &ev : events) {
      if (ev.token != current || phase == CapturePhase::Idle || ev.token != recordingToken)
        continue;
      switch (ev.kind) {
      case WorkerEvent::Kind::CaptureReady:
        if (phase == CapturePhase::Starting) {
          phase = CapturePhase::Recording;
          if (msgWindow)
            SetTimer(msgWindow, kAudioPumpTimerId, kAudioPumpMs, nullptr);
        }
        break;
      case WorkerEvent::Kind::ModelReady:
        if (phase == CapturePhase::Recording) {
          overlay.setState(recordingIsToggle ? VoiceOverlayState::RecordingToggle
                                             : VoiceOverlayState::RecordingHold);
          if (ui.voice.soundCue) {
            audio.suppressForMs(110);
            soundCue.playReady();
          }
        }
        break;
      case WorkerEvent::Kind::DraftText:
        updateDraft(ev.text);
        break;
      case WorkerEvent::Kind::SegmentText:
        commitSessionText(ev.text, ev.lang);
        break;
      case WorkerEvent::Kind::Command:
        executeVoiceCommand(ev.command);
        break;
      case WorkerEvent::Kind::SessionDone:
        if (phase != CapturePhase::Finishing)
          break;
        commitSessionText(ev.text, ev.lang);
        phase = CapturePhase::Idle;
        postHookClearBusy(recordingSeq);
        recordingSeq = 0;
        if (!uncommittedInSession.empty()) {
          showUncommitted();
        } else if (eraseFailed) {
          showEraseFailure();
        } else if (ui.voice.showPreview && !lastCommittedInSession.empty()) {
          overlay.showPreview(lastCommittedInSession);
        } else {
          overlay.hide();
        }
        break;
      case WorkerEvent::Kind::SessionError:
        cancelSession(recordingSeq);
        overlay.showNotice(ev.text, 2500);
        break;
      }
    }
  }

  void pumpAudio() {
    if (phase != CapturePhase::Recording)
      return;
    std::wstring audioErr;
    if (audio.takeRuntimeError(audioErr)) {
      cancelSession(recordingSeq);
      overlay.showNotice(audioErr, 3000);
      return;
    }
    sessionFocusMatches();
    std::array<float, kSpectrumBands> levels{};
    const float rms = audio.copyLevels(levels);
    overlay.setLevels(levels, rms);

    std::vector<float> chunk;
    audio.drainSamples(chunk);
    if (!chunk.empty()) {
      WorkerTask task;
      task.kind = WorkerTask::Kind::FeedAudio;
      task.token = recordingToken;
      task.samples = std::move(chunk);
      if (pushTask(std::move(task))) {
        finishSession(recordingSeq);
        postHookResetSession(recordingSeq);
        overlay.showNotice(isJapaneseUi() ? L"認識が遅れているため録音を停止しました。残りの音声を処理中です"
                                          : L"识别进度落后，已停止录音，正在处理已录内容", 4000);
      }
    }
  }

  void workerMain() {
    VoiceAsrEngine asr;
    VoiceLexicon lexicon;
    const fs::path voiceDir = homeDir / L"voice";
    uint64_t sessionToken = 0;
    VoiceOutputMode outputMode = VoiceOutputMode::Segment;
    bool postProcessEnabled = true;
    bool commandsEnabled = true;
    std::vector<VoiceTranscript> finalSegments;
    std::wstring lastDraft;

    auto tokenCancelled = [&](uint64_t tok) {
      return tok != activeToken.load(std::memory_order_acquire);
    };
    auto joinFinalSegments = [&]() {
      VoiceTranscript merged;
      for (auto &seg : finalSegments) {
        if (seg.text == L"\n") {
          merged.text.push_back(L'\n');
          continue;
        }
        if (!merged.text.empty() && merged.text.back() == L'\n') {
          merged.text += seg.text;
          if (!seg.lang.empty())
            merged.lang = seg.lang;
        } else {
          appendVoiceSegment(merged, std::move(seg));
        }
      }
      finalSegments.clear();
      return merged;
    };
    auto handleFinalizedSegment = [&](uint64_t tok, VoiceTranscript vt, bool forceBuffer) {
      if (tokenCancelled(tok)) return;
      if (vt.text.empty()) {
        if (!forceBuffer && !lastDraft.empty() && !tokenCancelled(tok))
          postEvent({WorkerEvent::Kind::SegmentText, tok, {}, {}});
        return;
      }
      if (commandsEnabled) {
        const VoiceCommand cmd = detectVoiceCommand(vt.text);
        if (cmd != VoiceCommand::None) {
          if (outputMode == VoiceOutputMode::Final) {
            if (cmd == VoiceCommand::Newline)
              finalSegments.push_back({L"\n", {}});
            else if (cmd == VoiceCommand::UndoLast && !finalSegments.empty())
              finalSegments.pop_back();
            else if (cmd == VoiceCommand::ClearSession)
              finalSegments.clear();
          } else if (!tokenCancelled(tok)) {
            postEvent({WorkerEvent::Kind::Command, tok, {}, {}, cmd});
          }
          return;
        }
      }
      if (postProcessEnabled)
        vt.text = postProcessVoiceText(vt.text, &lexicon, lmScorer, true);
      if (asr.activeModelKind() == VoiceModelKind::Qwen3Asr06B)
        lexicon.noteHotwordUsage(vt.text);
      if (forceBuffer || outputMode == VoiceOutputMode::Final) {
        if (!vt.text.empty())
          finalSegments.push_back(std::move(vt));
      } else if ((!vt.text.empty() || !lastDraft.empty()) && !tokenCancelled(tok)) {
        postEvent({WorkerEvent::Kind::SegmentText, tok, std::move(vt.text), std::move(vt.lang)});
      }
    };

    for (;;) {
      WorkerTask task;
      {
        std::unique_lock<std::mutex> lock(queueMutex);
        queueCv.wait(lock, [&]() { return !taskQueue.empty(); });
        task = std::move(taskQueue.front());
        taskQueue.pop_front();
        if (task.kind == WorkerTask::Kind::FeedAudio) queuedSamples -= task.samples.size();
      }
      if (task.kind == WorkerTask::Kind::Shutdown)
        break;

      if (task.kind == WorkerTask::Kind::IdleCheck) {
        if (!sessionToken && asr.hasLoadedRuntime()) {
          const auto package = activeVoicePackage(voiceDir);
          asr.refreshPackage(package);
          if (task.idleMinutes < 0)
            asr.shutdown(package);
          else
            asr.checkIdleUnload(task.idleMinutes);
          workerHasRuntime.store(asr.hasLoadedRuntime(), std::memory_order_release);
        }
        continue;
      }

      if (task.kind == WorkerTask::Kind::CancelSession) {
        audio.stop();
        std::vector<float> discard;
        audio.drainSamples(discard);
        if (task.token == sessionToken) {
          sessionToken = 0;
          finalSegments.clear();
          lastDraft.clear();
          asr.resetVad();
        }
        continue;
      }

      if (tokenCancelled(task.token))
        continue;

      if (task.kind == WorkerTask::Kind::StartCapture || task.kind == WorkerTask::Kind::StartSession) {
        sessionToken = 0;
        std::wstring err;
        if (task.kind == WorkerTask::Kind::StartCapture) {
          if (!audio.start(task.japaneseUi, err, &captureRequested, task.token)) {
            if (!tokenCancelled(task.token)) {
              if (captureRequested.load() != task.token)
                postEvent({WorkerEvent::Kind::SessionDone, task.token, {}});
              else
                postEvent({WorkerEvent::Kind::SessionError, task.token, std::move(err)});
            }
            continue;
          }
          if (tokenCancelled(task.token))
            continue;
          postEvent({WorkerEvent::Kind::CaptureReady, task.token, {}});
        }
        const auto package = activeVoicePackage(voiceDir);
        asr.refreshPackage(package);
        if (!package || package->empty()) {
          err = task.japaneseUi ? L"Finput の設定から音声モデルをダウンロードしてください"
                                : L"请先在 Finput 设置中下载离线语音模型";
        } else {
          asr.ensureLoaded(*package, task.language, task.japaneseUi, err);
          workerHasRuntime.store(asr.hasLoadedRuntime(), std::memory_order_release);
        }
        if (!err.empty()) {
          if (!tokenCancelled(task.token))
            postEvent({WorkerEvent::Kind::SessionError, task.token, std::move(err)});
          continue;
        }
        if (tokenCancelled(task.token))
          continue;
        const bool qwen = asr.activeModelKind() == VoiceModelKind::Qwen3Asr06B;
        if (task.postProcess || qwen)
          lexicon.ensureLoaded(homeDir, profileDir);
        asr.setHotwords(qwen ? lexicon.customHotwordsCsv(128, task.language, task.activeJapanese)
                            : std::string{});
        asr.resetVad();
        outputMode = task.outputMode;
        postProcessEnabled = task.postProcess;
        commandsEnabled = task.commands;
        finalSegments.clear();
        lastDraft.clear();
        sessionToken = task.token;
        postEvent({WorkerEvent::Kind::ModelReady, task.token, {}});
      } else if (task.kind == WorkerTask::Kind::FeedAudio) {
        if (task.token != sessionToken)
          continue;
        std::vector<std::vector<float>> segments;
        const bool live = outputMode == VoiceOutputMode::Live;
        asr.feedVad(task.samples.data(), task.samples.size(), segments, live);
        for (const auto &seg : segments) {
          if (tokenCancelled(task.token))
            break;
          handleFinalizedSegment(task.token, asr.transcribeWithLang(seg.data(), seg.size(), false,
              [&] { return tokenCancelled(task.token); }), false);
          lastDraft.clear();
        }
        if (live && !tokenCancelled(task.token)) {
          bool caughtUp;
          {
            std::lock_guard<std::mutex> lock(queueMutex);
            caughtUp = taskQueue.empty();
          }
          if (caughtUp) {
            auto draft = asr.transcribeDraft();
            if (!draft.text.empty() && draft.text != lastDraft && !tokenCancelled(task.token)) {
              lastDraft = draft.text;
              postEvent({WorkerEvent::Kind::DraftText, task.token, std::move(draft.text), {}});
            }
          }
        }
      } else if (task.kind == WorkerTask::Kind::FinishSession) {
        if (task.token != sessionToken)
          continue;
        std::vector<std::vector<float>> segments;
        // The broker stopped pumping before queuing FinishSession. Drain
        // any last packet after joining and before flushing VAD.
        audio.stop();
        std::vector<float> tail;
        audio.drainSamples(tail);
        asr.feedVad(tail.data(), tail.size(), segments);
        asr.flushVad(segments);

        for (const auto &seg : segments) {
          if (tokenCancelled(task.token))
            break;
          handleFinalizedSegment(task.token, asr.transcribeWithLang(seg.data(), seg.size(), false,
                                     [&] { return tokenCancelled(task.token); }),
                                 outputMode == VoiceOutputMode::Final);
        }

        VoiceTranscript combined = joinFinalSegments();
        sessionToken = 0;
        if (!tokenCancelled(task.token))
          postEvent({WorkerEvent::Kind::SessionDone, task.token, std::move(combined.text),
                     std::move(combined.lang)});
      }
    }

    asr.shutdown(activeVoicePackage(voiceDir));
  }

  static LRESULT CALLBACK msgProc(HWND w, UINT msg, WPARAM wp, LPARAM lp) {
    auto *self = reinterpret_cast<VoiceController *>(GetWindowLongPtrW(w, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
      self = reinterpret_cast<VoiceController *>(
          reinterpret_cast<CREATESTRUCTW *>(lp)->lpCreateParams);
      SetWindowLongPtrW(w, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    if (!self)
      return DefWindowProcW(w, msg, wp, lp);
    if (msg == WM_NCDESTROY) {
      self->msgWindow = nullptr;
      return 0;
    }
    if (msg == kMsgHotkeyAction) {
      self->handleHotkeyEvents();
      return 0;
    }
    if (msg == kMsgWorkerEvent) {
      self->handleWorkerEvents();
      return 0;
    }
    if (msg == WM_TIMER) {
      if (wp == kConfigPollTimerId) {
        self->reloadAppearanceIfChanged(false);
        if (self->workerHasRuntime.load(std::memory_order_acquire)) {
          WorkerTask idle;
          idle.kind = WorkerTask::Kind::IdleCheck;
          idle.idleMinutes = self->ui.voice.enabled ? self->ui.voice.idleUnloadMinutes : -1;
          self->pushTask(std::move(idle));
        }
        return 0;
      }
      if (wp == kAudioPumpTimerId) {
        self->pumpAudio();
        return 0;
      }
    }
    return DefWindowProcW(w, msg, wp, lp);
  }

public:
  VoiceController(fs::path home, fs::path profile, std::function<bool()> jaQuery,
                  LmScorer scorer = {})
      : homeDir(std::move(home)), profileDir(std::move(profile)),
        isJapaneseActive(std::move(jaQuery)), lmScorer(std::move(scorer)) {}

  VoiceController(const VoiceController &) = delete;
  VoiceController &operator=(const VoiceController &) = delete;
  ~VoiceController() { stop(); }

  bool start() {
    if (msgWindow)
      return true;
    const wchar_t *cls = L"Finput.VoiceController";
    WNDCLASSW wc{};
    if (!GetClassInfoW(GetModuleHandleW(nullptr), cls, &wc)) {
      wc.hInstance = GetModuleHandleW(nullptr);
      wc.lpfnWndProc = msgProc;
      wc.lpszClassName = cls;
      RegisterClassW(&wc);
    }
    msgWindow = CreateWindowExW(0, cls, nullptr, WS_POPUP, 0, 0, 0, 0, nullptr, nullptr,
                                GetModuleHandleW(nullptr), this);
    if (!msgWindow)
      return false;

    workerThread = std::thread([this]() { workerMain(); });
    reloadAppearanceIfChanged(true);
    SetTimer(msgWindow, kConfigPollTimerId, kConfigPollMs, nullptr);
    return true;
  }

  void stop() {
    activeToken.fetch_add(1, std::memory_order_acq_rel);
    captureRequested.store(0);
    audio.requestStop();
    discardDraft();
    stopHookThread();
    if (msgWindow) {
      KillTimer(msgWindow, kConfigPollTimerId);
      KillTimer(msgWindow, kAudioPumpTimerId);
    }
    soundCue.stop();
    if (workerThread.joinable()) {
      WorkerTask shut;
      shut.kind = WorkerTask::Kind::Shutdown;
      pushTask(std::move(shut));
      workerThread.join();
    }
    audio.stop();
    phase = CapturePhase::Idle;
    recordingSeq = 0;
    hotkeyEvents.clear();
    eventQueue.clear();
    overlay.destroy();
    if (msgWindow) {
      DestroyWindow(msgWindow);
      msgWindow = nullptr;
    }
  }
};

// Keep draft IPC, focus alignment and hook acknowledgements off the Rime STA.
// All controller state and HWNDs still have a single owner.
template<class Controller> class ControllerThread {
  Controller &controller;
  HANDLE shutdown = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  std::thread worker;

  void run() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return;
    if (controller.start()) {
      while (MsgWaitForMultipleObjectsEx(1, &shutdown, INFINITE, QS_ALLINPUT,
                                        MWMO_INPUTAVAILABLE) == WAIT_OBJECT_0 + 1) {
        MSG msg{};
        if (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
          if (msg.message == WM_QUIT) break;
          TranslateMessage(&msg);
          DispatchMessageW(&msg);
        }
      }
      controller.stop();
    }
    CoUninitialize();
  }
public:
  explicit ControllerThread(Controller &c) : controller(c) {}
  ~ControllerThread() {
    stop();
    if (shutdown) CloseHandle(shutdown);
  }
  void start() {
    if (!shutdown || worker.joinable()) return;
    ResetEvent(shutdown);
    try { worker = std::thread([this] { run(); }); }
    catch (const std::system_error &) { /* keyboard input remains available */ }
  }
  void stop() {
    if (worker.joinable()) {
      SetEvent(shutdown);
      worker.join();
    }
  }
};

} // namespace voice
