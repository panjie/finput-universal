#pragma once
#include <QString>

namespace finput::platform {
int runMaintenanceUi(const QString &worker, const QString &path, bool update,
                     const QString &existingDirectory = {});
int confirmUninstall(const QString &directory);
int showMaintenanceMessage(const QString &file, bool error);
}
