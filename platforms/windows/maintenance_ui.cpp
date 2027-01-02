#include "maintenance_ui.hpp"

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QDir>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPainter>
#include <QProcess>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QTimer>
#include <QVBoxLayout>
#include <windows.h>

namespace finput::platform {
namespace {

QString localized(const char *zh, const char *ja) {
  return QString::fromUtf8(PRIMARYLANGID(GetUserDefaultUILanguage()) == LANG_JAPANESE ? ja : zh);
}

QPixmap applicationMark(int size, qreal ratio) {
  const int pixels = qRound(size * ratio);
  auto icon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1),
                                            IMAGE_ICON, pixels, pixels, LR_DEFAULTCOLOR));
  if (!icon) return {};
  auto pixmap = QPixmap::fromImage(QImage::fromHICON(icon));
  DestroyIcon(icon);
  pixmap.setDevicePixelRatio(ratio);
  return pixmap;
}

class MaintenanceDialog final : public QDialog {
public:
  explicit MaintenanceDialog(int width, bool setup = false) {
    setWindowFlags((setup ? Qt::Window : Qt::Dialog) | Qt::WindowTitleHint |
                   Qt::WindowSystemMenuHint | Qt::WindowCloseButtonHint |
                   Qt::MSWindowsFixedSizeDialogHint);
    if (setup) setWindowFlag(Qt::WindowMinimizeButtonHint);
    setFixedWidth(width);
    setWindowIcon(QIcon(applicationMark(32, devicePixelRatioF())));
    setStyleSheet(R"(
      * { font-family: "Noto Sans CJK SC", "Noto Sans SC", "Noto Sans", sans-serif; }
      QDialog { background: #F8F8F4; }
      QLabel { color: #182D25; font-size: 14px; }
      QLabel#Heading { font-size: 23px; font-weight: 700; }
      QLabel#Description { color: #52675D; }
      QLabel#DetailLabel, QLabel#LocationHint { color: #52675D; font-size: 12px; }
      QFrame#Banner { background: #18382D; }
      QLabel#Brand { color: #F0F6EE; font-size: 30px; font-weight: 700; }
      QLabel#Subtitle { color: #BBD3C3; font-size: 13px; }
      QFrame#DetailCard {
        background: white; border: 1px solid #DFE6DE; border-radius: 10px;
      }
      QLabel#OptionLabel { font-size: 13px; }
      QLabel#OptionHint { color: #6B7F74; font-size: 12px; }
      QLineEdit {
        color: #182D25; background: #F8F8F4; border: 1px solid #CFDAD2;
        border-radius: 7px; padding: 7px 10px; font-size: 13.5px;
      }
      QLineEdit:hover { border-color: #8FA99B; }
      QLineEdit:focus { border-color: #195F48; background: white; }
      QPushButton {
        background: #195F48; color: white; border: 1px solid transparent;
        border-radius: 8px; padding: 9px 21px; font-size: 14px;
      }
      QPushButton:hover { background: #39755F; }
      QPushButton:pressed { background: #104634; }
      QPushButton:focus { border-color: #8FA99B; }
      QPushButton#Secondary, QPushButton#Browse { background: #E4EFE7; color: #195F48; }
      QPushButton#Secondary:hover, QPushButton#Browse:hover { background: #CEDBCD; }
      QPushButton#Browse { padding: 7px 14px; font-size: 13px; }
      QPushButton#Uninstall { min-width: 50px; font-size: 13px; }
      QProgressBar { border: none; background: #E4EFE7; height: 5px; }
      QProgressBar::chunk { background: #195F48; }
    )");
  }

  bool busy = false;
  void reject() override {
    if (!busy) QDialog::reject();
  }

protected:
  bool event(QEvent *event) override {
    const bool handled = QDialog::event(event);
    if ((event->type() == QEvent::LayoutRequest || event->type() == QEvent::Show) && layout()) {
      const int height = layout()->totalHeightForWidth(width());
      setFixedHeight(height >= 0 ? height : layout()->totalSizeHint().height());
    }
    return handled;
  }
};

class UninstallOption final : public QCheckBox {
public:
  UninstallOption() {
    QSizePolicy policy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    policy.setHeightForWidth(true);
    setSizePolicy(policy);
  }

  QSize sizeHint() const override { return layout()->totalSizeHint(); }
  QSize minimumSizeHint() const override { return layout()->totalMinimumSize(); }
  int heightForWidth(int width) const override { return layout()->totalHeightForWidth(width); }

protected:
  bool hitButton(const QPoint &position) const override { return rect().contains(position); }

  void paintEvent(QPaintEvent *) override {
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setBrush(Qt::white);
    painter.setPen(QColor(hasFocus() ? "#195F48" : "#DFE6DE"));
    painter.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 9, 9);

    const QRectF box(14.5, 13.5, 17, 17);
    painter.setBrush(isChecked() ? QColor("#195F48") : QColor(Qt::white));
    painter.setPen(QColor(isChecked() || underMouse() ? "#195F48" : "#9AAEA2"));
    painter.drawRoundedRect(box, 4, 4);
    if (isChecked()) {
      painter.setPen(QPen(Qt::white, 2, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
      painter.drawPolyline(QPolygonF{QPointF(18, 22), QPointF(22, 25), QPointF(28, 19)});
    }
  }
};

QLabel *label(const QString &text, const char *name) {
  auto *widget = new QLabel(text);
  widget->setObjectName(QString::fromLatin1(name));
  widget->setTextFormat(Qt::PlainText);
  widget->setWordWrap(true);
  return widget;
}

QPushButton *button(const QString &text, const char *name) {
  auto *widget = new QPushButton(text);
  widget->setObjectName(QString::fromLatin1(name));
  widget->setCursor(Qt::PointingHandCursor);
  return widget;
}

QString nearestDirectory(const QString &path) {
  if (QDir::isAbsolutePath(path)) {
    QDir directory(QDir::cleanPath(path));
    while (!directory.exists()) {
      const auto fullPath = directory.absolutePath();
      const auto parent = QFileInfo(fullPath).absolutePath();
      if (parent == fullPath) break;
      directory.setPath(parent);
    }
    if (directory.exists()) return directory.absolutePath();
  }
  return QStandardPaths::writableLocation(QStandardPaths::HomeLocation);
}

QString pickedDestination(const QString &path) {
  const QDir directory(path);
  if (directory.dirName().compare("Finput", Qt::CaseInsensitive) == 0)
    return directory.absolutePath();
  for (const auto *marker : {"Finput.Settings.exe", "FinputEngine.exe", "Uninstall.ps1",
                             "profile/finput_settings.json", "profile/appearance.ini",
                             "profile/finput_options.yaml", "data/finput_zh.schema.yaml",
                             "voice/version.txt"}) {
    if (QFileInfo(directory.filePath(QString::fromLatin1(marker))).isFile())
      return directory.absolutePath();
  }
  return directory.filePath("Finput");
}

bool sameDirectory(const QString &left, const QString &right) {
  const QFileInfo a(QDir::cleanPath(left)), b(QDir::cleanPath(right));
  const auto resolved = a.canonicalFilePath();
  return a.absoluteFilePath().compare(b.absoluteFilePath(), Qt::CaseInsensitive) == 0 ||
         (!resolved.isEmpty() && resolved.compare(b.canonicalFilePath(), Qt::CaseInsensitive) == 0);
}

} // namespace

int confirmUninstall(const QString &directory) {
  MaintenanceDialog window(460);
  window.setWindowTitle("Finput");
  auto *layout = new QVBoxLayout(&window);
  layout->setContentsMargins(26, 24, 26, 22);
  layout->setSpacing(0);
  auto *heading = label(localized("卸载 Finput", "Finput のアンインストール"), "Heading");
  heading->setStyleSheet("font-size: 21px;");
  layout->addWidget(heading);
  layout->addSpacing(9);
  auto *description = label(localized("将卸载当前账户的 Finput，并停用输入法。",
                                      "このアカウントの Finput をアンインストールし、入力機能を無効にします。"), "Description");
  description->setStyleSheet("font-size: 13px;");
  layout->addWidget(description);
  layout->addSpacing(17);

  auto *option = new UninstallOption();
  option->setObjectName("RemoveAllData");
  option->setCursor(Qt::PointingHandCursor);
  const auto optionText = localized("删除全部本地数据", "すべてのローカルデータを削除する");
  const auto hint = localized("永久删除安装目录（%1），包括设置、已安装的主题、自定义词、词典和学习记录。",
                              "インストールフォルダー（%1）を完全に削除します（設定、インストール済みのテーマ、単語登録、辞書、学習履歴を含みます）。")
                        .arg(QDir::toNativeSeparators(directory));
  option->setAccessibleName(optionText);
  option->setAccessibleDescription(hint);
  auto *optionLayout = new QVBoxLayout(option);
  optionLayout->setContentsMargins(43, 12, 14, 12);
  optionLayout->setSpacing(6);
  for (auto *text : {label(optionText, "OptionLabel"), label(hint, "OptionHint")}) {
    text->setAttribute(Qt::WA_TransparentForMouseEvents);
    optionLayout->addWidget(text);
  }
  layout->addWidget(option);
  layout->addSpacing(22);
  auto *remove = button(localized("卸载", "アンインストール"), "Uninstall");
  remove->setDefault(true);
  layout->addWidget(remove, 0, Qt::AlignRight);
  QObject::connect(remove, &QPushButton::clicked, &window, &QDialog::accept);
  return window.exec() == QDialog::Accepted ? (option->isChecked() ? 11 : 10) : 0;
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

int runMaintenanceUi(const QString &worker, const QString &path, bool update,
                     const QString &existingDirectory) {
  const bool upgrade = !existingDirectory.isEmpty();
  MaintenanceDialog window(540, true);
  window.setWindowTitle(update ? localized("Finput 更新", "Finput の更新")
                               : localized("Finput 安装程序", "Finput セットアップ"));
  auto *layout = new QVBoxLayout(&window);
  layout->setContentsMargins(0, 0, 0, 0);
  layout->setSpacing(0);

  auto *banner = new QFrame();
  banner->setObjectName("Banner");
  auto *bannerLayout = new QHBoxLayout(banner);
  bannerLayout->setContentsMargins(30, 24, 30, 24);
  bannerLayout->setSpacing(14);
  auto *mark = new QLabel();
  mark->setPixmap(applicationMark(52, window.devicePixelRatioF()));
  mark->setFixedSize(52, 52);
  bannerLayout->addWidget(mark);
  auto *brand = new QVBoxLayout();
  brand->setSpacing(0);
  brand->addWidget(label("Finput", "Brand"));
  brand->addWidget(label(localized("中文拼音  /  日本語ローマ字", "中国語ピンイン  /  日本語ローマ字"), "Subtitle"));
  bannerLayout->addLayout(brand, 1);
  layout->addWidget(banner);

  auto *body = new QVBoxLayout();
  body->setContentsMargins(30, 26, 30, 24);
  body->setSpacing(0);
  auto *heading = label(upgrade ? localized("更新 Finput", "Finput の更新")
                                : localized("安装 Finput", "Finput のインストール"), "Heading");
  auto *description = label(upgrade ? localized("更新输入引擎与词库，沿用已有设置和学习记录。",
                                                "既存の設定と学習履歴を引き継ぎ、入力エンジンと辞書を更新します。")
                                    : localized("为当前 Windows 用户安装中日双语输入法和离线词库。",
                                                "現在の Windows ユーザーに、中国語・日本語の入力機能とオフライン辞書をインストールします。"), "Description");
  body->addWidget(heading);
  body->addSpacing(8);
  body->addWidget(description);
  body->addSpacing(18);

  auto *card = new QFrame();
  card->setObjectName("DetailCard");
  auto *cardLayout = new QVBoxLayout(card);
  cardLayout->setContentsMargins(16, 12, 16, 12);
  cardLayout->setSpacing(7);
  auto *detailLabel = label(localized("安装位置", "インストール先"), "DetailLabel");
  auto *detail = label({}, "Detail");
  detail->hide();
  cardLayout->addWidget(detailLabel);
  cardLayout->addWidget(detail);
  auto *location = new QWidget();
  auto *locationLayout = new QHBoxLayout(location);
  locationLayout->setContentsMargins(0, 0, 0, 0);
  locationLayout->setSpacing(8);
  auto *destination = new QLineEdit(QDir::toNativeSeparators(path));
  destination->setAccessibleName(detailLabel->text());
  auto *browse = button(localized("浏览…", "参照…"), "Browse");
  browse->setAutoDefault(false);
  locationLayout->addWidget(destination, 1);
  locationLayout->addWidget(browse);
  cardLayout->addWidget(location);
  auto *hint = label({}, "LocationHint");
  cardLayout->addWidget(hint);
  auto *progress = new QProgressBar();
  progress->setTextVisible(false);
  progress->setFixedHeight(5);
  progress->hide();
  cardLayout->addWidget(progress);
  body->addWidget(card);

  auto *actions = new QWidget();
  auto *actionLayout = new QHBoxLayout(actions);
  actionLayout->setContentsMargins(0, 22, 0, 0);
  actionLayout->setSpacing(8);
  actionLayout->addStretch(1);
  auto *close = button(localized("取消", "キャンセル"), "Secondary");
  close->setAutoDefault(false);
  auto *start = button(upgrade ? localized("开始更新", "更新を開始")
                               : localized("开始安装", "インストールを開始"), "Action");
  start->setDefault(true);
  actionLayout->addWidget(close);
  actionLayout->addWidget(start);
  body->addWidget(actions);
  layout->addLayout(body);

  auto setHint = [&](const QString &text, bool invalid = false) {
    hint->setStyleSheet(invalid ? "color: #B42318;" : "");
    hint->setText(text);
    hint->setVisible(!text.isEmpty());
  };
  auto refreshHint = [&] {
    const auto target = destination->text().trimmed();
    setHint(upgrade && !target.isEmpty() && !sameDirectory(existingDirectory, target)
                ? localized("将把现有设置、词库、语音模型和学习记录迁移到新目录。",
                            "既存の設定・辞書・音声モデル・学習履歴を新しいフォルダーへ移行します。") : QString());
  };
  refreshHint();
  QObject::connect(destination, &QLineEdit::textChanged, &window, refreshHint);
  QObject::connect(browse, &QPushButton::clicked, &window, [&] {
    const auto selected = QFileDialog::getExistingDirectory(&window,
        localized("选择安装目录", "インストール先フォルダーを選択"),
        nearestDirectory(destination->text()));
    if (!selected.isEmpty())
      destination->setText(QDir::toNativeSeparators(pickedDestination(selected)));
  });

  QProcess process;
  bool succeeded = false;
  QObject::connect(close, &QPushButton::clicked, &window, &QDialog::reject);
  auto complete = [&](bool success, const QString &error) {
    window.busy = false;
    succeeded = success;
    progress->hide();
    if (success) {
      heading->setText(update ? localized("更新完成", "更新が完了しました")
                              : localized("Finput 已就绪", "Finput の準備ができました"));
      description->setText(update ? localized("已应用 Finput 更新。", "Finput の更新を適用しました。")
                                  : localized("按 Win + 空格，在简体中文或日语下选择 Finput。",
                                              "Win + Space を押し、中国語（簡体字）または日本語の Finput を選択してください。"));
      card->setVisible(!update);
      detailLabel->setText(localized("输入提示", "入力のヒント"));
      detail->setText(localized("轻按 Caps Lock 切换中文和日文，轻按 Shift 切换英文。",
                                "Caps Lock を短く押すと中国語と日本語が切り替わり、Shift を短く押すと英語に切り替わります。"));
      start->setText(localized("完成", "完了"));
      close->hide();
      if (update) QTimer::singleShot(700, &window, &QDialog::accept);
    } else {
      heading->setText(update ? localized("更新未完成", "更新が完了しませんでした")
                              : localized("安装未完成", "インストールが完了しませんでした"));
      description->setText(localized("处理以下问题后，可以重新尝试。",
                                     "以下の問題を解決してから、もう一度お試しください。"));
      detailLabel->setText(localized("详细信息", "詳細情報"));
      detail->setText(error.isEmpty() ? localized("操作未完成。", "処理を完了できませんでした。") : error);
      location->setVisible(!update);
      if (!update) refreshHint();
      start->setText(localized("重试", "再試行"));
    }
    actions->show();
    start->setFocus();
  };
  QObject::connect(&process, &QProcess::readyReadStandardOutput, &window, [&] {
    static const QRegularExpression progressLine(R"(^(\d+)%\s+(.+)$)");
    while (process.canReadLine()) {
      const auto match = progressLine.match(QString::fromUtf8(process.readLine()).trimmed());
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
    if (window.busy) return;
    if (succeeded) {
      window.accept();
      return;
    }
    auto target = destination->text().trimmed();
    if (target.startsWith('"') && target.endsWith('"') && target.size() >= 2)
      target = target.sliced(1, target.size() - 2).trimmed();
    static const QRegularExpression localPath(R"(^[A-Za-z]:[/\\])");
    if (!update && !localPath.match(target).hasMatch()) {
      setHint(localized("请选择本机磁盘上的完整路径（例如 D:\\Finput）。",
                        "ローカルドライブ上の完全なパスを指定してください（例: D:\\Finput）。"), true);
      destination->setFocus();
      return;
    }
    window.busy = true;
    actions->hide();
    location->hide();
    hint->hide();
    heading->setText(update || upgrade ? localized("正在更新 Finput", "Finput を更新しています")
                                      : localized("正在安装 Finput", "Finput をインストールしています"));
    description->setText(localized("安装或更新输入法注册信息时，请确认 Windows 的管理员提示。",
                                   "入力機能の登録や更新時に Windows の管理者権限の確認画面が表示されたら、許可してください。"));
    detailLabel->setText(update ? localized("更新进度", "更新の進行状況")
                                : localized("安装进度", "インストールの進行状況"));
    detail->clear();
    detail->show();
    progress->setValue(0);
    progress->show();
    process.start(worker, update ? QStringList{"--apply-unattended", path}
                                 : QStringList{"--install", "--dir", target});
  };
  QObject::connect(start, &QPushButton::clicked, &window, launch);
  if (update) {
    location->hide();
    actions->hide();
    QTimer::singleShot(0, &window, launch);
  }
  window.exec();
  return succeeded ? 0 : 1;
}

} // namespace finput::platform
