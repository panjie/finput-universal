#pragma once
#include "settings.hpp"
#include "unicode.hpp"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <fcitx-utils/event.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>
#include <fcitx/surroundingtext.h>
#include <filesystem>
#include <memory>
#include <signal.h>
#include <spawn.h>
#include <sstream>
#include <string>
#include <string_view>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>
#include <unordered_map>
#include <vector>

extern char **environ;

namespace finput {

namespace voice_detail {

struct ToggleShortcut {
  fcitx::KeySym sym = FcitxKey_None;
  bool ctrl = false;
  bool alt = false;
  bool shift = false;
};

inline fcitx::KeySym parseHoldKeySym(std::string_view name) {
  if (name == "Right Alt") return FcitxKey_Alt_R;
  if (name == "Left Alt") return FcitxKey_Alt_L;
  if (name == "Right Ctrl") return FcitxKey_Control_R;
  if (name == "Left Ctrl") return FcitxKey_Control_L;
  if (name == "Scroll Lock") return FcitxKey_Scroll_Lock;
  if (name == "Pause") return FcitxKey_Pause;
  if (name == "Insert") return FcitxKey_Insert;
  if (name.size() == 2 && name[0] == 'F' && name[1] >= '1' && name[1] <= '9')
    return static_cast<fcitx::KeySym>(FcitxKey_F1 + (name[1] - '1'));
  if (name.size() == 3 && name[0] == 'F' && name[1] == '1' && name[2] >= '0' && name[2] <= '2')
    return static_cast<fcitx::KeySym>(FcitxKey_F10 + (name[2] - '0'));
  return FcitxKey_None;
}

inline ToggleShortcut parseToggleShortcut(std::string_view name) {
  if (name.empty() || name == "None")
    return {};
  bool ctrl = false, alt = false, shift = false;
  std::string_view rest = name;
  for (;;) {
    if (rest.starts_with("Ctrl+")) {
      ctrl = true;
      rest.remove_prefix(5);
    } else if (rest.starts_with("Control+")) {
      ctrl = true;
      rest.remove_prefix(8);
    } else if (rest.starts_with("Alt+")) {
      alt = true;
      rest.remove_prefix(4);
    } else if (rest.starts_with("Shift+")) {
      shift = true;
      rest.remove_prefix(6);
    } else {
      break;
    }
  }
  fcitx::KeySym sym = FcitxKey_None;
  if (rest.size() == 2 && rest[0] == 'F' && rest[1] >= '1' && rest[1] <= '9') {
    sym = static_cast<fcitx::KeySym>(FcitxKey_F1 + (rest[1] - '1'));
  } else if (rest.size() == 3 && rest[0] == 'F' && rest[1] == '1' && rest[2] >= '0' &&
             rest[2] <= '2') {
    sym = static_cast<fcitx::KeySym>(FcitxKey_F10 + (rest[2] - '0'));
  } else if (ctrl || alt) {
    if (rest == "Space") sym = FcitxKey_space;
    else if (rest.size() == 1 && rest[0] >= 'A' && rest[0] <= 'Z')
      sym = static_cast<fcitx::KeySym>(FcitxKey_a + (rest[0] - 'A'));
    else if (rest.size() == 1 && rest[0] >= 'a' && rest[0] <= 'z')
      sym = static_cast<fcitx::KeySym>(FcitxKey_a + (rest[0] - 'a'));
    else if (rest.size() == 1 && rest[0] >= '0' && rest[0] <= '9')
      sym = static_cast<fcitx::KeySym>(FcitxKey_0 + (rest[0] - '0'));
  }
  if (sym == FcitxKey_None || (!ctrl && !alt && shift))
    return {};
  return {sym, ctrl, alt, shift};
}

inline std::string jsonEscape(std::string_view s) {
  std::string out;
  out.reserve(s.size() + 8);
  for (unsigned char c : s) {
    switch (c) {
    case '"': out += "\\\""; break;
    case '\\': out += "\\\\"; break;
    case '\n': out += "\\n"; break;
    case '\r': out += "\\r"; break;
    case '\t': out += "\\t"; break;
    default:
      if (c < 0x20) {
        char buf[8];
        std::snprintf(buf, sizeof buf, "\\u%04x", c);
        out += buf;
      } else {
        out.push_back(static_cast<char>(c));
      }
      break;
    }
  }
  return out;
}

struct JsonMsg {
  std::unordered_map<std::string, std::string> strings;
  std::unordered_map<std::string, uint64_t> uints;

