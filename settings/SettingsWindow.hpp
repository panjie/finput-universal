#pragma once
#include "Theme.hpp"
#include "ThemePlugin.hpp"
#include "Widgets.hpp"
#include "settings.hpp"
#include <QElapsedTimer>
#include <QMainWindow>
#include <filesystem>
#include <functional>
#include <set>
#include <vector>

class QComboBox;
class QFrame;
class QLabel;
class QLineEdit;
class QPlainTextEdit;
class QProcess;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QStackedWidget;
class QTimer;
class QTreeWidget;
class QVBoxLayout;

namespace finput {

class SettingsWindow final : public QMainWindow {
  Q_OBJECT

public:
  explicit SettingsWindow(std::filesystem::path configPath,
                          QWidget *parent = nullptr);
  ~SettingsWindow() override;

  const Settings &currentSettings() const { return settings; }
  void selectPage(int index);
  void reloadFromDisk();
  void resetToDefaults();
  void importThemeFromFile(const QString &filePath);

protected:
#ifdef Q_OS_WIN
  bool nativeEvent(const QByteArray &type, void *message, qintptr *result) override;
#endif
  bool eventFilter(QObject *obj, QEvent *event) override;
  void showEvent(QShowEvent *event) override;
  void hideEvent(QHideEvent *event) override;
  void changeEvent(QEvent *event) override;
  void closeEvent(QCloseEvent *event) override;
  void dragEnterEvent(QDragEnterEvent *event) override;
  void dropEvent(QDropEvent *event) override;

private:
  // Layout & UI helpers matching Settings.xaml
  QLabel *makeGroupHeading(QVBoxLayout *parent, const char *key,
                           int topMargin = 18);
  QFrame *makePanelCard(QVBoxLayout *parent, QVBoxLayout *&inner,
                        int vPad = 2, int hPad = 17);
  void addDivider(QVBoxLayout *panelLayout);
  ui::ToggleSwitch *addToggleRow(QVBoxLayout *panelLayout, const char *titleKey,
                                 const char *hintKey, bool Settings::*member,
                                 bool indent = false,
                                 QWidget **rowOut = nullptr);
  QWidget *addKeycapPairRow(QVBoxLayout *panelLayout, const char *leftTitleKey,
                            const char *leftCapKey, bool leftCapLiteral,
                            const char *rightTitleKey,
                            const char *rightCapKey, bool rightCapLiteral);

  // 8 pages matching Windows Settings.xaml
  void buildInputPage();
  void buildAppearancePage();
  void buildCandidateWindowPage();
  void buildVoicePage();
  void buildImmersivePage();
  void buildCandidatesPage();
  void buildFuzzyPage();
  void buildWordsPage();

  void rebuildAppRulesList();
  void openUpdateDialog();
  void startBackgroundUpdateCheck();
  void applyUpdateIndicator();
  QString updateHelperPath() const;
  QString installedVersion() const;
  void applyTheme();
  void syncWindowEffect();
  void retranslateUi();
  void syncUiFromSettings();
  void saveNow();
  void updatePreviews();

  std::filesystem::path path;
  Settings settings;
  ui::Palette pal;
  ui::ThemeRuntime themeRuntime;
  bool japanese = false;
  bool loading = false;
  int currentPageIdx = 0;

