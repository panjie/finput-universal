#include "immersive.hpp"
#include <QSaveFile>
#ifdef Q_OS_WIN
#include <QProcess>
#include <qt_windows.h>
#else
#include <QSocketNotifier>
#include <sys/socket.h>
#include <unistd.h>
#endif
#include "ImmersiveWindow.hpp"
#include "PlatformBackend.hpp"
#include "Theme.hpp"
#include <QApplication>
#include <QClipboard>
#include <QCloseEvent>
#include <QDate>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QLinearGradient>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRadialGradient>
#include <QScrollArea>
#include <QTextBrowser>
#include <QTimer>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <cstdlib>

namespace finput {
namespace {

class StationerySheet final : public QWidget {
  int lineSpacingPx = 38;
  int topOffsetPx = 112;

public:
  explicit StationerySheet(QWidget *parent = nullptr) : QWidget(parent) {}
  void setRuledMetrics(int spacing, int topOffset) {
    lineSpacingPx = std::max(20, spacing);
    topOffsetPx = topOffset;
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override {
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing);
    const QRectF r = QRectF(rect()).adjusted(14, 6, -14, -14);

    // Subtle desk shadows + stacked dark stationery peek layers
    p.setPen(Qt::NoPen);
    p.setBrush(QColor(0, 0, 0, 120));
    p.drawRoundedRect(r.adjusted(-6, 4, 6, 12), 6, 6);
    p.setBrush(QColor("#12110F"));
    p.setPen(QPen(QColor("#201E1A"), 1));
    p.drawRoundedRect(r.adjusted(10, 10, -10, 7), 2, 2);
    p.setBrush(QColor("#161512"));
    p.setPen(QPen(QColor("#26231D"), 1));
    p.drawRoundedRect(r.adjusted(5, 5, -5, 3), 2, 2);

    // Main cotton-paper A4 surface
    p.setBrush(QColor("#1D1B18"));
    p.setPen(QPen(QColor("#332F28"), 1));
    p.drawRoundedRect(r, 2, 2);

    // Subtle warm top-left bevel & overhead desk-lamp sheen
    p.setPen(QPen(QColor("#3E3930"), 1));
    p.drawLine(QPointF(r.left() + 1, r.top() + 1),
               QPointF(r.right() - 1, r.top() + 1));
    p.drawLine(QPointF(r.left() + 1, r.top() + 1),
               QPointF(r.left() + 1, r.bottom() - 1));
    QLinearGradient sheen(0, r.top(), 0, r.top() + 140);
    sheen.setColorAt(0.0, QColor(245, 224, 190, 16));
    sheen.setColorAt(1.0, QColor(245, 224, 190, 0));
    p.setPen(Qt::NoPen);
    p.setBrush(sheen);
    p.drawRect(QRectF(r.left() + 1, r.top() + 1, r.width() - 2, 140));

    // Faint horizontal writing rules
    p.setPen(QPen(QColor(235, 227, 212, 16), 1));
    const qreal left = r.left() + 72;
    const qreal right = r.right() - 72;
    for (int y = int(r.top()) + topOffsetPx + lineSpacingPx;
         y < int(r.bottom()) - 56; y += lineSpacingPx)
      p.drawLine(QPointF(left, y), QPointF(right, y));
  }
};

QString formatLetterDate(bool ja) {
  auto d = QDate::currentDate();
  int dow = d.dayOfWeek() % 7; // 0 = Sun
  if (ja) {
    static const char *kJaDays[7] = {"日", "月", "火", "水", "木", "金", "土"};
    return QStringLiteral("%1年%2月%3日（%4）")
        .arg(d.year())
        .arg(d.month())
        .arg(d.day())
        .arg(QString::fromUtf8(kJaDays[dow]));
  }
  static const char *kZhDays[7] = {"星期日", "星期一", "星期二", "星期三",
                                   "星期四", "星期五", "星期六"};
  return QStringLiteral("%1年%2月%3日 · %4")
      .arg(d.year())
      .arg(d.month())
      .arg(d.day())
      .arg(QString::fromUtf8(kZhDays[dow]));
}

int countReadableChars(const QString &text) {
  int n = 0;
  for (QChar c : text)
    if (!c.isSpace())
      ++n;
  return n;
}

} // namespace

QString ImmersiveWindow::T(const char *zh, const char *ja) const {
  return QString::fromUtf8(japaneseUi ? ja : zh);
}

std::filesystem::path ImmersiveWindow::draftPath() const {
#ifdef Q_OS_WIN
  return configPath.parent_path() / L"immersive_draft.txt";
#else
  const char *xdg = std::getenv("XDG_STATE_HOME");
  std::filesystem::path base;
  if (xdg && *xdg) {
    base = xdg;
  } else {
    const char *home = std::getenv("HOME");
    base = std::filesystem::path(home ? home : "/tmp") / ".local" / "state";
  }
  return base / "finput" / "immersive-draft.txt";
#endif
}

ImmersiveWindow::ImmersiveWindow(std::filesystem::path cfgPath, int commitSocketFd,
                                 QWidget *parent)
    : QWidget(parent), configPath(std::move(cfgPath)), commitFd(commitSocketFd) {
  settings = settingsFileStamp(configPath) ? loadSettings(configPath) : Settings{};
  japaneseUi = ui::isJapaneseUi(settings.uiLanguage);

  setWindowTitle(T("Finput · 沉浸写作", "Finput · 没入編集"));
  setWindowFlags(Qt::Window | Qt::FramelessWindowHint);
  setAttribute(Qt::WA_StyledBackground, true);

  setStyleSheet(R"(
    QScrollArea { background: transparent; border: none; }
    QScrollArea > QWidget > QWidget { background: transparent; }
    QScrollBar:vertical { background: transparent; width: 8px; margin: 4px 2px; }
    QScrollBar::handle:vertical { background: rgba(235, 227, 212, 42); border-radius: 4px; min-height: 36px; }
    QScrollBar::handle:vertical:hover { background: rgba(235, 227, 212, 82); }
    QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
    QPushButton#GhostBtn {
      background: rgba(255, 255, 255, 14);
      color: #C7BEA9;
      border: 1px solid rgba(255, 255, 255, 22);
      border-radius: 8px;
      padding: 6px 12px;
      font-size: 12px;
    }
    QPushButton#GhostBtn:hover {
      background: rgba(216, 180, 120, 36);
      color: #F4ECDD;
      border-color: rgba(216, 180, 120, 90);
    }
    QPushButton#PrimaryGhostBtn {
      background: rgba(216, 180, 120, 38);
      color: #F4ECDD;
      border: 1px solid rgba(216, 180, 120, 95);
      border-radius: 8px;
      padding: 6px 14px;
      font-size: 12px;
      font-weight: 600;
    }
    QPushButton#PrimaryGhostBtn:hover {
      background: rgba(216, 180, 120, 62);
    }
    QFrame#HudPill {
      background: rgba(20, 19, 17, 210);
      border: 1px solid rgba(235, 227, 212, 30);
      border-radius: 16px;
    }
    QFrame#DraftBanner {
      background: rgba(216, 180, 120, 22);
      border: 1px solid rgba(216, 180, 120, 68);
      border-radius: 10px;
    }
    QPlainTextEdit, QTextBrowser {
      background: transparent;
      border: none;
      color: #EBE3D4;
      selection-background-color: #7D633E;
      selection-color: #F8F3E8;
    }
  )");

  auto *outer = new QVBoxLayout(this);
  outer->setContentsMargins(24, 18, 24, 18);
  outer->setSpacing(10);

  // Top floating action bar
  {
    auto *topRow = new QHBoxLayout();
    topRow->addStretch(1);
    previewBtn = new QPushButton(T("预览 (Ctrl+P)", "プレビュー (Ctrl+P)"));
    previewBtn->setObjectName("GhostBtn");
    previewBtn->setCursor(Qt::PointingHandCursor);
    connect(previewBtn, &QPushButton::clicked, this,
            &ImmersiveWindow::togglePreview);

    clearBtn = new QPushButton(T("清空", "クリア"));
    clearBtn->setObjectName("GhostBtn");
    clearBtn->setCursor(Qt::PointingHandCursor);
    connect(clearBtn, &QPushButton::clicked, this, [this]() {
      editor->clear();
      deleteDraft();
      draftBanner->hide();
      updateCounts();
    });

    cancelBtn = new QPushButton(T("放弃 (Ctrl+W)", "破棄 (Ctrl+W)"));
    cancelBtn->setObjectName("GhostBtn");
    cancelBtn->setCursor(Qt::PointingHandCursor);
    connect(cancelBtn, &QPushButton::clicked, this,
            &ImmersiveWindow::cancelAndClose);

    commitBtn = new QPushButton(T("提交 (Esc)", "確定 (Esc)"));
    commitBtn->setObjectName("PrimaryGhostBtn");
    commitBtn->setCursor(Qt::PointingHandCursor);
    connect(commitBtn, &QPushButton::clicked, this,
            &ImmersiveWindow::commitAndClose);

    topRow->addWidget(previewBtn);
    topRow->addWidget(clearBtn);
    topRow->addWidget(cancelBtn);
    topRow->addWidget(commitBtn);
    outer->addLayout(topRow);
  }

  // Center scrollable desk holding the A4 sheet
  auto *scroll = new QScrollArea();
  scroll->setWidgetResizable(true);
  scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

  auto *desk = new QWidget();
  auto *deskLayout = new QVBoxLayout(desk);
  deskLayout->setContentsMargins(0, 8, 0, 24);
  deskLayout->setAlignment(Qt::AlignHCenter | Qt::AlignTop);

  // Draft restored banner (hidden unless previous draft exists)
  draftBanner = new QFrame();
  draftBanner->setObjectName("DraftBanner");
  draftBanner->setFixedWidth(794);
  draftBanner->hide();
  {
    auto *bl = new QHBoxLayout(draftBanner);
    bl->setContentsMargins(16, 8, 12, 8);
    auto *msg = new QLabel(
        T("已恢复上次未提交的草稿", "前回の未確定下書きを復元しました"));
    msg->setStyleSheet("color: #E6CBA0; font-size: 12.5px;");
    auto *dismiss = new QPushButton(T("知道了", "閉じる"));
    dismiss->setObjectName("GhostBtn");
    connect(dismiss, &QPushButton::clicked, draftBanner, &QWidget::hide);
    bl->addWidget(msg, 1);
    bl->addWidget(dismiss, 0);
  }
  deskLayout->addWidget(draftBanner);

  // Main A4 stationery sheet
  auto *sheet = new StationerySheet();
  sheet->setFixedWidth(822); // 794px paper + 14px shadows each side
  sheet->setMinimumHeight(860);
  sheetWidget = sheet;

  auto *sheetLayout = new QVBoxLayout(sheet);
  sheetLayout->setContentsMargins(86, 56, 86, 72);
  sheetLayout->setSpacing(0);

  // Letterhead
  {
    auto *hdr = new QHBoxLayout();
    hdr->setContentsMargins(0, 0, 0, 10);
    dateLabel = new QLabel(formatLetterDate(japaneseUi));
    dateLabel->setStyleSheet("color: #867E70; font-size: 13px;");
    stampLabel = new QLabel(T("信 笺", "便 箋"));
    stampLabel->setStyleSheet("color: #6B6254; font-size: 12.5px;");
    counterLabel = new QLabel(T("0 字", "0 文字"));
    counterLabel->setStyleSheet("color: #7C7467; font-size: 12.5px;");
    hdr->addWidget(dateLabel, 1);
    hdr->addWidget(stampLabel, 0);
    hdr->addSpacing(14);
    hdr->addWidget(counterLabel, 0);
    sheetLayout->addLayout(hdr);

    auto *r1 = new QFrame();
    r1->setFixedHeight(1);
    r1->setStyleSheet("background: #473F33;");
    sheetLayout->addWidget(r1);
    sheetLayout->addSpacing(3);
    auto *r2 = new QFrame();
    r2->setFixedHeight(1);
    r2->setStyleSheet("background: #2E2922;");
    sheetLayout->addWidget(r2);
    sheetLayout->addSpacing(24);
  }

  // Writing surface
  editor = new QPlainTextEdit();
  editor->setMinimumHeight(640);
  editor->setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
  editor->setPlaceholderText(T("展笺落笔…", "ここに書き始めてください…"));
  editor->installEventFilter(this);

  preview = new QTextBrowser();
  preview->setMinimumHeight(640);
  preview->setOpenExternalLinks(false);
  preview->hide();
  preview->installEventFilter(this);

  sheetLayout->addWidget(editor, 1);
  sheetLayout->addWidget(preview, 1);

  deskLayout->addWidget(sheet, 0, Qt::AlignHCenter);
  scroll->setWidget(desk);
  outer->addWidget(scroll, 1);

  // Bottom floating HUD pill
  {
    auto *hudRow = new QHBoxLayout();
    hudRow->addStretch(1);
    auto *pill = new QFrame();
    pill->setObjectName("HudPill");
    auto *pl = new QHBoxLayout(pill);
    pl->setContentsMargins(16, 6, 16, 6);
    auto *hudText = new QLabel(
        T("Esc 提交并关闭  ·  Ctrl+W 放弃  ·  Ctrl+P 预览  ·  Ctrl+± 调字号",
          "Esc 確定して閉じる  ·  Ctrl+W 破棄  ·  Ctrl+P プレビュー  ·  Ctrl+± 文字サイズ"));
    hudText->setStyleSheet("color: #9A9182; font-size: 12px;");
    pl->addWidget(hudText);
    hudRow->addWidget(pill);
    hudRow->addStretch(1);
    outer->addLayout(hudRow);
  }

  draftTimer = new QTimer(this);
  draftTimer->setSingleShot(true);
  draftTimer->setInterval(500);
  connect(draftTimer, &QTimer::timeout, this, &ImmersiveWindow::saveDraft);
  connect(editor, &QPlainTextEdit::textChanged, this, [this]() {
    updateCounts();
    draftTimer->start();
  });

  applyTypography();
  loadDraft();
  editor->setFocus();
}

