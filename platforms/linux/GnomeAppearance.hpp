#pragma once
#include "desktop.hpp"
#include <QCoreApplication>
#include <QDBusConnection>
#include <QDBusPendingReply>
#include <optional>

namespace finput {
// The Shell extension reads GSettings in its own session. Qt's offscreen
// platform has no desktop palette and cannot report these changes itself.
class GnomeAppearance final : public QObject {
  Q_OBJECT
  static constexpr auto service = "org.gnome.Shell";
  static constexpr auto path = "/org/finput/Position";
  static constexpr auto iface = "org.finput.Position";

  template<class T> void query(const char *method, void (GnomeAppearance::*setter)(T)) {
    auto request = QDBusMessage::createMethodCall(service, path, iface, method);
    request.setAutoStartService(false);
    auto *watch = new QDBusPendingCallWatcher(
        QDBusConnection::sessionBus().asyncCall(request, 1000), this);
    connect(watch, &QDBusPendingCallWatcher::finished, this, [this, setter, watch] {
      QDBusPendingReply<T> reply = *watch;
      watch->deleteLater();
      if (reply.isValid())
        (this->*setter)(reply.value());
    });
  }

  GnomeAppearance() : QObject(QCoreApplication::instance()) {
    auto bus = QDBusConnection::sessionBus();
    bus.connect(service, path, iface, "AccentChanged", this, SLOT(setAccent(QString)));
    bus.connect(service, path, iface, "ColorScheme", this, SLOT(setDark(bool)));
    query("Accent", &GnomeAppearance::setAccent);
    query("Probe", &GnomeAppearance::setDark);
  }

private slots:
  void setAccent(QString value) {
    if (accent != value) {
      accent = value;
      emit changed();
    }
  }
  void setDark(bool value) {
    if (dark != value) {
      dark = value;
      emit changed();
    }
  }

public:
  static GnomeAppearance *get() {
    static auto *instance = gnomeWayland() ? new GnomeAppearance : nullptr;
    return instance;
  }
  QString accent;
  std::optional<bool> dark;
signals:
  void changed();
};
} // namespace finput
