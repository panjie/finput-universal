#pragma once
#include <windows.h>

enum class CapsKey { Pass, Swallow, Tap, LongHold };

// Pure state machine for Caps Lock single-tap switching, long-hold immersive
// editing, and Shift + Caps Lock fullwidth typing, plus TSF lock-state
// restoration when running without LL hook.
class CapsLockGesture {
public:
  static constexpr WORD switchScan = 0x3a; // Caps Lock, paired with VK_F13.
  static constexpr ULONG_PTR restoreMarker = 0x46434150; // FCAP
  static constexpr ULONGLONG longHoldThresholdMs = 1000;
  static constexpr ULONGLONG longHoldRepeatTimeoutMs = 1500;
  bool held = false, wideHeld = false, wideAwaitingUp = false;
  bool longHoldArmed = false, longHoldConsumed = false;
  ULONGLONG holdStartMs = 0, longHoldEventMs = 0, wideAwaitingEventMs = 0;
  bool restoreNeeded = false, injectRestore = true;
  static inline thread_local bool restorePending = false;
  static inline thread_local DWORD restoreAt = 0;

  void resetFocusState() {
    held = wideHeld = wideAwaitingUp = false;
    longHoldArmed = longHoldConsumed = false;
    holdStartMs = longHoldEventMs = wideAwaitingEventMs = 0;
    restoreNeeded = false;
  }

  void resetExceptLongHold() {
    held = wideHeld = wideAwaitingUp = false;
    longHoldArmed = false;
    holdStartMs = wideAwaitingEventMs = 0;
    restoreNeeded = false;
  }

  void beginConsumedLongHold(ULONGLONG nowMs = 0) {
    held = wideHeld = wideAwaitingUp = false;
    longHoldArmed = false;
    holdStartMs = wideAwaitingEventMs = 0;
    longHoldConsumed = true;
    longHoldEventMs = nowMs;
  }

  bool longHoldActive(ULONGLONG nowMs = 0) const {
    if (!longHoldConsumed)
      return false;
    if (nowMs && longHoldEventMs && nowMs >= longHoldEventMs &&
        nowMs - longHoldEventMs > longHoldRepeatTimeoutMs)
      return false;
    return true;
  }

  bool wideAwaitingActive(ULONGLONG nowMs = 0) const {
    if (!wideAwaitingUp)
      return false;
    if (nowMs && wideAwaitingEventMs && nowMs >= wideAwaitingEventMs &&
        nowMs - wideAwaitingEventMs > longHoldRepeatTimeoutMs)
      return false;
    return true;
  }

  void cancelLongHold() { longHoldArmed = false; }

  bool onLongHoldTimer(ULONGLONG nowMs = 0) {
    if (!held || !longHoldArmed || wideHeld)
      return false;
    if (holdStartMs && nowMs && nowMs >= holdStartMs &&
        nowMs - holdStartMs < longHoldThresholdMs)
      return false;
    held = false;
    longHoldArmed = false;
    holdStartMs = 0;
    longHoldConsumed = true;
    longHoldEventMs = nowMs;
    return true;
  }

  static bool restoreRecent() {
    if (restorePending && GetTickCount() - restoreAt <= 1000)
      return true;
    restorePending = false;
    return false;
  }

  void restore() {
    restoreNeeded = false;
    if (restorePending || !injectRestore)
      return;
    INPUT keys[2]{};
    for (auto &key : keys) {
      key.type = INPUT_KEYBOARD;
      key.ki.wVk = VK_CAPITAL;
      key.ki.wScan = switchScan;
      key.ki.dwExtraInfo = restoreMarker;
    }
    keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
    // Set the marker before injecting: SendInput can run the hook synchronously.
    restorePending = true;
    restoreAt = GetTickCount();
    if (SendInput(2, keys, sizeof(INPUT)) != 2)
      restorePending = false;
  }