ImmersiveWindow::~ImmersiveWindow() {
#ifndef Q_OS_WIN
  if (commitFd >= 0) {
    ::close(commitFd);
    commitFd = -1;
  }
#endif
}

#ifdef Q_OS_WIN
void ImmersiveWindow::setWindowsTarget(quint32 foreground, quint32 focus) {
  targetWindow = foreground;
  targetFocus = focus;
  if (!targetWindow || !targetFocus)
    commitBtn->setText(T("复制正文 (Esc)", "本文をコピー (Esc)"));
}
#endif

QString ImmersiveWindow::editorText() const { return editor->toPlainText(); }

void ImmersiveWindow::setEditorText(const QString &text) {
  editor->setPlainText(text);
  updateCounts();
}

void ImmersiveWindow::loadDraft() {
  auto p = draftPath();
  QFile f(QFileInfo(p).filePath());
  if (!f.exists() || !f.open(QIODevice::ReadOnly))
    return;
  QString text = QString::fromUtf8(f.readAll());
  if (!text.isEmpty()) {
    editor->setPlainText(text);
    auto cur = editor->textCursor();
    cur.movePosition(QTextCursor::End);
    editor->setTextCursor(cur);
    draftBanner->show();
    updateCounts();
  }
}

bool ImmersiveWindow::saveDraft() {
  QString text = editor->toPlainText();
  if (text.isEmpty()) {
    deleteDraft();
    return true;
  }
  auto p = draftPath();
  std::error_code ec;
  std::filesystem::create_directories(p.parent_path(), ec);
  QSaveFile f(QFileInfo(p).filePath());
  const auto bytes = text.toUtf8();
  return f.open(QIODevice::WriteOnly) &&
         f.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner) &&
         f.write(bytes) == bytes.size() && f.commit();
}

