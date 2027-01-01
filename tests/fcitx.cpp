#include "immersive.hpp"
#include <sys/socket.h>
#include "popup.hpp"
#include <fcitx-utils/event.h>
#include <fcitx/addonmanager.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputmethodengine.h>
#include <fcitx/inputmethodgroup.h>
#include <fcitx/inputmethodmanager.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>
#include <fcitx/surroundingtext.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <unistd.h>
using namespace fcitx;
class Context final : public InputContext {
public:
  std::string commit;
  int leftForwards = 0;
  std::string prog = "finput-test";
  Context(InputContextManager &m) : InputContext(m, "finput-test") {
    created();
  }
  ~Context() { destroy(); }
  const char *frontend() const override { return "test"; }
  void commitStringImpl(const std::string &v) override { commit += v; }
  void updatePreeditImpl() override {}
  void deleteSurroundingTextImpl(int, unsigned) override {}
  void forwardKeyImpl(const ForwardKeyEvent &ev) override {
    if (!ev.isRelease() && ev.rawKey().sym() == FcitxKey_Left)
      ++leftForwards;
  }
};
void check(bool ok, const char *label) {
  if (!ok)
    throw std::runtime_error(label);
}
// Exercise the real addon event loop with a deterministic popup peer.
int mockPopup() {
  using namespace finput;
  Feedback f{0, Action::Ready, 0};
  transfer(0, &f, sizeof f, true);
  char buf[packetLimit + sizeof(Anchor)];
  if (std::string_view(getenv("FINPUT_TEST_PEER")) == "modes") {
    std::ofstream log(std::string(getenv("HOME")) + "/icons");
    while (transfer(0, buf, sizeof buf, false) >= ssize_t(sizeof(Anchor))) {
      Anchor frame;
      memcpy(&frame, buf, sizeof frame);
      if (frame.icon != ModeIcon::None)
        log << int(frame.icon) << std::flush;
    }
    return 0;
  }
  auto n = transfer(0, buf, sizeof buf, false);
  check(n > ssize_t(sizeof(Anchor)) && n <= ssize_t(sizeof buf), "frame");
  Anchor a;
  memcpy(&a, buf, sizeof a);
  auto r = decode({buf + sizeof a, size_t(n) - sizeof a});
  check(r && r->candidates.size() == 14, "14 candidates via IPC");
  f = {a.serial - 1, Action::Select, 0};
  transfer(0, &f, sizeof f, true);
  f = {a.serial, Action::Select, 13};
  transfer(0, &f, sizeof f, true);
  transfer(0, buf, sizeof buf, false);
  return 0;
}
int main(int argc, char **argv) try {
  if (argc == 4 && std::string_view(argv[1]) == "--immersive") {
    const int fd = std::stoi(argv[3]);
    for (int i = 0; i < 500 && !std::ifstream(getenv("FINPUT_SUBMIT_SIGNAL")); ++i)
      usleep(5000);
    const char body[] = "仅发给原窗口";
    check(write(fd, body, sizeof body) == sizeof body, "send immersive text");
    shutdown(fd, SHUT_WR);
    char ack = 0;
    check(read(fd, &ack, 1) == 1 && ack == finput::immersiveAck, "missing ACK");
    std::ofstream(getenv("FINPUT_SUBMIT_SIGNAL")) << "ack";
    // Keep the editor alive past loop.exit(). Unload must not schedule a
    // new reap timer on a stopped event loop.
    usleep(600000);
    return 0;
  }
  const bool gnome = argc == 2 && std::string_view(argv[1]) == "gnome";
  const bool custom = argc == 2 && std::string_view(argv[1]) == "gnome-custom";
  const bool client = argc == 2 && std::string_view(argv[1]) == "gnome-client";
  if (custom)
    setenv("FINPUT_GNOME_PANEL", "custom", 1);
  else
    unsetenv("FINPUT_GNOME_PANEL");
  const bool xwayland = argc == 2 && std::string_view(argv[1]) == "gnome-xwayland";
  if (xwayland || client || custom) {
    setenv("DISPLAY", ":99", 1);
    unsetenv("QT_QPA_PLATFORM");
  }
  setenv("XDG_CURRENT_DESKTOP", (gnome || xwayland || client || custom) ? "ubuntu:GNOME" : "Hyprland", 1);
  setenv("XDG_SESSION_TYPE", "wayland", 1);
  bool voice = argc == 2 && std::string_view(argv[1]) == "voice";
  bool immersive = argc == 2 && std::string_view(argv[1]) == "immersive";
  if (getenv("FINPUT_TEST_PEER"))
    return mockPopup();
  if (argc == 2 && !immersive && !voice) {
    std::ofstream(getenv("FINPUT_CONFIG"))
        << R"({"CandidateLines":2,"PageSize":7})";
    setenv("FINPUT_TEST_PEER", argv[1], 1);
    setenv("FINPUT_POPUP", argv[0], 1);
  } else {
    std::ofstream(getenv("FINPUT_CONFIG"))
        << R"({"SwitchShortcut":"Ctrl+;","EnglishShortcut":"Ctrl+'"})";
  }
  if (argc == 1) {
    auto dir = std::filesystem::path(getenv("FINPUT_PROFILE")) / "lua";
    std::filesystem::create_directories(dir);
    std::ofstream(dir / "finput_user_custom.lua") << R"lua(
      return function(api)
        return {snippets={["/app"]=function(ctx, env)
          local c = env.engine.context
          if api.app_is(c, "FINPUT-TEST.exe") and api.app_is(c, "finput-test")
              and not api.app_is(c, "other.exe") then return "APP_OK" end
          return "APP_BAD"
        end}}
      end
    )lua";
  }
  char name[] = "finput-test", disable[] = "--disable=all",
       enable[] = "--enable=finput";
  char *args[] = {name, disable, enable, nullptr};
  Instance instance(3, args);
  instance.addonManager().registerDefaultLoader(nullptr);
  instance.initialize();
  auto *addon = dynamic_cast<InputMethodEngine *>(
      instance.addonManager().addon("finput", true));
  check(addon, "load Finput addon");
  auto registered = instance.inputMethodManager().entry("finput");
  check(registered, "registered input method");
  const auto &entry = *registered;
  Context a(instance.inputContextManager()), b(instance.inputContextManager());
  auto send = [&](Context &ctx, Key key) {
    KeyEvent event(&ctx, key);
    addon->keyEvent(entry, event);
    return event.accepted();
  };
  auto type = [&](Context &ctx, std::string text) {
    for (char c : text)
      check(send(ctx, Key(KeySym(c))), "consume key");
  };
  if (argc == 2 && std::string_view(argv[1]) == "modes") {
    auto group = instance.inputMethodManager().currentGroup();
    group.inputMethodList().clear();
    for (auto name : {"finput", "finput-ja", "finput-en"})
      group.inputMethodList().emplace_back(name);
    group.setDefaultInputMethod("finput-ja");
    instance.inputMethodManager().setGroup(group);
    a.focusIn();
    instance.setCurrentInputMethod(&a, "finput-ja", false);
    auto &loop = instance.eventLoop();
    auto log = std::string(getenv("HOME")) + "/icons";
    size_t handled = 0;
    auto step = loop.addTimeEvent(
        CLOCK_MONOTONIC, now(CLOCK_MONOTONIC) + 10000, 1000,
        [&](auto *timer, auto) {
          std::string icons;
          std::ifstream(log) >> icons;
          if (icons.size() > handled) {
            handled = icons.size();
            if (icons == "2" || icons == "23" || icons == "232") {
              Key key(icons == "232" ? FcitxKey_Multi_key : FcitxKey_Shift_L);
              KeyEvent down(&a, key);
              KeyEvent up(&a, key, true);
              a.keyEvent(down);
              a.keyEvent(up);
            } else if (icons == "2321") {
              loop.exit();
              return false;
            }
          }
          timer->setNextInterval(20000);
          timer->setOneShot();
          return true;
        });
    auto timeout =
        loop.addTimeEvent(CLOCK_MONOTONIC, now(CLOCK_MONOTONIC) + 1500000, 1000,
                          [&](auto *, auto) {
                            loop.exit();
                            return false;
                          });
    loop.exec();
    std::string icons;
    std::ifstream(log) >> icons;
    std::cerr << "observed mode icons: " << icons << '\n';
    check(icons == "2321",
          "expected Japanese, English, Japanese, Chinese icons");
    return 0;
  }
  if (client || custom)
    a.setCapabilityFlags(CapabilityFlags(CapabilityFlag::ClientSideInputPanel) |
                         CapabilityFlag::RelativeRect | CapabilityFlag::Preedit);
  else if (xwayland)
    a.setCapabilityFlags(CapabilityFlag::ClientSideInputPanel);
  a.focusIn();
  if (argc == 2 && !immersive && !voice) {
    type(a, "shi");
    auto list = a.inputPanel().candidateList();
    check(list && list->size() == 14, "fallback before popup handshake");
    auto target = list->candidate(13).text().toString();
    auto &loop = instance.eventLoop();
    auto timeout =
        loop.addTimeEvent(CLOCK_MONOTONIC, now(CLOCK_MONOTONIC) + 500000, 1000,
                          [&](auto *, auto) {
                            loop.exit();
                            return false;
                          });
    loop.exec();
    if (gnome || client) {
      list = a.inputPanel().candidateList();
      check(a.commit.empty() && list && list->size() == 14,
            "GNOME keeps candidates in Fcitx after popup handshake timeout");
      if (client)
        check(!a.inputPanel().clientPreedit().empty(), "client receives preedit");
      list->candidate(13).select(&a);
      check(a.commit == target, "GNOME Fcitx panel selection");
      return 0;
    }
    check(a.commit == target, "ignore stale reply and commit candidate 14");
    return 0;
  }
  if (argc == 1) {
    type(a, "/app");
    auto apps = a.inputPanel().candidateList();
    check(apps && apps->size() && apps->candidate(0).text().toString() == "APP_OK",
          "application identity across Fcitx, worker and Lua");
    send(a, Key(FcitxKey_Escape));
  }
  type(a, "nihao");
  auto list = a.inputPanel().candidateList();
  check(list && list->size() > 0 &&
            list->candidate(0).text().toString() == "你好",
        "Chinese candidates");
  check(send(b, Key(FcitxKey_semicolon, KeyState::Ctrl)), "switch Japanese");
  type(b, "nihongo");
  check(b.inputPanel().preedit().toString() == "にほんご", "kana preedit");
  check(send(b, Key(FcitxKey_Left, KeyState::Ctrl)) &&
            b.inputPanel().preedit().cursor() == 9,
        "kana caret before last character");
  check(send(b, Key(FcitxKey_Right, KeyState::Ctrl)) &&
            b.inputPanel().preedit().cursor() == 12,
        "kana caret at end");
  list->candidate(0).select(&a);
  check(a.commit == "你好", "click candidate");
  b.focusIn();
  check(send(b, Key(FcitxKey_space)) && send(b, Key(FcitxKey_Return)),
        "Japanese conversion");
  check(b.commit == "日本語", "Japanese commit");
  check(send(b, Key(FcitxKey_apostrophe, KeyState::Ctrl)) &&
            b.inputPanel().auxUp().empty() && !send(b, Key(FcitxKey_a)),
        "English passthrough without stuck auxUp");
  check(send(b, Key(FcitxKey_apostrophe, KeyState::Ctrl)) &&
            addon->subMode(entry, b) == "あ" && b.inputPanel().auxUp().empty(),
        "return from English to Japanese");
  a.focusIn();
  type(a, "ni");
  check(send(a, Key(FcitxKey_semicolon, KeyState::Ctrl)) &&
            addon->subMode(entry, a) == "中",
        "shortcut ignored while composing");
  list->candidate(0).select(&a);
  check(a.commit == "你好", "stale candidate ignored");
  InputContextEvent reset(&a, EventType::InputContextReset);
  addon->reset(entry, reset);
  check(!a.inputPanel().candidateList() &&
            a.inputPanel().preedit().toString().empty(),
        "reset");
  for (auto id : {"finput-ja", "finput-en", "finput"}) {
    auto mode = instance.inputMethodManager().entry(id);
    check(mode, "registered language");
    InputContextEvent activate(&a, EventType::InputContextFocusIn);
    addon->activate(*mode, activate);
    std::string expected = mode->uniqueName() == "finput-ja"   ? "あ"
                           : mode->uniqueName() == "finput-en" ? "EN"
                                                               : "中";
    check(addon->subMode(*mode, a) == expected, "explicit language switch");
  }
  type(a, "ni");
  {
    auto en = instance.inputMethodManager().entry("finput-en");
    check(en, "finput-en entry");
    InputContextEvent activate(&a, EventType::InputContextFocusIn);
    addon->activate(*en, activate);
    check(!a.inputPanel().candidateList() &&
              a.inputPanel().preedit().toString().empty() &&
              !send(a, Key(FcitxKey_a)),
          "activate English clears active composition");
  }
  b.setCapabilityFlags(CapabilityFlag::SurroundingText);
  const bool fullJapanese = std::filesystem::exists(
      std::filesystem::path(getenv("FINPUT_DATA")) / "finput-ja-v1.bin");
  // The small fixture has neither kikai nor the context reranker.
  b.surroundingText().setText("工場の良い", 5, 3);
  type(b, fullJapanese ? "kikai" : "nihongo");
  check(b.inputPanel().candidateList() &&
            b.inputPanel().candidateList()->candidate(0).text().toString() ==
                (fullJapanese ? "機械" : "日本語"),
        "Japanese context before reversed selection");
  send(b, Key(FcitxKey_Escape));
  b.surroundingText().setText("良い", 2, 2);
  type(b, fullJapanese ? "kikai" : "kanji");
  check(b.inputPanel().candidateList()->candidate(0).text().toString() ==
            (fullJapanese ? "機会" : "漢字"),
        "refresh Japanese context");
  b.setCapabilityFlags(CapabilityFlag::Password);
  check(!b.inputPanel().candidateList(), "password clears context");
  a.setCapabilityFlags(CapabilityFlag::Password);
  check(!send(a, Key(FcitxKey_a)), "password passthrough");
  a.focusOut();
  b.focusOut();
  auto group = instance.inputMethodManager().currentGroup();
  group.inputMethodList().clear();
  for (auto name : {"finput", "finput-ja", "finput-en"})
    group.inputMethodList().emplace_back(name);
  group.setDefaultInputMethod("finput-ja");
  instance.inputMethodManager().setGroup(group);
  std::ofstream(getenv("FINPUT_CONFIG"))
      << R"({"DefaultInputLanguage":"zh","AppInputModes":{"FINPUT-TEST.exe":"ja"}})";
  if (voice)
    std::ofstream(getenv("FINPUT_CONFIG"))
        << R"({"AppInputModes":{"FINPUT-TEST.exe":"ja"},"VoiceEnabled":true,"VoiceHoldKey":"F9","VoiceToggleKey":"F10","VoiceLanguage":"follow"})";
  Context c(instance.inputContextManager());
  c.focusIn();
  check(instance.inputMethod(&c) == "finput-ja", "app overrides default");
  auto press = [&](KeySym sym, bool release = false) {
    KeyEvent key(&c, Key(sym), release);
    c.keyEvent(key);
  };
  if (voice) {
    instance.setCurrentInputMethod(&c, "finput-ja", false);
    auto &loop = instance.eventLoop();
    std::vector<std::unique_ptr<EventSourceTime>> events;
    auto later = [&](int ms, auto fn) {
      events.emplace_back(loop.addTimeEvent(CLOCK_MONOTONIC, now(CLOCK_MONOTONIC) + ms * 1000,
          1000, [fn](auto *, auto) { fn(); return false; }));
    };
    press(FcitxKey_F9);
    later(400, [&] { press(FcitxKey_F9, true); });
    later(900, [&] { press(FcitxKey_F10); });
    later(1300, [&] { press(FcitxKey_F10); });
    later(1800, [&] { press(FcitxKey_F9); });
    later(2100, [&] { press(FcitxKey_Escape); press(FcitxKey_F9, true); });
    later(2500, [&] { press(FcitxKey_F9); });
    later(2800, [&] { c.focusOut(); b.focusIn(); });
    later(3100, [&] {
      b.focusOut();
      c.setCapabilityFlags(CapabilityFlag::Password);
      c.focusIn();
      press(FcitxKey_F9);
    });
    later(3500, [&] { loop.exit(); });
    loop.exec();
    check(c.commit == "テストテスト", "voice hold, toggle, escape and focus checks");
    return 0;
  }
  if (immersive) {
    setenv("FINPUT_SETTINGS", argv[0], 1);
    const auto signal = std::string(getenv("HOME")) + "/submit";
    setenv("FINPUT_SUBMIT_SIGNAL", signal.c_str(), 1);
    press(FcitxKey_Multi_key);
    auto &loop = instance.eventLoop();
    auto later = [&](int ms, auto fn) {
      return loop.addTimeEvent(CLOCK_MONOTONIC, now(CLOCK_MONOTONIC) + ms * 1000,
                               1000, [fn](auto *, auto) { fn(); return false; });
    };
    b.commit.clear();
    auto submit = later(650, [&] {
      press(FcitxKey_Multi_key, true);
      c.focusOut();
      std::ofstream(signal) << "submit";
    });
    auto unrelated = later(850, [&] { b.focusIn(); });
    auto original = later(1050, [&] { b.focusOut(); c.focusIn(); });
    auto done = later(1300, [&] { loop.exit(); });
    loop.exec();
    std::string response;
    std::ifstream(signal) >> response;
    check(b.commit.empty() && c.commit == "仅发给原窗口" && response == "ack",
          "immersive commit must wait for original context and acknowledge once");
    return 0;
  }
  press(FcitxKey_Shift_L);
  press(FcitxKey_Shift_L, true);
  check(instance.inputMethod(&c) == "finput-en", "Shift tap English");
  press(FcitxKey_Shift_L);
  press(FcitxKey_Shift_L, true);
  check(instance.inputMethod(&c) == "finput-ja", "Shift return");
  press(FcitxKey_Multi_key);
  press(FcitxKey_Shift_L);
  press(FcitxKey_A);
  press(FcitxKey_Shift_L, true);
  press(FcitxKey_Multi_key, true);
  check(c.commit == "Ａ" && instance.inputMethod(&c) == "finput-ja",
        "full width");
  press(FcitxKey_Multi_key);
  press(FcitxKey_Multi_key, true);
  check(instance.inputMethod(&c) == "finput", "Caps tap");
  type(c, "nihao");
  press(FcitxKey_Shift_R);
  check(c.commit == "Ａ" && instance.inputMethod(&c) == "finput",
        "Shift down waits for a possible chord");
  press(FcitxKey_Shift_R, true);
  check(c.commit == "Ａnihao" && instance.inputMethod(&c) == "finput-en" &&
            !send(c, Key(FcitxKey_a)),
        "Shift commits original letters and enables English passthrough");
  press(FcitxKey_Shift_L);
  press(FcitxKey_Shift_L, true);
  check(instance.inputMethod(&c) == "finput", "Shift returns to Chinese");
  type(c, "ni'hao");
  press(FcitxKey_Shift_L);
  press(FcitxKey_Shift_L, true);
  check(c.commit == "Ａnihao" && instance.inputMethod(&c) == "finput",
        "Shift leaves input with a syllable separator intact");
  press(FcitxKey_Shift_L);
  press(FcitxKey_Multi_key);
  press(FcitxKey_exclam);
  press(FcitxKey_Multi_key, true);
  press(FcitxKey_Shift_L, true);
  check(c.commit == "Ａnihao你好！" && instance.inputMethod(&c) == "finput",
        "full width after pending candidate");
  c.focusOut();
  std::ofstream(getenv("FINPUT_CONFIG"))
      << R"({"DefaultInputLanguage":"en","SwitchShortcut":"Alt+Shift","CustomHotkey":"F8"})";
  c.focusIn();
  check(instance.inputMethod(&c) == "finput-en", "default language");
  press(FcitxKey_F8);
  check(instance.inputMethod(&c) == "finput",
        "custom key returns from English");
  for (bool reverse : {false, true}) {
    press(FcitxKey_Alt_L);
    press(FcitxKey_Shift_L);
    press(reverse ? FcitxKey_Alt_L : FcitxKey_Shift_L, true);
    press(reverse ? FcitxKey_Shift_L : FcitxKey_Alt_L, true);
    check(instance.inputMethod(&c) == (reverse ? "finput" : "finput-ja"),
          "Alt Shift");
  }
  c.focusOut();
  std::ofstream(getenv("FINPUT_CONFIG"))
      << R"({"CustomHotkey":"Ctrl+Shift+J"})";
  c.focusIn();
  check(send(c, Key(FcitxKey_J, KeyStates(KeyState::Ctrl) | KeyState::Shift)) &&
            instance.inputMethod(&c) == "finput-ja",
        "Ctrl Shift custom key");

  // --- Windows candidate window operations via Fcitx5 Addon ---
  std::ofstream(getenv("FINPUT_CONFIG"))
      << R"({"PageSize":7,"CandidateLines":1,"Horizontal":true,"PrevPage":"[","NextPage":"]"})";
  usleep(260000); // Past Engine's 250 ms settings stat throttle.
  a.setCapabilityFlags(CapabilityFlags());
  a.focusIn();
  {
    auto zh = instance.inputMethodManager().entry("finput");
    InputContextEvent act(&a, EventType::InputContextFocusIn);
    addon->activate(*zh, act);
  }
  a.commit.clear();
  type(a, "shi");
  auto compactList = a.inputPanel().candidateList();
  check(compactList && compactList->size() == 7, "compact 7 candidates");

  // Down expands 7x5 = 35 grid
  check(send(a, Key(FcitxKey_Down)), "Down expands grid");
  auto gridList = a.inputPanel().candidateList();
  check(gridList && gridList->size() == 35 && gridList->cursorIndex() == 0,
        "expanded 35-candidate grid at index 0");

  // Arrow navigation in grid: Right (+1), Down (+7 -> 8), Up (-7 -> 1), Left (-1 -> 0)
  check(send(a, Key(FcitxKey_Right)) &&
            a.inputPanel().candidateList()->cursorIndex() == 1,
        "grid Right moves to 1");
  check(send(a, Key(FcitxKey_Down)) &&
            a.inputPanel().candidateList()->cursorIndex() == 8,
        "grid Down moves to row 2 col 2 (index 8)");
  check(send(a, Key(FcitxKey_Up)) &&
            a.inputPanel().candidateList()->cursorIndex() == 1,
        "grid Up returns to 1");
  check(send(a, Key(FcitxKey_Left)) &&
            a.inputPanel().candidateList()->cursorIndex() == 0,
        "grid Left returns to 0");

  // Page_Down / Page_Up and ] / [ stay in grid mode
  auto page1First = a.inputPanel().candidateList()->candidate(0).text().toString();
  check(send(a, Key(FcitxKey_Next)), "Page_Down in grid");
  check(a.inputPanel().candidateList() &&
            a.inputPanel().candidateList()->size() > 7 &&
            a.inputPanel().candidateList()->candidate(0).text().toString() !=
                page1First,
        "grid page 2 via Page_Down");
  check(send(a, Key(FcitxKey_Prior)), "Page_Up in grid");
  check(a.inputPanel().candidateList()->candidate(0).text().toString() ==
            page1First,
        "grid page 1 via Page_Up");
  check(send(a, Key(FcitxKey_bracketright)), "] pages grid");
  check(a.inputPanel().candidateList() &&
            a.inputPanel().candidateList()->size() > 7 &&
            a.inputPanel().candidateList()->candidate(0).text().toString() !=
                page1First,
        "grid page 2 via ]");
  check(send(a, Key(FcitxKey_bracketleft)), "[ returns to grid page 1");
  check(a.inputPanel().candidateList() &&
            a.inputPanel().candidateList()->size() == 35 &&
            a.inputPanel().candidateList()->candidate(0).text().toString() ==
                page1First,
        "grid page 1 via [");

  // First Esc collapses grid back to compact WITHOUT cancelling composition
  check(send(a, Key(FcitxKey_Escape)), "Esc collapses grid");
  check(a.inputPanel().candidateList() &&
            a.inputPanel().candidateList()->size() == 7,
        "collapsed back to compact 7");
  // Second Esc cancels composition
  check(send(a, Key(FcitxKey_Escape)), "second Esc cancels");
  check(!a.inputPanel().candidateList(), "composition cancelled");

  // Grid Down + Space commits highlighted candidate
  a.commit.clear();
  type(a, "shi");
  check(send(a, Key(FcitxKey_Down)) && send(a, Key(FcitxKey_Down)),
        "expand and move to row 2");
  auto expectedRow2 =
      a.inputPanel().candidateList()->candidate(7).text().toString();
  check(send(a, Key(FcitxKey_space)), "Space commits grid selection");
  check(a.commit == expectedRow2, "committed row 2 grid candidate");

  // Grid digit 2 commits 2nd candidate
  a.commit.clear();
  type(a, "shi");
  check(send(a, Key(FcitxKey_Down)), "expand grid for digit select");
  auto expectedSecond =
      a.inputPanel().candidateList()->candidate(1).text().toString();
  check(send(a, Key(FcitxKey_2)), "digit 2 commits in grid");
  check(a.commit == expectedSecond, "committed 2nd grid candidate");

  // Tab Clause Studio: Tab enters, Shift+Left/Right resizes, Enter commits
  a.commit.clear();
  type(a, "jintiantianqi");
  check(send(a, Key(FcitxKey_Tab)), "Tab enters Clause Studio");
  check(send(a, Key(FcitxKey_Down)), "Down steps candidate in Studio (not grid)");
  check(a.inputPanel().candidateList() &&
            a.inputPanel().candidateList()->size() <= 7,
        "Studio Down does not expand grid");
  check(send(a, Key(FcitxKey_Right)), "Right moves to next clause");
  check(send(a, Key(FcitxKey_ISO_Left_Tab, KeyState::Shift)),
        "ISO_Left_Tab returns to previous clause");
  check(send(a, Key(FcitxKey_Return)), "Enter commits Studio sentence");
  check(!a.commit.empty(), "Clause Studio committed text");

  // Ctrl+Left / Ctrl+Right Chinese pinyin caret editing
  a.commit.clear();
  type(a, "nhao");
  check(send(a, Key(FcitxKey_Left, KeyState::Ctrl)) &&
            send(a, Key(FcitxKey_Left, KeyState::Ctrl)) &&
            send(a, Key(FcitxKey_Left, KeyState::Ctrl)),
        "Ctrl+Left moves pinyin caret");
  check(a.inputPanel().preedit().cursor() == 1, "visible caret before hao");
  check(send(a, Key(FcitxKey_i)), "insert 'i' at pinyin caret");
  check(a.inputPanel().candidateList() &&
            a.inputPanel().candidateList()->candidate(0).text().toString() ==
                "你好",
        "inserted 'i' turns nhao into nihao -> 你好");
  check(send(a, Key(FcitxKey_Escape)), "clear caret test");

  // Japanese grid: expands, Right previews candidate, Return confirms inline,
  // bare digit does not select when japaneseDirectSelect is false
  {
    auto ja = instance.inputMethodManager().entry("finput-ja");
    InputContextEvent act(&a, EventType::InputContextFocusIn);
    addon->activate(*ja, act);
  }
  a.commit.clear();
  type(a, fullJapanese ? "kankou" : "kanji");
  check(send(a, Key(FcitxKey_Down)), "Japanese Down expands grid");
  check(a.inputPanel().candidateList() &&
            a.inputPanel().candidateList()->size() > (fullJapanese ? 7 : 1),
        "Japanese grid expanded");
  auto jaFirst = a.inputPanel().candidateList()->candidate(0).text().toString();
  auto jaSecond = a.inputPanel().candidateList()->candidate(1).text().toString();
  check(send(a, Key(FcitxKey_Right)) &&
            a.inputPanel().candidateList()->cursorIndex() == 1,
        "Japanese grid Right moves to 1");
  check(a.inputPanel().preedit().toString() == jaSecond ||
            a.inputPanel().clientPreedit().toString() == jaSecond,
        "Japanese grid Right previews selected candidate");
  check(send(a, Key(FcitxKey_Return)), "Japanese Return confirms inline");
  check(a.commit == jaSecond && jaSecond != jaFirst,
        "Japanese grid Return committed previewed candidate");

  // Bare digit in Japanese grid does not select (ctrlDigit protection)
  a.commit.clear();
  type(a, fullJapanese ? "kankou" : "kanji");
  check(send(a, Key(FcitxKey_Down)), "Japanese grid for digit test");
  check(send(a, Key(FcitxKey_2)), "Japanese grid digit handled");
  check(a.commit.empty(), "Japanese grid bare digit did not select candidate");
  check(send(a, Key(FcitxKey_Escape)), "clear Japanese digit test");

  // --- Auto-pair symbols with cursor-back (Chinese + English + apostrophe guard) ---
  std::ofstream(getenv("FINPUT_CONFIG"))
      << R"({"AutoPairSymbols":true,"ChineseDirectSymbols":true,"PageSize":7})";
  usleep(260000);
  a.focusIn();
  {
    auto zh = instance.inputMethodManager().entry("finput");
    InputContextEvent act(&a, EventType::InputContextFocusIn);
    addon->activate(*zh, act);
  }
  a.commit.clear();
  a.leftForwards = 0;
  check(send(a, Key(FcitxKey_parenleft)), "Chinese auto-pair '('");
  check(a.commit == "（）" && a.leftForwards == 1,
        "Chinese auto-pair commits （） and moves caret left");

  {
    auto en = instance.inputMethodManager().entry("finput-en");
    InputContextEvent act(&a, EventType::InputContextFocusIn);
    addon->activate(*en, act);
  }
  a.commit.clear();
  a.leftForwards = 0;
  check(send(a, Key(FcitxKey_parenleft)), "English auto-pair '('");
  check(a.commit == "()" && a.leftForwards == 1,
        "English auto-pair commits () and moves caret left");

  // Apostrophe after word does NOT auto-pair; after space DOES auto-pair.
  a.setCapabilityFlags(CapabilityFlag::SurroundingText);
  a.surroundingText().setText("don", 3, 3);
  a.commit.clear();
  a.leftForwards = 0;
  check(!send(a, Key(FcitxKey_apostrophe)) && a.commit.empty(),
        "apostrophe after word is not auto-paired");
  a.surroundingText().setText("hi ", 3, 3);
  check(send(a, Key(FcitxKey_apostrophe)) && a.commit == "''" &&
            a.leftForwards == 1,
        "apostrophe after space is auto-paired");

  // Backspace replacement triggers replace-seq undo without error
  {
    auto zh = instance.inputMethodManager().entry("finput");
    InputContextEvent act(&a, EventType::InputContextFocusIn);
    addon->activate(*zh, act);
  }
  a.commit.clear();
  a.surroundingText().setText("", 0, 0);
  type(a, "shiyan");
  check(send(a, Key(FcitxKey_2)) && !a.commit.empty(),
        "commit 2nd candidate for replace-seq test");
  const std::string committedWord = a.commit;
  a.surroundingText().setText(committedWord, committedWord.size(),
                              committedWord.size());
  send(a, Key(FcitxKey_BackSpace));
  a.surroundingText().setText("", 0, 0);
  a.commit.clear();
  type(a, "shiyan");
  check(send(a, Key(FcitxKey_1)) && !a.commit.empty(),
        "retype after Backspace replacement succeeds");

  // Single-language mode (InputLanguages = zh / ja) disables switch shortcut
  // and coerces inactive language while preserving temporary English toggle.
  std::ofstream(getenv("FINPUT_CONFIG"))
      << R"({"InputLanguages":"zh","SwitchShortcut":"Ctrl+;","EnglishShortcut":"Ctrl+'"})";
  usleep(260000);
  {
    auto ja = instance.inputMethodManager().entry("finput-ja");
    InputContextEvent act(&a, EventType::InputContextFocusIn);
    addon->activate(*ja, act);
  }
  check(addon->subMode(entry, a) == "中",
        "zh-only mode coerces finput-ja activation to Chinese");
  check(!send(a, Key(FcitxKey_semicolon, KeyState::Ctrl)),
        "zh-only mode does not consume Ctrl+; switch shortcut");
  check(addon->subMode(entry, a) == "中",
        "zh-only mode stays Chinese after Ctrl+;");
  check(send(a, Key(FcitxKey_apostrophe, KeyState::Ctrl)),
        "zh-only mode still allows temporary English toggle");
  check(addon->subMode(entry, a) == "EN",
        "zh-only mode entered English");
  check(send(a, Key(FcitxKey_apostrophe, KeyState::Ctrl)),
        "zh-only mode returns from English");
  check(addon->subMode(entry, a) == "中",
        "zh-only mode returned to Chinese");

  std::ofstream(getenv("FINPUT_CONFIG"))
      << R"({"InputLanguages":"ja","SwitchShortcut":"Ctrl+;","EnglishShortcut":"Ctrl+'"})";
  usleep(260000);
  {
    auto zh = instance.inputMethodManager().entry("finput");
    InputContextEvent act(&a, EventType::InputContextFocusIn);
    addon->activate(*zh, act);
  }
  check(addon->subMode(entry, a) == "あ",
        "ja-only mode coerces finput activation to Japanese");
  check(!send(a, Key(FcitxKey_semicolon, KeyState::Ctrl)),
        "ja-only mode does not consume Ctrl+; switch shortcut");
  check(addon->subMode(entry, a) == "あ",
        "ja-only mode stays Japanese after Ctrl+;");
  check(send(a, Key(FcitxKey_apostrophe, KeyState::Ctrl)),
        "ja-only mode still allows temporary English toggle");
  check(addon->subMode(entry, a) == "EN",
        "ja-only mode entered English");
  check(send(a, Key(FcitxKey_apostrophe, KeyState::Ctrl)),
        "ja-only mode returns from English");
  check(addon->subMode(entry, a) == "あ",
        "ja-only mode returned to Japanese");

  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