  std::string str(const std::string &k) const {
    auto it = strings.find(k);
    return it != strings.end() ? it->second : std::string{};
  }
  uint64_t num(const std::string &k) const {
    auto it = uints.find(k);
    return it != uints.end() ? it->second : 0;
  }
};

inline bool parseJsonMsg(std::string_view s, JsonMsg &out) {
  size_t i = 0;
  auto skipWs = [&] {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n'))
      ++i;
  };
  auto parseStr = [&](std::string &res) -> bool {
    skipWs();
    if (i >= s.size() || s[i] != '"') return false;
    ++i;
    res.clear();
    while (i < s.size()) {
      char c = s[i++];
      if (c == '"') return true;
      if (c == '\\' && i < s.size()) {
        char e = s[i++];
        switch (e) {
        case '"': res.push_back('"'); break;
        case '\\': res.push_back('\\'); break;
        case '/': res.push_back('/'); break;
        case 'n': res.push_back('\n'); break;
        case 'r': res.push_back('\r'); break;
        case 't': res.push_back('\t'); break;
        case 'b': res.push_back('\b'); break;
        case 'f': res.push_back('\f'); break;
        case 'u':
          if (i + 4 <= s.size()) {
            uint32_t cp = 0;
            for (int k = 0; k < 4; ++k) {
              char h = s[i++];
              cp <<= 4;
              if (h >= '0' && h <= '9') cp |= uint32_t(h - '0');
              else if (h >= 'a' && h <= 'f') cp |= uint32_t(h - 'a' + 10);
              else if (h >= 'A' && h <= 'F') cp |= uint32_t(h - 'A' + 10);
            }
            res += fcitx::utf8::UCS4ToUTF8(cp);
          }
          break;
        default: res.push_back(e); break;
        }
      } else {
        res.push_back(c);
      }
    }
    return false;
  };
  skipWs();
  if (i >= s.size() || s[i++] != '{') return false;
  skipWs();
  if (i < s.size() && s[i] == '}') return true;
  while (i < s.size()) {
    std::string k;
    if (!parseStr(k)) return false;
    skipWs();
    if (i >= s.size() || s[i++] != ':') return false;
    skipWs();
    if (i >= s.size()) return false;
    if (s[i] == '"') {
      std::string v;
      if (!parseStr(v)) return false;
      out.strings[k] = std::move(v);
    } else if (std::isdigit(static_cast<unsigned char>(s[i]))) {
      uint64_t val = 0;
      while (i < s.size() && std::isdigit(static_cast<unsigned char>(s[i])))
        val = val * 10 + uint64_t(s[i++] - '0');
      out.uints[k] = val;
    } else {
      while (i < s.size() && s[i] != ',' && s[i] != '}') ++i;
    }
    skipWs();
    if (i >= s.size()) return false;
    if (s[i] == '}') return true;
    if (s[i++] != ',') return false;
  }
  return false;
}

inline bool isJapaneseLocale() {
  for (const char *var : {"LC_ALL", "LC_MESSAGES", "LANG"}) {
    if (const char *val = std::getenv(var); val && *val)
      return std::string_view(val).starts_with("ja");
  }
  return false;
}

inline bool isJapaneseUi(const Settings &s) {
  if (s.uiLanguage == "ja") return true;
  if (s.uiLanguage == "zh") return false;
  return isJapaneseLocale();
}

} // namespace voice_detail

class VoiceSession {
  static constexpr uint64_t kHoldArmDelayUs = 150000; // 150 ms matching Windows

  enum class State { Idle, HoldPending, RecordingHold, RecordingToggle, Finishing };

  fcitx::Instance &owner;
  State state = State::Idle;
  fcitx::ICUUID target{};
  fcitx::KeySym holdGestureSym = FcitxKey_None;
  fcitx::KeySym consumedHoldSym = FcitxKey_None;
  uint64_t consumedHoldAtUs = 0;
  uint64_t sessionSeq = 0;
  bool hasInlineDraft = false;
  bool lastJapaneseUi = false;
  std::vector<std::string> committedSegments;

  // Pending session parameters for HoldPending -> RecordingHold
  Settings pendingSettings;
  std::string pendingActiveLang = "zh";