void ImmersiveWindow::deleteDraft() {
  std::error_code ec;
  std::filesystem::remove(draftPath(), ec);
}

void ImmersiveWindow::applyTypography() {
  const QString family = QString::fromStdString(
      settings.immersiveFont.empty() ? "Noto Serif CJK SC"
                                     : settings.immersiveFont);
  const int pt = std::clamp(settings.immersiveFontSize, 14, 40);
  QFont f(family, pt);

  QString cssFamily = family;
  cssFamily.replace('\\', "\\\\").replace('"', "\\\"");
  const QString editorCss =
      QStringLiteral(
          "QPlainTextEdit, QPlainTextEdit > QWidget, "
          "QTextBrowser, QTextBrowser > QWidget {"
          " background: transparent; border: none; color: #EBE3D4;"
          " selection-background-color: #7D633E; selection-color: #F8F3E8;"
          " font-family: \"%1\"; font-size: %2pt; }")
          .arg(cssFamily)
          .arg(pt);

  editor->setStyleSheet(editorCss);
  preview->setStyleSheet(editorCss);
  editor->setFont(f);
  editor->viewport()->setFont(f);
  editor->document()->setDefaultFont(f);
  preview->setFont(f);
  preview->viewport()->setFont(f);
  preview->document()->setDefaultFont(f);

  QFontMetrics fm(f);
  if (auto *sheet = dynamic_cast<StationerySheet *>(sheetWidget))
    sheet->setRuledMetrics(fm.lineSpacing() + 2, 114);
}

