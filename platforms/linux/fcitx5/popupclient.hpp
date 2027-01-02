#pragma once
#include "channel.hpp"
#include "desktop.hpp"
#include "paint.hpp"
#ifdef FINPUT_NATIVE_POPUP
#include "nativepopup.hpp"
#endif
#include <chrono>
#include <fcitx-utils/event.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/instance.h>
#include <functional>

namespace finput {
// All state changes and replies run on the Fcitx event loop. Never wait for Qt
// to start or render on the input path.
class PopupClient {
  fcitx::Instance &instance;
  const bool gnome = gnomeWayland();
  const bool shell = gnomeShellPanel();
  const bool systemPanel = gnome && !shell && !gnomeXwaylandPopup();
  const bool preferClient = gnome && !shell && [] {
    const auto *mode = std::getenv("FINPUT_GNOME_PANEL");
    return !mode || std::string_view(mode) != "custom";
  }();
  // GTK and Qt can anchor their own Wayland popup to the input surface.
  // Leave the candidate list in Fcitx's InputPanel for those contexts only.
  bool usePanel(fcitx::InputContext *ic) const {
    const auto flags = ic->capabilityFlags();
    return systemPanel ||
           (preferClient && flags.test(fcitx::CapabilityFlag::ClientSideInputPanel) &&
            flags.test(fcitx::CapabilityFlag::RelativeRect));
  }
  Channel process;
  int fd = -1;
  bool ready = false;
  uint64_t serial = 0;
  fcitx::ICUUID owner{};
  Result current;
  ModeIcon icon = ModeIcon::None;
  bool visible() const {
    return icon != ModeIcon::None || hasPopupContent(current);
  }
  std::chrono::steady_clock::time_point retry{};
  std::unique_ptr<fcitx::EventSourceIO> io;
  std::vector<std::unique_ptr<fcitx::HandlerTableEntry<fcitx::EventHandler>>>
      watchers;
  std::function<void(fcitx::InputContext *, const Feedback &)> action;
  std::function<void(fcitx::InputContext *, const Result &, bool)> render;
#ifdef FINPUT_NATIVE_POPUP
  NativePopup native;
#endif
  static bool hasPopupContent(const Result &r) {
    return !r.candidates.empty() || r.rawPlaceholder ||
           (r.segmented && !r.preedit.empty());
  }
  void disconnect() {
#ifdef FINPUT_NATIVE_POPUP
    native.hide();
#endif
    io.reset();
    fd = -1;
    ready = false;
    icon = ModeIcon::None;
    retry = std::chrono::steady_clock::now() + std::chrono::seconds(5);
    process.closePopup();
  }
  bool sendFrame(fcitx::InputContext *ic) {
    auto rect = ic->cursorRect();
    auto placement =
        ic->capabilityFlags().test(fcitx::CapabilityFlag::RelativeRect)
            ? Placement::Relative
            : Placement::Global;
    if (rect.height() <= 0 && !rect.left() && !rect.top())
      placement = Placement::Unknown;
    if (!shell && ic->frontendName() == "wayland_v2" && visible()) {
#ifdef FINPUT_NATIVE_POPUP
      if (!native.attach(instance, ic, [this](Feedback f) {
            auto *target = instance.inputContextManager().findByUUID(owner);
            if (target && target->hasFocus() && f.serial == serial &&
                !target->capabilityFlags().testAny(
                    fcitx::CapabilityFlag::PasswordOrSensitive)) {
              if (f.action == Action::ThemeGesture && icon == ModeIcon::None)
                transfer(fd, &f, sizeof f, true, MSG_DONTWAIT);
              else
                action(target, f);
            }
          }))
        return false;
      placement = Placement::Native;
#else
      return false;
#endif
    }
#ifdef FINPUT_NATIVE_POPUP
    else
      native.hide();
#endif
    auto packet = popupPacket({serial, rect.left(), rect.top(), rect.height(),
                               placement, ic->scaleFactor(), icon},
                              current);
    if (transfer(fd, packet.data(), packet.size(), true, MSG_DONTWAIT) ==
        ssize_t(packet.size()))
      return true;
    disconnect();
    return false;
  }
  void receive() {
    Paint frame{};
    int file = -1;
    auto n = paintMessage(fd, frame, file, false);
    auto &f = frame.feedback;
    auto *ic = instance.inputContextManager().findByUUID(owner);
    if (file >= 0) {
#ifdef FINPUT_NATIVE_POPUP
      if (n == sizeof frame && f.action == Action::Paint &&
          f.serial == serial && ic && ic->hasFocus() &&
          visible() &&
          !ic->capabilityFlags().testAny(
              fcitx::CapabilityFlag::PasswordOrSensitive)) {
        native.present(frame, file);
        return;
      }
#endif
      close(file);
      return;
    }
    if (n != sizeof f) {
      bool restore = ready;
      disconnect();
      if (restore && ic && ic->hasFocus() && hasPopupContent(current) &&
          !ic->capabilityFlags().testAny(
              fcitx::CapabilityFlag::PasswordOrSensitive))
        render(ic, current, false);
      return;
    }
    if (f.action == Action::Ready)
      ready = true;
    if (!ic || !visible() || !ic->hasFocus() ||
        ic->capabilityFlags().testAny(
            fcitx::CapabilityFlag::PasswordOrSensitive))
      return;
    if (f.action == Action::Ready) {
      if (sendFrame(ic) && icon == ModeIcon::None)
        render(ic, current, true);
    } else if (f.serial == serial) {
      if (icon != ModeIcon::None) {
        if (f.action == Action::DismissIcon)
          hide(ic);
        return;
      }
      bool valid = false;
      if (f.action == Action::Select)
        valid = f.index >= 0 && size_t(f.index) < current.candidates.size();
      else if (f.action == Action::Previous || f.action == Action::Next)
        valid = true;
      else if (f.action == Action::SegmentHit)
        valid = f.index >= -3000 && f.index <= 1024;
      else if (f.action == Action::MoveCaret)
        valid = f.index >= 0 && f.index <= 65535;
      if (valid)
        action(ic, f);
    }
  }

public:
  void start(fcitx::InputContext *ic) {
#ifdef FINPUT_POPUP_PATH
    if (usePanel(ic) || fd >= 0 || std::chrono::steady_clock::now() < retry)
      return;
    auto path = getenv("FINPUT_POPUP");
    if (!path && !getenv("WAYLAND_DISPLAY") && !getenv("DISPLAY"))
      return;
    fd = process.openPopup(path ? path : FINPUT_POPUP_PATH);
    if (fd < 0) {
      disconnect();
      return;
    }
    io = instance.eventLoop().addIOEvent(fd, fcitx::IOEventFlag::In,
                                         [this](auto *, int, auto) {
                                           receive();
                                           return true;
                                         });
#endif
  }

