#pragma once
#include "settings.hpp"
#include <fcitx-utils/event.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

namespace finput {
class VoiceSession {
  fcitx::Instance &owner;
  fcitx::ICUUID target{};
  pid_t pid = -1;
  int fd = -1;
  fcitx::KeySym held = FcitxKey_None;
  bool recognizing = false;
  uint64_t deadline = 0;
  std::unique_ptr<fcitx::EventSourceTime> timer;

  static void status(fcitx::InputContext *ic, const std::string &message) {
    ic->inputPanel().setAuxUp(fcitx::Text(message));
    ic->updateUserInterface(fcitx::UserInterfaceComponent::InputPanel);
  }
  void disconnect() {
    if (fd >= 0)
      ::close(fd);
    fd = -1;
    held = FcitxKey_None;
    recognizing = false;
  }
  void poll() {
    using namespace fcitx;
    auto *ic = owner.inputContextManager().findByUUID(target);
    auto nowUs = fcitx::now(CLOCK_MONOTONIC);
    if (fd >= 0 &&
        (!ic || !ic->hasFocus() ||
         ic->capabilityFlags().testAny(CapabilityFlag::PasswordOrSensitive) ||
         nowUs > deadline)) {
      if (ic)
        status(ic, "");
      disconnect();
    }
    if (fd >= 0) {
      char buf[32768];
      auto n = recv(fd, buf, sizeof buf, MSG_DONTWAIT | MSG_TRUNC);
      if (n >= 0 || (errno != EAGAIN && errno != EINTR)) {
        std::string text;
        if (n > 1 && size_t(n) <= sizeof buf)
          text.assign(buf + 1, n - 1);
        bool valid = !text.empty() && text.find('\0') == std::string::npos &&
                     utf8::validate(text);
        disconnect();
        status(ic, "");
        if (valid && buf[0] == 'T')
          ic->commitString(text);
        else
          status(ic, valid && buf[0] == 'E' ? text : "离线语音识别失败");
      }
    }
    if (pid > 0) {
      auto result = waitpid(pid, nullptr, WNOHANG);
      if (result == pid || (result < 0 && errno == ECHILD))
        pid = -1;
    }
    if (pid > 0 || fd >= 0) {
      timer->setNextInterval(50000);
      timer->setOneShot();
    }
  }
  void start(fcitx::InputContext *ic, std::string lang, fcitx::KeySym hold) {
    if (pid > 0)
      return;
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0, pair)) {
      status(ic, "无法创建语音通道");
      return;
    }
    const char *path = getenv("FINPUT_VOICE");
    if (!path || !*path)
      path = FINPUT_VOICE_PATH;
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, pair[1], STDIN_FILENO);
    char *args[] = {const_cast<char *>(path), lang.data(), nullptr};
    int err = posix_spawn(&pid, path, &actions, nullptr, args, environ);
    posix_spawn_file_actions_destroy(&actions);
    close(pair[1]);
    if (err) {
      close(pair[0]);
      pid = -1;
      status(ic, "未安装 finput-voice");
      return;
    }
    target = ic->uuid();
    fd = pair[0];
    held = hold;
    auto nowUs = fcitx::now(CLOCK_MONOTONIC);
    deadline = nowUs + 245000000;
    timer = owner.eventLoop().addTimeEvent(CLOCK_MONOTONIC, nowUs + 50000, 5000,
                                           [this](auto *, uint64_t) {
                                             poll();
                                             return true;
                                           });
    status(ic, "● 离线听写 · Esc 取消");
  }

public:
  explicit VoiceSession(fcitx::Instance &instance) : owner(instance) {}
  ~VoiceSession() {
    disconnect();
    if (pid > 0)
      waitpid(pid, nullptr, WNOHANG);
  }
  void cancel(fcitx::InputContext *ic) {
    if (fd >= 0 && ic->uuid() == target) {
      disconnect();
      status(ic, "");
    }
  }
  bool handle(fcitx::KeyEvent &event, const Settings &s, bool composing,
              const char *language) {
    using namespace fcitx;
    auto *ic = event.inputContext();
    if (!s.voiceEnabled || composing) {
      cancel(ic);
      return false;
    }
    auto sym = event.rawKey().sym();
    bool hold = (sym == FcitxKey_Alt_R && s.voiceHoldKey == "Right Alt") ||
                (sym == FcitxKey_Control_R && s.voiceHoldKey == "Right Ctrl") ||
                (sym == FcitxKey_F9 && s.voiceHoldKey == "F9") ||
                (sym == FcitxKey_F10 && s.voiceHoldKey == "F10");
    auto key = event.key();
    bool toggle =
        (s.voiceToggleKey == "F9" && key.check(FcitxKey_F9)) ||
        (s.voiceToggleKey == "F10" && key.check(FcitxKey_F10)) ||
        (s.voiceToggleKey == "Ctrl+Alt+Space" &&
         key.check(FcitxKey_space, KeyStates(KeyState::Ctrl) | KeyState::Alt)) ||
        (s.voiceToggleKey == "Ctrl+Shift+Space" &&
         key.check(FcitxKey_space, KeyStates(KeyState::Ctrl) | KeyState::Shift)) ||
        (s.voiceToggleKey == "Alt+Shift+Space" &&
         key.check(FcitxKey_space, KeyStates(KeyState::Alt) | KeyState::Shift));
    if (fd >= 0 && ic->uuid() != target)
      return false;
    if (!event.isRelease() && sym == FcitxKey_Escape && fd >= 0) {
      cancel(ic);
      return true;
    }
    if (fd >= 0 && !recognizing &&
        ((event.isRelease() && sym == held && held != FcitxKey_None) ||
         (!event.isRelease() && toggle && held == FcitxKey_None &&
          !event.rawKey().states().test(KeyState::Repeat)))) {
      recognizing = true;
      send(fd, "S", 1, MSG_NOSIGNAL | MSG_DONTWAIT);
      status(ic, "正在离线识别…");
      return true;
    }
    if (event.isRelease())
      return false;
    if (hold || toggle) {
      if (fd < 0 && !event.rawKey().states().test(KeyState::Repeat))
        start(ic, s.voiceLanguage == "follow" ? language : s.voiceLanguage,
              hold ? sym : FcitxKey_None);
      return true;
    }
    if (!key.isModifier())
      cancel(ic);
    return false;
  }
};
} // namespace finput
