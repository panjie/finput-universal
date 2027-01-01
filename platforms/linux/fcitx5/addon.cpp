#include "unicode.hpp"
#include "immersive.hpp"
#include "voice.hpp"
#include <sys/socket.h>
#include "channel.hpp"
#include "popupclient.hpp"
#include "settings.hpp"
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <fcntl.h>
#include <fcitx-utils/event.h>
#include <fcitx-utils/utf8.h>
#include <fcitx/addonfactory.h>
#include <fcitx/addonmanager.h>
#include <fcitx/candidatelist.h>
#include <fcitx/inputcontext.h>
#include <fcitx/inputcontextmanager.h>
#include <fcitx/inputmethodengine.h>
#include <fcitx/inputmethodgroup.h>
#include <fcitx/inputmethodmanager.h>
#include <fcitx/inputpanel.h>
#include <fcitx/instance.h>
#include <fcitx/surroundingtext.h>
#include <functional>
#include <iostream>
#include <optional>
#include <spawn.h>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>
extern char **environ;
namespace finput {
using namespace fcitx;
namespace {
struct State final : InputContextProperty {
  Channel &channel;
  uint32_t id;
  Language language = Language::Chinese;
  bool composing = false;
  int selected = -1;
  int candidates = 0;
  int gridIndex = -1;
  int gridPages = 1;
  bool segmented = false;
  bool ctrlDigit = false;
  bool rawPlaceholder = false;
  bool caps = false, shift = false, alt = false;
  bool longHoldConsumed = false;
  KeySym tap = FcitxKey_None;
  std::chrono::steady_clock::time_point pressed{};
  std::unique_ptr<EventSourceTime> capsHoldTimer;
  std::string lastWord, beforeDeletion;
  std::chrono::steady_clock::time_point lastWordAt{};
  bool deletingWord = false, idleBoundary = false;
  void clearKeys() {
    caps = shift = alt = longHoldConsumed = false;
    tap = FcitxKey_None;
    capsHoldTimer.reset();
  }
  void clearUndo() {
    lastWord.clear();
    beforeDeletion.clear();
    deletingWord = false;
    idleBoundary = false;
  }
  uint64_t revision = 0;
  Language previous = Language::Chinese;
  State(Channel &c, uint32_t n) : channel(c), id(n) {}
  ~State() override { channel.request({id, language, Op::Drop}); }
};
class Word final : public CandidateWord {
  std::function<void(InputContext *)> callback;

public:
  Word(const std::string &text, std::function<void(InputContext *)> fn)
      : CandidateWord(Text(text)), callback(std::move(fn)) {}
  void select(InputContext *ic) const override {
    auto fn = callback;
    fn(ic);
  }
};
bool sensitive(InputContext *ic) {
  return ic->capabilityFlags().testAny(CapabilityFlag::PasswordOrSensitive);
}
std::string appName(std::string name) {
  name.erase(0, name.find_last_of("/\\") + 1);
  for (char &c : name)
    if (c >= 'A' && c <= 'Z')
      c = static_cast<char>(c + ('a' - 'A'));
  for (std::string suffix : {".exe", ".desktop"})
    if (name.size() > suffix.size() &&
        name.compare(name.size() - suffix.size(), suffix.size(), suffix) == 0)
      name.resize(name.size() - suffix.size());
  return name;
}
std::string applicationHash(std::string_view name) {
  uint64_t hash = 14695981039346656037ULL;
  for (unsigned char c : name)
    hash = (hash ^ c) * 1099511628211ULL;
  std::string key(16, '0');
  for (size_t i = key.size(); i; --i, hash >>= 4)
    key[i - 1] = "0123456789abcdef"[hash & 15];
  return key;
}
std::string windowsApplicationHash(std::string_view name) {
  uint64_t hash = 14695981039346656037ULL;
  auto add = [&](uint16_t unit) {
    hash = (hash ^ unit) * 1099511628211ULL;
  };
  for (size_t i = 0; i < name.size();) {
    auto cp = nextCodePoint(name, i);
    if (cp <= 0xffff) {
      add(static_cast<uint16_t>(cp));
    } else {
      cp -= 0x10000;
      add(static_cast<uint16_t>(0xd800 + (cp >> 10)));
      add(static_cast<uint16_t>(0xdc00 + (cp & 0x3ff)));
    }
  }
  std::string key(16, '0');
  for (size_t i = key.size(); i; --i, hash >>= 4)
    key[i - 1] = "0123456789abcdef"[hash & 15];
  return key;
}
bool isTerminalApp(const std::string &name) {
  static constexpr std::string_view kTerminals[] = {
      "foot",      "footclient", "alacritty", "kitty",        "ghostty",
      "wezterm",   "wezterm-gui", "konsole",  "gnome-terminal", "xterm",
      "urxvt",     "st",         "tilix",     "terminator",   "xfce4-terminal",
      "sakura",    "rio"};
  for (auto t : kTerminals)
    if (name == t)
      return true;
  return false;
}
std::optional<std::string> leftSurrounding(InputContext *ic, size_t maxChars) {
  const auto &ctx = ic->surroundingText();
  if (!ic->capabilityFlags().test(CapabilityFlag::SurroundingText) ||
      !ctx.isValid())
    return std::nullopt;
  const auto &text = ctx.text();
  auto start = std::min(ctx.cursor(), ctx.anchor());
  auto left = utf8::nextNChar(text.begin(), start);
  auto first = utf8::nextNChar(text.begin(),
                               start > maxChars ? start - maxChars : 0);
  return std::string(first, left);
}
char englishPairCloser(uint32_t sym, uint32_t mods) {
  if (mods & 4)
    return 0;
  switch (sym) {
  case '(':
    return ')';
  case '[':
    return ']';
  case '{':
    return '}';
  case '<':
    return '>';
  case '"':
    return '"';
  case '\'':
    return '\'';
  default:
    return 0;
  }
}
void snapshot(InputContext *ic, Request &req, bool learning) {
  req.snapshot = 1;
  auto name = appName(ic->program());
  if (learning && !name.empty()) {
    auto current = applicationHash(name);
    auto compatible = windowsApplicationHash(name + ".exe");
    std::copy(current.begin(), current.end(), req.legacyApplication);
    std::copy(compatible.begin(), compatible.end(), req.application);
  }
  const auto &ctx = ic->surroundingText();
  if (!ic->capabilityFlags().test(CapabilityFlag::SurroundingText) ||
      !ctx.isValid())
    return;
  const auto &text = ctx.text();
  auto start = std::min(ctx.cursor(), ctx.anchor());
  auto end = std::max(ctx.cursor(), ctx.anchor());
  auto left = utf8::nextNChar(text.begin(), start);
  auto right = utf8::nextNChar(left, end - start);
  if (!start)
    req.left[0] = 1;
  else {
    auto first = utf8::nextNChar(text.begin(), start > 64 ? start - 64 : 0);
    if (left - first <= 256)
      std::copy(first, left, req.left);
  }
  auto last = right;
  for (int i = 0; i < 6 && last != text.end(); ++i)
    last = utf8::nextNChar(last, 1);
  if (last - right <= 24)
    std::copy(right, last, req.right);
}
} // namespace
class Addon final : public InputMethodEngine {
  Instance &instance;
  VoiceSession voice{instance};
  Channel channel;
  std::filesystem::path settingsPath = defaultSettingsPath();
  Settings settings;
  Key custom;
  uint64_t settingsStamp = 0;
  std::chrono::steady_clock::time_point lastSettingsCheck{};
  void refreshSettings(bool force = false) {
    auto now = std::chrono::steady_clock::now();
    if (!force && lastSettingsCheck.time_since_epoch().count() != 0 &&
        now - lastSettingsCheck < std::chrono::milliseconds(250))
      return;
    lastSettingsCheck = now;
    auto stamp = settingsFileStamp(settingsPath);
    if (stamp == settingsStamp)
      return;
    settingsStamp = stamp;
    settings = stamp ? loadSettings(settingsPath) : Settings{};
    voice.syncConfig(settings);
    auto shortcut = settings.customHotkey;
    if (auto pos = shortcut.find("Ctrl+"); pos != std::string::npos)
      shortcut.replace(pos, 5, "Control+");
    custom = Key(shortcut).normalize();
    // Do not intercept bare text keys from an invalid configuration.
    if (custom.isModifier() ||
        (!custom.states().testAny(KeyStates(KeyState::Ctrl) | KeyState::Alt |
                                  KeyState::Super) &&
         (custom.sym() < FcitxKey_F1 || custom.sym() > FcitxKey_F35)))
      custom = Key();
  }
  Language clampLanguage(Language lang) const {
    if (lang == Language::Japanese && !settings.japaneseEnabled())
      return Language::Chinese;
    if (lang == Language::Chinese && !settings.chineseEnabled())
      return Language::Japanese;
    return lang;
  }
  void enforceLanguage(InputContext *ic, State &s) {
    s.previous = clampLanguage(s.previous);
    auto clamped = clampLanguage(s.language);
    if (clamped == s.language)
      return;
    s.language = clamped;
    s.clearKeys();
    if (s.composing)
      dispatch(ic, s, Op::Drop);
    if (available(clamped) && instance.inputMethod(ic) != method(clamped))
      instance.setCurrentInputMethod(ic, method(clamped), true);
  }
  bool isSwitchKey(const Key &key) const {
    if (!settings.bilingualEnabled())
      return false;
    if (custom.isValid() && key.check(custom))
      return true;
    if (settings.switchShortcut == "Ctrl+;")
      return key.check(FcitxKey_semicolon, KeyState::Ctrl);
    if (settings.switchShortcut == "Ctrl+J")
      return key.check(FcitxKey_j, KeyState::Ctrl);
    return false;
  }
  bool isEnglishKey(const Key &key) const {
    if (settings.englishShortcut == "Ctrl+'")
      return key.check(FcitxKey_apostrophe, KeyState::Ctrl);
    return false;
  }
  static const char *method(Language lang) {
    return lang == Language::Japanese  ? "finput-ja"
           : lang == Language::English ? "finput-en"
                                       : "finput";
  }
  bool available(Language lang) const {
    const auto &items =
        instance.inputMethodManager().currentGroup().inputMethodList();
    return std::any_of(items.begin(), items.end(), [lang](const auto &item) {
      return item.name() == method(lang);
    });
  }
  uint32_t nextId = 0;
  LambdaInputContextPropertyFactory<State> states{
      [this](InputContext &) { return new State(channel, ++nextId); }};
  PopupClient popup{
      instance,
      [this](InputContext *ic, const Feedback &f) {
        auto &s = *ic->propertyFor(&states);
        if (!s.composing || sensitive(ic))
          return;
        refreshSettings(false);
        if (f.action == Action::Select) {
          if (s.gridIndex >= 0) {
            auto grid = candidateGridLayout(settings);
            int page = s.gridIndex - s.gridIndex % grid.size();
            dispatch(ic, s, Op::SelectAbsolute, uint32_t(page + f.index));
          } else {
            dispatch(ic, s, Op::Select, uint32_t(f.index));
          }
        } else if (f.action == Action::Previous || f.action == Action::Next) {
          if (s.gridIndex >= 0) {
            auto grid = candidateGridLayout(settings);
            int page = s.gridIndex - s.gridIndex % grid.size();
            int target = f.action == Action::Previous
                             ? std::max(0, page - grid.size())
                             : (s.gridPages > page / grid.size() + 1
                                    ? page + grid.size()
                                    : s.gridIndex);
            dispatch(ic, s, Op::Grid, uint32_t(target), 0);
          } else {
            dispatch(ic, s, Op::Key,
                     f.action == Action::Previous ? FcitxKey_Prior
                                                  : FcitxKey_Next);
          }
        } else if (f.action == Action::SegmentHit) {
          dispatch(ic, s, Op::SegmentHit, uint32_t(int32_t(f.index)));
        } else if (f.action == Action::MoveCaret) {
          dispatch(ic, s, Op::MoveCaret, uint32_t(f.index));
        }
      },
      [this](InputContext *ic, const Result &r, bool custom) {
        render(ic, r, custom);
      }};
  void display(InputContext *ic, State &state, const Result &r) {
    state.selected = r.candidates.empty() ? -1 : std::max(0, r.selected);
    state.candidates = static_cast<int>(r.candidates.size());
    state.gridIndex = r.grid ? r.selected : -1;
    state.gridPages = r.grid ? std::max(1, r.gridPages) : 1;
    state.segmented = r.segmented;
    state.ctrlDigit = r.ctrlDigit;
    state.rawPlaceholder = r.rawPlaceholder;
    state.composing =
        !r.preedit.empty() || !r.candidates.empty() || r.rawPlaceholder;
    if (!r.commit.empty()) {
      ic->commitString(r.commit);
      for (int i = 0; i < r.commitBack; ++i) {
        ic->forwardKey(Key(FcitxKey_Left), false);
        ic->forwardKey(Key(FcitxKey_Left), true);
      }
      if (r.commitBack == 0 && state.language != Language::English &&
          r.commit.size() <= 96) {
        state.lastWord = r.commit;
        state.lastWordAt = std::chrono::steady_clock::now();
        state.deletingWord = false;
        state.beforeDeletion.clear();
      } else {
        state.clearUndo();
      }
    }
    render(ic, r, popup.show(ic, r));
  }
  void render(InputContext *ic, const Result &r, bool custom) {
    auto &state = *ic->propertyFor(&states);
    auto &panel = ic->inputPanel();
    panel.reset();
    ++state.revision;
    if (r.rawPlaceholder && !custom)
      panel.setAuxUp(Text(r.preedit));
    if (!r.preedit.empty() && !r.rawPlaceholder) {
      Text text(r.preedit, TextFormatFlag::Underline);
      text.setCursor(std::clamp(r.cursor, 0, int(r.preedit.size())));
      if (ic->capabilityFlags().test(CapabilityFlag::Preedit))
        panel.setClientPreedit(text);
      else if (!custom)
        panel.setPreedit(text);
    }
    if (!custom && !r.candidates.empty()) {
      auto list = std::make_unique<CommonCandidateList>();
      list->setPageSize(r.candidates.size());
      std::vector<std::string> labels;
      for (size_t i = 0; i < r.candidates.size(); ++i)
        labels.push_back(std::to_string(i + 1) + ". ");
      list->setLabels(labels);
      list->setLayoutHint(settings.horizontal ? CandidateLayoutHint::Horizontal
                                              : CandidateLayoutHint::Vertical);
      const auto grid = candidateGridLayout(settings);
      const int pageStart =
          r.grid ? (r.selected - r.selected % grid.size()) : 0;
      const int localSel =
          r.grid ? std::clamp(r.selected - pageStart, 0,
                              int(r.candidates.size()) - 1)
                 : std::clamp(r.selected, 0, int(r.candidates.size()) - 1);
      for (uint32_t i = 0; i < r.candidates.size(); ++i) {
        list->append<Word>(
            r.candidates[i],
            [this, i, pageStart, isGrid = r.grid, id = state.id,
             revision = state.revision](InputContext *target) {
              auto s = target->propertyFor(&states);
              if (s->id == id && s->revision == revision && s->composing &&
                  !sensitive(target))
                dispatch(target, *s,
                         isGrid ? Op::SelectAbsolute : Op::Select,
                         uint32_t(pageStart + int(i)));
            });
      }
      list->setCursorIndex(localSel);
      panel.setCandidateList(std::move(list));
    }
    ic->updatePreedit();
    ic->updateUserInterface(UserInterfaceComponent::InputPanel);
  }
  bool dispatch(InputContext *ic, State &s, Op op, uint32_t key = 0,
                uint32_t mods = 0) {
    Request req{s.id, s.language, op, key, mods};
    if (op == Op::Key && !s.composing && !sensitive(ic)) {
      snapshot(ic, req, settings.personalLearning);
      if (!isTerminalApp(appName(ic->program())))
        req.snapshot |= 2u;
    }
    auto r = channel.request(req);
    if (!r) {
      std::cerr << "Finput: engine unavailable\n";
      display(ic, s, {});
      return false;
    }
    if (op == Op::CommitLetters && !r->handled)
      return false; // Preserve the current preedit and candidate selection.
    display(ic, s, *r);
    return r->handled;
  }

