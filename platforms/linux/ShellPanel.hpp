#pragma once
#include "popup.hpp"
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusPendingReply>
#include <QDBusReply>
#include <QImage>
#include <QObject>
#include <QTimer>
#include <utility>

namespace finput {
// Unicast pixels to Shell. Keep at most one upload in flight and one newer
// frame, even if a theme animates faster than Shell can present.
class ShellPanel final : public QObject {
  Q_OBJECT
  QDBusConnection bus = QDBusConnection::sessionBus();
  static constexpr auto service = "org.gnome.Shell";
  static constexpr auto path = "/org/finput/Position";
  static constexpr auto iface = "org.finput.Position";
  bool voice = false;
  bool busy = false;
  bool composing = false;
  QTimer firstFrame;
  QDBusMessage queued;

  void send(QDBusMessage message) {
    busy = true;
    auto *watch = new QDBusPendingCallWatcher(bus.asyncCall(message, 1000), this);
    connect(watch, &QDBusPendingCallWatcher::finished, this, [this, watch] {
      QDBusPendingReply<> result = *watch;
      watch->deleteLater();
      busy = false;
      if (result.isError())
        QCoreApplication::quit();
      else
        flush();
    });
  }

  void flush() {
    if (!busy && !firstFrame.isActive() &&
        queued.type() != QDBusMessage::InvalidMessage)
      send(std::exchange(queued, QDBusMessage{}));
  }

public:
  ShellPanel() {
    firstFrame.setSingleShot(true);
    connect(&firstFrame, &QTimer::timeout, this, &ShellPanel::flush);
  }
  bool dark = false;
  int outputScale = 2;
  bool start(bool overlay = false) {
    voice = overlay;
    if (!bus.registerService(voice ? "org.finput.VoiceOverlay" : "org.finput.Candidates") ||
        !bus.connect(service, path, iface, "Pointer", this,
                     SIGNAL(pointer(uint,int,int,int))) ||
        !bus.connect(service, path, iface, "Output", this,
                     SIGNAL(output(uint,int))) ||
        !bus.connect(service, path, iface, "ColorScheme", this,
                     SIGNAL(colorScheme(bool))) ||
        !bus.connect(service, path, iface, "Disabled", QCoreApplication::instance(), SLOT(quit())))
      return false;
    auto probe = QDBusMessage::createMethodCall(service, path, iface, voice ? "VoiceProbe" : "Probe");
    probe.setAutoStartService(false);
    QDBusReply<bool> result = bus.call(probe, QDBus::Block, 1000);
    dark = result.value();
    return result.isValid();
  }
  void clear() {
    composing = false;
    firstFrame.stop();
    queued = {};
    bus.send(QDBusMessage::createMethodCall(service, path, iface, voice ? "VoiceHide" : "Hide"));
  }
  void presentVoice(bool top, int margin, bool recording, const QImage &image) {
    if (busy || image.isNull())
      return;
    auto message = QDBusMessage::createMethodCall(service, path, iface, "Voice");
    message << top << margin << recording << int(image.devicePixelRatio())
            << image.width() << image.height()
            << QByteArray(reinterpret_cast<const char *>(image.constBits()),
                          image.sizeInBytes());
    send(message);
  }
  bool uploading() const { return busy; }
  bool present(const Anchor &anchor, const QImage &image) {
    if (image.isNull() || image.sizeInBytes() > 16 * 1024 * 1024)
      return false;
    const bool relative = anchor.placement == Placement::Relative;
    const double scale = relative && anchor.scale > 0 ? anchor.scale : 1;
    // Keep the original method for extensions that only support 2x frames.
    const int pixels = int(image.devicePixelRatio());
    auto message = QDBusMessage::createMethodCall(
        service, path, iface, pixels == 2 ? "Present" : "PresentScaled");
    if (pixels != 2)
      message << pixels;
    message << uint(anchor.serial) << relative
            << (anchor.placement == Placement::Unknown)
            << qRound(anchor.x / scale) << qRound(anchor.y / scale)
            << qRound(anchor.height / scale) << (anchor.icon != ModeIcon::None)
            << image.width() << image.height()
            << QByteArray(reinterpret_cast<const char *>(image.constBits()),
                          image.sizeInBytes());
    // Qt can report a provisional rectangle before the preedit updates
    // the caret and scale. Coalesce only the first relative frame.
    const bool card = anchor.icon == ModeIcon::None;
    if (card && !composing && relative)
      firstFrame.start(16);
    else if (!card)
      firstFrame.stop();
    composing = card;
    queued = message;
    flush();
    return true;
  }
signals:
  void output(uint serial, int scale);
  void colorScheme(bool dark);
  void pointer(uint serial, int button, int x, int y);
};
} // namespace finput