  pid_t daemonPid = -1;
  int daemonFd = -1;
  std::string daemonReadBuf;
  std::chrono::steady_clock::time_point retryAt{};
  std::unique_ptr<fcitx::EventSourceIO> daemonIo;
  std::unique_ptr<fcitx::EventSourceTime> holdArmTimer;
  std::unique_ptr<fcitx::EventSourceTime> watchdogTimer;
  std::string lastSyncedConfig;

  static std::string resolveDaemonPath() {
    if (const char *env = std::getenv("FINPUT_ASR"); env && *env)
      return env;
    if (const char *v = std::getenv("FINPUT_VOICE"); v && *v) {
      auto sibling = std::filesystem::path(v).parent_path() / "finput-asr";
      if (::access(sibling.c_str(), X_OK) == 0)
        return sibling.string();
    }
#ifdef FINPUT_ASR_PATH
    return FINPUT_ASR_PATH;
#else
    return "/usr/bin/finput-asr";
#endif
  }

  static void clearClientPreedit(fcitx::InputContext *ic) {
    if (!ic)
      return;
    ic->inputPanel().setClientPreedit(fcitx::Text());
    ic->updatePreedit();
  }

  static void showFallbackStatus(fcitx::InputContext *ic, const std::string &msg) {
    if (!ic)
      return;
    if (std::getenv("WAYLAND_DISPLAY") || std::getenv("DISPLAY"))
      return;
    ic->inputPanel().setAuxUp(fcitx::Text(msg));
    ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
  }

  void closeDaemon() {
    daemonIo.reset();
    if (daemonFd >= 0) {
      ::close(daemonFd);
      daemonFd = -1;
    }
    daemonReadBuf.clear();
    if (daemonPid > 0) {
      int st = 0;
      pid_t r = ::waitpid(daemonPid, &st, WNOHANG);
      if (r == 0) {
        ::kill(daemonPid, SIGTERM);
        ::waitpid(daemonPid, &st, WNOHANG);
      }
      daemonPid = -1;
    }
    lastSyncedConfig.clear();
  }