  // tapEnabled is false when another switch key is configured: Caps Lock then
  // belongs to the system, including the Shift + Caps Lock fullwidth chord.
  CapsKey onKey(bool caps, bool up, bool repeat, bool shift, bool other,
                bool accepts, bool english, bool tapEnabled,
                bool longHoldEnabled = false, ULONGLONG nowMs = 0) {
    if (!tapEnabled) {
      // A setting change mid-gesture must not leave a swallowed key behind.
      held = wideHeld = wideAwaitingUp = false;
      longHoldArmed = longHoldConsumed = false;
      holdStartMs = longHoldEventMs = wideAwaitingEventMs = 0;
      return CapsKey::Pass;
    }
    if (caps) {
      if (longHoldConsumed) {
        if (up) {
          longHoldConsumed = false;
          longHoldEventMs = 0;
          return CapsKey::Swallow;
        }
        // In WH_KEYBOARD_LL, swallowing the initial Caps Lock down leaves
        // GetAsyncKeyState(VK_CAPITAL) clear, so hardware repeats arrive with
        // repeat == false. Keep swallowing until release (with a stale-state
        // timeout in case a key-up was dropped across UAC/desktop switches).
        if (repeat || longHoldActive(nowMs)) {
          if (nowMs)
            longHoldEventMs = nowMs;
          return CapsKey::Swallow;
        }
        longHoldConsumed = false;
        longHoldEventMs = 0;
      }
      if (wideAwaitingUp) {
        if (up) {
          wideAwaitingUp = false;
          wideAwaitingEventMs = 0;
          return CapsKey::Swallow;
        }
        // Like longHoldConsumed, hardware repeats while Caps Lock stays held
        // after releasing Shift arrive with repeat == false under WH_KEYBOARD_LL.
        if (repeat || wideAwaitingActive(nowMs)) {
          if (nowMs)
            wideAwaitingEventMs = nowMs;
          return CapsKey::Swallow;
        }
        wideAwaitingUp = false;
        wideAwaitingEventMs = 0;
      }
      if (wideHeld) {
        wideHeld = !up;
        return CapsKey::Swallow;
      }
      if (held) {
        if (up) {
          held = false;
          longHoldArmed = false;
          holdStartMs = 0;
          return CapsKey::Tap;
        }
        if (longHoldArmed && nowMs >= holdStartMs &&
            nowMs - holdStartMs >= longHoldThresholdMs) {
          held = false;
          longHoldArmed = false;
          holdStartMs = 0;
          longHoldConsumed = true;
          longHoldEventMs = nowMs;
          return CapsKey::LongHold;
        }
        return CapsKey::Swallow;
      }
      if (up || repeat || other || !accepts)
        return CapsKey::Pass;
      if (shift && !english) {
        wideHeld = true;
        longHoldArmed = false;
        holdStartMs = 0;
      } else if (shift) {
        return CapsKey::Pass;
      } else {
        held = true;
        longHoldArmed = longHoldEnabled;
        holdStartMs = nowMs;
      }
      return CapsKey::Swallow;
    }
    // Caps Lock went down first: Shift turns the pending tap into the chord.
    if (held && !up && !other && accepts && !english) {
      held = false;
      longHoldArmed = false;
      holdStartMs = 0;
      wideHeld = true;
    }
    // The Japanese layout releases Shift + Caps Lock without any key event,
    // so letting go of Shift ends the chord as well.
    if (up && wideHeld) {
      wideHeld = false;
      wideAwaitingUp = true;
      wideAwaitingEventMs = nowMs;
    }
    return CapsKey::Pass;
  }

  // Finish swallowed-key transitions if foreground focus left mid-gesture.
  // While longHoldConsumed or wideAwaitingUp is active (e.g. launching the
  // immersive editor while the user is still holding Caps Lock), swallow both
  // auto-repeats and release so Windows never toggles Caps Lock on during the
  // focus handoff.
  bool onFocusLostKey(bool caps, bool up, ULONGLONG nowMs = 0) {
    if (caps && longHoldActive(nowMs)) {
      if (up) {
        longHoldConsumed = false;
        longHoldEventMs = 0;
      } else if (nowMs) {
        longHoldEventMs = nowMs;
      }
      return true;
    }
    if (caps && wideAwaitingActive(nowMs)) {
      if (up) {
        wideAwaitingUp = false;
        wideAwaitingEventMs = 0;
      } else if (nowMs) {
        wideAwaitingEventMs = nowMs;
      }
      return true;
    }
    if (!up)
      return false;
    return onFocusLostKeyUp(caps);
  }

