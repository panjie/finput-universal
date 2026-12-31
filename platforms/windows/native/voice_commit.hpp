#pragma once
#include "common.hpp"
#include <chrono>
#include <climits>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string_view>
#include <vector>

namespace voice {

struct FocusWindowIdentity {
  HWND window = nullptr;
  DWORD thread = 0;
  DWORD process = 0;

  bool operator==(const FocusWindowIdentity &other) const {
    return window == other.window && thread == other.thread && process == other.process;
  }
};

struct VoiceFocus {
  FocusWindowIdentity foreground;
  FocusWindowIdentity focus;

  bool operator==(const VoiceFocus &other) const {
    return foreground == other.foreground && focus == other.focus;
  }

  static VoiceFocus capture() {
    VoiceFocus target;
    target.foreground.window = GetForegroundWindow();
    target.foreground.thread = GetWindowThreadProcessId(target.foreground.window,
                                                        &target.foreground.process);
    if (!target.foreground.thread)
      return {};
    GUITHREADINFO info{};
    info.cbSize = sizeof(info);
    if (!GetGUIThreadInfo(target.foreground.thread, &info) || !info.hwndFocus)
      return {};
    target.focus.window = info.hwndFocus;
    target.focus.thread = GetWindowThreadProcessId(info.hwndFocus, &target.focus.process);
    if (!target.focus.thread || GetForegroundWindow() != target.foreground.window)
      return {};
    return target;
  }

  bool matches() const { return focus.window && *this == capture(); }
};

inline HKL findInstalledLayout(LANGID lang) {
  int count = GetKeyboardLayoutList(0, nullptr);
  if (count <= 0)
    return nullptr;
  std::vector<HKL> list(static_cast<size_t>(count));
  count = GetKeyboardLayoutList(count, list.data());
  HKL primaryMatch = nullptr;
  for (int i = 0; i < count; ++i) {
    const LANGID id = LOWORD(reinterpret_cast<ULONG_PTR>(list[i]));
    if (id == lang)
      return list[i];
    if (!primaryMatch && PRIMARYLANGID(id) == PRIMARYLANGID(lang))
      primaryMatch = list[i];
  }
  return primaryMatch;
}

// Keep Notepad / RichEdit font selection aligned with the recognized script,
// but address the original focus only, including after any wait or fallback.
template <typename StillFocused>
void alignInputLanguage(const VoiceFocus &target, LANGID lang, StillFocused stillFocused) {
  const DWORD tid = target.focus.thread;
  auto currentLang = [tid]() { return LOWORD(reinterpret_cast<ULONG_PTR>(GetKeyboardLayout(tid))); };
  if (!lang || !stillFocused() || currentLang() == lang)
    return;
  const HKL layout = findInstalledLayout(lang);
  if (!layout)
    return;
  const LANGID layoutLang = LOWORD(reinterpret_cast<ULONG_PTR>(layout));
  auto request = [&](HWND wnd) {
    if (!stillFocused() ||
        !PostMessageW(wnd, WM_INPUTLANGCHANGEREQUEST, 0, reinterpret_cast<LPARAM>(layout)))
      return false;
    for (int i = 0; i < 3; ++i) {
      Sleep(5);
      if (!stillFocused())
        return false;
      if (currentLang() == layoutLang)
        return true;
    }
    return false;
  };
  if (!request(target.focus.window) && target.focus.window != target.foreground.window)
    request(target.foreground.window);
}

enum class VoiceCommitResult { NotSent, Uncertain, Sent };

struct VoiceInputResult {
  UINT queued = 0;
  bool focusGuardAccepted = false;
};

// SendInput enqueues input globally, not to an HWND. Inspect our marked
// events again on the low-level hook, suppressing the rest of the batch once
// focus no longer matches. Never reuse a pending batch for another target.
class VoiceInjectionGuard {
  static constexpr ULONG_PTR kSequenceMask = sizeof(ULONG_PTR) == 8 ? 0xFFFFFFFFULL : 0xFFFF;
  static constexpr ULONG_PTR kPrefix = sizeof(ULONG_PTR) == 8 ? 0x4649565400000000ULL : 0xF17A0000;
  std::mutex mutex;
  std::condition_variable changed;
  VoiceFocus target;
  ULONG_PTR marker = 0;
  ULONG_PTR sequence = 0;
  UINT observed = 0;
  bool rejected = false;

public:
  static bool owns(ULONG_PTR extra) { return (extra & ~kSequenceMask) == kPrefix; }

