#pragma once
#include "settings.hpp"
#include <QWidget>
#include <filesystem>

class QFrame;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QTextBrowser;
class QTimer;

namespace finput {

class ImmersiveWindow final : public QWidget {
  Q_OBJECT
  std::filesystem::path configPath;
  Settings settings;
  bool japaneseUi = false;
  int commitFd = -1;
  bool previewMode = false;
  bool committed = false;

  QWidget *sheetWidget = nullptr;
  QFrame *draftBanner = nullptr;
  QLabel *dateLabel = nullptr;
  QLabel *stampLabel = nullptr;
  QLabel *counterLabel = nullptr;
  QLabel *placeholderLabel = nullptr;
  QPlainTextEdit *editor = nullptr;
  QTextBrowser *preview = nullptr;
  QPushButton *previewBtn = nullptr;
  QPushButton *clearBtn = nullptr;
  QPushButton *commitBtn = nullptr;
  QPushButton *cancelBtn = nullptr;
  QTimer *draftTimer = nullptr;

  QString T(const char *zh, const char *ja) const;
  std::filesystem::path draftPath() const;
  void loadDraft();
  bool saveDraft();
  void finishTransfer(bool accepted);
  bool sending = false;
  bool transferFailed = false;
  QByteArray outgoing;
  qsizetype sent = 0;
#ifdef Q_OS_WIN
  quint32 targetWindow = 0;
  quint32 targetFocus = 0;
#endif
  void deleteDraft();
  void applyTypography();
  void updateCounts();
  void togglePreview();
  void adjustFontSize(int delta);
  void commitAndClose();
  void cancelAndClose();

public:
  explicit ImmersiveWindow(std::filesystem::path cfgPath, int commitSocketFd = -1,
                           QWidget *parent = nullptr);
  ~ImmersiveWindow() override;

  QString editorText() const;
  void setEditorText(const QString &text);
  bool isPreviewMode() const { return previewMode; }
#ifdef Q_OS_WIN
  void setWindowsTarget(quint32 foreground, quint32 focus);
#endif

signals:
  void dispatched();

protected:
  void paintEvent(QPaintEvent *) override;
  void keyPressEvent(QKeyEvent *e) override;
  bool eventFilter(QObject *obj, QEvent *e) override;
  void closeEvent(QCloseEvent *e) override;
};

} // namespace finput