  // Shell chrome
  ui::BrandLogoWidget *brandLogo = nullptr;
  QWidget *windowEffectOverlay = nullptr;
  std::vector<ui::NavRailButton *> navButtons;
  QPushButton *versionBtn = nullptr;
  QLabel *versionLabel = nullptr;
  QWidget *updateDot = nullptr;
  QLabel *updateBadgeLabel = nullptr;
  struct UpdateInfo {
    bool checked = false;
    bool hasUpdate = false;
    bool canSelfUpdate = false;
    QString currentVersion;
    QString latestVersion;
    QString releaseNotes;
    QString releaseUrl;
    QString assetName;
    qint64 assetSize = 0;
  };
  UpdateInfo latestUpdate;
  QElapsedTimer updateCheckAge;
  bool updateDialogOpen = false;
  QProcess *bgUpdateProc = nullptr;
  QLabel *sectionTitle = nullptr;
#ifdef Q_OS_WIN
  QWidget *captionButtons = nullptr;
  QPushButton *maximizeButton = nullptr;
  void updateCaptionButtons();
#endif
  QLabel *sectionDesc = nullptr;
  QScrollArea *scroller = nullptr;
  QStackedWidget *pages = nullptr;

  // Tracked themed & translatable controls
  struct ToggleBinding {
    ui::ToggleSwitch *sw;
    bool Settings::*member;
  };
  std::vector<ToggleBinding> toggles;
  std::vector<ui::PillSegmentGroup *> pillGroups;
  std::vector<ui::SegmentGroup *> segGroups;
  std::vector<std::function<void(bool)>> retranslators;

  // Input page controls
  ui::PillSegmentGroup *inputLangPill = nullptr;
  ui::PillSegmentGroup *defaultLangPill = nullptr;
  QWidget *switchRow = nullptr;
  QComboBox *switchCombo = nullptr;
  QVBoxLayout *appRulesLayout = nullptr;
  std::vector<ui::PillSegmentGroup *> appRulePills;
  QLineEdit *appNameEdit = nullptr;
  void updateLanguageAvailability();

  // Appearance page controls
  ui::PillSegmentGroup *uiLangPill = nullptr;
  ui::PillSegmentGroup *themePill = nullptr;
  ui::PillSegmentGroup *colorPill = nullptr;
  ui::PillSegmentGroup *effectPill = nullptr;
  QLabel *currentColorLabel = nullptr;
  QLabel *currentEffectLabel = nullptr;
  QWidget *themeOptionsSection = nullptr;
  QVBoxLayout *themeOptionsLayout = nullptr;
  QLabel *themeOptionsHeading = nullptr;
  QVBoxLayout *themePluginsLayout = nullptr;
  QLabel *themePluginStatusLabel = nullptr;
  std::vector<ui::ToggleSwitch *> dynamicThemeToggles;
  void rebuildThemeSwatches();
  void rebuildThemeOptionsPanel();
  void rebuildThemePluginsList();
  void importThemeDialog();

  // Candidate window page controls
  QComboBox *candFontCombo = nullptr;
  QComboBox *candSizeCombo = nullptr;
  ui::SegmentGroup *linesSeg = nullptr;
  ui::SegmentGroup *pageSizeSeg = nullptr;
  QLabel *linesLabel = nullptr;
  QLabel *countLabel = nullptr;
  ui::CandidatePreviewWidget *candPreview = nullptr;

