#include "CandidateWindow.hpp"
#include "VoiceOverlayWindow.hpp"
#include "desktop.hpp"
#include <QDBusVirtualObject>
#include <algorithm>
#include <iostream>
#include <stdexcept>
#include <sys/un.h>
#include <unistd.h>
using namespace finput;
void check(bool ok, const char *why) {
  if (!ok)
    throw std::runtime_error(why);
}
int main(int argc, char **argv) try {
  bool position = argc == 2 && std::string_view(argv[1]) == "--gnome-position";
  if (position) {
    setenv("XDG_CURRENT_DESKTOP", "GNOME", 1);
    setenv("XDG_SESSION_TYPE", "wayland", 1);
  }
  bool live = argc == 2 && std::string_view(argv[1]) == "--outputs";
  if (!live)
    setenv("QT_QPA_PLATFORM", "offscreen", 1);
  else
    setenv("QT_IM_MODULE", "compose", 1);
  if (!live && !position) {
    // $DISPLAY names an X server only while something listens on it.
    unsetenv("DISPLAY");
    check(!xDisplayReachable(), "no $DISPLAY");
    setenv("DISPLAY", "", 1);
    check(!xDisplayReachable(), "empty $DISPLAY");
    setenv("DISPLAY", ":abc", 1);
    check(!xDisplayReachable(), "malformed $DISPLAY");
    setenv("DISPLAY", "localhost:0", 1);
    check(xDisplayReachable(), "remote $DISPLAY is not probed");
    // Listen on the abstract socket of a display number nobody else uses.
    int server = -1;
    std::string display, name;
    for (int number = 240; server < 0; ++number) {
      const std::string path = "/tmp/.X11-unix/X" + std::to_string(number);
      if (!access(path.c_str(), F_OK))
        continue;
      name = std::string(1, '\0') + path;
      sockaddr_un address{};
      address.sun_family = AF_UNIX;
      std::memcpy(address.sun_path, name.data(), name.size());
      server = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
      if (::bind(server, reinterpret_cast<sockaddr *>(&address),
                 offsetof(sockaddr_un, sun_path) + name.size()) == 0 &&
          ::listen(server, 16) == 0) {
        display = ":" + std::to_string(number);
        break;
      }
      close(server);
      server = -1;
    }
    check(server >= 0 && !display.empty(), "free display number");
    setenv("DISPLAY", display.c_str(), 1);
    check(xDisplayReachable(), "abstract X socket is reachable");
    setenv("DISPLAY", ("unix:" + display.substr(1)).c_str(), 1);
    check(xDisplayReachable(), "unix host is local");
    setenv("DISPLAY", (display + ".0").c_str(), 1);
    check(xDisplayReachable(), "screen suffix is ignored");
    close(server);
    check(!xDisplayReachable(), "closed X socket is unreachable");
    unsetenv("DISPLAY");
  }
  QApplication app(argc, argv);
  for (double scale : {1., 1.25, 1.5, 1.6, 2.}) {
    QRect left(-1280, -240, 1280, 720), right(0, 0, 1920, 1080);
    Anchor a{1, qRound(1270 * scale), qRound(700 * scale), qRound(20 * scale),
             Placement::Relative, scale};
    auto caret = logicalCaret(a, left.topLeft());
    check(caret == QRect(-10, 460, 1, 20), "scaled relative caret");
    auto pos = ui::popupPosition(left, caret, QSize(420, 100));
    check(left.contains(QRect(pos, QSize(420, 100))) && pos.y() < caret.y(),
          "left screen bounds");
    check(screenDistance(left, {-1, -241}) < screenDistance(right, {-1, -241}),
          "nearest monitor in gap");
  }
  Settings prefs;
  prefs.pageSize = 7;
  prefs.candidateLines = 2;
  prefs.theme = "Light";
  prefs.emoji = false;
  auto config = defaultSettingsPath();
  check(saveSettings(config, prefs), "save config");
  Engine engine(getenv("FINPUT_DATA"), getenv("FINPUT_PROFILE"));
  auto key = [&](uint32_t k, uint32_t mods = 0,
                 Language lang = Language::Chinese) {
    return engine.process({1, lang, Op::Key, k, mods});
  };
  key('s');
  key('h');
  auto r = key('i');
  check(r.candidates.size() == 14, "two rows of seven");
  check(r.hint == MenuHint::SegmentOnly, "Tab segment hint");
  check(r.pinyinCaret == 3, "Chinese pinyin caret at end");
  check(key(0xff56).candidates.front() != r.candidates.front(), "next page");
  check(key(0xff55).candidates == r.candidates, "previous page");

  int pair[2];
  check(socketpair(AF_UNIX, SOCK_SEQPACKET, 0, pair) == 0, "socketpair");
  Popup popup(pair[1]);
  auto response = [&] {
    Feedback f{};
    check(transfer(pair[0], &f, sizeof f, false, MSG_DONTWAIT) == sizeof f,
          "popup response");
    return f;
  };
  check(response().action == Action::Ready, "startup");
  auto bounds = popup.screen()->geometry();
  auto frame = [&](const Result &res, uint64_t serial = 42,
                   Placement placement = Placement::Global, ModeIcon icon = ModeIcon::None) {
    auto packet = popupPacket(
        {serial, bounds.right() - 4, bounds.bottom() - 9, 16, placement, 1, icon},
        res);
    check(transfer(pair[0], packet.data(), packet.size(), true) ==
              ssize_t(packet.size()),
          "frame");
    for (int i = 0; i < 4; ++i)
      app.processEvents();
  };
  if (position) {
    struct Origin : QDBusVirtualObject {
      int x = 40;
      QString introspect(const QString &) const override { return {}; }
      bool handleMessage(const QDBusMessage &msg, const QDBusConnection &bus) override {
        if (msg.interface() != "org.finput.Position" || msg.member() != "GetOrigin")
          return false;
        return bus.send(msg.createReply(QVariantList{true, x, 100}));
      }
    } service;
    auto bus = QDBusConnection::sessionBus();
    check(bus.registerService("org.gnome.Shell") &&
              bus.registerVirtualObject("/org/finput/Position", &service),
          "mock GNOME position service");
    auto packet = popupPacket({1, 60, 80, 32, Placement::Relative, 2}, r);
    check(transfer(pair[0], packet.data(), packet.size(), true) == ssize_t(packet.size()),
          "relative frame");
    auto waitFor = [&](auto placed) {
      QElapsedTimer wait;
      wait.start();
      while (wait.elapsed() < 1500) {
        app.processEvents();
        if (popup.isVisible() && placed(popup.position()))
          return true;
        usleep(5000);
      }
      return false;
    };
    check(waitFor([](QPoint p) { return p == QPoint(70, 160); }), "GNOME relative caret");
    service.x += 50;
    check(waitFor([](QPoint p) { return p == QPoint(120, 160); }), "GNOME window move");
    bus.unregisterObject("/org/finput/Position");
    check(waitFor([&](QPoint p) { return p.y() == bounds.bottom() - popup.height() - 55; }),
          "GNOME extension disabled");
    return 0;
  }
  if (live) {
    const auto screens = app.screens();
    check(screens.size() == 2, "expected two outputs");
    for (auto *output : {screens[0], screens[1], screens[0]}) {
      bounds = output->geometry();
      frame(r);
      QElapsedTimer clock;
      clock.start();
      while (clock.elapsed() < 500) {
        app.processEvents();
        usleep(5000);
      }
      std::cout << "target " << output->name().toStdString() << " actual "
                << popup.screen()->name().toStdString() << " scale "
                << popup.devicePixelRatio() << std::endl;
      check(popup.isExposed() && popup.screen() == output, "wrong layer output");
    }
    return 0;
  }
  auto buildCard = [&](const Result &res, const Settings &st) {
    ui::CardOptions opts;
    opts.reading = QString::fromStdString(res.preedit);
    for (const auto &w : res.candidates)
      opts.words.append(QString::fromStdString(w));
    for (uint8_t m : res.marks)
      opts.marks.append(m);
    opts.layout = QString::fromStdString(res.layout);
    opts.family = QString::fromStdString(st.candidateFont);
    opts.points = st.candidateFontSize;
    opts.horizontal = st.horizontal;
    opts.perLine = st.pageSize;
    opts.available = std::min(1200, bounds.width() - 16);
    opts.selected = res.selected;
    opts.grid = res.grid;
    opts.gridPages = res.gridPages;
    opts.pinyinCaret = res.pinyinCaret;
    opts.hint = res.hint;
    opts.japaneseUi = ui::isJapaneseUi(st.uiLanguage);
    return ui::CandidateCard(opts);
  };
  auto clickAt = [&](QPoint pt) {
    QMouseEvent mouse(QEvent::MouseButtonPress, pt, popup.mapToGlobal(pt),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    app.sendEvent(&popup, &mouse);
  };

  // Compact 2x7 popup
  frame(r, 42);
  auto layout = buildCard(r, prefs);
  check(popup.isVisible() && popup.size() == layout.size, "actual popup size");
  check(popup.geometry().right() < bounds.right() &&
            popup.geometry().bottom() < bounds.bottom() - 9,
        "edge avoidance");
  check(layout.cells[7].top() > layout.cells[6].bottom(), "line break");
  auto shot = popup.screen()->grabWindow(popup.winId());
  check(!shot.isNull() && shot.save("candidate-2x7.png"),
        "offscreen popup capture");

  // Click candidate 14
  clickAt(layout.cells[13].center());
  auto click = response();
  check(click.action == Action::Select && click.index == 13 &&
            click.serial == 42,
        "click 14");

  // Mouse wheel
  QWheelEvent wheel(layout.cells[0].center(), layout.cells[0].center(), {},
                    QPoint(0, -120), Qt::NoButton, Qt::NoModifier,
                    Qt::NoScrollPhase, false);
  app.sendEvent(&popup, &wheel);
  check(response().action == Action::Next, "wheel");

  // Click Tab segment hint in header
  check(!layout.hints.isEmpty() && layout.hints.last().unit == 0,
        "Tab segment hint present");
  clickAt(layout.hints.last().rect.center());
  auto tabClick = response();
  check(tabClick.action == Action::SegmentHit && tabClick.index == 0,
        "click Tab hint sends SegmentHit(0)");

  // Click reading text to move caret
  clickAt(QPoint(layout.readingRect.left() + 2, layout.readingRect.center().y()));
  auto caretClick = response();
  check(caretClick.action == Action::MoveCaret && caretClick.index == 0,
        "click reading sends MoveCaret");

  // --- Expanded Grid (7x5 = 35 candidates) ---
  auto g = engine.process(
      {1, Language::Chinese, Op::Grid, uint32_t(int32_t(-1)), 0});
  check(g.grid && g.candidates.size() == 35 && g.selected == 0 &&
            g.gridPages >= 2,
        "expand 7x5 grid");
  frame(g, 43);
  auto gridCard = buildCard(g, prefs);
  check(popup.isVisible() && popup.size() == gridCard.size, "grid popup size");
  check(gridCard.cells.size() == 35 &&
            gridCard.cells[34].top() > gridCard.cells[27].bottom() &&
            gridCard.totalPages >= 2,
        "grid 5-row layout and page dots");
  auto gridShot = popup.screen()->grabWindow(popup.winId());
  check(!gridShot.isNull() && gridShot.save("candidate-grid-7x5.png"),
        "grid offscreen capture");

  // Navigate to second page of grid
  auto g2 = engine.process({1, Language::Chinese, Op::Grid, 35, 0});
  check(g2.grid && g2.selected == 35 && !g2.candidates.empty() &&
            g2.candidates.front() != g.candidates.front(),
        "grid page 2");
  frame(g2, 44);
  auto gridCard2 = buildCard(g2, prefs);
  check(gridCard2.currentPage == 1 && gridCard2.localSelected == 0,
        "grid page 2 state");

  // Click candidate in grid & commit via SelectAbsolute
  clickAt(gridCard2.cells[0].center());
  auto gridClick = response();
  check(gridClick.action == Action::Select && gridClick.index == 0 &&
            gridClick.serial == 44,
        "click grid candidate");
  auto pickedGrid = engine.process(
      {1, Language::Chinese, Op::SelectAbsolute, uint32_t(35 + gridClick.index)});
  check(pickedGrid.commit == g2.candidates[0], "commit absolute grid candidate");

  // --- Clause Studio (Tab segmentation) ---
  for (char c : std::string("jintiantianqi"))
    key(uint32_t(c));
  auto st = engine.process({1, Language::Chinese, Op::SegmentHit, 0});
  check(st.segmented && !st.layout.empty() && !st.candidates.empty(),
        "enter Clause Studio via SegmentHit");
  frame(st, 45);
  auto studioCard = buildCard(st, prefs);
  check(studioCard.studio.active && studioCard.studioChips.size() >= 2,
        "Studio 4-zone card layout");
  check(popup.isVisible() && popup.size() == studioCard.size,
        "Studio popup size");
  auto studioShot = popup.screen()->grabWindow(popup.winId());
  check(!studioShot.isNull() && studioShot.save("candidate-studio.png"),
        "Studio offscreen capture");

  // Click shrink/expand handles and inactive clause chip
  bool testedHandles = false, testedInactive = false;
  for (int i = 0; i < studioCard.studioChips.size(); ++i) {
    const auto &chip = studioCard.studioChips[i];
    if (!chip.shrinkBox.isEmpty() && !chip.expandBox.isEmpty()) {
      clickAt(chip.shrinkBox.center());
      auto sh = response();
      check(sh.action == Action::SegmentHit && sh.index == StudioAction::Shrink,
            "click Studio shrink handle");
      clickAt(chip.expandBox.center());
      auto ex = response();
      check(ex.action == Action::SegmentHit && ex.index == StudioAction::Expand,
            "click Studio expand handle");
      testedHandles = true;
    } else if (i < studioCard.studio.clauses.size() &&
               !studioCard.studio.clauses[i].punct &&
               !studioCard.studio.clauses[i].active && !testedInactive) {
      clickAt(chip.box.center());
      auto fc = response();
      check(fc.action == Action::SegmentHit &&
                fc.index == StudioAction::focusClause(chip.clauseIndex),
            "click inactive Studio clause focuses it");
      testedInactive = true;
    }
  }
  check(testedHandles && testedInactive, "tested Studio handles and clause focus");

  // Native popup in Studio mode carries handles, clauses, and candidates
  frame(st, 56, Placement::Native);
  {
    Paint paint{};
    int file = -1;
    check(paintMessage(pair[0], paint, file, false) == sizeof paint &&
              file >= 0 && paint.feedback.serial == 56 && paint.count > 0 &&
              lseek(file, 0, SEEK_END) ==
                  paint.width * paint.height * 4 * pixelScale * pixelScale &&
              !popup.isVisible(),
          "native Studio pixel buffer");
    bool hasShrink = false, hasCand = false;
    for (int i = 0; i < paint.count; ++i) {
      if (paint.targets[i].action == Action::SegmentHit &&
          paint.targets[i].index == StudioAction::Shrink)
        hasShrink = true;
      if (paint.targets[i].action == Action::Select &&
          paint.targets[i].index == 0)
        hasCand = true;
    }
    check(hasShrink && hasCand, "native Studio targets include handle and candidate");
    close(file);
  }
  engine.process({1, Language::Chinese, Op::Reset});

  // --- vv raw mode placeholder keeps popup visible with 0 candidates ---
  key('v');
  auto raw = key('v');
  check(raw.rawPlaceholder && raw.hint == MenuHint::RawMode &&
            raw.candidates.empty(),
        "vv raw placeholder state");
  frame(raw, 46);
  check(popup.isVisible(), "vv raw placeholder shows popup");
  engine.process({1, Language::Chinese, Op::Reset});

  // --- Vertical Dark mode + Native 45-candidate grid ---
  prefs.horizontal = false;
  prefs.theme = "Dark";
  prefs.pageSize = 9;
  check(saveSettings(config, prefs), "vertical dark config");
  usleep(260000); // Past Engine's 250 ms settings stat throttle.
  key('s');
  key('h');
  auto rDark = key('i');
  auto g45 = engine.process(
      {1, Language::Chinese, Op::Grid, uint32_t(int32_t(-1)), 0});
  check(g45.grid && g45.candidates.size() == 45, "45 candidates in 5x9 grid");
  frame(g45, 57, Placement::Native);
  {
    Paint paint{};
    int file = -1;
    check(paintMessage(pair[0], paint, file, false) == sizeof paint &&
              file >= 0 && paint.feedback.serial == 57 &&
              lseek(file, 0, SEEK_END) ==
                  paint.width * paint.height * 4 * pixelScale * pixelScale &&
              !popup.isVisible(),
          "native 45-candidate grid buffer");
    int selectCount = 0;
    for (int i = 0; i < paint.count; ++i)
      if (paint.targets[i].action == Action::Select)
        ++selectCount;
    check(selectCount == 45, "all 45 grid cells present in native targets");
    close(file);
  }
  frame({});
  check(!popup.isVisible(), "dismiss");

  std::vector<std::vector<char>> icons;
  uint64_t serial = 60;
  for (auto icon : {ModeIcon::Chinese, ModeIcon::Japanese, ModeIcon::English}) {
    frame({}, ++serial, Placement::Native, icon);
    Paint paint{};
    int file = -1;
    check(paintMessage(pair[0], paint, file, false) == sizeof paint &&
              file >= 0 && paint.count == 0 && paint.width == 22 &&
              paint.height == 22,
          "native mode icon");
    std::vector<char> pixels(paint.width * paint.height * 4 * pixelScale *
                             pixelScale);
    check(read(file, pixels.data(), pixels.size()) == ssize_t(pixels.size()) &&
              std::any_of(pixels.begin(), pixels.end(),
                          [](char x) { return x; }) &&
              std::find(icons.begin(), icons.end(), pixels) == icons.end(),
          "distinct visible mode icons");
    close(file);
    icons.push_back(std::move(pixels));
  }
  frame({}, ++serial, Placement::Global, ModeIcon::Chinese);
  check(popup.isVisible() && popup.size() == QSize(16, 16) &&
            bounds.contains(popup.geometry()) &&
            popup.flags().testFlag(Qt::WindowTransparentForInput),
        "click-through mode icon inside screen");
  QEventLoop loop;
  QTimer::singleShot(1300, &loop, &QEventLoop::quit);
  loop.exec();
  auto dismissed = response();
  check(!popup.isVisible() && dismissed.action == Action::DismissIcon &&
            dismissed.serial == serial,
        "mode icon fade out");
  frame({}, ++serial, Placement::Global, ModeIcon::English);
  frame(r, ++serial);
  check(popup.isVisible() && popup.width() > 16 &&
            !popup.flags().testFlag(Qt::WindowTransparentForInput),
        "typing replaces mode icon with interactive candidates");
  frame({}, ++serial);

  // Stress test 45 long words in both horizontal and vertical grid
  for (bool horizontal : {false, true}) {
    ui::CardOptions opts;
    opts.reading = "ceshi";
    for (int i = 0; i < 45; ++i)
      opts.words.append("这是一条非常长的测试候选词");
    opts.family = "Noto Sans CJK SC";
    opts.points = 16;
    opts.horizontal = horizontal;
    opts.perLine = 9;
    opts.available = 900;
    opts.grid = true;
    opts.gridPages = 2;
    ui::CandidateCard bigGrid(opts);
    check(bigGrid.cells.size() == 45 && bigGrid.size.width() <= 900, "45 fit");
    for (int i = 0; i < 45; ++i)
      check(bigGrid.hit(bigGrid.cells[i].center()) == i &&
                QRect(QPoint(), bigGrid.size).contains(bigGrid.cells[i]),
            "45-grid hit mapping");
  }
  // Seasonal effects rendering check (Sakura, Firefly, Ginkgo dark, Christmas)
  {
    ui::CardOptions fxOpts;
    fxOpts.reading = "nihao";
    fxOpts.words = {"你好", "拟好", "尼好", "你号", "逆浩", "泥嚎", "你豪"};
    fxOpts.marks = {ModelWordMark, NoMark, UserWordMark, LearnedWordMark,
                    CompletionMark, NoMark, NoMark};
    fxOpts.family = "Noto Sans CJK SC";
    fxOpts.points = 12;
    fxOpts.horizontal = true;
    fxOpts.perLine = 7;
    fxOpts.available = 800;
    fxOpts.hint = MenuHint::SegmentOnly;
    ui::CandidateCard fxCard(fxOpts);
    struct FxCase {
      ui::SeasonalEffect fx;
      bool dark;
      const char *scheme;
      const char *file;
    };
    const FxCase cases[] = {
        {ui::SeasonalEffect::Sakura, false, "Sakura", "candidate-fx-sakura.png"},
        {ui::SeasonalEffect::Firefly, true, "Green", "candidate-fx-firefly.png"},
        {ui::SeasonalEffect::Ginkgo, true, "Amber", "candidate-fx-ginkgo.png"},
        {ui::SeasonalEffect::Christmas, true, "Indigo",
         "candidate-fx-christmas.png"},
    };
    for (const auto &c : cases) {
      QImage img(fxCard.size * 2, QImage::Format_ARGB32_Premultiplied);
      img.setDevicePixelRatio(2);
      img.fill(Qt::transparent);
      QPainter painter(&img);
      fxCard.paint(painter, ui::buildPalette(c.scheme, c.dark), -1, c.fx, 2.5);
      check(img.save(c.file), c.file);
    }
  }

  // VoiceOverlayWindow rendering check across all Windows-parity states
  {
    VoiceOverlayWindow vo(-1);
    std::array<float, 16> bands{};
    for (size_t i = 0; i < bands.size(); ++i)
      bands[i] = 0.25f + 0.55f * float((i * 5) % 11) / 10.0f;
    vo.setLevels(bands, 0.65f);

    auto nonEmpty = [](const QImage &img) {
      if (img.width() < 200 || img.height() < 60)
        return false;
      int nonTransparent = 0;
      for (int y = 0; y < img.height(); y += 2)
        for (int x = 0; x < img.width(); x += 2)
          if (qAlpha(img.pixel(x, y)) > 20)
            ++nonTransparent;
      return nonTransparent > 500;
    };

    vo.setState(VoiceOverlayState::Loading);
    check(nonEmpty(vo.renderSnapshot(200)), "voice overlay loading");
    vo.setState(VoiceOverlayState::RecordingHold);
    check(nonEmpty(vo.renderSnapshot(250)), "voice overlay recording hold");
    vo.setState(VoiceOverlayState::RecordingToggle);
    check(nonEmpty(vo.renderSnapshot(300)), "voice overlay recording toggle");
    vo.setState(VoiceOverlayState::RecordingHold, QStringLiteral("实时识别草稿"));
    check(nonEmpty(vo.renderSnapshot(350)), "voice overlay draft");
    vo.setState(VoiceOverlayState::Transcribing);
    check(nonEmpty(vo.renderSnapshot(200)), "voice overlay transcribing");
    vo.showPreview(QStringLiteral("语音识别结果预览"));
    check(nonEmpty(vo.renderSnapshot(200)), "voice overlay preview");
    vo.showNotice(QStringLiteral("请先下载离线语音模型"));
    check(nonEmpty(vo.renderSnapshot(200)), "voice overlay notice");
    vo.hideImmediate();
    check(vo.currentRenderState() == VoiceOverlayState::Hidden, "voice overlay hidden");
  }

  close(pair[0]);
  close(pair[1]);
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