void ImmersiveWindow::updateCounts() {
  int chars = countReadableChars(editor->toPlainText());
  counterLabel->setText(japaneseUi ? QStringLiteral("%1 文字").arg(chars)
                                   : QStringLiteral("%1 字").arg(chars));
}

void ImmersiveWindow::togglePreview() {
  previewMode = !previewMode;
  if (previewMode) {
    preview->setMarkdown(editor->toPlainText());
    editor->hide();
    preview->show();
    previewBtn->setText(T("继续编辑 (Ctrl+P)", "編集へ戻る (Ctrl+P)"));
  } else {
    preview->hide();
    editor->show();
    editor->setFocus();
    previewBtn->setText(T("预览 (Ctrl+P)", "プレビュー (Ctrl+P)"));
  }
}

void ImmersiveWindow::adjustFontSize(int delta) {
  int next = std::clamp(settings.immersiveFontSize + delta, 14, 40);
  if (next == settings.immersiveFontSize)
    return;
  settings.immersiveFontSize = next;
  applyTypography();
  platform::saveSettingsFile(configPath, settings, nullptr);
}

void ImmersiveWindow::finishTransfer(bool accepted) {
  if (!sending)
    return;
  sending = false;
#ifndef Q_OS_WIN
  for (auto *notifier : findChildren<QSocketNotifier *>(QString(), Qt::FindDirectChildrenOnly))
    notifier->setEnabled(false);
  ::close(commitFd);
  commitFd = -1;
#else
  if (accepted) {
    QSaveFile recent(QFileInfo(configPath.parent_path() / L"immersive_last_submission.txt").filePath());
    const auto bytes = editor->toPlainText().toUtf8();
    if (recent.open(QIODevice::WriteOnly) && recent.write(bytes) == bytes.size())
      recent.commit();
  }
#endif
  outgoing.clear();
  if (accepted) {
    committed = true;
    deleteDraft();
    close();
    emit dispatched();
  } else {
    transferFailed = true;
    counterLabel->setText(T("未能提交，草稿已保留。请复制正文。",
                            "送信失敗。下書きを保存しました。本文をコピーしてください。"));
    commitBtn->setText(T("复制正文 (Esc)", "本文をコピー (Esc)"));
    showFullScreen();
    editor->setFocus();
  }
}