  // Voice page controls
  struct VoiceModelRow {
    QString id;
    QString name;
    QString specTag;
    const char *tierKey = nullptr;
    const char *langsKey = nullptr;
    int downloadMb = 0;
    double installedMb = 0.0;
    bool installed = false;
    bool active = false;
    ui::VoiceRadioButton *radio = nullptr;
    QLabel *nameLabel = nullptr;
    QLabel *specLabel = nullptr;
    QFrame *badgeFrame = nullptr;
    QWidget *badgeDot = nullptr;
    QLabel *badgeLabel = nullptr;
    QLabel *summaryLabel = nullptr;
    QPushButton *selectBtn = nullptr;
    QPushButton *downloadBtn = nullptr;
    QPushButton *cancelBtn = nullptr;
    QPushButton *redownloadBtn = nullptr;
    QPushButton *deleteBtn = nullptr;
    QWidget *progressWrap = nullptr;
    QProgressBar *progressBar = nullptr;
    QLabel *progressLabel = nullptr;
  };
  std::vector<VoiceModelRow> voiceModels;
  QPushButton *voiceImportBtn = nullptr;
  QWidget *voiceFeedbackBar = nullptr;
  QLabel *voiceFeedbackLabel = nullptr;
  QFrame *voiceTriggerCard = nullptr;
  QFrame *voiceOverlayCard = nullptr;
  ui::ToggleSwitch *voiceEnabledSwitch = nullptr;
  QProcess *voiceJob = nullptr;
  QString voiceBusyModelId;
  bool voiceDownloading = false;
  bool voiceImporting = false;
  bool voiceCancelRequested = false;
  bool voiceStatusAvailable = false;
  bool closeAfterVoiceJob = false;
  void runVoiceCommand(QProcess &process, QStringList args);
  void cancelVoiceDownload();
  void refreshVoiceStatus();
  void refreshVoiceIcons();
  void showVoiceFeedback(const QString &msg);
  void startVoiceDownload(const QString &modelId, bool force);
  void startVoiceImport();
  void selectVoiceModel(const QString &modelId);
  void deleteVoiceModel(const QString &modelId);
  QComboBox *voiceHoldCombo = nullptr;
  QComboBox *voiceToggleCombo = nullptr;
  QComboBox *voiceLangCombo = nullptr;
  QComboBox *voiceOutputCombo = nullptr;
  QComboBox *voicePosCombo = nullptr;
  QComboBox *voiceIdleCombo = nullptr;

  // Immersive page controls
  QComboBox *immFontCombo = nullptr;
  QComboBox *immSizeCombo = nullptr;
  ui::ImmersivePreviewWidget *immPreview = nullptr;

  // Candidates page controls
  QWidget *numericRow = nullptr;
  QLabel *zhConversionHeading = nullptr;
  QFrame *zhConversionCard = nullptr;
  QLabel *jaConversionHeading = nullptr;
  QFrame *jaConversionCard = nullptr;
  QWidget *jaStandardKeys = nullptr;
  QWidget *jaDirectKeys = nullptr;
  QComboBox *prevPageCombo = nullptr;
  QComboBox *nextPageCombo = nullptr;

  // Fuzzy page controls
  QLabel *zhFuzzyHeading = nullptr;
  QFrame *zhFuzzyCard = nullptr;
  QLabel *jaFuzzyHeading = nullptr;
  QFrame *jaFuzzyCard = nullptr;

  // Words page controls (unified custom + learned/assembled words editor)
  QPlainTextEdit *wordsEdit = nullptr;
  QPushButton *wordsImportBtn = nullptr;
  QLabel *wordImportStatus = nullptr;
  QTreeWidget *learnedWords = nullptr;
  QLabel *learnedWordsStatus = nullptr;
  QPushButton *learnedWordsReload = nullptr;
  QPushButton *learnedWordsDelete = nullptr;
  bool deletingLearnedWords = false;
  bool closeAfterWordJob = false;
  const char *learnedWordResult = nullptr;
  QTimer *wordsSaveTimer = nullptr;
  std::set<QString> assembledWords;
  std::set<QString> assembledOnly;
  std::vector<QString> pendingAssembledKeys;
  QProcess *wordProc = nullptr;
  struct WordTask {
    QString lang;
    QByteArray payload; // Empty for listing.
    std::vector<QString> keys;
  };
  std::vector<WordTask> wordTasks;
  bool wordsLoadedOnce = false;
  bool wordsLoading = false;
  bool wordsDirtyDuringSave = false;
  void nextWordTask();
  void wordTaskFailed();
  void stopWordProc();
  void refreshAssembledWords();
  void mergeAssembledWords(const std::vector<QString> &keys);
  void commitWordsDraft();
  void flushPendingWordDeletes();
  void updateLearnedWordActions();
  void deleteSelectedLearnedWords();
  void finishLearnedWordDelete(bool success);
  void queueWordDeletes(const std::vector<QString> &keys);
};

} // namespace finput
