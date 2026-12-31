#pragma once
#include "CandidateCard.hpp"
#include "paint.hpp"
#include "settings.hpp"
#include <QApplication>
#include <QCursor>
#include <QElapsedTimer>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QProcess>
#include <QRasterWindow>
#include <QScreen>
#include <QSocketNotifier>
#include <QStyleHints>
#include <QTimer>
#include <sys/mman.h>
#ifdef FINPUT_LAYER
#include <LayerShellQt/Window>
#endif

namespace finput {
class Popup final : public QRasterWindow {
  Anchor anchor{};
  Result current{};
  int hoverId = -1;
  Settings settings;
  uint64_t stamp = 0;
  uint64_t themesStamp = 0;
  ui::Palette pal;
  QString scheme;
  ui::SeasonalEffect effect = ui::SeasonalEffect::None;
  ui::ThemeRuntime themeRuntime;
  QMargins cardOuter;
  std::optional<ui::CandidateCard> card;
  QSocketNotifier socket;
  QTimer timer;
  QTimer animTimer;
  QElapsedTimer animClock;
  QProcess windowInfo;
  std::optional<QPoint> origin;
  unsigned generation = 0, queried = 0;
  bool locating = false;

  static bool hasContent(const Result &r) {
    return !r.candidates.empty() || r.rawPlaceholder ||
           (r.segmented && !r.preedit.empty());
  }
  static Action toAction(ui::CardHitKind kind) {
    switch (kind) {
    case ui::CardHitKind::Candidate:
      return Action::Select;
    case ui::CardHitKind::SegmentHit:
      return Action::SegmentHit;
    case ui::CardHitKind::MoveCaret:
      return Action::MoveCaret;
    case ui::CardHitKind::None:
      break;
    }
    return Action::Ready;
  }
  void locate() {
    if (anchor.placement != Placement::Relative || !hasContent(current) ||
        !qEnvironmentVariableIsSet("HYPRLAND_INSTANCE_SIGNATURE") ||
        windowInfo.state() != QProcess::NotRunning)
      return;
    queried = generation;
    if (!origin && !isVisible()) {
      locating = true;
      QTimer::singleShot(70, this, [this, expected = generation] {
        if (generation == expected && locating) {
          locating = false;
          refresh();
        }
      });
    }
    windowInfo.start("hyprctl", {"-j", "activewindow"});
  }
#ifdef FINPUT_LAYER
  LayerShellQt::Window *layer = nullptr;
#endif
  void reply(Action action, int index = 0) {
    Feedback f{anchor.serial, action, index};
    if (transfer(socket.socket(), &f, sizeof f, true, MSG_DONTWAIT) != sizeof f)
      QCoreApplication::quit();
  }
  bool paintNative() {
    auto size = card->totalSize(cardOuter);
    auto regions = card->nativeTargets(maxPaintTargets);
    Paint msg{{anchor.serial, Action::Paint, 0},
              size.width(),
              size.height(),
              int(regions.size()),
              {}};
    for (int i = 0; i < msg.count; ++i) {
      const auto &r = regions[i];
      msg.targets[i] = {r.rect.x() + cardOuter.left(),
                        r.rect.y() + cardOuter.top(), r.rect.width(),
                        r.rect.height(), toAction(r.kind), r.index};
    }
    int fd = memfd_create("finput-card", MFD_CLOEXEC);
    if (fd < 0)
      return false;
    size *= pixelScale;
    auto bytes = size.width() * size.height() * 4;
    void *data = MAP_FAILED;
    if (!ftruncate(fd, bytes))
      data = mmap(nullptr, bytes, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    bool ok = false;
    if (data != MAP_FAILED) {
      {
        QImage image(static_cast<uchar *>(data), size.width(), size.height(),
                     QImage::Format_ARGB32_Premultiplied);
        image.setDevicePixelRatio(pixelScale);
        image.fill(Qt::transparent);
        QPainter painter(&image);
        card->paint(painter, pal, -1, effect, animClock.elapsed() * 0.001,
                    &themeRuntime, cardOuter);
      }
      munmap(data, bytes);
      ok = paintMessage(socket.socket(), msg, fd, true) == sizeof msg;
    }
    ::close(fd);
    return ok;
  }
  void refresh() {
    if (!hasContent(current) ||
        (locating && anchor.placement == Placement::Relative))
      return;
    auto path = defaultSettingsPath();
    auto next = settingsFileStamp(path);
    if (next != stamp) {
      settings = next ? loadSettings(path) : Settings{};
      stamp = next;
    }
    bool dark = settings.theme == "Dark" ||
                (settings.theme == "System" && ui::isSystemDark());
    auto themesDir = userThemesDir(path);
    themesStamp = ui::themesDirStamp(themesDir);
    themeRuntime.sync(settings, themesDir, dark);
    scheme = ui::effectiveColorScheme(settings.colorScheme, settings.colorSeed);
    effect = themeRuntime.seasonalEffect();
    pal = themeRuntime.palette();
    QRect caret(anchor.x, anchor.y, 1, std::max(anchor.height, 1));
    bool located = anchor.placement == Placement::Global;
    if (anchor.placement == Placement::Relative && origin) {
      // Fcitx reports surface pixels, Hyprland reports logical window origins.
      if (anchor.scale > 0)
        caret = QRect(qRound(anchor.x / anchor.scale),
                      qRound(anchor.y / anchor.scale), 1,
                      std::max(1, qRound(anchor.height / anchor.scale)));
      caret.translate(*origin);
      located = true;
    }
    auto *output =
        located ? QGuiApplication::screenAt(caret.topLeft()) : nullptr;
    if (!output)
      output = screen();
    auto bounds = output->geometry();

    ui::CardOptions opts;
    opts.reading = QString::fromStdString(current.preedit);
    for (const auto &w : current.candidates)
      opts.words.append(QString::fromStdString(w));
    for (uint8_t m : current.marks)
      opts.marks.append(m);
    opts.layout = QString::fromStdString(current.layout);
    opts.family = QString::fromStdString(settings.candidateFont);
    opts.points = settings.candidateFontSize;
    opts.horizontal = settings.horizontal;
    opts.perLine = settings.pageSize;
    opts.available = std::min(1200, bounds.width() - 16);
    opts.selected = current.selected;
    opts.grid = current.grid;
    opts.gridPages = current.gridPages;
    opts.pinyinCaret = current.pinyinCaret;
    opts.hint = current.hint;
    opts.japaneseUi = ui::isJapaneseUi(settings.uiLanguage);

    cardOuter = themeRuntime.outerMargins(pal.dark);
    card.emplace(opts);
    if (anchor.placement == Placement::Native) {
      if (isVisible())
        hide();
      if (themeRuntime.wantsAnimation()) {
        int ms = std::max(50, themeRuntime.animationIntervalMs());
        if (!animTimer.isActive() || animTimer.interval() != ms)
          animTimer.start(ms);
      } else {
        animTimer.stop();
      }
      if (!paintNative())
        QCoreApplication::quit();
      return;
    }
    auto size = card->totalSize(cardOuter);
    auto pos =
        located ? ui::popupPosition(bounds.adjusted(6, 6, -6, -6), caret,
                                    card->size, cardOuter)
                : QPoint(bounds.center().x() - size.width() / 2,
                         bounds.bottom() - size.height() - 55);
    resize(size);
#ifdef FINPUT_LAYER
    if (layer) {
      if (located)
        layer->setScreen(output);
      layer->setWantsToBeOnActiveScreen(!located);
      layer->setDesiredSize(size);
      if (located) {
        layer->setAnchors(
            LayerShellQt::Window::Anchors(LayerShellQt::Window::AnchorLeft) |
            LayerShellQt::Window::AnchorTop);
        layer->setMargins(
            QMargins(pos.x() - bounds.left(), pos.y() - bounds.top(), 0, 0));
      } else {
        layer->setAnchors(LayerShellQt::Window::AnchorBottom);
        layer->setMargins(QMargins(0, 0, 0, 56));
      }
    } else
#endif
      setPosition(pos);
    show();
    if (themeRuntime.wantsAnimation()) {
      int ms = themeRuntime.animationIntervalMs();
      if (!animTimer.isActive() || animTimer.interval() != ms)
        animTimer.start(ms);
    } else {
      animTimer.stop();
    }
    update();
  }
  void receive() {
    char buf[packetLimit + sizeof(Anchor)];
    auto n = transfer(socket.socket(), buf, sizeof buf, false);
    if (n < ssize_t(sizeof(Anchor)) || n > ssize_t(sizeof buf)) {
      QCoreApplication::quit();
      return;
    }
    memcpy(&anchor, buf, sizeof anchor);
    auto r = decode({buf + sizeof anchor, size_t(n) - sizeof anchor});
    if (!r || !hasContent(*r)) {
      hide();
      timer.stop();
      animTimer.stop();
      ++generation;
      locating = false;
      origin.reset();
      current = {};
      card.reset();
      return;
    }
    current = std::move(*r);
    hoverId = -1;
    if (!origin)
      locate();
    refresh();
    if (!timer.isActive())
      timer.start(250);
  }
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(QRect(QPoint(), size()), Qt::transparent);
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    if (card)
      card->paint(p, pal, hoverId, effect, animClock.elapsed() * 0.001,
                  &themeRuntime, cardOuter);
  }
  bool event(QEvent *e) override {
    if (e->type() == QEvent::Leave && hoverId != -1) {
      hoverId = -1;
      unsetCursor();
      update();
    }
    return QRasterWindow::event(e);
  }
  void mouseMoveEvent(QMouseEvent *e) override {
    const QPoint local =
        e->position().toPoint() - QPoint(cardOuter.left(), cardOuter.top());
    const bool insideCard = card && QRect(QPoint(), card->size).contains(local);
    auto hit = insideCard ? card->hitTarget(local) : ui::CardHit{};
    if (hit.kind == ui::CardHitKind::MoveCaret)
      setCursor(Qt::IBeamCursor);
    else if (hit.kind != ui::CardHitKind::None)
      setCursor(Qt::PointingHandCursor);
    else
      unsetCursor();
    if (hoverId != hit.hoverId) {
      hoverId = hit.hoverId;
      update();
    }
  }
  void mousePressEvent(QMouseEvent *e) override {
    if (!card || e->button() != Qt::LeftButton)
      return;
    const QPoint local =
        e->position().toPoint() - QPoint(cardOuter.left(), cardOuter.top());
    if (!QRect(QPoint(), card->size).contains(local))
      return;
    auto hit = card->hitTarget(local);
    if (hit.kind != ui::CardHitKind::None)
      reply(toAction(hit.kind), hit.index);
  }
  void mouseDoubleClickEvent(QMouseEvent *e) override {
    if (!card)
      return;
    const QPoint local =
        e->position().toPoint() - QPoint(cardOuter.left(), cardOuter.top());
    if (!QRect(QPoint(), card->size).contains(local))
      return;
    bool right = e->button() == Qt::RightButton;
    if (!right && e->button() != Qt::LeftButton)
      return;
    if (!right && card->hitTarget(local).kind != ui::CardHitKind::None)
      return;
    if (themeRuntime.handlesDoubleClick(right) &&
        themeRuntime.applyDoubleClick(right, settings)) {
      auto path = defaultSettingsPath();
      saveSettings(path, settings);
      stamp = settingsFileStamp(path);
      refresh();
    }
  }
  void wheelEvent(QWheelEvent *e) override {
    if (e->angleDelta().y())
      reply(e->angleDelta().y() > 0 ? Action::Previous : Action::Next);
  }

public:
  explicit Popup(int fd) : socket(fd, QSocketNotifier::Read) {
    auto flags =
        Qt::FramelessWindowHint | Qt::WindowDoesNotAcceptFocus | Qt::Tool;
    if (QGuiApplication::platformName() == "xcb")
      flags |= Qt::BypassWindowManagerHint;
    setFlags(flags);
    auto fmt = format();
    fmt.setAlphaBufferSize(8);
    setFormat(fmt);
#ifdef FINPUT_LAYER
    if (QGuiApplication::platformName().startsWith("wayland")) {
      layer = LayerShellQt::Window::get(this);
      layer->setScope("finput-candidates");
      layer->setKeyboardInteractivity(
          LayerShellQt::Window::KeyboardInteractivityNone);
      layer->setActivateOnShow(false);
      layer->setExclusiveZone(-1);
      layer->setLayer(LayerShellQt::Window::LayerOverlay);
    }
#endif
    connect(QGuiApplication::styleHints(), &QStyleHints::colorSchemeChanged,
            this, [this] {
              if (card)
                refresh();
            });
    connect(&socket, &QSocketNotifier::activated, this, [this] { receive(); });
    animClock.start();
    connect(&animTimer, &QTimer::timeout, this, [this] {
      if (!card || !hasContent(current) || !themeRuntime.wantsAnimation()) {
        animTimer.stop();
        return;
      }
      if (anchor.placement == Placement::Native) {
        if (!paintNative())
          QCoreApplication::quit();
      } else if (isVisible()) {
        update();
      }
    });
    connect(&timer, &QTimer::timeout, this, [this] {
      locate();
      auto path = defaultSettingsPath();
      if (stamp != settingsFileStamp(path) ||
          themesStamp != ui::themesDirStamp(userThemesDir(path)) ||
          ui::effectiveColorScheme(settings.colorScheme, settings.colorSeed) !=
              scheme ||
          ui::resolveSeasonalEffect(settings.effectId, settings.effectSeed) !=
              effect)
        refresh();
    });
    connect(&windowInfo, &QProcess::finished, this, [this] {
      auto at = QJsonDocument::fromJson(windowInfo.readAllStandardOutput())
                    .object()["at"]
                    .toArray();
      if (queried != generation) {
        locate();
        return;
      }
      bool first = locating;
      locating = false;
      if (hasContent(current) && anchor.placement == Placement::Relative) {
        if (at.size() == 2) {
          QPoint point(at[0].toInt(), at[1].toInt());
          if (point == origin)
            return;
          origin = point;
        } else if (!first)
          return;
        refresh();
      }
    });
    reply(Action::Ready);
  }
};
} // namespace finput