  bool onFocusLostKeyUp(bool caps) {
    if (!held && !wideHeld && !wideAwaitingUp && !longHoldConsumed)
      return false;
    if (caps) {
      held = wideHeld = wideAwaitingUp = false;
      longHoldArmed = longHoldConsumed = false;
      holdStartMs = longHoldEventMs = wideAwaitingEventMs = 0;
      return true;
    }
    if (wideHeld) {
      wideHeld = false;
      wideAwaitingUp = true;
      wideAwaitingEventMs = 0;
    }
    return false;
  }

  static bool isCapsLockKey(const KBDLLHOOKSTRUCT &key) {
    return key.vkCode == VK_CAPITAL ||
           (key.vkCode != VK_F13 && key.scanCode == switchScan &&
            !(key.flags & LLKHF_EXTENDED));
  }

  static bool isShiftKey(DWORD vk) {
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT;
  }
};

enum class AltShiftAction { Pass, Trigger };

// Pure state machine for clean Alt + Shift language switching.
// Triggers only on release when Alt and Shift were pressed together (in either
// order) with no Ctrl/Win and no intervening non-Alt/non-Shift key press.
class AltShiftGesture {
public:
  static constexpr WORD switchScan = 0x38; // Left Alt, paired with VK_F13 fallback.
  static constexpr WORD maskVk = 0xE8; // Unassigned VK to disarm OS Alt+Shift and Alt menu.
  static constexpr ULONG_PTR maskMarker = 0x46414C54; // FALT

  bool armed = false;
  bool dirty = false;
  bool injectMask = true;

  void reset() { armed = dirty = false; }

  static bool isAltKey(DWORD vk) {
    return vk == VK_MENU || vk == VK_LMENU || vk == VK_RMENU;
  }

  static bool isShiftKey(DWORD vk) {
    return vk == VK_SHIFT || vk == VK_LSHIFT || vk == VK_RSHIFT;
  }

  // Inject an unassigned key down/up while Alt and Shift are still held in OS
  // state, then re-inject the swallowed modifier key-up. This cancels Windows'
  // built-in Left Alt+Shift language switch and window menu-bar activation
  // without breaking Alt+Shift+<key> shortcuts or leaving modifiers stuck.
  bool injectMaskAndRelease(const KBDLLHOOKSTRUCT &key) const {
    if (!injectMask)
      return false;
    INPUT keys[3]{};
    keys[0].type = INPUT_KEYBOARD;
    keys[0].ki.wVk = maskVk;
    keys[0].ki.dwExtraInfo = maskMarker;
    keys[1].type = INPUT_KEYBOARD;
    keys[1].ki.wVk = maskVk;
    keys[1].ki.dwFlags = KEYEVENTF_KEYUP;
    keys[1].ki.dwExtraInfo = maskMarker;
    keys[2].type = INPUT_KEYBOARD;
    keys[2].ki.wVk = static_cast<WORD>(key.vkCode);
    keys[2].ki.wScan = static_cast<WORD>(key.scanCode);
    keys[2].ki.dwFlags = KEYEVENTF_KEYUP |
                         ((key.flags & LLKHF_EXTENDED) ? KEYEVENTF_EXTENDEDKEY : 0);
    keys[2].ki.dwExtraInfo = maskMarker;
    return SendInput(3, keys, sizeof(INPUT)) == 3;
  }

  AltShiftAction onKey(bool isAlt, bool isShift, bool up,
                       bool altAfter, bool shiftAfter, bool otherMod,
                       bool accepts, bool enabled) {
    if (!enabled) {
      reset();
      return AltShiftAction::Pass;
    }
    if (!isAlt && !isShift) {
      if (!up && (altAfter || shiftAfter || armed)) {
        armed = false;
        dirty = true;
      }
      if (!altAfter && !shiftAfter)
        dirty = false;
      return AltShiftAction::Pass;
    }
    if (!up) {
      if (otherMod) {
        armed = false;
        dirty = true;
        return AltShiftAction::Pass;
      }
      if (!dirty && altAfter && shiftAfter && accepts)
        armed = true;
      return AltShiftAction::Pass;
    }
    AltShiftAction result = AltShiftAction::Pass;
    if (armed && !dirty && !otherMod && (!altAfter || !shiftAfter)) {
      armed = false;
      result = AltShiftAction::Trigger;
    }
    if (!altAfter && !shiftAfter) {
      armed = false;
      dirty = false;
    }
    return result;
  }
};