  int immersiveFd = -1;
  pid_t immersivePid = -1;
  std::unique_ptr<EventSourceIO> immersiveIo;
  std::string immersiveBuf;
  std::unique_ptr<EventSourceTime> immersiveTimeout;
  ICUUID immersiveTarget{};
  std::chrono::steady_clock::time_point immersiveDeadline{};
  std::unique_ptr<EventSourceTime> reapEditor;
  void checkEditorExit(bool shuttingDown = false) {
    if (immersivePid <= 0)
      return;
    auto status = ::waitpid(immersivePid, nullptr, WNOHANG);
    if (status == immersivePid || (status < 0 && errno == ECHILD)) {
      immersivePid = -1;
      return;
    }
    // The Fcitx event loop has already stopped during addon unload.
    if (shuttingDown)
      return;
    reapEditor = instance.eventLoop().addTimeEvent(
        CLOCK_MONOTONIC, fcitx::now(CLOCK_MONOTONIC) + 500000, 10000,
        [this](auto *, uint64_t) {
          checkEditorExit();
          return false;
        });
  }

  void closeImmersiveSocket(bool shuttingDown = false) {
    immersiveTimeout.reset();
    immersiveIo.reset();
    immersiveBuf.clear();
    if (immersiveFd >= 0) {
      ::close(immersiveFd);
      immersiveFd = -1;
    }
    checkEditorExit(shuttingDown);
  }
  void flushImmersiveCommit(InputContext *ic) {
    if (!immersiveTimeout || !ic || ic->uuid() != immersiveTarget ||
        !ic->hasFocus() || sensitive(ic))
      return;
    if (std::chrono::steady_clock::now() >= immersiveDeadline ||
        ::send(immersiveFd, "", 0, MSG_NOSIGNAL | MSG_DONTWAIT) < 0) {
      closeImmersiveSocket();
      return;
    }
    auto text = std::exchange(immersiveBuf, {});
    immersiveTimeout.reset();
    ic->commitString(text);
    ::send(immersiveFd, &immersiveAck, 1, MSG_NOSIGNAL | MSG_DONTWAIT);
    closeImmersiveSocket();
  }
  void launchImmersive(InputContext *ic) {
#ifdef FINPUT_SETTINGS_PATH
    if (!ic || sensitive(ic) || immersiveFd >= 0 || immersivePid > 0)
      return;
    const char *envPath = std::getenv("FINPUT_SETTINGS");
    std::string bin =
        (envPath && *envPath) ? envPath : FINPUT_SETTINGS_PATH;
    int sockets[2]{-1, -1};
    if (::socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, sockets) != 0)
      return;
    if (::fcntl(sockets[1], F_SETFD, 0) < 0) {
      ::close(sockets[0]);
      ::close(sockets[1]);
      return;
    }
    std::string fdArg = std::to_string(sockets[1]);
    std::string flagImm = "--immersive";
    std::string flagFd = "--commit-socket";
    char *argv[] = {bin.data(), flagImm.data(), flagFd.data(), fdArg.data(),
                    nullptr};
    pid_t pid = -1;
    if (::posix_spawn(&pid, bin.c_str(), nullptr, nullptr, argv, environ) != 0) {
      ::close(sockets[0]);
      ::close(sockets[1]);
      return;
    }
    ::close(sockets[1]);
    immersiveFd = sockets[0];
    immersivePid = pid;
    immersiveBuf.clear();
    immersiveTarget = ic->uuid();
    immersiveIo = instance.eventLoop().addIOEvent(
        immersiveFd, IOEventFlag::In, [this](auto *, int fd, auto) {
          char chunk[4096];
          ssize_t n = ::read(fd, chunk, sizeof chunk);
          if (n > 0) {
            if (immersiveBuf.size() + size_t(n) > immersiveLimit + 1) {
              closeImmersiveSocket();
              return false;
            }
            immersiveBuf.append(chunk, size_t(n));
            return true;
          }
          if (n < 0 && (errno == EINTR || errno == EAGAIN))
            return true;
          immersiveIo.reset();
          auto *target = instance.inputContextManager().findByUUID(immersiveTarget);
          // A clean half-close alone is insufficient: a crashed editor also
          // produces EOF. Require the final NUL and a live peer.
          if (n < 0 || immersiveBuf.size() < 2 || immersiveBuf.back() != 0 ||
              !target || immersiveBuf.find(char(0)) != immersiveBuf.size() - 1) {
            closeImmersiveSocket();
            return false;
          }
          immersiveBuf.pop_back();
          immersiveDeadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
          immersiveTimeout = instance.eventLoop().addTimeEvent(
              CLOCK_MONOTONIC, fcitx::now(CLOCK_MONOTONIC) + 5000000, 10000,
              [this](auto *, uint64_t) {
                closeImmersiveSocket();
                return false;
              });
          flushImmersiveCommit(target);
          return false;
        });
#else
    (void)ic;
#endif
  }