void ImmersiveWindow::commitAndClose() {
  if (committed || sending)
    return;
  draftTimer->stop();
  const QString text = editor->toPlainText();
  const bool hasTarget =
#ifdef Q_OS_WIN
      targetWindow && targetFocus && !transferFailed;
#else
      commitFd >= 0;
#endif
  if (!hasTarget || text.isEmpty()) {
    if (!text.isEmpty())
      QGuiApplication::clipboard()->setText(text);
    if (transferFailed) {
      saveDraft();
      counterLabel->setText(T("已复制，请手动粘贴", "コピーしました。手動で貼り付けてください"));
      return;
    }
    committed = true;
    deleteDraft();
    close();
    return;
  }
  if (!saveDraft()) {
    counterLabel->setText(T("草稿保存失败，请复制正文", "下書き保存失敗。本文をコピーしてください"));
    return;
  }
  outgoing = text.toUtf8();
  if (outgoing.contains(char(0))
#ifndef Q_OS_WIN
      || outgoing.size() > qsizetype(immersiveLimit)
#endif
      ) {
#ifdef Q_OS_WIN
    counterLabel->setText(T("正文含空字符，请复制正文", "ヌル文字あり。本文をコピーしてください"));
#else
    counterLabel->setText(T("正文超过 512 KiB 或含空字符，请复制正文",
                            "512 KiB 超過またはヌル文字あり。本文をコピーしてください"));
#endif
    return;
  }
  sending = true;
#ifdef Q_OS_WIN
  auto *helper = new QProcess(this);
  const auto owner = static_cast<quint32>(winId());
  connect(helper, &QProcess::started, this, [this, helper] {
    AllowSetForegroundWindow(static_cast<DWORD>(helper->processId()));
    // The editor owns foreground activation while the user is submitting.
    // Return it to the original window before hiding or sending the payload.
    const auto target = reinterpret_cast<HWND>(static_cast<ULONG_PTR>(targetWindow));
    if (IsWindow(target) && GetForegroundWindow() == reinterpret_cast<HWND>(winId()))
      SetForegroundWindow(target);
    hide();
    helper->write(outgoing);
    helper->closeWriteChannel();
  });
  connect(helper, &QProcess::finished, this, [this, helper](int code, QProcess::ExitStatus status) {
    const auto error = QString::fromUtf8(helper->readAllStandardError()).trimmed();
    helper->deleteLater();
    finishTransfer(code == 0 && status == QProcess::NormalExit);
    if (transferFailed && !error.isEmpty())
      counterLabel->setToolTip(error);
  });
  connect(helper, &QProcess::errorOccurred, this, [this, helper](QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart) {
      helper->deleteLater();
      finishTransfer(false);
    }
  });
  QTimer::singleShot(8000, helper, [helper] {
    if (helper->state() != QProcess::NotRunning) helper->kill();
  });
  helper->start(QDir(QCoreApplication::applicationDirPath()).absoluteFilePath("../Finput.Settings.exe"),
                {"--commit-immersive", QString::number(targetWindow), QString::number(targetFocus),
                 QString::number(owner)});