  PopupClient(fcitx::Instance &i, decltype(action) a, decltype(render) r)
      : instance(i), action(std::move(a)), render(std::move(r)) {
    using namespace fcitx;
    for (auto type :
         {EventType::InputContextFocusOut, EventType::InputContextDestroyed,
          EventType::InputContextCapabilityChanged,
          EventType::InputContextCursorRectChanged}) {
      watchers.emplace_back(instance.watchEvent(
          type, EventWatcherPhase::PreInputMethod, [this, type](Event &event) {
            auto *ic = static_cast<InputContextEvent &>(event).inputContext();
            if (!visible() || ic->uuid() != owner)
              return;
            if (type == EventType::InputContextCursorRectChanged) {
              if (ready && !sendFrame(ic) && icon == ModeIcon::None)
                render(ic, current, false);
            } else if (type != EventType::InputContextCapabilityChanged ||
                       ic->capabilityFlags().testAny(
                           CapabilityFlag::PasswordOrSensitive))
              hide(ic);
          }));
    }
  }
  void hide(fcitx::InputContext *ic) {
    if (owner != ic->uuid() || !visible())
      return;
    ++serial;
    current = {};
    icon = ModeIcon::None;
    if (ready)
      sendFrame(ic);
  }
  bool showMode(fcitx::InputContext *ic, Language lang) {
    if (usePanel(ic) || !ic->hasFocus() ||
        ic->capabilityFlags().testAny(fcitx::CapabilityFlag::PasswordOrSensitive))
      return false;
    start(ic);
    if (fd < 0)
      return false;
    ++serial;
    owner = ic->uuid();
    current = {};
    icon = lang == Language::Chinese    ? ModeIcon::Chinese
           : lang == Language::Japanese ? ModeIcon::Japanese
                                        : ModeIcon::English;
    return !ready || sendFrame(ic);
  }
  void dismissMode(fcitx::InputContext *ic) {
    if (icon != ModeIcon::None)
      hide(ic);
  }
  bool show(fcitx::InputContext *ic, const Result &r) {
    if (usePanel(ic) || !ic->hasFocus() || !hasPopupContent(r) ||
        ic->capabilityFlags().testAny(
            fcitx::CapabilityFlag::PasswordOrSensitive)) {
      hide(ic);
      return false;
    }
    start(ic);
    ++serial;
    owner = ic->uuid();
    icon = ModeIcon::None;
    current = r;
    current.commit.clear();
    return ready && sendFrame(ic);
  }
};
} // namespace finput