  bool ensureDaemon() {
    if (daemonPid > 0) {
      int st = 0;
      pid_t r = ::waitpid(daemonPid, &st, WNOHANG);
      if (r == daemonPid || (r < 0 && errno == ECHILD)) {
        daemonPid = -1;
        closeDaemon();
      }
    }
    if (daemonFd >= 0)
      return true;
    auto now = std::chrono::steady_clock::now();
    if (now < retryAt)
      return false;

    const std::string bin = resolveDaemonPath();
    if (bin.empty() || ::access(bin.c_str(), X_OK) != 0) {
      retryAt = now + std::chrono::seconds(2);
      return false;
    }

    int pair[2]{-1, -1};
    if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) != 0)
      return false;

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, pair[1], STDIN_FILENO);
    std::string binCopy = bin;
    char flag[] = "--daemon";
    char *argv[] = {binCopy.data(), flag, nullptr};
    pid_t pid = -1;
    int err = ::posix_spawn(&pid, bin.c_str(), &actions, nullptr, argv, environ);
    posix_spawn_file_actions_destroy(&actions);
    ::close(pair[1]);
    if (err != 0 || pid <= 0) {
      ::close(pair[0]);
      retryAt = now + std::chrono::seconds(2);
      return false;
    }
    ::fcntl(pair[0], F_SETFL, O_NONBLOCK);
    daemonPid = pid;
    daemonFd = pair[0];
    daemonIo = owner.eventLoop().addIOEvent(
        daemonFd, fcitx::IOEventFlag::In, [this](auto *, int, auto) {
          onDaemonReadable();
          return true;
        });
    return true;
  }

  bool sendDaemonJson(const std::string &json) {
    if (daemonFd < 0)
      return false;
    std::string line = json + "\n";
    size_t sent = 0;
    while (sent < line.size()) {
      ssize_t n = ::send(daemonFd, line.data() + sent, line.size() - sent,
                         MSG_NOSIGNAL | MSG_DONTWAIT);
      if (n < 0) {
        if (errno == EINTR)
          continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK)
          return false;
        handleDaemonDisconnect();
        return false;
      }
      sent += static_cast<size_t>(n);
    }
    return true;
  }

  void handleDaemonDisconnect() {
    auto *ic = owner.inputContextManager().findByUUID(target);
    if (hasInlineDraft) {
      clearClientPreedit(ic);
      hasInlineDraft = false;
    }
    holdArmTimer.reset();
    watchdogTimer.reset();
    state = State::Idle;
    holdGestureSym = FcitxKey_None;
    committedSegments.clear();
    closeDaemon();
    retryAt = std::chrono::steady_clock::now() + std::chrono::seconds(1);
  }

  void executeCommand(fcitx::InputContext *ic, const std::string &cmd) {
    if (!ic || !ic->hasFocus() ||
        ic->capabilityFlags().testAny(fcitx::CapabilityFlag::PasswordOrSensitive))
      return;
    if (hasInlineDraft) {
      clearClientPreedit(ic);
      hasInlineDraft = false;
    }
    if (cmd == "newline") {
      ic->forwardKey(fcitx::Key(FcitxKey_Return), false);
      ic->forwardKey(fcitx::Key(FcitxKey_Return), true);
      committedSegments.push_back("\n");
      return;
    }
    if (cmd == "undo_last" || cmd == "clear_session") {
      if (committedSegments.empty())
        return;
      const size_t keep = cmd == "undo_last" ? committedSegments.size() - 1 : 0;
      std::string suffix;
      for (size_t i = keep; i < committedSegments.size(); ++i)
        suffix += committedSegments[i];
      if (suffix.empty()) {
        committedSegments.resize(keep);
        return;
      }
      const size_t charCount = fcitx::utf8::lengthValidated(suffix);
      if (charCount == fcitx::utf8::INVALID_LENGTH || charCount == 0) {
        committedSegments.clear();
        return;
      }
      const auto &st = ic->surroundingText();
      if (ic->capabilityFlags().test(fcitx::CapabilityFlag::SurroundingText) && st.isValid()) {
        const auto &text = st.text();
        const unsigned cur = std::min(st.cursor(), st.anchor());
        const unsigned selEnd = std::max(st.cursor(), st.anchor());
        bool matched = false;
        if (cur == selEnd && cur >= charCount) {
          auto endIt = fcitx::utf8::nextNChar(text.begin(), cur);
          auto startIt = fcitx::utf8::nextNChar(text.begin(), cur - charCount);
          if (std::string_view(&*startIt, static_cast<size_t>(endIt - startIt)) == suffix) {
            ic->deleteSurroundingText(-static_cast<int>(charCount), static_cast<unsigned>(charCount));
            committedSegments.resize(keep);
            matched = true;
          }
        }
        if (!matched) {
          committedSegments.clear();
          const char *msg = lastJapaneseUi
                                ? "削除を完了できませんでした。入力内容を確認してください"
                                : "未能完成撤回，请检查已输入的文字";
          sendDaemonJson(std::string("{\"cmd\":\"notice\",\"text\":\"") +
                         voice_detail::jsonEscape(msg) + "\",\"duration_ms\":4000}");
        }
      } else if (charCount <= 200) {
        for (size_t i = 0; i < charCount; ++i) {
          ic->forwardKey(fcitx::Key(FcitxKey_BackSpace), false);
          ic->forwardKey(fcitx::Key(FcitxKey_BackSpace), true);
        }
        committedSegments.resize(keep);
      } else {
        committedSegments.clear();
      }
    }
  }

  void handleDaemonMessage(const std::string &line) {
    voice_detail::JsonMsg msg;
    if (!voice_detail::parseJsonMsg(line, msg))
      return;
    const std::string type = msg.str("type");
    const uint64_t seq = msg.num("seq");
    if (seq != sessionSeq || state == State::Idle || state == State::HoldPending)
      return;

    auto *ic = owner.inputContextManager().findByUUID(target);
    const bool usableIc =
        ic && ic->hasFocus() &&
        !ic->capabilityFlags().testAny(fcitx::CapabilityFlag::PasswordOrSensitive);

    if (type == "ready") {
      if (usableIc)
        showFallbackStatus(ic, "● 离线听写 · Esc 取消");
      return;
    }
    if (type == "draft") {
      if (state == State::RecordingHold || state == State::RecordingToggle) {
        const std::string text = msg.str("text");
        if (usableIc && !text.empty() && fcitx::utf8::validate(text) &&
            ic->capabilityFlags().test(fcitx::CapabilityFlag::Preedit)) {
          fcitx::Text preedit(text, fcitx::TextFormatFlag::Underline);
          preedit.setCursor(static_cast<int>(text.size()));
          ic->inputPanel().setClientPreedit(preedit);
          ic->updatePreedit();
          hasInlineDraft = true;
        }
      }
      return;
    }
    if (type == "commit") {
      if (hasInlineDraft) {
        clearClientPreedit(ic);
        hasInlineDraft = false;
      }
      const std::string text = msg.str("text");
      if (usableIc && !text.empty() && fcitx::utf8::validate(text)) {
        ic->commitString(text);
        committedSegments.push_back(text);
      }
      return;
    }
    if (type == "command") {
      executeCommand(ic, msg.str("cmd"));
      return;
    }
    if (type == "done") {
      if (hasInlineDraft) {
        clearClientPreedit(ic);
        hasInlineDraft = false;
      }
      const std::string text = msg.str("text");
      if (usableIc && !text.empty() && fcitx::utf8::validate(text)) {
        ic->commitString(text);
        committedSegments.push_back(text);
      }
      showFallbackStatus(ic, "");
      watchdogTimer.reset();
      state = State::Idle;
      holdGestureSym = FcitxKey_None;
      return;
    }
    if (type == "error") {
      if (hasInlineDraft) {
        clearClientPreedit(ic);
        hasInlineDraft = false;
      }
      const std::string errText = msg.str("message");
      if (usableIc)
        showFallbackStatus(ic, errText.empty() ? "离线语音识别失败" : errText);
      watchdogTimer.reset();
      state = State::Idle;
      holdGestureSym = FcitxKey_None;
    }
  }

  void onDaemonReadable() {
    char buf[16384];
    for (;;) {
      ssize_t n = ::recv(daemonFd, buf, sizeof buf, MSG_DONTWAIT);
      if (n > 0) {
        daemonReadBuf.append(buf, static_cast<size_t>(n));
        size_t nl = 0;
        while ((nl = daemonReadBuf.find('\n')) != std::string::npos) {
          std::string line = daemonReadBuf.substr(0, nl);
          daemonReadBuf.erase(0, nl + 1);
          if (!line.empty() && line.back() == '\r')
            line.pop_back();
          if (!line.empty())
            handleDaemonMessage(line);
        }
      } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
        break;
      } else if (n < 0 && errno == EINTR) {
        continue;
      } else {
        handleDaemonDisconnect();
        break;
      }
    }
  }

  void beginDaemonSession(fcitx::InputContext *ic, const Settings &s,
                          const std::string &activeLang, bool toggleMode) {
    if (!ic || !ic->hasFocus() ||
        ic->capabilityFlags().testAny(fcitx::CapabilityFlag::PasswordOrSensitive)) {
      state = State::Idle;
      holdGestureSym = FcitxKey_None;
      return;
    }
    if (!ensureDaemon()) {
      state = State::Idle;
      holdGestureSym = FcitxKey_None;
      showFallbackStatus(ic, "未安装 finput-asr");
      return;
    }

    ++sessionSeq;
    if (sessionSeq == 0)
      ++sessionSeq;
    target = ic->uuid();
    state = toggleMode ? State::RecordingToggle : State::RecordingHold;
    hasInlineDraft = false;
    committedSegments.clear();
    lastJapaneseUi = voice_detail::isJapaneseUi(s);

    const std::string resolvedLang =
        s.voiceLanguage == "follow" ? (activeLang == "ja" ? "ja" : "zh") : s.voiceLanguage;
    const bool inlinePreedit = ic->capabilityFlags().test(fcitx::CapabilityFlag::Preedit);

    std::ostringstream oss;
    oss << "{\"cmd\":\"start\",\"seq\":" << sessionSeq
        << ",\"mode\":\"" << (toggleMode ? "toggle" : "hold") << "\""
        << ",\"lang\":\"" << voice_detail::jsonEscape(resolvedLang) << "\""
        << ",\"overlay_lang\":\"" << voice_detail::jsonEscape(s.voiceLanguage) << "\""
        << ",\"active_ja\":" << (activeLang == "ja" ? "true" : "false")
        << ",\"output_mode\":\"" << voice_detail::jsonEscape(s.voiceOutputMode) << "\""
        << ",\"post_process\":" << (s.voicePostProcess ? "true" : "false")
        << ",\"commands\":" << (s.voiceCommands ? "true" : "false")
        << ",\"show_preview\":" << (s.voiceShowPreview ? "true" : "false")
        << ",\"sound_cue\":" << (s.voiceSoundCue ? "true" : "false")
        << ",\"idle_minutes\":" << s.voiceIdleUnloadMinutes
        << ",\"position\":\"" << voice_detail::jsonEscape(s.voiceOverlayPosition) << "\""
        << ",\"ja_ui\":" << (lastJapaneseUi ? "true" : "false")
        << ",\"inline_preedit\":" << (inlinePreedit ? "true" : "false") << "}";

    if (!sendDaemonJson(oss.str())) {
      state = State::Idle;
      holdGestureSym = FcitxKey_None;
      return;
    }

    showFallbackStatus(ic, "● 离线听写 · Esc 取消");

    // Safety watchdog (245s) in case a recording is abandoned without focusOut.
    watchdogTimer = owner.eventLoop().addTimeEvent(
        CLOCK_MONOTONIC, fcitx::now(CLOCK_MONOTONIC) + 245000000ULL, 100000,
        [this, expected = sessionSeq](auto *, uint64_t) {
          if (sessionSeq == expected && state != State::Idle) {
            if (auto *cur = owner.inputContextManager().findByUUID(target))
              cancel(cur);
            else
              cancelInternal();
          }
          return false;
        });
  }

  void stopDaemonSession(fcitx::InputContext *ic) {
    if (state != State::RecordingHold && state != State::RecordingToggle)
      return;
    state = State::Finishing;
    holdGestureSym = FcitxKey_None;
    sendDaemonJson("{\"cmd\":\"stop\",\"seq\":" + std::to_string(sessionSeq) + "}");
    showFallbackStatus(ic, "正在离线识别…");
  }

  void cancelInternal() {
    holdArmTimer.reset();
    watchdogTimer.reset();
    if (state == State::RecordingHold || state == State::RecordingToggle ||
        state == State::Finishing) {
      sendDaemonJson("{\"cmd\":\"cancel\",\"seq\":" + std::to_string(sessionSeq) + "}");
    }
    state = State::Idle;
    holdGestureSym = FcitxKey_None;
    hasInlineDraft = false;
    committedSegments.clear();
  }