#else
  outgoing.append(char(0));
  hide(); // Return focus to the originating context before waiting for its ACK.
  auto *writer = new QSocketNotifier(commitFd, QSocketNotifier::Write, this);
  connect(writer, &QSocketNotifier::activated, this, [this, writer] {
    const auto n = ::send(commitFd, outgoing.constData() + sent,
                          outgoing.size() - sent, MSG_NOSIGNAL | MSG_DONTWAIT);
    if (n < 0 && (errno == EINTR || errno == EAGAIN))
      return;
    if (n > 0 && (sent += n) < outgoing.size())
      return;
    writer->setEnabled(false);
    if (n <= 0 || ::shutdown(commitFd, SHUT_WR) != 0)
      return finishTransfer(false);
    auto *reader = new QSocketNotifier(commitFd, QSocketNotifier::Read, this);
    connect(reader, &QSocketNotifier::activated, this, [this, reader] {
      char ack = 0;
      const auto n = ::recv(commitFd, &ack, 1, MSG_DONTWAIT);
      if (n < 0 && (errno == EINTR || errno == EAGAIN))
        return;
      reader->setEnabled(false);
      finishTransfer(n == 1 && ack == immersiveAck);
    });
  });
  QTimer::singleShot(8000, this, [this] { finishTransfer(false); });
