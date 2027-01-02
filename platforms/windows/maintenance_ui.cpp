#include "maintenance_ui.hpp"
#include "Theme.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QFileDialog>
#include <QFile>
#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMessageBox>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QTimer>
#include <QVBoxLayout>

namespace finput::platform {

class MaintenanceDialog final : public QDialog {
public:
  bool busy = false;
  void reject() override { if (!busy) QDialog::reject(); }
};

int confirmUninstall(const QString &directory) {
  const bool ja = QLocale::system().language() == QLocale::Japanese;
  QDialog window;
  window.setWindowTitle(ja ? QStringLiteral("Finput のアンインストール") : QStringLiteral("卸载 Finput"));
  window.setMinimumWidth(460);
  auto *layout = new QVBoxLayout(&window);
  layout->setContentsMargins(25, 23, 25, 23);
  auto *description = new QLabel(ja ? QStringLiteral("このアカウントの Finput をアンインストールし、入力機能を無効にします。")
                                   : QStringLiteral("将卸载当前账户的 Finput，并停用输入法。"));
  description->setWordWrap(true);
  layout->addWidget(description);
  auto *all = new QCheckBox(ja ? QStringLiteral("すべてのローカルデータを削除する")
                              : QStringLiteral("删除全部本地数据"));
  layout->addWidget(all);
  auto *warning = new QLabel((ja ? QStringLiteral("設定、辞書、学習履歴を含め、次のフォルダーを完全に削除します。\n%1")
                                : QStringLiteral("将永久删除下列目录中的设置、词典和学习记录。\n%1")).arg(directory));
  warning->setTextFormat(Qt::PlainText);
  warning->setWordWrap(true);
  warning->hide();
  layout->addWidget(warning);
  QObject::connect(all, &QCheckBox::toggled, warning, &QLabel::setVisible);
  auto *buttons = new QHBoxLayout();
  buttons->addStretch(1);
  auto *cancel = new QPushButton(ja ? QStringLiteral("中止") : QStringLiteral("取消"));
  auto *remove = new QPushButton(ja ? QStringLiteral("アンインストール") : QStringLiteral("卸载"));
  cancel->setDefault(true);
  buttons->addWidget(cancel);
  buttons->addWidget(remove);
  layout->addLayout(buttons);
  QObject::connect(cancel, &QPushButton::clicked, &window, &QDialog::reject);
  QObject::connect(remove, &QPushButton::clicked, &window, &QDialog::accept);
  return window.exec() == QDialog::Accepted ? (all->isChecked() ? 11 : 10) : 0;
}

int showMaintenanceMessage(const QString &file, bool error) {
  QFile input(file);
  if (!input.open(QIODevice::ReadOnly)) return 1;
  QApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
  QMessageBox message(error ? QMessageBox::Critical : QMessageBox::Information, QStringLiteral("Finput"),
                      QString::fromUtf8(input.readAll()), QMessageBox::Ok);
  message.setTextFormat(Qt::PlainText);
  message.exec();
  return 0;
}

int runMaintenanceUi(const QString &worker, const QString &path, bool update, bool upgrade) {
  const bool ja = QLocale::system().language() == QLocale::Japanese;
  auto tr = [ja](const char *zh, const char *japanese) {
    return QString::fromUtf8(ja ? japanese : zh);
  };
  MaintenanceDialog window;
  window.setWindowTitle(update ? tr("Finput 更新", "Finput の更新")
                               : tr("Finput 安装程序", "Finput セットアップ"));
  window.setMinimumWidth(490);
  auto *layout = new QVBoxLayout(&window);
  layout->setContentsMargins(25, 23, 25, 23);
  layout->setSpacing(14);
  const auto palette = ui::buildPalette("Green", ui::isSystemDark());
  window.setStyleSheet(ui::buildWindowStyleSheet(palette) +
      QString("QDialog { background: %1; } QLabel { color: %2; }")
          .arg(palette.canvas.name(), palette.ink.name()));

  auto *heading = new QLabel(update ? tr("正在应用更新", "更新を適用しています")
      : upgrade ? tr("升级 Finput", "Finput を更新") : tr("安装 Finput", "Finput をインストール"));
  heading->setObjectName("SectionTitle");
  layout->addWidget(heading);
  auto *detail = new QLabel(update ? QString() : tr("选择 Finput 的安装目录。", "Finput のインストール先を選択してください。"));
  detail->setWordWrap(true);
  detail->setTextFormat(Qt::PlainText);
  layout->addWidget(detail);

  auto *destination = new QLineEdit(QDir::toNativeSeparators(path));
  auto *browse = new QPushButton(tr("浏览…", "参照…"));
  auto *destinationRow = new QHBoxLayout();
  destinationRow->addWidget(destination, 1);
  destinationRow->addWidget(browse);
  layout->addLayout(destinationRow);
  destination->setVisible(!update);
  browse->setVisible(!update);
  auto *progress = new QProgressBar();
  progress->setRange(0, 100);
  progress->hide();
  layout->addWidget(progress);

  auto *actions = new QHBoxLayout();
  actions->addStretch(1);
  auto *close = new QPushButton(tr("关闭", "閉じる"));
  close->setObjectName("TintButton");
  auto *start = new QPushButton(upgrade ? tr("升级", "更新") : tr("安装", "インストール"));
  start->setObjectName("PrimaryButton");
  actions->addWidget(close);
  actions->addWidget(start);
  layout->addLayout(actions);
  start->setVisible(!update);
  QProcess process;
  bool &busy = window.busy;
  bool succeeded = false;
  auto dismiss = [&] { if (!busy) window.done(succeeded ? QDialog::Accepted : QDialog::Rejected); };
  QObject::connect(close, &QPushButton::clicked, &window, dismiss);
  QObject::connect(browse, &QPushButton::clicked, &window, [&] {
    const auto chosen = QFileDialog::getExistingDirectory(&window,
        tr("选择安装目录", "インストール先を選択"), destination->text());
    if (!chosen.isEmpty()) destination->setText(QDir::toNativeSeparators(chosen));
  });

  auto complete = [&](bool ok, const QString &error) {
    busy = false;
    succeeded = ok;
    close->setEnabled(true);
    if (ok) {
      progress->setValue(100);
      heading->setText(update ? tr("更新完成", "更新が完了しました")
                              : tr("安装完成", "インストールが完了しました"));
      detail->setText(update ? tr("已应用 Finput 更新。", "Finput の更新を適用しました。")
                             : tr("可以从 Windows 输入法列表切换到 Finput。", "Windows の入力方式一覧から Finput を選択できます。"));
      if (update) QTimer::singleShot(700, &window, dismiss);
    } else {
      progress->hide();
      detail->setText(error.isEmpty() ? tr("操作未完成。", "処理を完了できませんでした。") : error);
      start->setEnabled(!update);
      destination->setEnabled(!update);
      browse->setEnabled(!update);
    }
  };
  QObject::connect(&process, &QProcess::readyReadStandardOutput, &window, [&] {
    static const QRegularExpression lineFormat(R"(^(\d+)%\s+(.+)$)");
    while (process.canReadLine()) {
      const auto line = QString::fromUtf8(process.readLine()).trimmed();
      const auto match = lineFormat.match(line);
      if (match.hasMatch()) {
        progress->setValue(match.captured(1).toInt());
        detail->setText(match.captured(2));
      }
    }
  });
  QObject::connect(&process, &QProcess::finished, &window, [&](int code, QProcess::ExitStatus status) {
    complete(code == 0 && status == QProcess::NormalExit,
             QString::fromUtf8(process.readAllStandardError()).trimmed());
  });
  QObject::connect(&process, &QProcess::errorOccurred, &window, [&](auto error) {
    if (error == QProcess::FailedToStart) complete(false, process.errorString());
  });
  auto launch = [&] {
    if (busy || succeeded) return;
    if (!update && !QDir::isAbsolutePath(destination->text())) {
      detail->setText(tr("请输入完整的安装目录。", "インストール先の絶対パスを指定してください。"));
      return;
    }
    busy = true;
    close->setEnabled(false);
    start->setEnabled(false);
    destination->setEnabled(false);
    browse->setEnabled(false);
    progress->setValue(0);
    progress->show();
    process.start(worker, update ? QStringList{"--apply-unattended", path}
                                : QStringList{"--install", "--dir", destination->text()});
  };
  QObject::connect(start, &QPushButton::clicked, &window, launch);
  if (update) QTimer::singleShot(0, &window, launch);
  window.exec();
  return succeeded ? 0 : 1;
}

} // namespace finput::platform