public:
  explicit VoiceSession(fcitx::Instance &instance) : owner(instance) {}
  ~VoiceSession() {
    holdArmTimer.reset();
    watchdogTimer.reset();
    closeDaemon();
  }

  void syncConfig(const Settings &s) {
    if (daemonFd < 0)
      return;
    const bool jaUi = voice_detail::isJapaneseUi(s);
    std::ostringstream oss;
    oss << "{\"cmd\":\"config\",\"enabled\":" << (s.voiceEnabled ? "true" : "false")
        << ",\"idle_minutes\":" << s.voiceIdleUnloadMinutes
        << ",\"position\":\"" << voice_detail::jsonEscape(s.voiceOverlayPosition) << "\""
        << ",\"overlay_lang\":\"" << voice_detail::jsonEscape(s.voiceLanguage) << "\""
        << ",\"ja_ui\":" << (jaUi ? "true" : "false") << "}";
    const std::string payload = oss.str();
    if (payload == lastSyncedConfig)
      return;
    lastSyncedConfig = payload;
    sendDaemonJson(payload);
    if (!s.voiceEnabled && state != State::Idle) {
      if (auto *ic = owner.inputContextManager().findByUUID(target))
        cancel(ic);
      else
        cancelInternal();
    }
  }

  void cancel(fcitx::InputContext *ic) {
    if (state == State::Idle)
      return;
    if (ic && ic->uuid() != target)
      return;
    if (hasInlineDraft)
      clearClientPreedit(ic);
    showFallbackStatus(ic, "");
    cancelInternal();
  }

  bool handle(fcitx::KeyEvent &event, const Settings &s, bool composing, const char *language) {
    using namespace fcitx;
    auto *ic = event.inputContext();
    if (!s.voiceEnabled || composing) {
      cancel(ic);
      return false;
    }

    const KeySym sym = event.rawKey().sym();
    const bool isRelease = event.isRelease();
    const bool isRepeat = event.rawKey().states().test(KeyState::Repeat);
    const uint64_t nowUs = fcitx::now(CLOCK_MONOTONIC);

    // Consume trailing repeats / key-up of a hold gesture canceled via Esc.
    if (consumedHoldSym != FcitxKey_None && sym == consumedHoldSym) {
      if (isRelease) {
        consumedHoldSym = FcitxKey_None;
        consumedHoldAtUs = 0;
        return true;
      }
      if (nowUs - consumedHoldAtUs < 1500000ULL) {
        consumedHoldAtUs = nowUs;
        return true;
      }
      consumedHoldSym = FcitxKey_None;
      consumedHoldAtUs = 0;
    }

    const KeySym activeHoldSym =
        (state == State::HoldPending || state == State::RecordingHold)
            ? holdGestureSym
            : voice_detail::parseHoldKeySym(s.voiceHoldKey);
    const bool isHoldKey = activeHoldSym != FcitxKey_None && sym == activeHoldSym;

    const auto toggleSpec = voice_detail::parseToggleShortcut(s.voiceToggleKey);
    KeyStates toggleMods;
    if (toggleSpec.ctrl) toggleMods |= KeyState::Ctrl;
    if (toggleSpec.alt) toggleMods |= KeyState::Alt;
    if (toggleSpec.shift) toggleMods |= KeyState::Shift;
    const bool isToggleKey =
        toggleSpec.sym != FcitxKey_None && event.key().check(toggleSpec.sym, toggleMods);

    if (state != State::Idle && ic->uuid() != target)
      return false;

    if (state == State::HoldPending) {
      if (isHoldKey) {
        if (!isRelease)
          return true; // Swallow auto-repeat while waiting 150 ms arm timer.
        holdArmTimer.reset();
        state = State::Idle;
        holdGestureSym = FcitxKey_None;
        return true; // Short tap < 150 ms: quietly canceled.
      }
      if (isRelease)
        return false; // Ignore key-up rollover from previously typed key.
      // Another key pressed during HoldPending -> abort hold and replay modifier chord.
      holdArmTimer.reset();
      const KeySym replay = holdGestureSym;
      state = State::Idle;
      holdGestureSym = FcitxKey_None;
      if (replay != FcitxKey_None && Key(replay).isModifier())
        ic->forwardKey(Key(replay), false);
      return false;
    }

    if (state == State::RecordingHold) {
      if (isHoldKey) {
        if (!isRelease)
          return true;
        stopDaemonSession(ic);
        return true;
      }
      if (!isRelease && sym == FcitxKey_Escape) {
        consumedHoldSym = holdGestureSym;
        consumedHoldAtUs = nowUs;
        cancel(ic);
        return true;
      }
      return false;
    }

    if (state == State::RecordingToggle) {
      if (!isRelease && sym == FcitxKey_Escape) {
        cancel(ic);
        return true;
      }
      if (!isRelease && !isRepeat && isToggleKey) {
        stopDaemonSession(ic);
        return true;
      }
      return false;
    }

    if (state == State::Finishing) {
      if (!isRelease && sym == FcitxKey_Escape) {
        cancel(ic);
        return true;
      }
      return false;
    }

    // State::Idle
    if (isRelease)
      return false;

    if (isToggleKey && !isRepeat) {
      beginDaemonSession(ic, s, language ? language : "zh", true);
      return true;
    }

    if (isHoldKey && !isRepeat) {
      const KeyStates st = event.rawKey().states();
      const bool hasSuper = st.test(KeyState::Super);
      const bool hasShift = st.test(KeyState::Shift);
      const bool hasCtrl =
          st.test(KeyState::Ctrl) && sym != FcitxKey_Control_L && sym != FcitxKey_Control_R;
      const bool hasAlt = st.test(KeyState::Alt) && sym != FcitxKey_Alt_L && sym != FcitxKey_Alt_R;
      if (!hasSuper && !hasShift && !hasCtrl && !hasAlt) {
        state = State::HoldPending;
        holdGestureSym = sym;
        target = ic->uuid();
        pendingSettings = s;
        pendingActiveLang = language ? language : "zh";
        holdArmTimer = owner.eventLoop().addTimeEvent(
            CLOCK_MONOTONIC, nowUs + kHoldArmDelayUs, 5000,
            [this](auto *, uint64_t) {
              if (state != State::HoldPending)
                return false;
              auto *cur = owner.inputContextManager().findByUUID(target);
              beginDaemonSession(cur, pendingSettings, pendingActiveLang, false);
              return false;
            });
        return true;
      }
    }

    return false;
  }
};

} // namespace finput