#endif
}

void ImmersiveWindow::cancelAndClose() {
  if (sending)
    return;
  draftTimer->stop();
  committed = true;
  deleteDraft();
#ifndef Q_OS_WIN
  if (commitFd >= 0) {
    ::close(commitFd);
    commitFd = -1;
  }
#endif
  close();
}

void ImmersiveWindow::paintEvent(QPaintEvent *) {
  QPainter p(this);
  QRadialGradient desk(width() * 0.5, height() * 0.32,
                       std::max(width(), height()) * 0.72);
  desk.setColorAt(0.0, QColor("#181613"));
  desk.setColorAt(1.0, QColor("#0B0B0C"));
  p.fillRect(rect(), desk);
}

void ImmersiveWindow::keyPressEvent(QKeyEvent *e) {
#ifdef Q_OS_WIN
  if (e->key() == Qt::Key_R && e->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier)) {
    if (!previewMode && editor->toPlainText().isEmpty()) {
      QFile recent(QFileInfo(configPath.parent_path() / L"immersive_last_submission.txt").filePath());
      if (recent.open(QIODevice::ReadOnly)) {
        setEditorText(QString::fromUtf8(recent.readAll()));
        editor->moveCursor(QTextCursor::End);
        saveDraft();
      }
    }
    return;
  }
#endif
  if (e->key() == Qt::Key_Escape && e->modifiers() == Qt::NoModifier) {
    commitAndClose();
    return;
  }
  if (e->modifiers() & Qt::ControlModifier) {
    if (e->key() == Qt::Key_W) {
      cancelAndClose();
      return;
    }
    if (e->key() == Qt::Key_P) {
      togglePreview();
      return;
    }
    if (e->key() == Qt::Key_Plus || e->key() == Qt::Key_Equal) {
      adjustFontSize(2);
      return;
    }
    if (e->key() == Qt::Key_Minus) {
      adjustFontSize(-2);
      return;
    }
    if (e->key() == Qt::Key_0) {
      settings.immersiveFontSize = 22;
      applyTypography();
      platform::saveSettingsFile(configPath, settings, nullptr);
      return;
    }
  }
  QWidget::keyPressEvent(e);
}

bool ImmersiveWindow::eventFilter(QObject *obj, QEvent *e) {
  if ((obj == editor || obj == preview) && e->type() == QEvent::KeyPress) {
    auto *ke = static_cast<QKeyEvent *>(e);
    if (
#ifdef Q_OS_WIN
        (ke->key() == Qt::Key_R && ke->modifiers() == (Qt::ControlModifier | Qt::ShiftModifier)) ||
#endif
        (ke->key() == Qt::Key_Escape && ke->modifiers() == Qt::NoModifier) ||
        ((ke->modifiers() & Qt::ControlModifier) &&
         (ke->key() == Qt::Key_W || ke->key() == Qt::Key_P ||
          ke->key() == Qt::Key_Plus || ke->key() == Qt::Key_Equal ||
          ke->key() == Qt::Key_Minus || ke->key() == Qt::Key_0))) {
      keyPressEvent(ke);
      return true;
    }
  }
  if ((obj == editor || obj == preview) && e->type() == QEvent::Wheel) {
    auto *we = static_cast<QWheelEvent *>(e);
    if (we->modifiers() & Qt::ControlModifier) {
      adjustFontSize(we->angleDelta().y() > 0 ? 2 : -2);
      return true;
    }
  }
  return QWidget::eventFilter(obj, e);
}

void ImmersiveWindow::closeEvent(QCloseEvent *e) {
  if (sending) {
    e->ignore();
    return;
  }
  draftTimer->stop();
  if (!committed && !saveDraft()) {
    counterLabel->setText(T("草稿保存失败，请复制正文", "下書き保存失敗。本文をコピーしてください"));
    e->ignore();
    return;
  }
#ifndef Q_OS_WIN
  if (commitFd >= 0) {
    ::close(commitFd);
    commitFd = -1;
  }
#endif
  QWidget::closeEvent(e);
}

} // namespace finput