  std::vector<std::unique_ptr<HandlerTableEntry<EventHandler>>> watchers;
  bool active(InputContext *ic) const {
    auto name = instance.inputMethod(ic);
    return name == "finput" || name == "finput-ja" || name == "finput-en";
  }
  void focus(InputContext *ic) {
    if (!ic->hasFocus() || sensitive(ic))
      return;
    flushImmersiveCommit(ic);
    if (!active(ic))
      return;
    refreshSettings(true);
    auto &s = *ic->propertyFor(&states);
    s.clearKeys();
    s.clearUndo();
    auto name = appName(ic->program());
    auto mode = settings.defaultInputLanguage;
    for (const auto &[app, value] : settings.appInputModes)
      if (!name.empty() && appName(app) == name) {
        mode = value;
        break;
      }
    if (mode != "en" && mode != "ja" && mode != "zh") {
      enforceLanguage(ic, s);
      return;
    }
    auto lang = clampLanguage(mode == "en"   ? Language::English
                              : mode == "ja" ? Language::Japanese
                                             : Language::Chinese);
    if (available(lang) && instance.inputMethod(ic) != method(lang))
      instance.setCurrentInputMethod(ic, method(lang), true);
    else if (s.language != lang) {
      s.language = lang;
      if (s.composing)
        dispatch(ic, s, Op::Drop);
    }
  }
  void toggle(InputContext *ic, State &s, bool en) {
    if (!s.composing) {
      if (s.language == Language::English) {
        s.language = clampLanguage(s.previous);
      } else if (en) {
        s.previous = clampLanguage(s.language);
        s.language = Language::English;
      } else {
        if (!settings.bilingualEnabled())
          return;
        s.language = s.language == Language::Chinese ? Language::Japanese
                                                     : Language::Chinese;
      }
      // Keep the desktop indicator in sync when separate modes are
      // installed. A single-entry installation still supports the original
      // local shortcuts.
      dispatch(ic, s, Op::Drop);
      if (available(s.language) &&
          instance.inputMethod(ic) != method(s.language)) {
        instance.setCurrentInputMethod(ic, method(s.language), false);
      } else if (!popup.showMode(ic, s.language) && instance.inputMethodEntry(ic))
        instance.showInputMethodInformation(ic);
    }
  }
  void gesture(KeyEvent &event) {
    auto ic = event.inputContext();
    if (!event.isRelease())
      popup.dismissMode(ic);
    if (sensitive(ic) || !active(ic))
      return;
    refreshSettings();
    auto &state = *ic->propertyFor(&states);
    if (voice.handle(event, settings, state.composing,
                     state.language == Language::Japanese ? "ja" :
                     state.language == Language::English ? "en" : "zh")) {
      state.clearKeys();
      event.filterAndAccept();
      return;
    }
    bool switchEnabled = settings.bilingualEnabled();
    bool capsEnabled = switchEnabled && settings.switchShortcut == "CapsLock";
    bool chordEnabled = switchEnabled && settings.switchShortcut == "Alt+Shift";
    bool english = settings.englishShortcut == "Shift";
    if (!capsEnabled && !chordEnabled && !english)
      return;
    auto &s = *ic->propertyFor(&states);
    auto key = event.rawKey();
    auto sym = key.sym();
    bool caps = capsEnabled &&
                (sym == FcitxKey_Caps_Lock || sym == FcitxKey_Multi_key);
    bool shift = sym == FcitxKey_Shift_L || sym == FcitxKey_Shift_R;
    bool alt = sym == FcitxKey_Alt_L || sym == FcitxKey_Alt_R;
    bool chord = chordEnabled;
    auto now = std::chrono::steady_clock::now();
    if (event.isRelease()) {
      bool pair = chord && s.alt && s.shift && (shift || alt);
      bool tap = s.tap != FcitxKey_None && (s.tap == sym || pair) &&
                 now - s.pressed < std::chrono::milliseconds(500);
      bool wasLongHold = caps && s.longHoldConsumed;
      if (shift)
        s.shift = false;
      if (alt)
        s.alt = false;
      if (caps) {
        s.caps = false;
        s.longHoldConsumed = false;
        s.capsHoldTimer.reset();
      }
      s.tap = FcitxKey_None;
      if (wasLongHold) {
        event.filterAndAccept();
        return;
      }
      if (tap && (caps || pair || (shift && english))) {
        const bool englishTap = shift && !pair;
        if (!s.composing ||
            (englishTap && dispatch(ic, s, Op::CommitLetters)))
          toggle(ic, s, englishTap);
        if (caps)
          event.filterAndAccept();
        else
          event.filter();
      } else if (caps)
        event.filterAndAccept();
      return;
    }
    bool pair = chord && ((shift && s.alt) || (alt && s.shift));
    bool plain =
        !key.states().testAny(KeyStates(KeyState::Ctrl) | KeyState::Super |
                              KeyState::Alt | KeyState::Shift);
    if (caps && s.caps) {
      s.tap = FcitxKey_None;
      event.filterAndAccept();
      return;
    }
    if (!caps)
      s.capsHoldTimer.reset();
    if (caps)
      s.caps = true;
    if (shift)
      s.shift = true;
    if (alt)
      s.alt = true;
    if (caps && plain && !s.composing && !s.shift && !s.alt &&
        settings.immersiveEnabled) {
      auto targetUuid = ic->uuid();
      s.capsHoldTimer = instance.eventLoop().addTimeEvent(
          CLOCK_MONOTONIC, fcitx::now(CLOCK_MONOTONIC) + 450000, 10000,
          [this, targetUuid](EventSourceTime *, uint64_t) {
            auto *target =
                instance.inputContextManager().findByUUID(targetUuid);
            if (!target)
              return false;
            auto &st = *target->propertyFor(&states);
            if (st.caps && !st.shift && !st.alt && !st.composing &&
                target->hasFocus()) {
              st.longHoldConsumed = true;
              st.tap = FcitxKey_None;
              launchImmersive(target);
            }
            return false;
          });
    }
    if (s.caps && s.shift && sym >= 32 && sym <= 126 &&
        !key.states().testAny(KeyStates(KeyState::Ctrl) | KeyState::Super |
                              KeyState::Alt)) {
      s.tap = FcitxKey_None;
      if (s.composing && s.selected >= 0)
        dispatch(ic, s, s.gridIndex >= 0 ? Op::SelectAbsolute : Op::Select,
                 uint32_t(s.selected));
      if (!s.composing) {
        ic->commitString(utf8::UCS4ToUTF8(sym == 32 ? 0x3000 : sym + 0xfee0));
        event.filterAndAccept();
      }
      return;
    }
    bool candidate = (plain && (caps || (shift && english))) ||
                     (pair && !key.states().testAny(KeyStates(KeyState::Ctrl) |
                                                    KeyState::Super));
    s.tap = candidate && (!s.composing || (shift && !pair && !s.caps))
                ? sym
                : FcitxKey_None;
    s.pressed = now;
    if (caps)
      event.filterAndAccept();
    else if (shift && (english || s.caps || pair))
      event.filter(); // Forward the modifier without arming Fcitx's Shift
                      // trigger.
  }

public:
  explicit Addon(Instance &owner) : instance(owner) {
    refreshSettings(true);
    instance.inputContextManager().registerProperty("finputState", &states);
    watchers.emplace_back(instance.watchEvent(
        EventType::InputContextSwitchInputMethod,
        EventWatcherPhase::PostInputMethod, [this](Event &e) {
          auto &change = static_cast<InputContextSwitchInputMethodEvent &>(e);
          auto *ic = change.inputContext();
          if (!active(ic) || sensitive(ic) ||
              change.reason() == InputMethodSwitchedReason::CapabilityChanged) {
            popup.dismissMode(ic);
            return;
          }
          auto &s = *ic->propertyFor(&states);
          if (!s.composing)
            popup.showMode(ic, s.language);
        }));
    for (auto type : {EventType::InputContextFocusOut, EventType::InputContextSwitchInputMethod,
                      EventType::InputContextReset})
      watchers.emplace_back(instance.watchEvent(type, EventWatcherPhase::PreInputMethod,
          [this](Event &e) { voice.cancel(static_cast<InputContextEvent &>(e).inputContext()); }));
    watchers.emplace_back(instance.watchEvent(
        EventType::InputContextFocusIn, EventWatcherPhase::PostInputMethod,
        [this](Event &e) {
          focus(static_cast<InputContextEvent &>(e).inputContext());
        }));
    watchers.emplace_back(instance.watchEvent(
        EventType::InputContextKeyEvent, EventWatcherPhase::PreInputMethod,
        [this](Event &e) { gesture(static_cast<KeyEvent &>(e)); }));
    watchers.emplace_back(instance.watchEvent(
        EventType::InputContextCapabilityChanged,
        EventWatcherPhase::PostInputMethod, [this](Event &e) {
          auto ic = static_cast<InputContextEvent &>(e).inputContext();
          if (sensitive(ic)) {
            voice.cancel(ic);
            auto &s = *ic->propertyFor(&states);
            if (!s.composing && !active(ic))
              return;
            s.clearKeys();
            dispatch(ic, s, Op::Drop);
          }
        }));
  }
  ~Addon() override { closeImmersiveSocket(true); }
  void activate(const InputMethodEntry &entry,
                InputContextEvent &event) override {
    auto *ic = event.inputContext();
    auto &s = *ic->propertyFor(&states);
    refreshSettings(false);
    auto lang = clampLanguage(entry.uniqueName() == "finput-ja"
                                  ? Language::Japanese
                              : entry.uniqueName() == "finput-en"
                                  ? Language::English
                                  : Language::Chinese);
    if (lang != Language::English && !sensitive(ic))
      popup.start(ic);
    if (lang == Language::English && s.language != Language::English)
      s.previous = clampLanguage(s.language);
    bool changed = s.language != lang;
    s.language = lang;
    if (changed)
      s.clearKeys();
    if (changed && s.composing)
      dispatch(ic, s, Op::Drop);
  }
  void keyEvent(const InputMethodEntry &, KeyEvent &event) override {
    auto *ic = event.inputContext();
    auto key = event.key();
    if (event.isRelease() || key.isModifier())
      return;
    auto &s = *ic->propertyFor(&states);
    if (sensitive(ic)) {
      if (s.composing)
        dispatch(ic, s, Op::Drop);
      return;
    }
    refreshSettings(false);
    enforceLanguage(ic, s);
    if (custom.isValid() || key.states().test(KeyState::Ctrl)) {
      bool sw = isSwitchKey(key);
      bool en = isEnglishKey(key);
      if (sw || en) {
        toggle(ic, s, en);
        event.filterAndAccept();
        return;
      }
    }
    if (key.states().test(KeyState::Alt) || key.states().test(KeyState::Super))
      return;
    if (s.language == Language::English) {
      if (settings.autoPairSymbols && !isTerminalApp(appName(ic->program()))) {
        if (char closer = englishPairCloser(key.sym(), uint32_t(key.states()) & 5)) {
          if (key.sym() == '\'') {
            auto left = leftSurrounding(ic, 1);
            if (!left)
              return;
            if (!left->empty()) {
              unsigned char ch = static_cast<unsigned char>(left->back());
              if (ch == '_' || std::isalnum(ch))
                return;
            }
          }
          std::string paired{static_cast<char>(key.sym()), closer};
          ic->commitString(paired);
          ic->forwardKey(Key(FcitxKey_Left), false);
          ic->forwardKey(Key(FcitxKey_Left), true);
          event.filterAndAccept();
        }
      }
      return;
    }
    if (!s.composing) {
      auto now = std::chrono::steady_clock::now();
      if (!key.states().test(KeyState::Ctrl) && key.sym() == FcitxKey_BackSpace) {
        if (!s.lastWord.empty() &&
            now - s.lastWordAt <= std::chrono::seconds(5)) {
          if (!s.deletingWord) {
            auto left = leftSurrounding(ic, 64);
            if (left && left->size() >= s.lastWord.size() &&
                left->compare(left->size() - s.lastWord.size(),
                              s.lastWord.size(), s.lastWord) == 0) {
              s.beforeDeletion =
                  left->substr(0, left->size() - s.lastWord.size());
              s.deletingWord = true;
            } else {
              s.lastWord.clear();
            }
          }
        } else {
          s.lastWord.clear();
          s.deletingWord = false;
        }
        s.idleBoundary = true;
        return;
      }
      if (key.states().test(KeyState::Ctrl) || key.sym() < 33 ||
          key.sym() > 126) {
        if (key.sym() == FcitxKey_Return || key.sym() == FcitxKey_Tab ||
            key.sym() == FcitxKey_Delete ||
            (key.sym() >= FcitxKey_Home && key.sym() <= FcitxKey_Next)) {
          s.clearUndo();
          s.idleBoundary = true;
        }
        return;
      }
      if (std::exchange(s.idleBoundary, false)) {
        bool replacing = false;
        if (std::exchange(s.deletingWord, false) &&
            now - s.lastWordAt <= std::chrono::seconds(5)) {
          if (auto left = leftSurrounding(ic, 64)) {
            replacing = (*left == s.beforeDeletion) ||
                        (s.beforeDeletion.size() >= 32 &&
                         left->size() >= s.beforeDeletion.size() &&
                         left->compare(left->size() - s.beforeDeletion.size(),
                                       s.beforeDeletion.size(),
                                       s.beforeDeletion) == 0);
          }
        }
        s.lastWord.clear();
        s.beforeDeletion.clear();
        channel.request({s.id, s.language, Op::Reset, replacing ? 1u : 0u});
      }
    }
    uint32_t sym = key.sym();
    uint32_t mods = uint32_t(key.states()) & 5;
    if (sym == FcitxKey_ISO_Left_Tab) {
      sym = FcitxKey_Tab;
      mods |= 1;
    }
    if (s.composing && !mods && sym == FcitxKey_Down && s.candidates > 0 &&
        !s.segmented && s.gridIndex < 0) {
      if (dispatch(ic, s, Op::Grid, uint32_t(int32_t(-1)), 0))
        event.filterAndAccept();
      return;
    }
    if (s.composing && s.gridIndex >= 0) {
      const auto grid = candidateGridLayout(settings);
      const int index = s.gridIndex;
      const int page = index - index % grid.size();
      if (!mods) {
        if (sym == FcitxKey_Left || sym == FcitxKey_Right ||
            sym == FcitxKey_Up || sym == FcitxKey_Down) {
          int step = sym == FcitxKey_Left    ? -1
                     : sym == FcitxKey_Right ? 1
                     : sym == FcitxKey_Up    ? -grid.columns
                                             : grid.columns;
          int target = std::max(0, index + step);
          if (sym == FcitxKey_Up && index < grid.columns)
            target = index;
          int fallback = 0;
          if (sym == FcitxKey_Down) {
            if (s.candidates < grid.size()) {
              int last = page + s.candidates - 1;
              target = index / grid.columns == last / grid.columns
                           ? index
                           : std::min(target, last);
            } else if (target >= page + grid.size()) {
              fallback = target % grid.columns;
            }
          }
          if (dispatch(ic, s, Op::Grid, uint32_t(target), uint32_t(fallback)))
            event.filterAndAccept();
          return;
        }
        if (sym == FcitxKey_Prior || sym == FcitxKey_Next) {
          int target = sym == FcitxKey_Prior
                           ? std::max(0, page - grid.size())
                           : (s.gridPages > page / grid.size() + 1
                                  ? page + grid.size()
                                  : index);
          if (dispatch(ic, s, Op::Grid, uint32_t(target), 0))
            event.filterAndAccept();
          return;
        }
        int slot = (sym >= FcitxKey_1 && sym <= FcitxKey_9)
                       ? int(sym - FcitxKey_1)
                       : (sym == FcitxKey_0 ? 9 : -1);
        if (slot >= 0 && (!s.ctrlDigit || s.segmented) && slot < s.candidates) {
          if (dispatch(ic, s, Op::SelectAbsolute, uint32_t(page + slot), 0))
            event.filterAndAccept();
          return;
        }
        if (!s.segmented &&
            (sym == FcitxKey_space ||
             (sym == FcitxKey_Return && s.language != Language::Japanese))) {
          if (dispatch(ic, s, Op::SelectAbsolute, uint32_t(index), 0))
            event.filterAndAccept();
          return;
        }
        if (sym == FcitxKey_Escape) {
          if (dispatch(ic, s, Op::State))
            event.filterAndAccept();
          return;
        }
      }
      if (dispatch(ic, s, Op::GridKey, sym, mods))
        event.filterAndAccept();
      return;
    }
    if (dispatch(ic, s, Op::Key, sym, mods))
      event.filterAndAccept();
  }
  void reset(const InputMethodEntry &, InputContextEvent &event) override {
    auto ic = event.inputContext();
    auto &s = *ic->propertyFor(&states);
    s.clearKeys();
    dispatch(ic, s, Op::Drop);
  }
  static std::string subModeImpl(const State &s) {
    return s.language == Language::Chinese    ? "中"
           : s.language == Language::Japanese ? "あ"
                                              : "EN";
  }
  std::string subMode(const InputMethodEntry &, InputContext &ic) override {
    return subModeImpl(*ic.propertyFor(&states));
  }
};
class Factory final : public AddonFactory {
  AddonInstance *create(AddonManager *manager) override {
    return new Addon(*manager->instance());
  }
};
} // namespace finput
FCITX_ADDON_FACTORY_V2_BACKWARDS(finput, finput::Factory)