  template <typename StillFocused>
  bool accept(ULONG_PTR extra, StillFocused stillFocused) {
    std::lock_guard<std::mutex> lock(mutex);
    if (!marker || extra != marker)
      return false;
    if (!rejected && !stillFocused(target))
      rejected = true;
    ++observed;
    changed.notify_one();
    return !rejected;
  }

  template <typename Send>
  VoiceInputResult send(const VoiceFocus &captured, std::vector<INPUT> &inputs, Send sendInput,
                        bool hookInstalled = true) {
    const auto count = static_cast<UINT>(inputs.size());
    if (!hookInstalled) {
      // SendInput cannot be recalled. Once the foreground changes, only the
      // low-level hook can suppress the remaining injected events, so fail
      // closed instead of sending a blind batch without that guard.
      return {};
    }
    {
      std::lock_guard<std::mutex> lock(mutex);
      marker = kPrefix | (++sequence & kSequenceMask);
      target = captured;
      observed = 0;
      rejected = false;
    }
    for (auto &input : inputs)
      input.ki.dwExtraInfo = marker;

    const UINT queued = sendInput(count, inputs.data(), sizeof(INPUT));
    const auto timeoutMs = std::chrono::milliseconds(
        200 + std::min<size_t>(queued, 4000) * 3);
    std::unique_lock<std::mutex> lock(mutex);
    const bool acknowledged = changed.wait_for(lock, timeoutMs,
        [&]() { return observed >= queued; });
    marker = 0;
    return {queued, acknowledged && !rejected};
  }
};

template <typename StillFocused, typename AlignLanguage, typename Send>
VoiceCommitResult commitVoiceText(std::wstring_view text, StillFocused stillFocused,
                                  AlignLanguage alignLanguage, Send send) {
  if (text.empty() || text.size() > UINT_MAX / 2 || !stillFocused())
    return VoiceCommitResult::NotSent;
  alignLanguage();
  if (!stillFocused())
    return VoiceCommitResult::NotSent;

  // One submission, no sleeps or retries between characters (including UTF-16
  // surrogate pairs). Recheck focus immediately before and after the batch.
  std::vector<INPUT> inputs;
  inputs.reserve(text.size() * 2);
  for (size_t i = 0; i < text.size(); ++i) {
    wchar_t ch = text[i];
    if (ch == L'\r' && i + 1 < text.size() && text[i + 1] == L'\n')
      continue;
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    if (ch == L'\n' || ch == L'\r') {
      input.ki.wVk = VK_RETURN;
      input.ki.wScan = static_cast<WORD>(MapVirtualKeyW(VK_RETURN, MAPVK_VK_TO_VSC));
      inputs.push_back(input);
      input.ki.dwFlags = KEYEVENTF_KEYUP;
      inputs.push_back(input);
    } else {
      input.ki.wScan = static_cast<WORD>(ch);
      input.ki.dwFlags = KEYEVENTF_UNICODE;
      inputs.push_back(input);
      input.ki.dwFlags |= KEYEVENTF_KEYUP;
      inputs.push_back(input);
    }
  }
  if (!stillFocused())
    return VoiceCommitResult::NotSent;
  const VoiceInputResult result = send(inputs);
  const bool sameFocus = stillFocused();
  if (!result.queued)
    return VoiceCommitResult::NotSent;
  if (result.queued != inputs.size() || !result.focusGuardAccepted || !sameFocus)
    return VoiceCommitResult::Uncertain;
  return VoiceCommitResult::Sent;
}

template <typename StillFocused, typename Send>
VoiceCommitResult commitVoiceKey(WORD vk, size_t repeat, StillFocused stillFocused, Send send) {
  if (!vk || repeat == 0 || repeat > 256 || !stillFocused())
    return VoiceCommitResult::NotSent;
  std::vector<INPUT> inputs;
  inputs.reserve(repeat * 2);
  for (size_t i = 0; i < repeat; ++i) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    input.ki.wVk = vk;
    inputs.push_back(input);
    input.ki.dwFlags = KEYEVENTF_KEYUP;
    inputs.push_back(input);
  }
  if (!stillFocused())
    return VoiceCommitResult::NotSent;
  const VoiceInputResult result = send(inputs);
  const bool sameFocus = stillFocused();
  if (!result.queued)
    return VoiceCommitResult::NotSent;
  if (result.queued != inputs.size() || !result.focusGuardAccepted || !sameFocus)
    return VoiceCommitResult::Uncertain;
  return VoiceCommitResult::Sent;
}

} // namespace voice
