#include "SettingsWindow.hpp"
#include "PlatformBackend.hpp"
#include <QApplication>
#include <QComboBox>
#include <QCoreApplication>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGraphicsOpacityEffect>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeySequence>
#include <QLabel>
#include <QLineEdit>
#include <QMimeData>
#include <QMessageBox>
#include <QSlider>
#include <QPainter>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QProcess>
#include <QProgressBar>
#include <QProxyStyle>
#include <QPushButton>
#include <QRandomGenerator>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QStyleOption>
#include <QTime>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <QVBoxLayout>
#include <algorithm>

namespace finput {

namespace {

void clearLayout(QLayout *layout) {
  if (!layout)
    return;
  while (QLayoutItem *item = layout->takeAt(0)) {
    if (QWidget *w = item->widget()) {
      w->hide();
      w->deleteLater();
      delete item;
    } else if (QLayout *child = item->layout()) {
      clearLayout(child);
      // QLayout inherits QLayoutItem and layout() returns `this`, so
      // deleting `child` frees `item` itself; never delete both.
      delete child;
    } else {
      delete item;
    }
  }
}

class WindowEffectOverlay final : public QWidget {
  ui::ThemeRuntime *runtime = nullptr;
  const ui::Palette *pal = nullptr;
  const bool *japanese = nullptr;
  QElapsedTimer clock;
  QTimer timer;
  bool active = false;

public:
  WindowEffectOverlay(QWidget *parent, ui::ThemeRuntime *rt,
                      const ui::Palette *palette, const bool *ja)
      : QWidget(parent), runtime(rt), pal(palette), japanese(ja) {
    setObjectName("WindowEffectOverlay");
    setAttribute(Qt::WA_TransparentForMouseEvents, true);
    setAttribute(Qt::WA_TranslucentBackground, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setFocusPolicy(Qt::NoFocus);
    clock.start();
    connect(&timer, &QTimer::timeout, this, [this]() {
      if (active && isVisible())
        update();
    });
    hide();
  }

  void sync(bool windowVisible) {
    const bool want = runtime && runtime->hasWindowEffect();
    active = want;
    if (!want) {
      timer.stop();
      hide();
      return;
    }
    if (parentWidget())
      setGeometry(parentWidget()->rect());
    show();
    raise();
    if (windowVisible) {
      const int ms = runtime->windowAnimationIntervalMs();
      if (!timer.isActive() || timer.interval() != ms)
        timer.start(ms);
    } else {
      timer.stop();
    }
    update();
  }

protected:
  void paintEvent(QPaintEvent *) override {
    if (!active || !runtime || !pal || !japanese || width() < 16 ||
        height() < 16)
      return;
    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    const QRectF bounds(0.0, 0.0, width(), height());
    const double sec = clock.isValid() ? clock.elapsed() / 1000.0 : 0.0;
    runtime->renderOverlay(p, bounds, bounds, 0.0, "window", pal->dark,
                           *japanese, sec, false);
  }
};

class ChevronStyle final : public QProxyStyle {
  QColor arrowColor;

public:
  explicit ChevronStyle(const QColor &c) : QProxyStyle("fusion"), arrowColor(c) {}
  void setArrowColor(const QColor &c) { arrowColor = c; }
  void drawPrimitive(PrimitiveElement elem, const QStyleOption *opt,
                     QPainter *p, const QWidget *w) const override {
    if (elem == PE_IndicatorArrowDown && opt) {
      p->save();
      p->setRenderHint(QPainter::Antialiasing, true);
      QPen pen(arrowColor, 1.45, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
      p->setPen(pen);
      const QPointF c = opt->rect.center();
      p->drawLine(QPointF(c.x() - 4.0, c.y() - 2.0),
                  QPointF(c.x(), c.y() + 2.0));
      p->drawLine(QPointF(c.x(), c.y() + 2.0),
                  QPointF(c.x() + 4.0, c.y() - 2.0));
      p->restore();
      return;
    }
    QProxyStyle::drawPrimitive(elem, opt, p, w);
  }
};

struct PageMeta {
  ui::IconKind icon;
  const char *titleKey;
  const char *descKey;
};

constexpr PageMeta kPages[8] = {
    {ui::IconKind::Keyboard, "Input", "InputDescription"},
    {ui::IconKind::Sun, "Appearance", "AppearanceDescription"},
    {ui::IconKind::WindowGrid, "CandidateWindow", "CandidateWindowDescription"},
    {ui::IconKind::Microphone, "Voice", "VoiceDescription"},
    {ui::IconKind::PaperDoc, "Immersive", "ImmersiveDescription"},
    {ui::IconKind::ListLines, "Candidates", "CandidatesDescription"},
    {ui::IconKind::Equalizer, "Fuzzy", "FuzzyDescription"},
    {ui::IconKind::DocPlus, "Words", "WordsDescription"},
};

QString findFinputCli() {
  const QString sibling =
      QDir(QCoreApplication::applicationDirPath()).filePath("finput-cli");
  if (QFileInfo::exists(sibling))
    return sibling;
  const QString inPath = QStandardPaths::findExecutable("finput-cli");
  if (!inPath.isEmpty())
    return inPath;
  const QString localBin = QDir::home().filePath(".local/bin/finput-cli");
  if (QFileInfo::exists(localBin))
    return localBin;
  return "finput-cli";
}

QStringList commonFonts(const QString &preferred) {
  QStringList list;
  const QStringList preferredList = {preferred,        "Noto Sans CJK SC",
                                     "Noto Sans SC",   "Noto Serif CJK SC",
                                     "Noto Serif SC",  "Noto Sans",
                                     "Source Han Sans"};
  const QStringList installed = QFontDatabase::families();
  for (const auto &f : preferredList) {
    if (!f.isEmpty() && !list.contains(f))
      list.append(f);
  }
  for (const auto &f : installed) {
    if (!list.contains(f))
      list.append(f);
  }
  return list;
}

} // namespace

SettingsWindow::SettingsWindow(std::filesystem::path configPath,
                               QWidget *parent)
    : QMainWindow(parent), path(std::move(configPath)) {
  resize(840, 640);
  setMinimumSize(685, 450);
  setAcceptDrops(true);

  auto *root = new QWidget(this);
  auto *rootLayout = new QHBoxLayout(root);
  rootLayout->setContentsMargins(0, 0, 0, 0);
  rootLayout->setSpacing(0);

  // --- Left Navigation Rail (200px, exact Settings.xaml) ---
  auto *rail = new QWidget(root);
  rail->setObjectName("NavRail");
  rail->setFixedWidth(200);
  auto *railLayout = new QVBoxLayout(rail);
  railLayout->setContentsMargins(15, 29, 15, 18);
  railLayout->setSpacing(2);

  auto *brandRow = new QHBoxLayout();
  brandRow->setContentsMargins(8, 0, 0, 32);
  brandRow->setSpacing(8);
  brandLogo = new ui::BrandLogoWidget(rail);
  auto *brandTitle = new QLabel("Finput", rail);
  brandTitle->setObjectName("BrandTitle");
  brandRow->addWidget(brandLogo, 0, Qt::AlignVCenter);
  brandRow->addWidget(brandTitle, 1, Qt::AlignVCenter);
  railLayout->addLayout(brandRow);

  for (int i = 0; i < 8; ++i) {
    auto *btn = new ui::NavRailButton(kPages[i].icon, "", rail);
    connect(btn, &QPushButton::clicked, this, [this, i]() { selectPage(i); });
    navButtons.push_back(btn);
    railLayout->addWidget(btn);
  }

  railLayout->addStretch(1);

  versionBtn = new QPushButton(rail);
  versionBtn->setObjectName("VersionButton");
  versionBtn->setCursor(Qt::PointingHandCursor);
  {
    auto *vLay = new QHBoxLayout(versionBtn);
    vLay->setContentsMargins(8, 5, 8, 5);
    vLay->setSpacing(0);
    versionLabel = new QLabel(installedVersion(), versionBtn);
    versionLabel->setObjectName("VersionLabel");
    updateDot = new QWidget(versionBtn);
    updateDot->setFixedSize(7, 7);
    updateDot->setStyleSheet("background-color: #FF4D4F; border-radius: 3px;");
    updateDot->hide();
    updateBadgeLabel = new QLabel(versionBtn);
    updateBadgeLabel->setObjectName("UpdateBadgeText");
    updateBadgeLabel->hide();
    vLay->addWidget(versionLabel, 0, Qt::AlignVCenter);
    vLay->addSpacing(7);
    vLay->addWidget(updateDot, 0, Qt::AlignVCenter);
    vLay->addSpacing(5);
    vLay->addWidget(updateBadgeLabel, 0, Qt::AlignVCenter);
    vLay->addStretch(1);
    versionBtn->setFixedHeight(28);
  }
  retranslators.push_back([this](bool) { applyUpdateIndicator(); });
  if (platform::usesNativeUpdater()) {
    connect(versionBtn, &QPushButton::clicked, this, [] {
      platform::openNativeUpdater();
    });
  } else {
    connect(versionBtn, &QPushButton::clicked, this,
            &SettingsWindow::openUpdateDialog);
    QTimer::singleShot(500, this, &SettingsWindow::startBackgroundUpdateCheck);
  }
  railLayout->addWidget(versionBtn);

  rootLayout->addWidget(rail);

  // --- Right Content Surface (Margin 29,23,29,19 exact Settings.xaml) ---
  auto *surface = new QWidget(root);
  surface->setObjectName("ContentSurface");
  auto *surfaceLayout = new QVBoxLayout(surface);
  surfaceLayout->setContentsMargins(29, 23, 29, 19);
  surfaceLayout->setSpacing(0);

  sectionTitle = new QLabel(surface);
  sectionTitle->setObjectName("SectionTitle");
  sectionDesc = new QLabel(surface);
  sectionDesc->setObjectName("SectionDescription");
  sectionDesc->setWordWrap(true);
  sectionDesc->setContentsMargins(0, 5, 0, 18);

  surfaceLayout->addWidget(sectionTitle);
  surfaceLayout->addWidget(sectionDesc);

  scroller = new QScrollArea(surface);
  scroller->setWidgetResizable(true);
  scroller->setFrameShape(QFrame::NoFrame);
  scroller->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);

  pages = new QStackedWidget(scroller);
  buildInputPage();
  buildAppearancePage();
  buildCandidateWindowPage();
  buildVoicePage();
  buildImmersivePage();
  buildCandidatesPage();
  buildFuzzyPage();
  buildWordsPage();

  scroller->setWidget(pages);
  surfaceLayout->addWidget(scroller, 1);

  rootLayout->addWidget(surface, 1);
  setCentralWidget(root);

  windowEffectOverlay =
      new WindowEffectOverlay(root, &themeRuntime, &pal, &japanese);
  root->installEventFilter(this);

  auto *closeSc = new QShortcut(QKeySequence::Close, this);
  connect(closeSc, &QShortcut::activated, this, &QWidget::close);
  auto *escSc = new QShortcut(QKeySequence(Qt::Key_Escape), this);
  connect(escSc, &QShortcut::activated, this, &QWidget::close);

  reloadFromDisk();
  selectPage(0);
  auto *watch = new QTimer(this);
  connect(watch, &QTimer::timeout, this, [this] {
    if (!isVisible() || isMinimized() ||
        !themeRuntime.resourcesChanged(userThemesDir(path)))
      return;
    applyTheme();
    rebuildThemeSwatches();
    rebuildThemeOptionsPanel();
    rebuildThemePluginsList();
    retranslateUi();
    updatePreviews();
  });
  watch->start(1000);
}

SettingsWindow::~SettingsWindow() {
  stopLearnedProc();
  if (bgUpdateProc && bgUpdateProc->state() != QProcess::NotRunning) {
    bgUpdateProc->terminate();
    if (!bgUpdateProc->waitForFinished(300))
      bgUpdateProc->kill();
  }
  if (voiceJob && voiceJob->state() != QProcess::NotRunning) {
    voiceJob->terminate();
    if (!voiceJob->waitForFinished(500))
      voiceJob->kill();
  }
}

void SettingsWindow::stopLearnedProc() {
  if (!learnedProc)
    return;
  QProcess *p = learnedProc;
  learnedProc = nullptr;
  p->disconnect(this);
  if (p->state() != QProcess::NotRunning) {
    p->kill();
    p->waitForFinished(500);
  }
  p->deleteLater();
}

QLabel *SettingsWindow::makeGroupHeading(QVBoxLayout *parent, const char *key,
                                         int topMargin) {
  auto *lbl = new QLabel();
  lbl->setObjectName("GroupHeading");
  lbl->setContentsMargins(1, topMargin, 0, 8);
  parent->addWidget(lbl);
  retranslators.push_back(
      [lbl, key](bool ja) { lbl->setText(ui::trUi(key, ja)); });
  return lbl;
}

QFrame *SettingsWindow::makePanelCard(QVBoxLayout *parent, QVBoxLayout *&inner,
                                      int vPad, int hPad) {
  auto *card = new QFrame();
  card->setObjectName("PanelCard");
  inner = new QVBoxLayout(card);
  inner->setContentsMargins(hPad, vPad, hPad, vPad);
  inner->setSpacing(0);
  parent->addWidget(card);
  return card;
}

void SettingsWindow::addDivider(QVBoxLayout *panelLayout) {
  auto *line = new QFrame();
  line->setObjectName("RowDivider");
  panelLayout->addWidget(line);
}

ui::ToggleSwitch *SettingsWindow::addToggleRow(QVBoxLayout *panelLayout,
                                               const char *titleKey,
                                               const char *hintKey,
                                               bool Settings::*member,
                                               bool indent,
                                               QWidget **rowOut) {
  auto *row = new QWidget();
  if (rowOut)
    *rowOut = row;
  auto *hl = new QHBoxLayout(row);
  hl->setContentsMargins(indent ? 16 : 0, 11, 0, 11);
  hl->setSpacing(12);

  auto *textCol = new QVBoxLayout();
  textCol->setContentsMargins(0, 0, 0, 0);
  textCol->setSpacing(3);

  auto *title = new QLabel(row);
  title->setObjectName("RowTitle");
  title->setWordWrap(true);
  textCol->addWidget(title);

  QLabel *hint = nullptr;
  if (hintKey) {
    hint = new QLabel(row);
    hint->setObjectName("RowHint");
    hint->setWordWrap(true);
    textCol->addWidget(hint);
  }

  auto *sw = new ui::ToggleSwitch(row);
  sw->setAccessibleName(ui::trUi(titleKey, false));
  toggles.push_back({sw, member});

  retranslators.push_back([title, hint, sw, titleKey, hintKey](bool ja) {
    const QString t = ui::trUi(titleKey, ja);
    title->setText(t);
    sw->setAccessibleName(t);
    if (hint && hintKey)
      hint->setText(ui::trUi(hintKey, ja));
  });

  connect(sw, &QCheckBox::toggled, this, [this, member](bool checked) {
    if (loading)
      return;
    settings.*member = checked;
    if (numericRow && member == &Settings::association)
      numericRow->setEnabled(checked);
    if (jaStandardKeys && jaDirectKeys &&
        member == &Settings::japaneseDirectSelect) {
      jaStandardKeys->setVisible(!checked);
      jaDirectKeys->setVisible(checked);
    }
    if (member == &Settings::reduceMotion) {
      applyTheme();
      updatePreviews();
    }
    if (member == &Settings::horizontal) {
      retranslateUi();
      updatePreviews();
    }
    saveNow();
  });

  hl->addLayout(textCol, 1);
  hl->addWidget(sw, 0, Qt::AlignVCenter);
  panelLayout->addWidget(row);
  return sw;
}

QWidget *SettingsWindow::addKeycapPairRow(
    QVBoxLayout *panelLayout, const char *leftTitleKey, const char *leftCapKey,
    bool leftCapLiteral, const char *rightTitleKey, const char *rightCapKey,
    bool rightCapLiteral) {
  auto *w = new QWidget();
  auto *hl = new QHBoxLayout(w);
  hl->setContentsMargins(0, 9, 0, 9);
  hl->setSpacing(12);

  auto *lt = new QLabel(w);
  lt->setObjectName("RowTitle");
  auto *lc = new QLabel(w);
  lc->setObjectName("KeycapBadge");

  auto *sep = new QFrame(w);
  sep->setObjectName("VerticalDivider");

  auto *rt = new QLabel(w);
  rt->setObjectName("RowTitle");
  auto *rc = new QLabel(w);
  rc->setObjectName("KeycapBadge");

  hl->addWidget(lt, 1);
  hl->addWidget(lc, 0);
  hl->addWidget(sep);
  hl->addWidget(rt, 1);
  hl->addWidget(rc, 0);

  retranslators.push_back([lt, lc, rt, rc, leftTitleKey, leftCapKey,
                           leftCapLiteral, rightTitleKey, rightCapKey,
                           rightCapLiteral](bool ja) {
    lt->setText(ui::trUi(leftTitleKey, ja));
    lc->setText(leftCapLiteral ? QString::fromUtf8(leftCapKey)
                               : ui::trUi(leftCapKey, ja));
    rt->setText(ui::trUi(rightTitleKey, ja));
    rc->setText(rightCapLiteral ? QString::fromUtf8(rightCapKey)
                                : ui::trUi(rightCapKey, ja));
  });

  panelLayout->addWidget(w);
  return w;
}

// --- Page 0: Input (输入与切换) ---
void SettingsWindow::buildInputPage() {
  auto *page = new QWidget();
  auto *vl = new QVBoxLayout(page);
  vl->setContentsMargins(0, 0, 6, 12);
  vl->setSpacing(0);

  makeGroupHeading(vl, "InputMode", 0);
  QVBoxLayout *card = nullptr;
  makePanelCard(vl, card);

  // InputLanguages pill row (both / zh / ja)
  {
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 8, 0, 8);
    row->setSpacing(12);
    auto *col = new QVBoxLayout();
    col->setSpacing(3);
    auto *lbl = new QLabel();
    lbl->setObjectName("RowTitle");
    auto *hint = new QLabel();
    hint->setObjectName("RowHint");
    hint->setWordWrap(true);
    col->addWidget(lbl);
    col->addWidget(hint);
    inputLangPill = new ui::PillSegmentGroup();
    inputLangPill->setOptions({
        {"both", QStringLiteral("中·あ"), ""},
        {"zh", QStringLiteral("中"), ""},
        {"ja", QStringLiteral("あ"), ""},
    });
    pillGroups.push_back(inputLangPill);
    connect(inputLangPill, &ui::PillSegmentGroup::activated, this,
            [this](const QString &id) {
              if (loading)
                return;
              settings.inputLanguages = id.toStdString();
              updateLanguageAvailability();
              saveNow();
            });
    retranslators.push_back([this, lbl, hint](bool ja) {
      lbl->setText(ui::trUi("InputLanguages", ja));
      hint->setText(ui::trUi("InputLanguagesHint", ja));
      inputLangPill->setOptionTooltip("both", ui::trUi("InputLangBoth", ja));
      inputLangPill->setOptionTooltip("zh", ui::trUi("InputLangZh", ja));
      inputLangPill->setOptionTooltip("ja", ui::trUi("InputLangJa", ja));
    });
    row->addLayout(col, 1);
    row->addWidget(inputLangPill, 0, Qt::AlignVCenter);
    card->addLayout(row);
  }
  addDivider(card);

  // DefaultInputLanguage pill row
  {
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 8, 0, 8);
    auto *lbl = new QLabel();
    lbl->setObjectName("RowTitle");
    defaultLangPill = new ui::PillSegmentGroup();
    defaultLangPill->setOptions({
        {"system", "", "", ui::IconKind::Monitor},
        {"zh", "中", ""},
        {"ja", "あ", ""},
        {"en", "英", ""},
    });
    pillGroups.push_back(defaultLangPill);
    connect(defaultLangPill, &ui::PillSegmentGroup::activated, this,
            [this](const QString &id) {
              if (loading)
                return;
              settings.defaultInputLanguage = id.toStdString();
              saveNow();
            });
    retranslators.push_back([this, lbl](bool ja) {
      lbl->setText(ui::trUi("DefaultInputLanguage", ja));
      defaultLangPill->setOptionTooltip("system", ui::trUi("System", ja));
      defaultLangPill->setOptionTooltip("zh", ui::trUi("AppInputChinese", ja));
      defaultLangPill->setOptionTooltip("ja", ui::trUi("AppInputJapanese", ja));
      defaultLangPill->setOptionTooltip("en", ui::trUi("AppInputEnglish", ja));
    });
    row->addWidget(lbl, 1);
    row->addWidget(defaultLangPill, 0, Qt::AlignVCenter);
    card->addLayout(row);
  }
  addDivider(card);

  // Switch shortcut combo (LIVE in addon.cpp!)
  {
    switchRow = new QWidget();
    auto *row = new QHBoxLayout(switchRow);
    row->setContentsMargins(0, 9, 0, 9);
    auto *lbl = new QLabel(switchRow);
    lbl->setObjectName("RowTitle");
    switchCombo = new QComboBox(switchRow);
    switchCombo->setMinimumWidth(140);
    switchCombo->addItem("CapsLock", "CapsLock");
    switchCombo->addItem("Ctrl+;", "Ctrl+;");
    switchCombo->addItem("Ctrl+J", "Ctrl+J");
    switchCombo->addItem("Alt+Shift", "Alt+Shift");
    if (platform::supportsSwitchNone())
      switchCombo->addItem("None", "None");
    connect(switchCombo, &QComboBox::currentIndexChanged, this, [this](int i) {
      if (loading || i < 0)
        return;
      settings.switchShortcut = switchCombo->itemData(i).toString().toStdString();
      settings.hotkey = settings.switchShortcut;
      platform::onSwitchShortcutChanged(settings);
      saveNow();
    });
    retranslators.push_back([this, lbl](bool ja) {
      lbl->setText(ui::trUi("Switch", ja));
      if (int idx = switchCombo->findData("None"); idx >= 0)
        switchCombo->setItemText(idx, ui::trUi("NoneEffect", ja));
    });
    row->addWidget(lbl, 1);
    row->addWidget(switchCombo, 0, Qt::AlignVCenter);
    card->addWidget(switchRow);
  }
  addDivider(card);

  // Temporary English Keycap hint row
  {
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 9, 0, 9);
    auto *col = new QVBoxLayout();
    col->setSpacing(3);
    auto *t = new QLabel();
    t->setObjectName("RowTitle");
    auto *h = new QLabel();
    h->setObjectName("RowHint");
    h->setWordWrap(true);
    col->addWidget(t);
    col->addWidget(h);
    auto *cap = new QLabel("Shift");
    cap->setObjectName("KeycapBadge");
    retranslators.push_back([t, h](bool ja) {
      t->setText(ui::trUi("English", ja));
      h->setText(ui::trUi("EnglishHint", ja));
    });
    row->addLayout(col, 1);
    row->addWidget(cap, 0, Qt::AlignVCenter);
    card->addLayout(row);
  }

  // App Input Modes panel
  makeGroupHeading(vl, "AppInputModes", 18);
  QVBoxLayout *appCard = nullptr;
  makePanelCard(vl, appCard, 12, 16);

  auto *appHint = new QLabel();
  appHint->setObjectName("RowHint");
  appHint->setWordWrap(true);
  appHint->setContentsMargins(0, 0, 0, 8);
  appCard->addWidget(appHint);

  appRulesLayout = new QVBoxLayout();
  appRulesLayout->setSpacing(6);
  appCard->addLayout(appRulesLayout);

  auto *execLbl = new QLabel();
  execLbl->setObjectName("RowHint");
  execLbl->setContentsMargins(0, 8, 0, 4);
  appCard->addWidget(execLbl);

  auto *addRow = new QHBoxLayout();
  addRow->setSpacing(8);
  appNameEdit = new QLineEdit();
  auto *addBtn = new QPushButton();
  addBtn->setObjectName("TintButton");
  addBtn->setCursor(Qt::PointingHandCursor);
  connect(addBtn, &QPushButton::clicked, this, [this]() {
    QString name = appNameEdit->text().trimmed();
    if (name.isEmpty())
      return;
    for (const auto &r : settings.appInputModes) {
      if (QString::fromStdString(r.first).compare(name, Qt::CaseInsensitive) == 0)
        return;
    }
    if (settings.appInputModes.size() >= 64)
      return;
    settings.appInputModes.emplace_back(name.toStdString(), "en");
    appNameEdit->clear();
    rebuildAppRulesList();
    saveNow();
  });
  addRow->addWidget(appNameEdit, 1);
  addRow->addWidget(addBtn, 0);
  appCard->addLayout(addRow);

  retranslators.push_back([appHint, execLbl, addBtn](bool ja) {
    appHint->setText(ui::trUi("AppInputHint", ja));
    execLbl->setText(ui::trUi("AppExecutable", ja));
    addBtn->setText(ui::trUi("AppInputAdd", ja));
  });

  vl->addStretch(1);
  pages->addWidget(page);
}

void SettingsWindow::rebuildAppRulesList() {
  clearLayout(appRulesLayout);
  for (size_t i = 0; i < settings.appInputModes.size(); ++i) {
    auto *rowWidget = new QWidget();
    auto *hl = new QHBoxLayout(rowWidget);
    hl->setContentsMargins(0, 0, 0, 0);
    hl->setSpacing(8);

    auto *nameLbl =
        new QLabel(QString::fromStdString(settings.appInputModes[i].first),
                   rowWidget);
    nameLbl->setObjectName("RowTitle");

    auto *modeCombo = new QComboBox(rowWidget);
    modeCombo->setMinimumWidth(94);
    modeCombo->addItem(ui::trUi("AppInputChinese", japanese), "zh");
    modeCombo->addItem(ui::trUi("AppInputJapanese", japanese), "ja");
    modeCombo->addItem(ui::trUi("AppInputEnglish", japanese), "en");
    if (auto *model = qobject_cast<QStandardItemModel *>(modeCombo->model())) {
      if (auto *item = model->item(0))
        item->setEnabled(settings.chineseEnabled());
      if (auto *item = model->item(1))
        item->setEnabled(settings.japaneseEnabled());
    }
    int idx = modeCombo->findData(
        QString::fromStdString(settings.appInputModes[i].second));
    modeCombo->setCurrentIndex(idx >= 0 ? idx : 2);
    connect(modeCombo, &QComboBox::currentIndexChanged, this,
            [this, i, modeCombo](int cIdx) {
              if (i >= settings.appInputModes.size() || cIdx < 0)
                return;
              settings.appInputModes[i].second =
                  modeCombo->itemData(cIdx).toString().toStdString();
              saveNow();
            });

    auto *delBtn =
        new QPushButton(ui::trUi("AppInputRemove", japanese), rowWidget);
    delBtn->setObjectName("TintButton");
    delBtn->setCursor(Qt::PointingHandCursor);
    connect(delBtn, &QPushButton::clicked, this, [this, i]() {
      if (i >= settings.appInputModes.size())
        return;
      settings.appInputModes.erase(settings.appInputModes.begin() +
                                   static_cast<ptrdiff_t>(i));
      rebuildAppRulesList();
      saveNow();
    });

    hl->addWidget(nameLbl, 1);
    hl->addWidget(modeCombo, 0);
    hl->addWidget(delBtn, 0);
    appRulesLayout->addWidget(rowWidget);
  }
}

void SettingsWindow::updateLanguageAvailability() {
  const bool zh = settings.chineseEnabled();
  const bool ja = settings.japaneseEnabled();
  const bool both = settings.bilingualEnabled();

  if (defaultLangPill) {
    defaultLangPill->setOptionEnabled("zh", zh);
    defaultLangPill->setOptionEnabled("ja", ja);
    if (!zh && settings.defaultInputLanguage == "zh") {
      settings.defaultInputLanguage = "ja";
      defaultLangPill->setSelectedId("ja");
    } else if (!ja && settings.defaultInputLanguage == "ja") {
      settings.defaultInputLanguage = "zh";
      defaultLangPill->setSelectedId("zh");
    }
  }
  if (switchRow)
    switchRow->setEnabled(both);

  if (zhConversionHeading)
    zhConversionHeading->setEnabled(zh);
  if (zhConversionCard)
    zhConversionCard->setEnabled(zh);
  if (jaConversionHeading)
    jaConversionHeading->setEnabled(ja);
  if (jaConversionCard)
    jaConversionCard->setEnabled(ja);

  if (zhFuzzyHeading)
    zhFuzzyHeading->setEnabled(zh);
  if (zhFuzzyCard)
    zhFuzzyCard->setEnabled(zh);
  if (jaFuzzyHeading)
    jaFuzzyHeading->setEnabled(ja);
  if (jaFuzzyCard)
    jaFuzzyCard->setEnabled(ja);

  if (learnedFilterSeg) {
    learnedFilterSeg->setItemEnabled(1, zh);
    learnedFilterSeg->setItemEnabled(2, ja);
    if ((!zh && learnedFilterLang == "zh") ||
        (!ja && learnedFilterLang == "ja")) {
      learnedFilterLang = "all";
      learnedFilterSeg->setCurrentValue(0);
      rebuildLearnedList();
    }
  }

  rebuildAppRulesList();
}

// --- Page 1: Appearance (外观与语言) ---
void SettingsWindow::buildAppearancePage() {
  auto *page = new QWidget();
  auto *vl = new QVBoxLayout(page);
  vl->setContentsMargins(0, 4, 6, 12);
  vl->setSpacing(0);

  QVBoxLayout *card = nullptr;
  makePanelCard(vl, card);

  // UI Language
  {
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 9, 0, 9);
    auto *lbl = new QLabel();
    lbl->setObjectName("RowTitle");
    uiLangPill = new ui::PillSegmentGroup();
    uiLangPill->setOptions({
        {"System", "", "", ui::IconKind::Monitor},
        {"zh", "中", "简体中文"},
        {"ja", "あ", "日本語"},
    });
    pillGroups.push_back(uiLangPill);
    connect(uiLangPill, &ui::PillSegmentGroup::activated, this,
            [this](const QString &id) {
              if (loading)
                return;
              settings.uiLanguage = id.toStdString();
              retranslateUi();
              rebuildAppRulesList();
              updatePreviews();
              saveNow();
            });
    retranslators.push_back([this, lbl](bool ja) {
      lbl->setText(ui::trUi("Language", ja));
      uiLangPill->setOptionTooltip("System", ui::trUi("System", ja));
    });
    row->addWidget(lbl, 1);
    row->addWidget(uiLangPill, 0, Qt::AlignVCenter);
    card->addLayout(row);
  }
  addDivider(card);

  // Dark / Light / System Theme
  {
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 9, 0, 9);
    auto *lbl = new QLabel();
    lbl->setObjectName("RowTitle");
    themePill = new ui::PillSegmentGroup();
    themePill->setOptions({
        {"System", "", "", ui::IconKind::Monitor},
        {"Light", "", "", ui::IconKind::Sun},
        {"Dark", "", "", ui::IconKind::Moon},
    });
    pillGroups.push_back(themePill);
    connect(themePill, &ui::PillSegmentGroup::activated, this,
            [this](const QString &id) {
              if (loading)
                return;
              settings.theme = id.toStdString();
              applyTheme();
              rebuildThemePluginsList();
              updatePreviews();
              saveNow();
            });
    retranslators.push_back([this, lbl](bool ja) {
      lbl->setText(ui::trUi("Theme", ja));
      themePill->setOptionTooltip("System", ui::trUi("System", ja));
      themePill->setOptionTooltip("Light", ui::trUi("Light", ja));
      themePill->setOptionTooltip("Dark", ui::trUi("Dark", ja));
    });
    row->addWidget(lbl, 1);
    row->addWidget(themePill, 0, Qt::AlignVCenter);
    card->addLayout(row);
  }
  addDivider(card);

  // 6 Color Scheme Swatches + Random
  {
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 9, 0, 9);
    auto *lbl = new QLabel();
    lbl->setObjectName("RowTitle");
    currentColorLabel = new QLabel();
    currentColorLabel->setObjectName("RowHint");
    currentColorLabel->setContentsMargins(10, 0, 8, 0);

    colorPill = new ui::PillSegmentGroup();
    pillGroups.push_back(colorPill);
    connect(colorPill, &ui::PillSegmentGroup::activated, this,
            [this](const QString &id) {
              if (loading)
                return;
              if (id == "Random") {
                settings.colorSeed =
                    static_cast<int>(QRandomGenerator::global()->bounded(1, 0x7fffffff));
              } else {
                settings.colorSeed = 0;
                settings.colorScheme = id.toStdString();
              }
              applyTheme();
              retranslateUi();
              rebuildThemeOptionsPanel();
              updatePreviews();
              saveNow();
            });
    retranslators.push_back([this, lbl](bool ja) {
      lbl->setText(ui::trUi("ColorScheme", ja));
      for (const auto &s : ui::kColorSchemes)
        colorPill->setOptionTooltip(s.id, ui::trUi(s.labelKey, ja));
      for (const auto &p : themeRuntime.plugins())
        if (p.isTheme())
          colorPill->setOptionTooltip(QString::fromStdString(p.id),
                                      p.localizedName(ja));
      colorPill->setOptionTooltip("Random", ui::trUi("RandomColorHint", ja));
      if (const auto *tp = themeRuntime.themePlugin()) {
        currentColorLabel->setText(tp->localizedName(ja));
      } else {
        QString eff = ui::effectiveColorScheme(settings.colorScheme,
                                               settings.colorSeed);
        currentColorLabel->setText(ui::trUi(eff.toStdString(), ja));
      }
    });
    row->addWidget(lbl, 0);
    row->addWidget(currentColorLabel, 1);
    row->addWidget(colorPill, 0, Qt::AlignVCenter);
    card->addLayout(row);
  }
  addDivider(card);

  // Season Effect (+ user effect plugins)
  {
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 9, 0, 9);
    auto *lbl = new QLabel();
    lbl->setObjectName("RowTitle");
    currentEffectLabel = new QLabel();
    currentEffectLabel->setObjectName("RowHint");
    currentEffectLabel->setContentsMargins(10, 0, 8, 0);

    effectPill = new ui::PillSegmentGroup();
    pillGroups.push_back(effectPill);
    connect(effectPill, &ui::PillSegmentGroup::activated, this,
            [this](const QString &id) {
              if (loading)
                return;
              if (id == "Random") {
                settings.effectId.clear();
                settings.effectSeed =
                    static_cast<int>(QRandomGenerator::global()->bounded(1, 0x7fffffff));
              } else {
                settings.effectId = id.toStdString();
                settings.effectSeed = 0;
              }
              applyTheme();
              retranslateUi();
              rebuildThemeOptionsPanel();
              updatePreviews();
              saveNow();
            });
    retranslators.push_back([this, lbl](bool ja) {
      lbl->setText(ui::trUi("SeasonEffect", ja));
      effectPill->setOptionTooltip("None", ui::trUi("NoneEffect", ja));
      effectPill->setOptionTooltip(
          "Sakura", ui::seasonalEffectLabel(ui::SeasonalEffect::Sakura, ja));
      effectPill->setOptionTooltip(
          "Firefly", ui::seasonalEffectLabel(ui::SeasonalEffect::Firefly, ja));
      effectPill->setOptionTooltip(
          "Ginkgo", ui::seasonalEffectLabel(ui::SeasonalEffect::Ginkgo, ja));
      effectPill->setOptionTooltip(
          "Christmas",
          ui::seasonalEffectLabel(ui::SeasonalEffect::Christmas, ja));
      for (const auto &p : themeRuntime.plugins())
        if (p.isEffect() && !p.isTheme())
          effectPill->setOptionTooltip(QString::fromStdString(p.id),
                                       p.localizedName(ja));
      effectPill->setOptionTooltip("Random", ui::trUi("RandomEffectHint", ja));
      if (const auto *ep = themeRuntime.effectPlugin()) {
        currentEffectLabel->setText(ep->localizedName(ja));
      } else {
        auto resolved =
            ui::resolveSeasonalEffect(settings.effectId, settings.effectSeed);
        currentEffectLabel->setText(
            settings.effectSeed > 0
                ? QStringLiteral("%1 · %2")
                      .arg(ui::trUi("RandomEffect", ja),
                           ui::seasonalEffectLabel(resolved, ja))
                : ui::seasonalEffectLabel(resolved, ja));
      }
    });
    row->addWidget(lbl, 0);
    row->addWidget(currentEffectLabel, 1);
    row->addWidget(effectPill, 0, Qt::AlignVCenter);
    card->addLayout(row);
  }

  addDivider(card);
  addToggleRow(card, "ReduceMotion", "ReduceMotionHint", &Settings::reduceMotion);

  // Dynamic Theme Plugin Options Section (shown only when active theme/effect declares options)
  themeOptionsSection = new QWidget();
  auto *optWrap = new QVBoxLayout(themeOptionsSection);
  optWrap->setContentsMargins(0, 0, 0, 0);
  optWrap->setSpacing(0);
  themeOptionsHeading = new QLabel();
  themeOptionsHeading->setObjectName("GroupHeading");
  themeOptionsHeading->setContentsMargins(1, 18, 0, 8);
  optWrap->addWidget(themeOptionsHeading);
  makePanelCard(optWrap, themeOptionsLayout);
  themeOptionsSection->hide();
  vl->addWidget(themeOptionsSection);

  // Theme Plugins section header + Import & Open Themes Folder buttons
  auto *hdrRow = new QHBoxLayout();
  hdrRow->setContentsMargins(1, 18, 0, 8);
  hdrRow->setSpacing(8);
  auto *plugHeading = new QLabel();
  plugHeading->setObjectName("GroupHeading");
  auto *importBtn = new QPushButton();
  importBtn->setObjectName("HeaderActionButton");
  importBtn->setCursor(Qt::PointingHandCursor);
  connect(importBtn, &QPushButton::clicked, this,
          &SettingsWindow::importThemeDialog);
  auto *openDirBtn = new QPushButton();
  openDirBtn->setObjectName("HeaderActionButton");
  openDirBtn->setCursor(Qt::PointingHandCursor);
  auto openThemesFolder = [this]() {
    auto dir = userThemesDir(path);
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    QDesktopServices::openUrl(
        QUrl::fromLocalFile(QString::fromStdU16String(dir.u16string())));
  };
  connect(openDirBtn, &QPushButton::clicked, this, openThemesFolder);
  hdrRow->addWidget(plugHeading, 1);
  hdrRow->addWidget(importBtn, 0);
  hdrRow->addWidget(openDirBtn, 0);
  vl->addLayout(hdrRow);

  QVBoxLayout *plugCard = nullptr;
  makePanelCard(vl, plugCard, 12, 12);
  themePluginsLayout = new QVBoxLayout();
  themePluginsLayout->setContentsMargins(0, 0, 0, 0);
  themePluginsLayout->setSpacing(6);
  plugCard->addLayout(themePluginsLayout);
  themePluginStatusLabel = new QLabel();
  themePluginStatusLabel->setObjectName("AccentHint");
  themePluginStatusLabel->setWordWrap(true);
  themePluginStatusLabel->hide();
  plugCard->addWidget(themePluginStatusLabel);

  retranslators.push_back(
      [this, plugHeading, importBtn, openDirBtn](bool ja) {
        plugHeading->setText(ui::trUi("ThemePlugins", ja));
        importBtn->setText(ui::trUi("ImportTheme", ja));
        openDirBtn->setText(ja ? QStringLiteral("テーマフォルダ")
                               : QStringLiteral("主题目录"));
        if (themeOptionsHeading)
          themeOptionsHeading->setText(ja ? QStringLiteral("テーマオプション")
                                          : QStringLiteral("主题选项"));
      });

  vl->addStretch(1);
  pages->addWidget(page);
}

void SettingsWindow::rebuildThemeSwatches() {
  if (!colorPill || !effectPill)
    return;
  std::vector<ui::PillOption> swatchOpts;
  for (const auto &s : ui::kColorSchemes) {
    swatchOpts.push_back(
        {s.id, "", ui::trUi(s.labelKey, japanese), ui::IconKind::None,
         QColor(s.lightHex), QColor(s.darkHex), true});
  }
  for (const auto &p : themeRuntime.plugins()) {
    if (!p.isTheme())
      continue;
    ui::PillOption po{QString::fromStdString(p.id), "",
                      p.localizedName(japanese), ui::IconKind::None,
                      p.swatchColor(false), p.swatchColor(true), true};
    po.swatchLightStops = p.swatchColors(false);
    po.swatchDarkStops = p.swatchColors(true);
    swatchOpts.push_back(std::move(po));
  }
  swatchOpts.push_back({"Random", "", ui::trUi("RandomColorHint", japanese),
                        ui::IconKind::Shuffle});
  colorPill->setOptions(std::move(swatchOpts));
  colorPill->setSelectedId(
      settings.colorSeed > 0 ? "Random"
                             : QString::fromStdString(settings.colorScheme));

  std::vector<ui::PillOption> fxOpts = {
      {"None", "", ui::trUi("NoneEffect", japanese), ui::IconKind::Ban},
      {"Sakura", "", ui::seasonalEffectLabel(ui::SeasonalEffect::Sakura, japanese),
       ui::IconKind::Sakura},
      {"Firefly", "",
       ui::seasonalEffectLabel(ui::SeasonalEffect::Firefly, japanese),
       ui::IconKind::Firefly},
      {"Ginkgo", "", ui::seasonalEffectLabel(ui::SeasonalEffect::Ginkgo, japanese),
       ui::IconKind::Ginkgo},
      {"Christmas", "",
       ui::seasonalEffectLabel(ui::SeasonalEffect::Christmas, japanese),
       ui::IconKind::Snowflake},
  };
  for (const auto &p : themeRuntime.plugins()) {
    if (p.isEffect() && !p.isTheme()) {
      ui::PillOption po{QString::fromStdString(p.id), "",
                        p.localizedName(japanese), ui::IconKind::None,
                        p.swatchColor(false), p.swatchColor(true), true};
      po.swatchLightStops = p.swatchColors(false);
      po.swatchDarkStops = p.swatchColors(true);
      fxOpts.push_back(std::move(po));
    }
  }
  fxOpts.push_back({"Random", "", ui::trUi("RandomEffectHint", japanese),
                    ui::IconKind::Shuffle});
  effectPill->setOptions(std::move(fxOpts));
  if (settings.effectSeed > 0) {
    effectPill->setSelectedId("Random");
  } else if (const auto *ep = themeRuntime.effectPlugin()) {
    effectPill->setSelectedId(QString::fromStdString(ep->id));
  } else {
    auto fx = ui::resolveSeasonalEffect(settings.effectId, 0);
    effectPill->setSelectedId(ui::seasonalEffectId(fx));
  }
}

void SettingsWindow::rebuildThemeOptionsPanel() {
  if (!themeOptionsSection || !themeOptionsLayout)
    return;
  dynamicThemeToggles.clear();
  clearLayout(themeOptionsLayout);

  std::vector<const ui::ThemePlugin *> activePlugins;
  if (const auto *tp = themeRuntime.themePlugin(); tp && !tp->options.empty())
    activePlugins.push_back(tp);
  if (const auto *ep = themeRuntime.effectPlugin();
      ep && !ep->options.empty() && ep != themeRuntime.themePlugin())
    activePlugins.push_back(ep);

  if (activePlugins.empty()) {
    themeOptionsSection->hide();
    return;
  }

  bool firstRow = true;
  for (const auto *plug : activePlugins) {
    const std::string pid = plug->id;
    auto savedIt = settings.themeOptions.find(pid);
    const auto *saved =
        savedIt != settings.themeOptions.end() ? &savedIt->second : nullptr;

    for (const auto &opt : plug->options) {
      if (!firstRow)
        addDivider(themeOptionsLayout);
      firstRow = false;

      auto *row = new QHBoxLayout();
      row->setContentsMargins(0, 9, 0, 9);
      auto *lbl = new QLabel(opt.localizedLabel(japanese));
      lbl->setObjectName("RowTitle");
      row->addWidget(lbl, 1);

      const std::string curVal = plug->optionValue(opt.key, saved);
      const std::string okey = opt.key;

      if (opt.type == "bool") {
        auto *sw = new ui::ToggleSwitch();
        sw->setPaletteColors(pal);
        sw->setChecked(curVal == "1" || curVal == "true" || curVal == "True");
        dynamicThemeToggles.push_back(sw);
        connect(sw, &QCheckBox::toggled, this, [this, pid, okey](bool on) {
          if (loading)
            return;
          settings.themeOptions[pid][okey] = on ? "1" : "0";
          applyTheme();
          updatePreviews();
          saveNow();
        });
        row->addWidget(sw, 0);
      } else if (opt.type == "select") {
        auto *cb = new QComboBox();
        cb->setMinimumWidth(140);
        int curIdx = 0;
        for (size_t i = 0; i < opt.choices.size(); ++i) {
          const auto &ch = opt.choices[i];
          cb->addItem(ui::pickLocalized(ch.label, japanese,
                                        QString::fromStdString(ch.value)),
                      QString::fromStdString(ch.value));
          if (ch.value == curVal)
            curIdx = int(i);
        }
        cb->setCurrentIndex(curIdx);
        connect(cb, &QComboBox::currentIndexChanged, this,
                [this, cb, pid, okey](int idx) {
                  if (loading || idx < 0)
                    return;
                  settings.themeOptions[pid][okey] =
                      cb->itemData(idx).toString().toStdString();
                  applyTheme();
                  updatePreviews();
                  saveNow();
                });
        row->addWidget(cb, 0);
      } else if (opt.type == "range") {
        double step = opt.step > 1e-6 ? opt.step : 0.1;
        int steps = std::max(1, int(std::lround((opt.max - opt.min) / step)));
        double v = std::clamp(std::strtod(curVal.c_str(), nullptr), opt.min, opt.max);
        int pos = std::clamp(int(std::lround((v - opt.min) / step)), 0, steps);
        auto *valLbl = new QLabel(QString::number(v, 'f', 2));
        valLbl->setObjectName("RowHint");
        valLbl->setMinimumWidth(40);
        auto *slider = new QSlider(Qt::Horizontal);
        slider->setRange(0, steps);
        slider->setValue(pos);
        slider->setFixedWidth(130);
        double minV = opt.min;
        connect(slider, &QSlider::valueChanged, this,
                [this, valLbl, pid, okey, minV, step](int p) {
                  double nv = minV + p * step;
                  valLbl->setText(QString::number(nv, 'f', 2));
                  if (loading)
                    return;
                  settings.themeOptions[pid][okey] =
                      QString::number(nv, 'f', 3).toStdString();
                  applyTheme();
                  updatePreviews();
                  saveNow();
                });
        row->addWidget(valLbl, 0);
        row->addWidget(slider, 0);
      }
      themeOptionsLayout->addLayout(row);
    }
  }
  themeOptionsSection->show();
}

void SettingsWindow::rebuildThemePluginsList() {
  if (!themePluginsLayout)
    return;
  clearLayout(themePluginsLayout);

  const auto &plugins = themeRuntime.plugins();
  if (plugins.empty()) {
    auto *dropBtn = new QPushButton(
        japanese ? QStringLiteral(".finput-theme をドロップまたはクリックして追加")
                 : QStringLiteral("拖放 .finput-theme 到此处安装，或点击导入"));
    dropBtn->setObjectName("DropZoneButton");
    dropBtn->setCursor(Qt::PointingHandCursor);
    connect(dropBtn, &QPushButton::clicked, this,
            &SettingsWindow::importThemeDialog);
    themePluginsLayout->addWidget(dropBtn);
    return;
  }

  for (size_t i = 0; i < plugins.size(); ++i) {
    if (i > 0)
      addDivider(themePluginsLayout);
    const auto plugin = plugins[i];
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 6, 0, 6);
    row->setSpacing(8);

    auto *dot = new QLabel();
    dot->setFixedSize(16, 16);
    const auto dotStops = plugin.swatchColors(pal.dark);
    QString dotBg;
    if (dotStops.size() >= 2) {
      QStringList parts;
      for (size_t k = 0; k < dotStops.size(); ++k) {
        parts << QStringLiteral("stop:%1 %2")
                     .arg(double(k) / double(dotStops.size() - 1), 0, 'f', 3)
                     .arg(dotStops[k].name());
      }
      dotBg = QStringLiteral("qlineargradient(x1:0, y1:0, x2:1, y2:1, %1)")
                  .arg(parts.join(QStringLiteral(", ")));
    } else {
      dotBg = dotStops.front().name();
    }
    dot->setStyleSheet(
        QStringLiteral("background:%1; border:1px solid %2; border-radius:8px;")
            .arg(dotBg, pal.line.name()));

    auto *infoCol = new QVBoxLayout();
    infoCol->setSpacing(1);
    QString kindBadge =
        plugin.kind == "effect"
            ? (japanese ? QStringLiteral("エフェクト") : QStringLiteral("特效"))
            : (plugin.kind == "bundle"
                   ? (japanese ? QStringLiteral("バンドル") : QStringLiteral("合集"))
                   : (japanese ? QStringLiteral("テーマ") : QStringLiteral("主题")));
    auto *title = new QLabel(
        QStringLiteral("%1  ·  %2  v%3")
            .arg(plugin.localizedName(japanese), kindBadge,
                 QString::fromStdString(plugin.version)));
    title->setObjectName("RowTitle");
    title->setWordWrap(true);
    QString sub = plugin.localizedDescription(japanese);
    if (!plugin.author.empty()) {
      QString authorStr = QString::fromStdString(plugin.author);
      sub = sub.isEmpty() ? authorStr : (sub + QStringLiteral(" · ") + authorStr);
    }
    infoCol->addWidget(title);
    if (!sub.isEmpty()) {
      auto *desc = new QLabel(sub);
      desc->setObjectName("RowHint");
      desc->setWordWrap(true);
      infoCol->addWidget(desc);
    }

    auto *delBtn = new QPushButton(japanese ? QStringLiteral("削除")
                                            : QStringLiteral("卸载"));
    delBtn->setObjectName("DangerButton");
    delBtn->setCursor(Qt::PointingHandCursor);
    connect(delBtn, &QPushButton::clicked, this, [this, plugin]() {
      std::string err;
      if (ui::uninstallThemePlugin(plugin.id, userThemesDir(path), &err)) {
        if (settings.colorScheme == plugin.id)
          settings.colorScheme = "Green";
        if (settings.effectId == plugin.id)
          settings.effectId = "None";
        settings.themeOptions.erase(plugin.id);
        applyTheme();
        rebuildThemeSwatches();
        rebuildThemeOptionsPanel();
        rebuildThemePluginsList();
        retranslateUi();
        updatePreviews();
        saveNow();
      } else if (themePluginStatusLabel) {
        themePluginStatusLabel->setText(QString::fromStdString(err));
        themePluginStatusLabel->show();
      }
    });

    row->addWidget(dot, 0, Qt::AlignVCenter);
    row->addLayout(infoCol, 1);
    row->addWidget(delBtn, 0);
    themePluginsLayout->addLayout(row);
  }
}

void SettingsWindow::importThemeFromFile(const QString &filePath) {
  std::string installedId, err;
  if (ui::installThemePackage(QFileInfo(filePath).filesystemFilePath(), userThemesDir(path),
                              &installedId, &err)) {
    applyTheme();
    if (const auto *tp =
            ui::findThemePlugin(themeRuntime.plugins(), installedId, true)) {
      settings.colorSeed = 0;
      settings.colorScheme = tp->id;
    } else if (const auto *ep = ui::findThemePlugin(themeRuntime.plugins(),
                                                    installedId, false)) {
      settings.effectSeed = 0;
      settings.effectId = ep->id;
    }
    applyTheme();
    rebuildThemeSwatches();
    rebuildThemeOptionsPanel();
    rebuildThemePluginsList();
    retranslateUi();
    updatePreviews();
    saveNow();
    if (themePluginStatusLabel) {
      themePluginStatusLabel->setText(
          (japanese ? QStringLiteral("インストール完了: ")
                    : QStringLiteral("已安装并启用：")) +
          QString::fromStdString(installedId));
      themePluginStatusLabel->show();
    }
  } else if (themePluginStatusLabel) {
    themePluginStatusLabel->setText(
        (japanese ? QStringLiteral("インストール失敗: ")
                  : QStringLiteral("安装失败：")) +
        QString::fromStdString(err));
    themePluginStatusLabel->show();
  }
}

void SettingsWindow::importThemeDialog() {
  QString filePath = QFileDialog::getOpenFileName(
      this,
      japanese ? QStringLiteral("テーマプラグインをインポート")
               : QStringLiteral("导入主题插件"),
      QDir::homePath(),
      "Finput Theme (*.finput-theme *.zip);;All Files (*)");
  if (!filePath.isEmpty())
    importThemeFromFile(filePath);
}

void SettingsWindow::dragEnterEvent(QDragEnterEvent *event) {
  if (event->mimeData()->hasUrls()) {
    for (const QUrl &u : event->mimeData()->urls()) {
      QString lp = u.toLocalFile();
      if (lp.endsWith(".finput-theme", Qt::CaseInsensitive) ||
          lp.endsWith(".zip", Qt::CaseInsensitive)) {
        event->acceptProposedAction();
        return;
      }
    }
  }
}

void SettingsWindow::dropEvent(QDropEvent *event) {
  for (const QUrl &u : event->mimeData()->urls()) {
    QString lp = u.toLocalFile();
    if (lp.endsWith(".finput-theme", Qt::CaseInsensitive) ||
        lp.endsWith(".zip", Qt::CaseInsensitive)) {
      importThemeFromFile(lp);
      selectPage(1);
      return;
    }
  }
}

// --- Page 2: Candidate Window (候选窗) ---
void SettingsWindow::buildCandidateWindowPage() {
  auto *page = new QWidget();
  auto *vl = new QVBoxLayout(page);
  vl->setContentsMargins(0, 0, 6, 12);
  vl->setSpacing(0);

  makeGroupHeading(vl, "CandidateLayout", 0);
  QVBoxLayout *card = nullptr;
  makePanelCard(vl, card);

  // Font
  {
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 10, 0, 10);
    auto *lbl = new QLabel();
    lbl->setObjectName("RowTitle");
    candFontCombo = new QComboBox();
    candFontCombo->setFixedWidth(210);
    candFontCombo->addItems(commonFonts("Noto Sans CJK SC"));
    connect(candFontCombo, &QComboBox::currentTextChanged, this,
            [this](const QString &f) {
              if (loading || f.isEmpty())
                return;
              settings.candidateFont = f.toStdString();
              updatePreviews();
              saveNow();
            });
    retranslators.push_back(
        [lbl](bool ja) { lbl->setText(ui::trUi("Font", ja)); });
    row->addWidget(lbl, 1);
    row->addWidget(candFontCombo, 0);
    card->addLayout(row);
  }
  addDivider(card);

  // Font Size (9..20)
  {
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 10, 0, 10);
    auto *lbl = new QLabel();
    lbl->setObjectName("RowTitle");
    candSizeCombo = new QComboBox();
    candSizeCombo->setMinimumWidth(82);
    for (int sz = 9; sz <= 20; ++sz)
      candSizeCombo->addItem(QString::number(sz), sz);
    connect(candSizeCombo, &QComboBox::currentIndexChanged, this,
            [this](int idx) {
              if (loading || idx < 0)
                return;
              settings.candidateFontSize = candSizeCombo->itemData(idx).toInt();
              updatePreviews();
              saveNow();
            });
    retranslators.push_back(
        [lbl](bool ja) { lbl->setText(ui::trUi("CandidateFontSize", ja)); });
    row->addWidget(lbl, 1);
    row->addWidget(candSizeCombo, 0);
    card->addLayout(row);
  }
  addDivider(card);

  // Horizontal toggle
  addToggleRow(card, "HorizontalName", nullptr, &Settings::horizontal);
  addDivider(card);

  // Lines / Columns segment
  {
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 11, 0, 11);
    linesLabel = new QLabel();
    linesLabel->setObjectName("RowTitle");
    linesSeg = new ui::SegmentGroup();
    linesSeg->setItems({{1, "1"}, {2, "2"}, {3, "3"}});
    segGroups.push_back(linesSeg);
    connect(linesSeg, &ui::SegmentGroup::valueChanged, this, [this](int v) {
      if (loading)
        return;
      settings.candidateLines = v;
      updatePreviews();
      saveNow();
    });
    retranslators.push_back([this](bool ja) {
      linesLabel->setText(ui::trUi(
          settings.horizontal ? "LinesRows" : "LinesColumns", ja));
    });
    row->addWidget(linesLabel, 1);
    row->addWidget(linesSeg, 0, Qt::AlignVCenter);
    card->addLayout(row);
  }
  addDivider(card);

  // Page Size segment (3, 5, 7, 9)
  {
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 11, 0, 11);
    countLabel = new QLabel();
    countLabel->setObjectName("RowTitle");
    pageSizeSeg = new ui::SegmentGroup();
    pageSizeSeg->setItems({{3, "3"}, {5, "5"}, {7, "7"}, {9, "9"}});
    segGroups.push_back(pageSizeSeg);
    connect(pageSizeSeg, &ui::SegmentGroup::valueChanged, this, [this](int v) {
      if (loading)
        return;
      settings.pageSize = v;
      updatePreviews();
      saveNow();
    });
    retranslators.push_back([this](bool ja) {
      countLabel->setText(ui::trUi(
          settings.horizontal ? "CountRows" : "CountColumns", ja));
    });
    row->addWidget(countLabel, 1);
    row->addWidget(pageSizeSeg, 0, Qt::AlignVCenter);
    card->addLayout(row);
  }

  // Live Preview Stage
  makeGroupHeading(vl, "Preview", 18);
  candPreview = new ui::CandidatePreviewWidget();
  vl->addWidget(candPreview);

  vl->addStretch(1);
  pages->addWidget(page);
}

// --- Page 3: Voice (语音输入) ---
QString SettingsWindow::voiceHelperPath() const {
  if (const auto env = qEnvironmentVariable("FINPUT_VOICE"); !env.isEmpty())
    return env;
  return QCoreApplication::applicationDirPath() + "/finput-voice";
}

void SettingsWindow::showVoiceFeedback(const QString &msg) {
  if (!voiceFeedbackBar || !voiceFeedbackLabel)
    return;
  voiceFeedbackLabel->setText(msg);
  voiceFeedbackBar->setVisible(!msg.isEmpty());
}

void SettingsWindow::refreshVoiceIcons() {
  if (voiceImportBtn) {
    voiceImportBtn->setIcon(ui::makeVectorIcon(ui::IconKind::Folder, pal.accent, 14, 1.35));
    voiceImportBtn->setIconSize(QSize(14, 14));
  }
  for (auto &row : voiceModels) {
    if (row.radio)
      row.radio->setPaletteColors(pal);
    if (row.badgeDot)
      row.badgeDot->setStyleSheet(
          QString("background-color: %1; border-radius: 3px;").arg(pal.accent.name()));
    if (row.downloadBtn) {
      row.downloadBtn->setIcon(ui::makeVectorIcon(ui::IconKind::Download, pal.onAccent, 14, 1.45));
      row.downloadBtn->setIconSize(QSize(14, 14));
    }
    if (row.redownloadBtn) {
      row.redownloadBtn->setIcon(ui::makeVectorIcon(ui::IconKind::Refresh, pal.soft, 14, 1.4));
      row.redownloadBtn->setIconSize(QSize(14, 14));
    }
    if (row.deleteBtn) {
      row.deleteBtn->setIcon(ui::makeVectorIcon(ui::IconKind::Trash, pal.soft, 14, 1.35));
      row.deleteBtn->setIconSize(QSize(14, 14));
    }
  }
}

void SettingsWindow::refreshVoiceStatus() {
  if (platform::usesNativeVoiceManager() || voiceModels.empty())
    return;
  const bool anyBusy = voiceDownloading || voiceImporting;
  bool probeOk = false;
  bool hasPwRecord = !QStandardPaths::findExecutable("pw-record").isEmpty();
  QMap<QString, QJsonObject> statusMap;
  if (!anyBusy) {
    QProcess probe;
    probe.start(voiceHelperPath(), {"--status-json"});
    probeOk = probe.waitForFinished(1500) && probe.exitStatus() == QProcess::NormalExit &&
              probe.exitCode() == 0;
    if (probeOk) {
      auto doc = QJsonDocument::fromJson(probe.readAllStandardOutput());
      auto root = doc.object();
      hasPwRecord = root.value("has_pw_record").toBool(hasPwRecord);
      for (const auto &v : root.value("models").toArray()) {
        auto obj = v.toObject();
        statusMap.insert(obj.value("id").toString(), obj);
      }
    }
  }

  int installedCount = 0;
  for (auto &row : voiceModels) {
    if (probeOk && statusMap.contains(row.id)) {
      const auto obj = statusMap.value(row.id);
      row.installed = obj.value("installed").toBool();
      row.active = obj.value("active").toBool();
      row.downloadMb = obj.value("download_mb").toInt(row.downloadMb);
      row.installedMb = obj.value("installed_mb").toDouble(row.installedMb);
    }
    if (row.installed)
      ++installedCount;
  }

  const bool anyInstalled = installedCount > 0;
  auto setPanelEnabled = [](QFrame *panel, bool enabled) {
    if (!panel)
      return;
    panel->setEnabled(enabled);
    if (enabled) {
      panel->setGraphicsEffect(nullptr);
    } else {
      auto *eff = qobject_cast<QGraphicsOpacityEffect *>(panel->graphicsEffect());
      if (!eff) {
        eff = new QGraphicsOpacityEffect(panel);
        panel->setGraphicsEffect(eff);
      }
      eff->setOpacity(0.55);
    }
  };
  setPanelEnabled(voiceTriggerCard, anyInstalled);
  setPanelEnabled(voiceOverlayCard, anyInstalled);
  if (voiceImportBtn)
    voiceImportBtn->setEnabled(!anyBusy);

  for (auto &row : voiceModels) {
    const bool isDownloadingThis = voiceDownloading && voiceBusyModelId == row.id;
    const bool isImportingThis = voiceImporting && voiceBusyModelId == row.id;
    const bool isBusyThis = isDownloadingThis || isImportingThis;

    if (row.radio) {
      row.radio->setModelState(row.installed, row.active);
      row.radio->setEnabled(row.installed && !row.active && !anyBusy);
      row.radio->setCursor(row.radio->isEnabled() ? Qt::PointingHandCursor : Qt::ArrowCursor);
      row.radio->setToolTip(ui::trUi("VoiceSelectModel", japanese));
    }

    QString summary;
    QString badgeText;
    if (row.installed) {
      summary = ui::trUi("VoiceModelSummaryInstalled", japanese)
                    .arg(ui::trUi(row.langsKey, japanese),
                         ui::trUi(row.tierKey, japanese),
                         QString::number(row.installedMb, 'f', 1));
      badgeText = row.active
                      ? ui::trUi(installedCount > 1 ? "VoiceBadgeActive" : "VoiceBadgeReady",
                                 japanese)
                      : ui::trUi("VoiceBadgeInstalled", japanese);
    } else {
      summary = ui::trUi("VoiceModelSummaryMissing", japanese)
                    .arg(ui::trUi(row.langsKey, japanese),
                         ui::trUi(row.tierKey, japanese),
                         QString::number(row.downloadMb));
    }
    if (row.summaryLabel)
      row.summaryLabel->setText(summary);
    if (row.badgeFrame && row.badgeLabel && row.badgeDot) {
      row.badgeLabel->setText(badgeText);
      row.badgeFrame->setVisible(!badgeText.isEmpty());
      row.badgeDot->setVisible(row.active);
    }

    if (row.selectBtn) {
      row.selectBtn->setText(ui::trUi("VoiceSelectShort", japanese));
      row.selectBtn->setVisible(row.installed && !row.active && !isBusyThis);
      row.selectBtn->setEnabled(!anyBusy);
    }
    if (row.downloadBtn) {
      row.downloadBtn->setText(ui::trUi("VoiceDownloadShort", japanese));
      row.downloadBtn->setVisible(!row.installed && !isBusyThis);
      row.downloadBtn->setEnabled(!anyBusy);
    }
    if (row.cancelBtn) {
      row.cancelBtn->setText(ui::trUi("VoiceCancelShort", japanese));
      row.cancelBtn->setVisible(isDownloadingThis);
      row.cancelBtn->setEnabled(isDownloadingThis);
    }
    if (row.redownloadBtn) {
      row.redownloadBtn->setToolTip(ui::trUi("VoiceRedownload", japanese));
      row.redownloadBtn->setVisible(row.installed && !isBusyThis);
      row.redownloadBtn->setEnabled(!anyBusy);
    }
    if (row.deleteBtn) {
      row.deleteBtn->setText(ui::trUi("VoiceDeleteShort", japanese));
      row.deleteBtn->setToolTip(ui::trUi("VoiceDelete", japanese));
      row.deleteBtn->setVisible(row.installed && !isBusyThis);
      row.deleteBtn->setEnabled(!anyBusy);
    }
    if (row.progressWrap) {
      row.progressWrap->setVisible(isBusyThis);
      if (!isBusyThis && row.progressBar && row.progressLabel) {
        row.progressBar->setRange(0, 100);
        row.progressBar->setValue(0);
        row.progressLabel->clear();
      }
    }
  }
  if (!anyBusy && !hasPwRecord && voiceFeedbackLabel && voiceFeedbackLabel->text().isEmpty()) {
    showVoiceFeedback(ui::trUi("VoiceMissingPwRecord", japanese));
  }
}

void SettingsWindow::startVoiceDownload(const QString &modelId, bool force) {
  if (platform::usesNativeVoiceManager() || voiceDownloading || voiceImporting || !voiceJob)
    return;
  voiceDownloading = true;
  voiceCancelRequested = false;
  voiceBusyModelId = modelId;
  showVoiceFeedback({});
  refreshVoiceStatus();
  for (auto &row : voiceModels) {
    if (row.id == modelId && row.progressBar && row.progressLabel) {
      row.progressBar->setRange(0, 100);
      row.progressBar->setValue(0);
      row.progressLabel->setText(ui::trUi("VoiceDownloadingRuntime", japanese).arg(0));
    }
  }
  QStringList args = {"--install", modelId, "--progress"};
  if (force)
    args.append("--force");
  voiceJob->start(voiceHelperPath(), args);
}

void SettingsWindow::startVoiceImport() {
  if (platform::usesNativeVoiceManager() || voiceDownloading || voiceImporting || !voiceJob)
    return;
  const QString folder =
      QFileDialog::getExistingDirectory(this, ui::trUi("VoiceImport", japanese));
  if (folder.isEmpty())
    return;

  QProcess inspect;
  inspect.start(voiceHelperPath(), {"--inspect-import", folder});
  if (!inspect.waitForFinished(5000) || inspect.exitStatus() != QProcess::NormalExit ||
      inspect.exitCode() != 0) {
    showVoiceFeedback(
        ui::trUi("VoiceImportFailed", japanese)
            .arg(QString::fromUtf8(inspect.readAllStandardError()).trimmed()));
    return;
  }
  const auto lines = QString::fromUtf8(inspect.readAllStandardOutput())
                         .split('\n', Qt::SkipEmptyParts);
  QString selected = lines.isEmpty() ? QStringLiteral("sense-voice-small-int8") : lines.first().trimmed();
  if (lines.size() > 1) {
    QDialog picker(this);
    picker.setWindowTitle(ui::trUi("VoiceChooseImport", japanese));
    picker.setStyleSheet(styleSheet());
    picker.setMinimumWidth(300);
    auto *pl = new QVBoxLayout(&picker);
    pl->setContentsMargins(16, 16, 16, 16);
    pl->setSpacing(8);
    QString picked;
    for (const auto &row : voiceModels) {
      if (!lines.contains(row.id))
        continue;
      auto *btn = new QPushButton(row.name, &picker);
      btn->setObjectName("VoiceRowSecondaryButton");
      connect(btn, &QPushButton::clicked, &picker, [&] {
        picked = row.id;
        picker.accept();
      });
      pl->addWidget(btn);
    }
    if (picker.exec() != QDialog::Accepted || picked.isEmpty())
      return;
    selected = picked;
  }

  voiceImporting = true;
  voiceCancelRequested = false;
  voiceBusyModelId = selected;
  showVoiceFeedback({});
  refreshVoiceStatus();
  for (auto &row : voiceModels) {
    if (row.id == selected && row.progressBar && row.progressLabel) {
      row.progressBar->setRange(0, 0);
      row.progressLabel->setText(ui::trUi("VoiceExtracting", japanese));
    }
  }
  voiceJob->start(voiceHelperPath(), {"--import-dir", folder, "--model", selected, "--progress"});
}

void SettingsWindow::selectVoiceModel(const QString &modelId) {
  if (platform::usesNativeVoiceManager() || voiceDownloading || voiceImporting)
    return;
  QProcess proc;
  proc.start(voiceHelperPath(), {"--select", modelId});
  const bool ok = proc.waitForFinished(5000) && proc.exitStatus() == QProcess::NormalExit &&
                  proc.exitCode() == 0;
  showVoiceFeedback(ok ? QString() : ui::trUi("VoiceSwitchFailed", japanese));
  refreshVoiceStatus();
}

void SettingsWindow::deleteVoiceModel(const QString &modelId) {
  if (platform::usesNativeVoiceManager() || voiceDownloading || voiceImporting)
    return;
  QProcess proc;
  proc.start(voiceHelperPath(), {"--delete", modelId});
  const bool ok = proc.waitForFinished(5000) && proc.exitStatus() == QProcess::NormalExit &&
                  proc.exitCode() == 0;
  if (!ok) {
    showVoiceFeedback(ui::trUi("VoiceDeleteFailed", japanese));
    refreshVoiceStatus();
    return;
  }
  refreshVoiceStatus();
  const bool anyLeft = std::any_of(voiceModels.begin(), voiceModels.end(),
                                   [](const VoiceModelRow &r) { return r.installed; });
  if (!anyLeft && settings.voiceEnabled) {
    settings.voiceEnabled = false;
    if (voiceEnabledSwitch) {
      loading = true;
      voiceEnabledSwitch->setChecked(false);
      loading = false;
    }
    saveNow();
  }
  showVoiceFeedback(ui::trUi("VoiceDeleteDone", japanese));
}

void SettingsWindow::buildVoicePage() {
  auto *page = new QWidget();
  auto *vl = new QVBoxLayout(page);
  vl->setContentsMargins(0, 0, 6, 12);
  vl->setSpacing(0);

  auto *modelHeader = new QHBoxLayout();
  modelHeader->setContentsMargins(1, 0, 0, 8);
  auto *modelHeading = new QLabel();
  modelHeading->setObjectName("GroupHeading");
  retranslators.push_back([modelHeading](bool ja) {
    modelHeading->setText(ui::trUi("VoiceModel", ja));
  });
  modelHeader->addWidget(modelHeading, 1, Qt::AlignVCenter);
  if (!platform::usesNativeVoiceManager()) {
    voiceImportBtn = new QPushButton();
    voiceImportBtn->setObjectName("HeaderActionButton");
    voiceImportBtn->setFixedHeight(28);
    voiceImportBtn->setCursor(Qt::PointingHandCursor);
    retranslators.push_back([this](bool ja) {
      voiceImportBtn->setText(ui::trUi("VoiceImport", ja));
      voiceImportBtn->setToolTip(ui::trUi("VoiceImportHint", ja));
    });
    connect(voiceImportBtn, &QPushButton::clicked, this,
            [this] { startVoiceImport(); });
    modelHeader->addWidget(voiceImportBtn, 0, Qt::AlignVCenter);
  }
  vl->addLayout(modelHeader);

  QVBoxLayout *modelCard = nullptr;
  makePanelCard(vl, modelCard, 2, 17);

  if (platform::usesNativeVoiceManager()) {
    auto *models = new QPushButton();
    models->setObjectName("HeaderActionButton");
    retranslators.push_back([models](bool ja) {
      models->setText(ja ? QStringLiteral("音声モデルの管理") : QStringLiteral("管理语音模型"));
    });
    connect(models, &QPushButton::clicked, this, [] {
      platform::openNativeVoiceManager();
    });
    modelCard->addWidget(models);
  } else {
  voiceJob = new QProcess(this);
  voiceModels.clear();
  struct CatalogSeed {
    const char *id;
    const char *name;
    const char *spec;
    const char *tierKey;
    const char *langsKey;
    int downloadMb;
    double installedMb;
  };
  static constexpr CatalogSeed kCatalog[] = {
      {"sense-voice-small-int8", "SenseVoice-Small", "int8", "VoiceTierLight",
       "VoiceLangsSenseVoice", 164, 261.8},
      {"qwen3-asr-0.6b-int8", "Qwen3-ASR-0.6B", "int8", "VoiceTierAccurate",
       "VoiceLangsQwen3Asr", 847, 974.6},
  };
  for (size_t idx = 0; idx < std::size(kCatalog); ++idx) {
    if (idx > 0)
      addDivider(modelCard);
    const auto &seed = kCatalog[idx];
    VoiceModelRow row;
    row.id = QString::fromLatin1(seed.id);
    row.name = QString::fromLatin1(seed.name);
    row.specTag = QString::fromLatin1(seed.spec);
    row.tierKey = seed.tierKey;
    row.langsKey = seed.langsKey;
    row.downloadMb = seed.downloadMb;
    row.installedMb = seed.installedMb;

    auto *mainRow = new QHBoxLayout();
    mainRow->setContentsMargins(0, 12, 0, 12);
    mainRow->setSpacing(0);

    row.radio = new ui::VoiceRadioButton();
    connect(row.radio, &QPushButton::clicked, this,
            [this, id = row.id] { selectVoiceModel(id); });
    mainRow->addWidget(row.radio, 0, Qt::AlignVCenter);
    mainRow->addSpacing(12);

    auto *infoCol = new QVBoxLayout();
    infoCol->setContentsMargins(0, 0, 14, 0);
    infoCol->setSpacing(4);

    auto *titleRow = new QHBoxLayout();
    titleRow->setContentsMargins(0, 0, 0, 0);
    titleRow->setSpacing(0);
    row.nameLabel = new QLabel(row.name);
    row.nameLabel->setObjectName("RowTitle");
    QFont nameFont = row.nameLabel->font();
    nameFont.setWeight(QFont::DemiBold);
    row.nameLabel->setFont(nameFont);
    titleRow->addWidget(row.nameLabel, 0, Qt::AlignVCenter);

    row.specLabel = new QLabel(row.specTag);
    row.specLabel->setObjectName("SpecTag");
    titleRow->addSpacing(8);
    titleRow->addWidget(row.specLabel, 0, Qt::AlignVCenter);

    row.badgeFrame = new QFrame();
    row.badgeFrame->setObjectName("VoiceStatusBadge");
    auto *badgeLay = new QHBoxLayout(row.badgeFrame);
    badgeLay->setContentsMargins(7, 1, 7, 1);
    badgeLay->setSpacing(5);
    row.badgeDot = new QWidget(row.badgeFrame);
    row.badgeDot->setFixedSize(6, 6);
    row.badgeLabel = new QLabel(row.badgeFrame);
    row.badgeLabel->setObjectName("VoiceStatusBadgeText");
    badgeLay->addWidget(row.badgeDot, 0, Qt::AlignVCenter);
    badgeLay->addWidget(row.badgeLabel, 0, Qt::AlignVCenter);
    row.badgeFrame->hide();
    titleRow->addSpacing(6);
    titleRow->addWidget(row.badgeFrame, 0, Qt::AlignVCenter);
    titleRow->addStretch(1);
    infoCol->addLayout(titleRow);

    row.summaryLabel = new QLabel();
    row.summaryLabel->setObjectName("RowHint");
    row.summaryLabel->setWordWrap(true);
    infoCol->addWidget(row.summaryLabel);
    mainRow->addLayout(infoCol, 1);

    auto *btnRow = new QHBoxLayout();
    btnRow->setContentsMargins(0, 0, 0, 0);
    btnRow->setSpacing(6);

    row.selectBtn = new QPushButton();
    row.selectBtn->setObjectName("VoiceRowSecondaryButton");
    row.selectBtn->setCursor(Qt::PointingHandCursor);
    connect(row.selectBtn, &QPushButton::clicked, this,
            [this, id = row.id] { selectVoiceModel(id); });
    btnRow->addWidget(row.selectBtn);

    row.downloadBtn = new QPushButton();
    row.downloadBtn->setObjectName("VoiceRowPrimaryButton");
    row.downloadBtn->setCursor(Qt::PointingHandCursor);
    connect(row.downloadBtn, &QPushButton::clicked, this,
            [this, id = row.id] { startVoiceDownload(id, false); });
    btnRow->addWidget(row.downloadBtn);

    row.cancelBtn = new QPushButton();
    row.cancelBtn->setObjectName("VoiceRowSecondaryButton");
    row.cancelBtn->setCursor(Qt::PointingHandCursor);
    row.cancelBtn->hide();
    connect(row.cancelBtn, &QPushButton::clicked, this, [this] {
      if (voiceDownloading && voiceJob && voiceJob->state() != QProcess::NotRunning) {
        voiceCancelRequested = true;
        voiceJob->terminate();
      }
    });
    btnRow->addWidget(row.cancelBtn);

    row.redownloadBtn = new QPushButton();
    row.redownloadBtn->setObjectName("VoiceRowIconButton");
    row.redownloadBtn->setCursor(Qt::PointingHandCursor);
    row.redownloadBtn->hide();
    connect(row.redownloadBtn, &QPushButton::clicked, this,
            [this, id = row.id] { startVoiceDownload(id, true); });
    btnRow->addWidget(row.redownloadBtn);

    row.deleteBtn = new QPushButton();
    row.deleteBtn->setObjectName("VoiceRowDangerButton");
    row.deleteBtn->setCursor(Qt::PointingHandCursor);
    row.deleteBtn->hide();
    connect(row.deleteBtn, &QPushButton::clicked, this,
            [this, id = row.id] { deleteVoiceModel(id); });
    btnRow->addWidget(row.deleteBtn);

    mainRow->addLayout(btnRow, 0);
    modelCard->addLayout(mainRow);

    row.progressWrap = new QWidget();
    auto *progLay = new QVBoxLayout(row.progressWrap);
    progLay->setContentsMargins(30, 0, 0, 12);
    progLay->setSpacing(5);
    row.progressBar = new QProgressBar(row.progressWrap);
    row.progressBar->setObjectName("VoiceProgressBar");
    row.progressBar->setTextVisible(false);
    row.progressBar->setRange(0, 100);
    row.progressLabel = new QLabel(row.progressWrap);
    row.progressLabel->setObjectName("RowHint");
    row.progressLabel->setWordWrap(true);
    progLay->addWidget(row.progressBar);
    progLay->addWidget(row.progressLabel);
    row.progressWrap->hide();
    modelCard->addWidget(row.progressWrap);

    voiceModels.push_back(row);
  }

  voiceFeedbackBar = new QWidget();
  auto *fbLay = new QVBoxLayout(voiceFeedbackBar);
  fbLay->setContentsMargins(0, 0, 0, 0);
  fbLay->setSpacing(0);
  addDivider(fbLay);
  voiceFeedbackLabel = new QLabel(voiceFeedbackBar);
  voiceFeedbackLabel->setObjectName("RowHint");
  voiceFeedbackLabel->setWordWrap(true);
  voiceFeedbackLabel->setContentsMargins(0, 9, 0, 11);
  fbLay->addWidget(voiceFeedbackLabel);
  voiceFeedbackBar->hide();
  modelCard->addWidget(voiceFeedbackBar);

  connect(voiceJob, &QProcess::readyReadStandardOutput, this, [this] {
    const auto lines = QString::fromUtf8(voiceJob->readAllStandardOutput())
                           .split('\n', Qt::SkipEmptyParts);
    for (const auto &raw : lines) {
      const auto parts = raw.trimmed().split(' ', Qt::SkipEmptyParts);
      if (parts.size() < 3 || parts[0] != "PROGRESS")
        continue;
      const QString stage = parts[1];
      const int pct = parts[2].toInt();
      for (auto &row : voiceModels) {
        if (row.id != voiceBusyModelId || !row.progressBar || !row.progressLabel)
          continue;
        if (stage == "extract") {
          row.progressBar->setRange(0, 0);
          row.progressLabel->setText(ui::trUi("VoiceExtracting", japanese));
        } else {
          row.progressBar->setRange(0, 100);
          row.progressBar->setValue(std::clamp(pct, 0, 100));
          QString text;
          if (stage == "runtime")
            text = ui::trUi("VoiceDownloadingRuntime", japanese).arg(pct);
          else if (stage == "model")
            text = ui::trUi("VoiceDownloadingModel", japanese).arg(row.name).arg(pct);
          else
            text = ui::trUi("VoiceDownloadingVad", japanese).arg(pct);
          row.progressLabel->setText(text);
        }
      }
    }
  });

  connect(voiceJob, &QProcess::finished, this,
          [this](int code, QProcess::ExitStatus exitStatus) {
            const bool wasDownloading = voiceDownloading;
            const bool wasImporting = voiceImporting;
            const bool cancelled = voiceCancelRequested || code == 130;
            const QString err = QString::fromUtf8(voiceJob->readAllStandardError()).trimmed();
            voiceDownloading = false;
            voiceImporting = false;
            voiceCancelRequested = false;
            voiceBusyModelId.clear();

            if (cancelled) {
              showVoiceFeedback(ui::trUi("VoiceDownloadCancelled", japanese));
            } else if (code == 0 && exitStatus == QProcess::NormalExit) {
              if (!settings.voiceEnabled) {
                settings.voiceEnabled = true;
                if (voiceEnabledSwitch) {
                  loading = true;
                  voiceEnabledSwitch->setChecked(true);
                  loading = false;
                }
                saveNow();
              }
              showVoiceFeedback(ui::trUi(wasImporting ? "VoiceImportDone" : "VoiceDownloadDone",
                                         japanese));
            } else if (wasDownloading || wasImporting) {
              showVoiceFeedback(ui::trUi(wasImporting ? "VoiceImportFailed" : "VoiceDownloadFailed",
                                         japanese)
                                    .arg(err.isEmpty() ? QString::number(code) : err));
            }
            refreshVoiceStatus();
          });

  connect(voiceJob, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
    if (error == QProcess::FailedToStart) {
      const bool wasImporting = voiceImporting;
      voiceDownloading = false;
      voiceImporting = false;
      voiceCancelRequested = false;
      voiceBusyModelId.clear();
      showVoiceFeedback(ui::trUi(wasImporting ? "VoiceImportFailed" : "VoiceDownloadFailed",
                                 japanese)
                            .arg(voiceJob->errorString()));
      refreshVoiceStatus();
    }
  });

  retranslators.push_back([this](bool) { refreshVoiceStatus(); });
  }

  makeGroupHeading(vl, "VoiceTrigger", 18);
  QVBoxLayout *trigCard = nullptr;
  voiceTriggerCard = makePanelCard(vl, trigCard);
  voiceEnabledSwitch =
      addToggleRow(trigCard, "VoiceEnabled", "VoiceEnabledHint", &Settings::voiceEnabled);
  addDivider(trigCard);

  auto addComboRow = [&](QVBoxLayout *parent, const char *titleKey,
                         const char *hintKey, QComboBox *&combo,
                         const std::vector<std::pair<QString, QString>> &opts,
                         std::function<void(const QString &)> onChange) {
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 9, 0, 9);
    auto *col = new QVBoxLayout();
    col->setSpacing(3);
    auto *t = new QLabel();
    t->setObjectName("RowTitle");
    col->addWidget(t);
    QLabel *h = nullptr;
    if (hintKey) {
      h = new QLabel();
      h->setObjectName("RowHint");
      h->setWordWrap(true);
      col->addWidget(h);
    }
    combo = new QComboBox();
    combo->setMinimumWidth(148);
    for (const auto &[label, val] : opts)
      combo->addItem(label, val);
    connect(combo, &QComboBox::currentIndexChanged, this,
            [this, combo, onChange](int idx) {
              if (loading || idx < 0)
                return;
              onChange(combo->itemData(idx).toString());
              saveNow();
            });
    retranslators.push_back([t, h, titleKey, hintKey](bool ja) {
      t->setText(ui::trUi(titleKey, ja));
      if (h && hintKey)
        h->setText(ui::trUi(hintKey, ja));
    });
    row->addLayout(col, 1);
    row->addWidget(combo, 0, Qt::AlignVCenter);
    parent->addLayout(row);
  };

  addComboRow(trigCard, "VoiceHoldKey", "VoiceHoldKeyHint", voiceHoldCombo,
              {{"Right Alt", "Right Alt"},
               {"Right Ctrl", "Right Ctrl"},
               {"F9", "F9"},
               {"F10", "F10"},
               {"None", "None"}},
              [this](const QString &v) {
                settings.voiceHoldKey = v.toStdString();
                if (v != "None" && v.toStdString() == settings.voiceToggleKey && voiceToggleCombo) {
                  settings.voiceToggleKey = "None";
                  int noneIdx = voiceToggleCombo->findData("None");
                  if (noneIdx >= 0) {
                    loading = true;
                    voiceToggleCombo->setCurrentIndex(noneIdx);
                    loading = false;
                  }
                }
              });
  addDivider(trigCard);
  addComboRow(trigCard, "VoiceToggleKey", "VoiceToggleKeyHint", voiceToggleCombo,
              {{"Ctrl+Alt+Space", "Ctrl+Alt+Space"},
               {"Ctrl+Shift+Space", "Ctrl+Shift+Space"},
               {"Alt+Shift+Space", "Alt+Shift+Space"},
               {"F9", "F9"},
               {"F10", "F10"},
               {"None", "None"}},
              [this](const QString &v) {
                settings.voiceToggleKey = v.toStdString();
                if (v != "None" && v.toStdString() == settings.voiceHoldKey && voiceHoldCombo) {
                  settings.voiceHoldKey = "None";
                  int noneIdx = voiceHoldCombo->findData("None");
                  if (noneIdx >= 0) {
                    loading = true;
                    voiceHoldCombo->setCurrentIndex(noneIdx);
                    loading = false;
                  }
                }
              });
  addDivider(trigCard);
  addComboRow(trigCard, "VoiceLanguage", nullptr, voiceLangCombo,
              {{"auto", "auto"},
               {"follow", "follow"},
               {"zh", "zh"},
               {"ja", "ja"},
               {"en", "en"}},
              [this](const QString &v) { settings.voiceLanguage = v.toStdString(); });
  addDivider(trigCard);
  addComboRow(trigCard, "VoiceOutputMode", nullptr, voiceOutputCombo,
              {{"live", "live"}, {"segment", "segment"}, {"final", "final"}},
              [this](const QString &v) {
                settings.voiceOutputMode = v.toStdString();
              });
  addDivider(trigCard);
  addToggleRow(trigCard, "VoicePostProcess", "VoicePostProcessHint",
               &Settings::voicePostProcess);
  addDivider(trigCard);
  addToggleRow(trigCard, "VoiceCommands", "VoiceCommandsHint",
               &Settings::voiceCommands);

  makeGroupHeading(vl, "VoiceOverlay", 18);
  QVBoxLayout *ovCard = nullptr;
  voiceOverlayCard = makePanelCard(vl, ovCard);
  addComboRow(ovCard, "VoicePosition", nullptr, voicePosCombo,
              {{"bottom", "bottom"}, {"top", "top"}},
              [this](const QString &v) {
                settings.voiceOverlayPosition = v.toStdString();
              });
  addDivider(ovCard);
  addToggleRow(ovCard, "VoicePreview", nullptr, &Settings::voiceShowPreview);
  addDivider(ovCard);
  addToggleRow(ovCard, "VoiceSoundCue", nullptr, &Settings::voiceSoundCue);
  addDivider(ovCard);
  addComboRow(ovCard, "VoiceIdleUnload", nullptr, voiceIdleCombo,
              {{"5", "5"}, {"10", "10"}, {"30", "30"}, {"0", "0"}},
              [this](const QString &v) {
                settings.voiceIdleUnloadMinutes = v.toInt();
              });

  retranslators.push_back([this](bool ja) {
    voiceLangCombo->setItemText(0, ui::trUi("VoiceLangAuto", ja));
    voiceLangCombo->setItemText(1, ui::trUi("VoiceLangFollow", ja));
    voiceLangCombo->setItemText(2, ui::trUi("VoiceLangZh", ja));
    voiceLangCombo->setItemText(3, ui::trUi("VoiceLangJa", ja));
    voiceLangCombo->setItemText(4, ui::trUi("VoiceLangEn", ja));
    voiceOutputCombo->setItemText(0, ui::trUi("VoiceLive", ja));
    voiceOutputCombo->setItemText(1, ui::trUi("VoiceSegment", ja));
    voiceOutputCombo->setItemText(2, ui::trUi("VoiceFinal", ja));
    voicePosCombo->setItemText(0, ui::trUi("VoicePosBottom", ja));
    voicePosCombo->setItemText(1, ui::trUi("VoicePosTop", ja));
    voiceIdleCombo->setItemText(0, ui::trUi("VoiceIdle5", ja));
    voiceIdleCombo->setItemText(1, ui::trUi("VoiceIdle10", ja));
    voiceIdleCombo->setItemText(2, ui::trUi("VoiceIdle30", ja));
    voiceIdleCombo->setItemText(3, ui::trUi("VoiceIdleNever", ja));
  });

  vl->addStretch(1);
  pages->addWidget(page);
}

// --- Page 4: Immersive (沉浸编辑) ---
void SettingsWindow::buildImmersivePage() {
  auto *page = new QWidget();
  auto *vl = new QVBoxLayout(page);
  vl->setContentsMargins(0, 0, 6, 12);
  vl->setSpacing(0);

  makeGroupHeading(vl, "ImmersiveTrigger", 0);
  QVBoxLayout *card = nullptr;
  makePanelCard(vl, card);
  addToggleRow(card, "ImmersiveEnabled", "ImmersiveEnabledHint",
               &Settings::immersiveEnabled);
  addDivider(card);
  addKeycapPairRow(card, "ImmersiveKeyCommit", "Esc", true,
                   "ImmersiveKeyCancel", "Ctrl+W", true);

  makeGroupHeading(vl, "ImmersiveTypography", 18);
  QVBoxLayout *typoCard = nullptr;
  makePanelCard(vl, typoCard);
  {
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 10, 0, 10);
    auto *lbl = new QLabel();
    lbl->setObjectName("RowTitle");
    immFontCombo = new QComboBox();
    immFontCombo->setFixedWidth(210);
    immFontCombo->addItems(commonFonts("Noto Serif CJK SC"));
    connect(immFontCombo, &QComboBox::currentTextChanged, this,
            [this](const QString &f) {
              if (loading || f.isEmpty())
                return;
              settings.immersiveFont = f.toStdString();
              updatePreviews();
              saveNow();
            });
    retranslators.push_back(
        [lbl](bool ja) { lbl->setText(ui::trUi("ImmersiveFont", ja)); });
    row->addWidget(lbl, 1);
    row->addWidget(immFontCombo, 0);
    typoCard->addLayout(row);
  }
  addDivider(typoCard);
  {
    auto *row = new QHBoxLayout();
    row->setContentsMargins(0, 10, 0, 10);
    auto *lbl = new QLabel();
    lbl->setObjectName("RowTitle");
    immSizeCombo = new QComboBox();
    immSizeCombo->setMinimumWidth(82);
    for (int sz = 14; sz <= 40; sz += 2)
      immSizeCombo->addItem(QString::number(sz), sz);
    connect(immSizeCombo, &QComboBox::currentIndexChanged, this,
            [this](int idx) {
              if (loading || idx < 0)
                return;
              settings.immersiveFontSize = immSizeCombo->itemData(idx).toInt();
              updatePreviews();
              saveNow();
            });
    retranslators.push_back(
        [lbl](bool ja) { lbl->setText(ui::trUi("ImmersiveFontSize", ja)); });
    row->addWidget(lbl, 1);
    row->addWidget(immSizeCombo, 0);
    typoCard->addLayout(row);
  }

  makeGroupHeading(vl, "ImmersivePreview", 18);
  immPreview = new ui::ImmersivePreviewWidget();
  vl->addWidget(immPreview);

  {
    auto *launchRow = new QHBoxLayout();
    launchRow->setContentsMargins(0, 12, 0, 0);
    auto *launchBtn = new QPushButton();
    launchBtn->setObjectName("TintButton");
    launchBtn->setCursor(Qt::PointingHandCursor);
    connect(launchBtn, &QPushButton::clicked, this, [this]() {
      QProcess::startDetached(
          QCoreApplication::applicationFilePath(),
          {"--immersive", "--config", QString::fromStdU16String(path.u16string())});
    });
    retranslators.push_back([launchBtn](bool ja) {
      launchBtn->setText(ja ? QStringLiteral("没入編集を開く")
                            : QStringLiteral("立即打开沉浸写作"));
    });
    launchRow->addWidget(launchBtn, 0);
    launchRow->addStretch(1);
    vl->addLayout(launchRow);
  }

  vl->addStretch(1);
  pages->addWidget(page);
}

// --- Page 5: Candidates & Conversion (候选与变换) ---
void SettingsWindow::buildCandidatesPage() {
  auto *page = new QWidget();
  auto *vl = new QVBoxLayout(page);
  vl->setContentsMargins(0, 0, 6, 12);
  vl->setSpacing(0);

  // Candidate Content
  makeGroupHeading(vl, "CandidateContent", 0);
  QVBoxLayout *contentCard = nullptr;
  makePanelCard(vl, contentCard);
  addToggleRow(contentCard, "Emoji", nullptr, &Settings::emoji);
  addDivider(contentCard);
  addToggleRow(contentCard, "Association", "AssociationHint",
               &Settings::association);
  addToggleRow(contentCard, "NumericAssociation", "NumericAssociationHint",
               &Settings::numericAssociation, true, &numericRow);

  // Ranking & Learning
  makeGroupHeading(vl, "CandidateRanking", 18);
  QVBoxLayout *rankCard = nullptr;
  makePanelCard(vl, rankCard);
  addToggleRow(rankCard, "CandidateRerank", "CandidateRerankHint",
               &Settings::candidateRerank);
  addDivider(rankCard);
  addToggleRow(rankCard, "PersonalLearning", "PersonalLearningHint",
               &Settings::personalLearning);

  // Common Conversion
  makeGroupHeading(vl, "CommonConversion", 18);
  QVBoxLayout *commonCard = nullptr;
  makePanelCard(vl, commonCard);
  addToggleRow(commonCard, "Completion", "CompletionHint",
               &Settings::completion);
  addDivider(commonCard);
  addToggleRow(commonCard, "EnglishMixed", "EnglishMixedHint",
               &Settings::englishMixed);
  addDivider(commonCard);
  addToggleRow(commonCard, "UppercaseConversion", "UppercaseConversionHint",
               &Settings::uppercaseConversion);
  addDivider(commonCard);
  addToggleRow(commonCard, "VvRawMode", "VvRawModeHint", &Settings::vvRawMode);
  addDivider(commonCard);
  addToggleRow(commonCard, "ContinuousPunctuation", "ContinuousPunctuationHint",
               &Settings::continuousPunctuation);
  addDivider(commonCard);
  addToggleRow(commonCard, "AutoPairSymbols", "AutoPairSymbolsHint",
               &Settings::autoPairSymbols);

  // Chinese Conversion
  zhConversionHeading = makeGroupHeading(vl, "ChineseConversion", 18);
  QVBoxLayout *zhCard = nullptr;
  zhConversionCard = makePanelCard(vl, zhCard);
  addToggleRow(zhCard, "Simplification", "SimplificationHint",
               &Settings::simplification);
  addDivider(zhCard);
  addToggleRow(zhCard, "ChineseCorrection", "ChineseCorrectionHint",
               &Settings::chineseCorrection);
  addDivider(zhCard);
  addToggleRow(zhCard, "DirectSymbols", "DirectSymbolsHint",
               &Settings::chineseDirectSymbols);
  addDivider(zhCard);
  addToggleRow(zhCard, "FullShape", "FullShapeHint", &Settings::fullShape);

  // Japanese Conversion
  jaConversionHeading = makeGroupHeading(vl, "Conversion", 18);
  QVBoxLayout *jaCard = nullptr;
  jaConversionCard = makePanelCard(vl, jaCard);
  addToggleRow(jaCard, "JapaneseDirectSelect", "JapaneseDirectSelectHint",
               &Settings::japaneseDirectSelect);
  addDivider(jaCard);
  jaStandardKeys =
      addKeycapPairRow(jaCard, "Cycle", "Space", false, "Commit", "Enter", true);
  jaDirectKeys = addKeycapPairRow(jaCard, "Commit", "Space", false,
                                  "DigitSelect", "1–9", true);
  addDivider(jaCard);
  addToggleRow(jaCard, "JapaneseCorrection", "JapaneseCorrectionHint",
               &Settings::japaneseCorrection);
  addDivider(jaCard);
  addToggleRow(jaCard, "DirectSymbols", "DirectSymbolsHint",
               &Settings::japaneseDirectSymbols);

  // Paging keys
  makeGroupHeading(vl, "Paging", 18);
  QVBoxLayout *pagingCard = nullptr;
  makePanelCard(vl, pagingCard, 12, 16);
  auto *pagingRow = new QHBoxLayout();
  pagingRow->setSpacing(18);

  const QStringList pageKeys = {",",       ".",          "[",
                                "]",       "=",          "Page Up",
                                "Page Down", "Ctrl+Left", "Ctrl+Right"};
  auto *prevCol = new QVBoxLayout();
  auto *prevLbl = new QLabel();
  prevLbl->setObjectName("RowTitle");
  prevPageCombo = new QComboBox();
  prevPageCombo->setEditable(true);
  prevPageCombo->addItems(pageKeys);
  connect(prevPageCombo, &QComboBox::currentTextChanged, this,
          [this](const QString &v) {
            if (loading || v.trimmed().isEmpty())
              return;
            settings.prevPage = v.trimmed().toStdString();
            saveNow();
          });
  prevCol->addWidget(prevLbl);
  prevCol->addWidget(prevPageCombo);

  auto *nextCol = new QVBoxLayout();
  auto *nextLbl = new QLabel();
  nextLbl->setObjectName("RowTitle");
  nextPageCombo = new QComboBox();
  nextPageCombo->setEditable(true);
  nextPageCombo->addItems(pageKeys);
  connect(nextPageCombo, &QComboBox::currentTextChanged, this,
          [this](const QString &v) {
            if (loading || v.trimmed().isEmpty())
              return;
            settings.nextPage = v.trimmed().toStdString();
            saveNow();
          });
  nextCol->addWidget(nextLbl);
  nextCol->addWidget(nextPageCombo);

  retranslators.push_back([prevLbl, nextLbl](bool ja) {
    prevLbl->setText(ui::trUi("PrevPage", ja));
    nextLbl->setText(ui::trUi("NextPage", ja));
  });

  pagingRow->addLayout(prevCol, 1);
  pagingRow->addLayout(nextCol, 1);
  pagingCard->addLayout(pagingRow);

  vl->addStretch(1);
  pages->addWidget(page);
}

// --- Page 6: Fuzzy (模糊音) ---
void SettingsWindow::buildFuzzyPage() {
  auto *page = new QWidget();
  auto *vl = new QVBoxLayout(page);
  vl->setContentsMargins(0, 0, 6, 12);
  vl->setSpacing(0);

  auto addFuzzyRow = [&](QVBoxLayout *card, const char *titleKey,
                         const QString &examples, bool Settings::*member) {
    auto *row = new QWidget();
    auto *hl = new QHBoxLayout(row);
    hl->setContentsMargins(0, 12, 0, 12);
    hl->setSpacing(12);
    auto *col = new QVBoxLayout();
    col->setSpacing(3);
    auto *t = new QLabel(row);
    t->setObjectName("RowTitle");
    auto *ex = new QLabel(examples, row);
    ex->setObjectName("RowHint");
    col->addWidget(t);
    col->addWidget(ex);
    auto *sw = new ui::ToggleSwitch(row);
    toggles.push_back({sw, member});
    retranslators.push_back([t, sw, titleKey](bool ja) {
      const QString label = ui::trUi(titleKey, ja);
      t->setText(label);
      sw->setAccessibleName(label);
    });
    connect(sw, &QCheckBox::toggled, this, [this, member](bool checked) {
      if (loading)
        return;
      settings.*member = checked;
      saveNow();
    });
    hl->addLayout(col, 1);
    hl->addWidget(sw, 0, Qt::AlignVCenter);
    card->addWidget(row);
  };

  zhFuzzyHeading = makeGroupHeading(vl, "FuzzyChinese", 0);
  QVBoxLayout *zhCard = nullptr;
  zhFuzzyCard = makePanelCard(vl, zhCard);
  addFuzzyRow(zhCard, "Retroflex", "z / zh　  c / ch　  s / sh",
              &Settings::retroflex);
  addDivider(zhCard);
  addFuzzyRow(zhCard, "NL", "n / l", &Settings::initialNL);
  addDivider(zhCard);
  addFuzzyRow(zhCard, "Nasal", "en / eng　  in / ing", &Settings::nasal);

  jaFuzzyHeading = makeGroupHeading(vl, "FuzzyJapanese", 18);
  QVBoxLayout *jaCard = nullptr;
  jaFuzzyCard = makePanelCard(vl, jaCard);
  addFuzzyRow(jaCard, "JapaneseFuzzyVoicing", "か／が　た／だ",
              &Settings::japaneseFuzzyVoicing);
  addDivider(jaCard);
  addFuzzyRow(jaCard, "JapaneseFuzzyLongVowel", "おばさん／おばあさん",
              &Settings::japaneseFuzzyLongVowel);
  addDivider(jaCard);
  addFuzzyRow(jaCard, "JapaneseFuzzyGeminate", "きて／きって",
              &Settings::japaneseFuzzyGeminate);
  addDivider(jaCard);
  addFuzzyRow(jaCard, "JapaneseFuzzyYoon", "びょういん／びよういん",
              &Settings::japaneseFuzzyYoon);

  vl->addStretch(1);
  pages->addWidget(page);
}

// --- Page 7: Custom Words (自定义词) ---
void SettingsWindow::buildWordsPage() {
  auto *page = new QWidget();
  auto *vl = new QVBoxLayout(page);
  vl->setContentsMargins(0, 4, 6, 12);
  vl->setSpacing(0);

  QVBoxLayout *card = nullptr;
  makePanelCard(vl, card, 14, 16);

  auto *hint = new QLabel();
  hint->setObjectName("RowHint");
  hint->setWordWrap(true);
  hint->setContentsMargins(0, 0, 0, 8);
  card->addWidget(hint);

  wordsEdit = new QPlainTextEdit();
  wordsEdit->setMinimumHeight(185);
  wordsEdit->setLineWrapMode(QPlainTextEdit::NoWrap);
  wordsSaveTimer = new QTimer(this);
  wordsSaveTimer->setSingleShot(true);
  wordsSaveTimer->setInterval(400);
  connect(wordsSaveTimer, &QTimer::timeout, this, [this]() {
    if (loading)
      return;
    settings.customWords = wordsEdit->toPlainText().toStdString();
    saveNow();
  });
  connect(wordsEdit, &QPlainTextEdit::textChanged, this, [this]() {
    if (loading)
      return;
    wordsSaveTimer->start();
  });
  card->addWidget(wordsEdit);

  auto *btnRow = new QHBoxLayout();
  btnRow->setContentsMargins(0, 10, 0, 6);
  auto *importBtn = new QPushButton();
  importBtn->setObjectName("TintButton");
  importBtn->setCursor(Qt::PointingHandCursor);
  connect(importBtn, &QPushButton::clicked, this, [this]() {
    QString filePath = QFileDialog::getOpenFileName(
        this, ui::trUi("ImportWords", japanese), QDir::homePath(),
        "Text Files (*.txt *.tsv);;All Files (*)");
    if (filePath.isEmpty())
      return;
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly))
      return;
    QString incoming = QString::fromUtf8(f.readAll()).trimmed();
    if (incoming.isEmpty())
      return;
    QString existing = wordsEdit->toPlainText().trimmed();
    QString merged = existing.isEmpty() ? incoming : (existing + "\n" + incoming);
    wordsEdit->setPlainText(merged);
    wordImportStatus->setText(QString("已导入：%1").arg(QFileInfo(filePath).fileName()));
  });
  btnRow->addWidget(importBtn, 0);
  btnRow->addStretch(1);
  card->addLayout(btnRow);

  auto *importHint = new QLabel();
  importHint->setObjectName("RowHint");
  importHint->setWordWrap(true);
  card->addWidget(importHint);

  wordImportStatus = new QLabel();
  wordImportStatus->setObjectName("AccentHint");
  wordImportStatus->setWordWrap(true);
  card->addWidget(wordImportStatus);

  if (platform::usesNativeWordsManager()) {
    auto *manage = new QPushButton();
    manage->setObjectName("HeaderActionButton");
    retranslators.push_back([manage](bool ja) {
      manage->setText(ja ? QStringLiteral("学習済みユーザー辞書") : QStringLiteral("管理已学习自造词"));
    });
    connect(manage, &QPushButton::clicked, this, [] {
      platform::openNativeWordsManager();
    });
    vl->addWidget(manage);
  } else {
  // Learned / Assembled User Words Management Card
  auto *learnedHeading = new QLabel();
  learnedHeading->setObjectName("GroupHeading");
  learnedHeading->setContentsMargins(1, 18, 0, 8);
  vl->addWidget(learnedHeading);

  QVBoxLayout *learnedCard = nullptr;
  makePanelCard(vl, learnedCard, 12, 14);
  {
    auto *topRow = new QHBoxLayout();
    topRow->setSpacing(6);
    learnedFilterSeg = new ui::SegmentGroup();
    learnedFilterSeg->setItems({
        {0, QStringLiteral("全部")},
        {1, QStringLiteral("中文")},
        {2, QStringLiteral("日本語")},
    });
    learnedFilterSeg->setCurrentValue(0);
    segGroups.push_back(learnedFilterSeg);
    connect(learnedFilterSeg, &ui::SegmentGroup::valueChanged, this,
            [this](int v) {
              learnedFilterLang = v == 1 ? "zh" : (v == 2 ? "ja" : "all");
              rebuildLearnedList();
            });

    learnedSearchEdit = new QLineEdit();
    learnedSearchEdit->setClearButtonEnabled(true);
    connect(learnedSearchEdit, &QLineEdit::textChanged, this,
            [this]() { rebuildLearnedList(); });

    learnedRefreshBtn = new QPushButton();
    learnedRefreshBtn->setObjectName("HeaderActionButton");
    learnedRefreshBtn->setCursor(Qt::PointingHandCursor);
    connect(learnedRefreshBtn, &QPushButton::clicked, this,
            &SettingsWindow::refreshLearnedWords);

    learnedDeleteBtn = new QPushButton();
    learnedDeleteBtn->setObjectName("DangerButton");
    learnedDeleteBtn->setCursor(Qt::PointingHandCursor);
    learnedDeleteBtn->setEnabled(false);
    connect(learnedDeleteBtn, &QPushButton::clicked, this,
            &SettingsWindow::deleteSelectedLearnedWords);

    topRow->addWidget(learnedFilterSeg, 0);
    topRow->addWidget(learnedSearchEdit, 1);
    topRow->addWidget(learnedRefreshBtn, 0);
    topRow->addWidget(learnedDeleteBtn, 0);
    learnedCard->addLayout(topRow);
    learnedCard->addSpacing(8);

    learnedList = new QListWidget();
    learnedList->setMinimumHeight(140);
    learnedList->setMaximumHeight(220);
    learnedList->setAlternatingRowColors(false);
    connect(learnedList, &QListWidget::itemChanged, this, [this]() {
      int checked = 0;
      for (int i = 0; i < learnedList->count(); ++i)
        if (learnedList->item(i)->checkState() == Qt::Checked)
          ++checked;
      learnedDeleteBtn->setEnabled(!learnedProc && checked > 0);
    });
    learnedCard->addWidget(learnedList);
    learnedCard->addSpacing(6);

    learnedStatusLabel = new QLabel();
    learnedStatusLabel->setObjectName("RowHint");
    learnedStatusLabel->setWordWrap(true);
    learnedCard->addWidget(learnedStatusLabel);

    retranslators.push_back(
        [this, learnedHeading](bool ja) {
          learnedHeading->setText(ja ? QStringLiteral("学習済みユーザー辞書")
                                     : QStringLiteral("已学习自造词库"));
          learnedFilterSeg->setItems({
              {0, ja ? QStringLiteral("すべて") : QStringLiteral("全部")},
              {1, QStringLiteral("中文")},
              {2, QStringLiteral("日本語")},
          });
          learnedFilterSeg->setItemEnabled(1, settings.chineseEnabled());
          learnedFilterSeg->setItemEnabled(2, settings.japaneseEnabled());
          learnedFilterSeg->setCurrentValue(learnedFilterLang == "zh" ? 1
                                            : learnedFilterLang == "ja" ? 2
                                                                        : 0);
          learnedSearchEdit->setPlaceholderText(
              ja ? QStringLiteral("読み・語句を検索…")
                 : QStringLiteral("搜索读音或词条…"));
          learnedRefreshBtn->setText(ja ? QStringLiteral("更新")
                                        : QStringLiteral("刷新"));
          learnedDeleteBtn->setText(ja ? QStringLiteral("選択を削除")
                                       : QStringLiteral("删除所选"));
        });
  }
  }
  retranslators.push_back([hint, importBtn, importHint](bool ja) {
    hint->setText(ui::trUi("WordHint", ja));
    importBtn->setText(ui::trUi("ImportWords", ja));
    importHint->setText(ui::trUi("WordImportHint", ja));
  });

  vl->addStretch(1);
  pages->addWidget(page);
}

void SettingsWindow::refreshLearnedWords() {
  if (!learnedList || learnedProc)
    return;
  learnedLoadedOnce = true;
  learnedList->setEnabled(false);
  learnedRefreshBtn->setEnabled(false);
  learnedDeleteBtn->setEnabled(false);
  pendingEntries.clear();
  deletedCount = 0;
  deletingEntries = !wordTasks.empty();
  learnedStatusLabel->setText(deletingEntries
      ? (japanese ? QStringLiteral("削除中…") : QStringLiteral("正在删除…"))
      : (japanese ? QStringLiteral("読み込み中…") : QStringLiteral("正在读取自造词库…")));
  // Pop tasks from the back. Only publish a complete bilingual snapshot.
  wordTasks.insert(wordTasks.begin(), {{"ja", {}}, {"zh", {}}});
  nextWordTask();
}

void SettingsWindow::wordTaskFailed() {
  wordTasks.clear();
  pendingEntries.clear();
  learnedLoadedOnce = false;
  learnedRefreshBtn->setEnabled(true);
  learnedStatusLabel->setText(deletingEntries
      ? (japanese ? QStringLiteral("処理失敗。削除確認済み %1 件。再読み込みしてください。")
                  : QStringLiteral("操作失败，已确认删除 %1 条。请刷新核对词库。")).arg(deletedCount)
      : (japanese ? QStringLiteral("読み込み失敗。再読み込みしてください。")
                  : QStringLiteral("词库读取失败，请检查 finput-cli 后刷新。")));
}

void SettingsWindow::nextWordTask() {
  if (wordTasks.empty()) {
    learnedEntries.swap(pendingEntries);
    pendingEntries.clear();
    learnedList->setEnabled(true);
    learnedRefreshBtn->setEnabled(true);
    rebuildLearnedList();
    if (deletingEntries)
      learnedStatusLabel->setText((japanese ? QStringLiteral("%1 件削除。")
                                            : QStringLiteral("已删除 %1 条。")).arg(deletedCount)
                                  + learnedStatusLabel->text());
    return;
  }
  const auto cli = findFinputCli();
  if (cli.isEmpty())
    return wordTaskFailed();
  const auto task = wordTasks.back();
  wordTasks.pop_back();
  auto *proc = new QProcess(this);
  learnedProc = proc;
  connect(proc, &QProcess::errorOccurred, this, [this, proc](auto error) {
    if (error == QProcess::FailedToStart && learnedProc == proc) {
      learnedProc = nullptr;
      proc->deleteLater();
      wordTaskFailed();
    }
  });
  connect(proc, &QProcess::finished, this,
          [this, proc, task](int code, QProcess::ExitStatus status) {
    learnedProc = nullptr;
    proc->deleteLater();
    if (status != QProcess::NormalExit || code != 0)
      return wordTaskFailed();
    const auto out = proc->readAllStandardOutput();
    if (!task.payload.isEmpty()) {
      bool ok = false;
      int count = out.trimmed().toInt(&ok);
      if (!ok || count < 0 || count > 64)
        return wordTaskFailed();
      deletedCount += count;
    } else {
      for (const auto &line : QString::fromUtf8(out).split('\n', Qt::SkipEmptyParts)) {
        const auto tab = line.indexOf('\t');
        if (tab <= 0 || tab + 1 == line.size())
          return wordTaskFailed();
        pendingEntries.push_back({task.lang, line.left(tab), line.mid(tab + 1)});
      }
    }
    nextWordTask();
  });
  QTimer::singleShot(30000, proc, [proc] {
    if (proc->state() != QProcess::NotRunning)
      proc->kill();
  });
  proc->start(cli, {"--manage-words", task.lang, task.payload.isEmpty() ? "list" : "-"});
  if (!task.payload.isEmpty())
    proc->write(task.payload);
  proc->closeWriteChannel();
}

void SettingsWindow::rebuildLearnedList() {
  if (!learnedList || !learnedStatusLabel || !learnedList->isEnabled())
    return;
  learnedList->blockSignals(true);
  learnedList->clear();
  const QString query =
      learnedSearchEdit ? learnedSearchEdit->text().trimmed().toLower() : "";
  int shown = 0;
  for (const auto &e : learnedEntries) {
    if (learnedFilterLang != "all" && e.lang != learnedFilterLang)
      continue;
    if (!query.isEmpty() && !e.reading.toLower().contains(query) &&
        !e.word.toLower().contains(query))
      continue;
    QString tag = e.lang == "ja" ? QStringLiteral("[日]") : QStringLiteral("[中]");
    auto *item = new QListWidgetItem(
        QStringLiteral("%1  %2  ·  %3").arg(tag, e.word, e.reading));
    item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
    item->setCheckState(Qt::Unchecked);
    item->setData(Qt::UserRole, QStringList{e.lang, e.reading, e.word});
    learnedList->addItem(item);
    ++shown;
  }
  learnedList->blockSignals(false);
  learnedDeleteBtn->setEnabled(false);
  if (learnedEntries.empty()) {
    learnedStatusLabel->setText(
        japanese ? QStringLiteral("自造語はまだ登録されていません（Tab 文節編集で作成した語句がここに表示されます）")
                 : QStringLiteral("暂无自造词条（通过 Tab 分段组出的新词会显示在此处，可勾选批量删除）"));
  } else {
    learnedStatusLabel->setText(
        japanese ? QStringLiteral("表示中 %1 / 合計 %2 件").arg(shown).arg(learnedEntries.size())
                 : QStringLiteral("显示 %1 / 共 %2 条自造词").arg(shown).arg(learnedEntries.size()));
  }
}

void SettingsWindow::deleteSelectedLearnedWords() {
  if (!learnedList || !learnedList->isEnabled() || learnedProc)
    return;
  QStringList zhRows, jaRows;
  for (int i = 0; i < learnedList->count(); ++i) {
    auto *item = learnedList->item(i);
    if (item->checkState() != Qt::Checked)
      continue;
    const auto fields = item->data(Qt::UserRole).toStringList();
    if (fields.size() != 3)
      return;
    (fields[0] == "ja" ? jaRows : zhRows).append(fields[1] + '\t' + fields[2]);
  }
  auto enqueue = [this](const QString &lang, const QStringList &rows) {
    for (int pos = 0; pos < rows.size(); pos += 64)
      wordTasks.push_back({lang, ("delete_batch\n" + rows.mid(pos, 64).join('\n')).toUtf8()});
  };
  enqueue("zh", zhRows);
  enqueue("ja", jaRows);
  if (wordTasks.empty())
    return;
  refreshLearnedWords();
}

void SettingsWindow::selectPage(int index) {
  if (index < 0 || index >= 8)
    return;
  if (index == 7 && !learnedLoadedOnce)
    refreshLearnedWords();
  currentPageIdx = index;
  for (int i = 0; i < pages->count(); ++i) {
    auto *w = pages->widget(i);
    if (i == index) {
      w->setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
    } else {
      w->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    }
  }
  pages->setCurrentIndex(index);
  pages->adjustSize();
  for (int i = 0; i < static_cast<int>(navButtons.size()); ++i)
    navButtons[i]->setActive(i == index);
  sectionTitle->setText(ui::trUi(kPages[index].titleKey, japanese));
  sectionDesc->setText(ui::trUi(kPages[index].descKey, japanese));
  if (scroller && scroller->verticalScrollBar())
    scroller->verticalScrollBar()->setValue(0);
}

void SettingsWindow::applyTheme() {
  bool dark = false;
  if (settings.theme == "Dark")
    dark = true;
  else if (settings.theme == "Light")
    dark = false;
  else
    dark = ui::isSystemDark();

  themeRuntime.sync(settings, userThemesDir(path), dark);
  pal = themeRuntime.palette();

  if (auto *cs = dynamic_cast<ChevronStyle *>(qApp->style())) {
    cs->setArrowColor(pal.soft);
  } else {
    qApp->setStyle(new ChevronStyle(pal.soft));
  }

  setStyleSheet(ui::buildWindowStyleSheet(pal));
  brandLogo->setColor(pal.railMark);
  for (auto *btn : navButtons)
    btn->setPaletteColors(pal);
  for (auto &tb : toggles)
    tb.sw->setPaletteColors(pal);
  for (auto *sw : dynamicThemeToggles)
    sw->setPaletteColors(pal);
  for (auto *pg : pillGroups)
    pg->setPaletteColors(pal);
  for (auto *sg : segGroups)
    sg->setPaletteColors(pal);
  if (candPreview)
    candPreview->setPaletteColors(pal);
  refreshVoiceIcons();
  syncWindowEffect();
}

void SettingsWindow::syncWindowEffect() {
  if (!windowEffectOverlay)
    return;
  const bool running = isVisible() && !isMinimized();
  static_cast<WindowEffectOverlay *>(windowEffectOverlay)->sync(running);
}

bool SettingsWindow::eventFilter(QObject *obj, QEvent *event) {
  if (obj == centralWidget() && event->type() == QEvent::Resize &&
      windowEffectOverlay) {
    windowEffectOverlay->setGeometry(centralWidget()->rect());
    windowEffectOverlay->raise();
  }
  return QMainWindow::eventFilter(obj, event);
}

void SettingsWindow::showEvent(QShowEvent *event) {
  QMainWindow::showEvent(event);
  syncWindowEffect();
}

void SettingsWindow::hideEvent(QHideEvent *event) {
  QMainWindow::hideEvent(event);
  syncWindowEffect();
}

void SettingsWindow::changeEvent(QEvent *event) {
  QMainWindow::changeEvent(event);
  if (event && event->type() == QEvent::WindowStateChange)
    syncWindowEffect();
}

void SettingsWindow::retranslateUi() {
  japanese = ui::isJapaneseUi(settings.uiLanguage);
  setWindowTitle(ui::trUi("Title", japanese));
  for (int i = 0; i < 8; ++i)
    navButtons[i]->setText(ui::trUi(kPages[i].titleKey, japanese));
  sectionTitle->setText(ui::trUi(kPages[currentPageIdx].titleKey, japanese));
  sectionDesc->setText(ui::trUi(kPages[currentPageIdx].descKey, japanese));
  for (const auto &fn : retranslators)
    fn(japanese);
  if (windowEffectOverlay && !windowEffectOverlay->isHidden())
    windowEffectOverlay->update();
}

void SettingsWindow::updatePreviews() {
  if (candPreview) {
    candPreview->setPreviewOptions(
        QString::fromStdString(settings.candidateFont),
        settings.candidateFontSize, settings.horizontal,
        settings.candidateLines, settings.pageSize,
        themeRuntime.seasonalEffect(), &themeRuntime);
  }
  if (immPreview) {
    immPreview->setPreviewOptions(
        QString::fromStdString(settings.immersiveFont),
        settings.immersiveFontSize, ui::trUi("ImmersiveStamp", japanese),
        ui::trUi("ImmersivePreviewSample", japanese));
  }
}

void SettingsWindow::syncUiFromSettings() {
  loading = true;
  for (const auto &tb : toggles)
    tb.sw->setChecked(settings.*(tb.member));

  inputLangPill->setSelectedId(
      QString::fromStdString(settings.inputLanguages));
  defaultLangPill->setSelectedId(
      QString::fromStdString(settings.defaultInputLanguage));
  int swIdx =
      switchCombo->findData(QString::fromStdString(settings.switchShortcut));
  switchCombo->setCurrentIndex(swIdx >= 0 ? swIdx : 0);

  uiLangPill->setSelectedId(QString::fromStdString(settings.uiLanguage));
  themePill->setSelectedId(QString::fromStdString(settings.theme));
  colorPill->setSelectedId(
      settings.colorSeed > 0 ? "Random"
                             : QString::fromStdString(settings.colorScheme));
  if (settings.effectSeed > 0) {
    effectPill->setSelectedId("Random");
  } else {
    auto fx = ui::resolveSeasonalEffect(settings.effectId, 0);
    effectPill->setSelectedId(ui::seasonalEffectId(fx));
  }

  candFontCombo->setCurrentText(QString::fromStdString(settings.candidateFont));
  int csIdx = candSizeCombo->findData(settings.candidateFontSize);
  if (csIdx >= 0)
    candSizeCombo->setCurrentIndex(csIdx);
  linesSeg->setCurrentValue(settings.candidateLines);
  pageSizeSeg->setCurrentValue(settings.pageSize);

  auto setComboData = [](QComboBox *cb, const QVariant &v) {
    int i = cb->findData(v);
    if (i >= 0)
      cb->setCurrentIndex(i);
  };
  setComboData(voiceHoldCombo, QString::fromStdString(settings.voiceHoldKey));
  setComboData(voiceToggleCombo,
               QString::fromStdString(settings.voiceToggleKey));
  setComboData(voiceLangCombo, QString::fromStdString(settings.voiceLanguage));
  setComboData(voiceOutputCombo,
               QString::fromStdString(settings.voiceOutputMode));
  setComboData(voicePosCombo,
               QString::fromStdString(settings.voiceOverlayPosition));
  setComboData(voiceIdleCombo, QString::number(settings.voiceIdleUnloadMinutes));

  immFontCombo->setCurrentText(QString::fromStdString(settings.immersiveFont));
  int isIdx = immSizeCombo->findData(settings.immersiveFontSize);
  if (isIdx >= 0)
    immSizeCombo->setCurrentIndex(isIdx);

  if (numericRow)
    numericRow->setEnabled(settings.association);
  if (jaStandardKeys && jaDirectKeys) {
    jaStandardKeys->setVisible(!settings.japaneseDirectSelect);
    jaDirectKeys->setVisible(settings.japaneseDirectSelect);
  }
  prevPageCombo->setCurrentText(QString::fromStdString(settings.prevPage));
  nextPageCombo->setCurrentText(QString::fromStdString(settings.nextPage));
  wordsEdit->setPlainText(QString::fromStdString(settings.customWords));

  loading = false;
  applyTheme();
  rebuildThemeSwatches();
  rebuildThemeOptionsPanel();
  rebuildThemePluginsList();
  retranslateUi();
  updateLanguageAvailability();
  updatePreviews();
}

void SettingsWindow::reloadFromDisk() {
  settings = loadSettings(path);
  syncUiFromSettings();
}

void SettingsWindow::resetToDefaults() {
  if (wordsSaveTimer)
    wordsSaveTimer->stop();
  settings = Settings{};
  syncUiFromSettings();
  saveNow();
}

void SettingsWindow::closeEvent(QCloseEvent *event) {
  if (wordsSaveTimer && wordsSaveTimer->isActive()) {
    wordsSaveTimer->stop();
    settings.customWords = wordsEdit->toPlainText().toStdString();
    saveNow();
  }
  QMainWindow::closeEvent(event);
}

void SettingsWindow::saveNow() {
  std::string err;
  const bool ok = platform::saveSettingsFile(path, settings, &err);
  if (!ok)
    qWarning("Finput: failed to save settings: %s", err.c_str());
}

QString SettingsWindow::updateHelperPath() const {
  if (const auto env = qEnvironmentVariable("FINPUT_UPDATE"); !env.isEmpty())
    return env;
  const QString sibling = QCoreApplication::applicationDirPath() + "/finput-update";
  if (QFileInfo(sibling).isExecutable())
    return sibling;
  const QString installed = QDir::homePath() + "/.local/opt/finput/bin/finput-update";
  if (QFileInfo(installed).isExecutable())
    return installed;
  return sibling;
}

QString SettingsWindow::installedVersion() const {
  auto readFirstLine = [](const QString &filePath) -> QString {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly))
      return {};
    const QString line = QString::fromUtf8(f.readLine()).trimmed();
    return line.startsWith('v') ? line : (line.isEmpty() ? QString() : "v" + line);
  };
  const QString appDir = QCoreApplication::applicationDirPath();
  for (const QString &cand : {
           QDir(appDir).absoluteFilePath("../.finput-release"),
           QDir(appDir).absoluteFilePath("../share/finput/finput-version"),
           QDir::homePath() + "/.local/opt/finput/.finput-release",
           QDir::homePath() + "/.local/opt/finput/share/finput/finput-version",
           QStringLiteral("/usr/share/finput/finput-version"),
       }) {
    if (const QString v = readFirstLine(cand); !v.isEmpty())
      return v;
  }
#ifdef FINPUT_VERSION
  return QStringLiteral("v" FINPUT_VERSION);
#else
  return QStringLiteral("v0.1.0");
#endif
}

void SettingsWindow::applyUpdateIndicator() {
  if (!versionBtn || !updateDot || !updateBadgeLabel)
    return;
  const bool hasUpdate = latestUpdate.checked && latestUpdate.hasUpdate;
  updateDot->setVisible(hasUpdate);
  updateBadgeLabel->setText(ui::trUi("UpdateAvailableShort", japanese));
  updateBadgeLabel->setVisible(hasUpdate);
  if (hasUpdate) {
    versionBtn->setToolTip(
        ui::trUi("UpdateAvailableTooltip", japanese).arg(latestUpdate.latestVersion));
  } else {
    versionBtn->setToolTip(ui::trUi("CheckForUpdates", japanese));
  }
}

void SettingsWindow::startBackgroundUpdateCheck() {
  if (platform::usesNativeUpdater())
    return;
  if (QGuiApplication::platformName() == "offscreen" ||
      qEnvironmentVariable("FINPUT_DISABLE_UPDATE_CHECK") == "1")
    return;
  const QString helper = updateHelperPath();
  if (!QFileInfo(helper).isExecutable())
    return;
  if (bgUpdateProc && bgUpdateProc->state() != QProcess::NotRunning)
    return;
  bgUpdateProc = new QProcess(this);
  connect(bgUpdateProc, &QProcess::finished, this,
          [this](int code, QProcess::ExitStatus exitStatus) {
            auto *proc = bgUpdateProc;
            bgUpdateProc = nullptr;
            if (!proc)
              return;
            if (code == 0 && exitStatus == QProcess::NormalExit) {
              const auto doc = QJsonDocument::fromJson(proc->readAllStandardOutput());
              if (doc.isObject()) {
                const auto obj = doc.object();
                latestUpdate.checked = true;
                latestUpdate.hasUpdate = obj.value("has_update").toBool();
                latestUpdate.canSelfUpdate = obj.value("can_self_update").toBool();
                latestUpdate.currentVersion = obj.value("current_version").toString();
                latestUpdate.latestVersion = obj.value("latest_version").toString();
                latestUpdate.releaseNotes = obj.value("release_notes").toString();
                latestUpdate.releaseUrl = obj.value("release_url").toString();
                latestUpdate.assetName = obj.value("asset_name").toString();
                latestUpdate.assetSize = obj.value("asset_size").toInteger();
                applyUpdateIndicator();
              }
            }
            proc->deleteLater();
          });
  connect(bgUpdateProc, &QProcess::errorOccurred, this, [this](QProcess::ProcessError) {
    if (bgUpdateProc) {
      bgUpdateProc->deleteLater();
      bgUpdateProc = nullptr;
    }
  });
  bgUpdateProc->start(helper, {"check", "--json"});
}

void SettingsWindow::openUpdateDialog() {
  if (voiceDownloading || voiceImporting)
    return;
  if (bgUpdateProc && bgUpdateProc->state() != QProcess::NotRunning) {
    bgUpdateProc->terminate();
    bgUpdateProc->deleteLater();
    bgUpdateProc = nullptr;
  }

  const QString helper = updateHelperPath();
  const QString curVer = installedVersion().mid(1);
  auto formatBytes = [](qint64 bytes) -> QString {
    if (bytes <= 0)
      return {};
    if (bytes >= 1024LL * 1024LL)
      return QString("%1 MB").arg(double(bytes) / (1024.0 * 1024.0), 0, 'f', 1);
    if (bytes >= 1024LL)
      return QString("%1 KB").arg(double(bytes) / 1024.0, 0, 'f', 0);
    return QString("%1 B").arg(bytes);
  };

  QDialog dlg(this);
  dlg.setWindowTitle(ui::trUi("UpdateDialogTitle", japanese));
  dlg.setStyleSheet(styleSheet());
  dlg.setFixedWidth(468);

  auto *root = new QVBoxLayout(&dlg);
  root->setContentsMargins(24, 20, 24, 20);
  root->setSpacing(0);

  auto *heading = new QLabel(&dlg);
  heading->setObjectName("UpdateHeading");
  heading->setWordWrap(true);
  root->addWidget(heading);

  auto *versionLine = new QLabel(&dlg);
  versionLine->setObjectName("RowHint");
  versionLine->setWordWrap(true);
  versionLine->setContentsMargins(0, 4, 0, 0);
  root->addWidget(versionLine);

  auto *metaPill = new QLabel(&dlg);
  metaPill->setObjectName("UpdateMetaPill");
  metaPill->setWordWrap(true);
  metaPill->setSizePolicy(QSizePolicy::Maximum, QSizePolicy::Preferred);
  metaPill->hide();
  auto *metaWrap = new QVBoxLayout();
  metaWrap->setContentsMargins(0, 12, 0, 0);
  metaWrap->addWidget(metaPill, 0, Qt::AlignLeft);
  root->addLayout(metaWrap);

  auto *notesCard = new QFrame(&dlg);
  notesCard->setObjectName("PanelCard");
  auto *notesLay = new QVBoxLayout(notesCard);
  notesLay->setContentsMargins(12, 10, 12, 10);
  auto *notesBox = new QPlainTextEdit(notesCard);
  notesBox->setReadOnly(true);
  notesBox->setFrameShape(QFrame::NoFrame);
  notesBox->setStyleSheet("background: transparent; border: none; font-size: 12.5px;");
  notesBox->setMaximumHeight(190);
  notesLay->addWidget(notesBox);
  notesCard->hide();
  auto *notesWrap = new QVBoxLayout();
  notesWrap->setContentsMargins(0, 12, 0, 0);
  notesWrap->addWidget(notesCard);
  root->addLayout(notesWrap);

  auto *progressWrap = new QWidget(&dlg);
  auto *progLay = new QVBoxLayout(progressWrap);
  progLay->setContentsMargins(0, 14, 0, 0);
  progLay->setSpacing(6);
  auto *progressStatus = new QLabel(progressWrap);
  progressStatus->setObjectName("RowHint");
  progressStatus->setWordWrap(true);
  auto *progressBar = new QProgressBar(progressWrap);
  progressBar->setObjectName("UpdateProgressBar");
  progressBar->setTextVisible(false);
  progLay->addWidget(progressStatus);
  progLay->addWidget(progressBar);
  progressWrap->hide();
  root->addWidget(progressWrap);

  auto *errorLabel = new QLabel(&dlg);
  errorLabel->setObjectName("UpdateErrorText");
  errorLabel->setWordWrap(true);
  errorLabel->setContentsMargins(0, 10, 0, 0);
  errorLabel->hide();
  root->addWidget(errorLabel);

  auto *actions = new QHBoxLayout();
  actions->setContentsMargins(0, 18, 0, 0);
  actions->setSpacing(8);
  actions->addStretch(1);
  auto *secondaryBtn = new QPushButton(&dlg);
  secondaryBtn->setObjectName("TintButton");
  secondaryBtn->setCursor(Qt::PointingHandCursor);
  auto *primaryBtn = new QPushButton(&dlg);
  primaryBtn->setObjectName("PrimaryButton");
  primaryBtn->setCursor(Qt::PointingHandCursor);
  primaryBtn->setDefault(true);
  actions->addWidget(secondaryBtn);
  actions->addWidget(primaryBtn);
  root->addLayout(actions);

  QProcess *proc = nullptr;
  bool busy = false;
  bool downloading = false;
  bool cancelRequested = false;
  bool launchApplyOnClose = false;
  QString stagedDir;

  auto renderChecking = [&] {
    heading->setText(ui::trUi("UpdateChecking", japanese));
    versionLine->setText(ui::trUi("UpdateCurrentVersion", japanese).arg(curVer));
    metaPill->hide();
    notesCard->hide();
    errorLabel->hide();
    progressWrap->show();
    progressBar->setRange(0, 0);
    progressStatus->setText(ui::trUi("UpdateCheckingDetail", japanese));
    primaryBtn->hide();
    secondaryBtn->setText(ui::trUi("UpdateCancel", japanese));
    secondaryBtn->setEnabled(true);
    dlg.adjustSize();
  };

  auto renderResult = [&](const UpdateInfo &info) {
    errorLabel->hide();
    progressWrap->hide();
    progressBar->setRange(0, 100);
    if (!info.hasUpdate) {
      heading->setText(ui::trUi("UpdateUpToDate", japanese));
      const QString v = info.currentVersion.isEmpty() ? curVer : info.currentVersion;
      versionLine->setText(ui::trUi("UpdateCurrentVersion", japanese).arg(v));
      metaPill->hide();
      notesCard->hide();
      secondaryBtn->setText(ui::trUi("UpdateClose", japanese));
      secondaryBtn->setEnabled(true);
      primaryBtn->setText(ui::trUi("UpdateRecheck", japanese));
      primaryBtn->setEnabled(true);
      primaryBtn->show();
      dlg.adjustSize();
      return;
    }

    heading->setText(ui::trUi("UpdateFound", japanese).arg(info.latestVersion));
    const QString fromVer = info.currentVersion.isEmpty() ? curVer : info.currentVersion;
    versionLine->setText(QString("v%1  →  v%2").arg(fromVer, info.latestVersion));
    if (!info.canSelfUpdate) {
      metaPill->setText(ui::trUi("UpdateManualHint", japanese));
      metaPill->show();
      primaryBtn->setText(ui::trUi("UpdateOpenDownload", japanese));
    } else {
      const QString sz = formatBytes(info.assetSize);
      metaPill->setText(sz.isEmpty()
                            ? ui::trUi("UpdateMetaPackageNoSize", japanese).arg(info.assetName)
                            : ui::trUi("UpdateMetaPackage", japanese).arg(info.assetName, sz));
      metaPill->show();
      primaryBtn->setText(ui::trUi("UpdateNow", japanese));
    }
    if (!info.releaseNotes.trimmed().isEmpty()) {
      notesBox->setPlainText(info.releaseNotes.trimmed());
      notesCard->show();
    } else {
      notesCard->hide();
    }
    secondaryBtn->setText(ui::trUi("UpdateLater", japanese));
    secondaryBtn->setEnabled(true);
    primaryBtn->setEnabled(true);
    primaryBtn->show();
    dlg.adjustSize();
  };

  auto renderError = [&](const QString &msg, bool retryCheck) {
    progressWrap->hide();
    progressBar->setRange(0, 100);
    errorLabel->setText(msg);
    errorLabel->show();
    secondaryBtn->setText(ui::trUi("UpdateClose", japanese));
    secondaryBtn->setEnabled(true);
    primaryBtn->setText(ui::trUi(retryCheck ? "UpdateRetry" : "UpdateRetryInstall", japanese));
    primaryBtn->setEnabled(true);
    primaryBtn->show();
    dlg.adjustSize();
  };

  auto startCheck = [&] {
    if (busy)
      return;
    if (!QFileInfo(helper).isExecutable()) {
      renderError(ui::trUi("UpdateCheckFailed", japanese).arg("finput-update not found"), true);
      return;
    }
    busy = true;
    downloading = false;
    cancelRequested = false;
    renderChecking();
    proc = new QProcess(&dlg);
    connect(proc, &QProcess::finished, &dlg,
            [&](int code, QProcess::ExitStatus exitStatus) {
              auto *p = proc;
              proc = nullptr;
              busy = false;
              const bool wasCancelled = cancelRequested || code == 130;
              cancelRequested = false;
              if (!p)
                return;
              const QByteArray out = p->readAllStandardOutput();
              const QString err = QString::fromUtf8(p->readAllStandardError()).trimmed();
              p->deleteLater();
              if (wasCancelled) {
                renderError(ui::trUi("UpdateCancelled", japanese), true);
                return;
              }
              if (code != 0 || exitStatus != QProcess::NormalExit) {
                renderError(
                    ui::trUi("UpdateCheckFailed", japanese)
                        .arg(err.isEmpty() ? QString::number(code) : err),
                    true);
                return;
              }
              const auto doc = QJsonDocument::fromJson(out);
              if (!doc.isObject()) {
                renderError(ui::trUi("UpdateCheckFailed", japanese).arg("Invalid response"), true);
                return;
              }
              const auto obj = doc.object();
              latestUpdate.checked = true;
              latestUpdate.hasUpdate = obj.value("has_update").toBool();
              latestUpdate.canSelfUpdate = obj.value("can_self_update").toBool();
              latestUpdate.currentVersion = obj.value("current_version").toString();
              latestUpdate.latestVersion = obj.value("latest_version").toString();
              latestUpdate.releaseNotes = obj.value("release_notes").toString();
              latestUpdate.releaseUrl = obj.value("release_url").toString();
              latestUpdate.assetName = obj.value("asset_name").toString();
              latestUpdate.assetSize = obj.value("asset_size").toInteger();
              applyUpdateIndicator();
              renderResult(latestUpdate);
            });
    connect(proc, &QProcess::errorOccurred, &dlg, [&](QProcess::ProcessError error) {
      if (error == QProcess::FailedToStart && proc) {
        const QString err = proc->errorString();
        proc->deleteLater();
        proc = nullptr;
        busy = false;
        renderError(ui::trUi("UpdateCheckFailed", japanese).arg(err), true);
      }
    });
    proc->start(helper, {"check", "--json"});
  };

  auto startStage = [&] {
    if (busy)
      return;
    busy = true;
    downloading = true;
    cancelRequested = false;
    stagedDir.clear();
    errorLabel->hide();
    progressWrap->show();
    progressBar->setRange(0, 100);
    progressBar->setValue(0);
    progressStatus->setText(ui::trUi("UpdatePreparing", japanese));
    primaryBtn->hide();
    secondaryBtn->setText(ui::trUi("UpdateCancel", japanese));
    secondaryBtn->setEnabled(true);
    dlg.adjustSize();

    proc = new QProcess(&dlg);
    connect(proc, &QProcess::readyReadStandardOutput, &dlg, [&] {
      if (!proc)
        return;
      const auto lines = QString::fromUtf8(proc->readAllStandardOutput())
                             .split('\n', Qt::SkipEmptyParts);
      for (const auto &raw : lines) {
        const auto parts = raw.trimmed().split(' ', Qt::SkipEmptyParts);
        if (parts.size() < 2 || parts[0] != "PROGRESS")
          continue;
        const QString phase = parts[1];
        if (phase == "downloading" && parts.size() >= 5) {
          const int pct = std::clamp(parts[2].toInt(), 0, 100);
          const qint64 done = parts[3].toLongLong();
          const qint64 total = parts[4].toLongLong();
          progressBar->setRange(0, 100);
          progressBar->setValue(pct);
          if (total > 0) {
            progressStatus->setText(ui::trUi("UpdateDownloadingSize", japanese)
                                        .arg(latestUpdate.assetName, formatBytes(done),
                                             formatBytes(total)));
          } else {
            progressStatus->setText(
                ui::trUi("UpdateDownloading", japanese).arg(latestUpdate.assetName).arg(pct));
          }
        } else if (phase == "verifying") {
          progressBar->setRange(0, 0);
          progressStatus->setText(ui::trUi("UpdateVerifying", japanese));
        } else if (phase == "extracting") {
          progressBar->setRange(0, 0);
          progressStatus->setText(ui::trUi("UpdateExtracting", japanese));
        } else if (phase == "ready" && parts.size() >= 3) {
          stagedDir = raw.trimmed().section(' ', 2);
          progressBar->setRange(0, 0);
          progressStatus->setText(ui::trUi("UpdateApplying", japanese));
        }
      }
    });
    connect(proc, &QProcess::finished, &dlg,
            [&](int code, QProcess::ExitStatus exitStatus) {
              auto *p = proc;
              proc = nullptr;
              busy = false;
              downloading = false;
              const bool wasCancelled = cancelRequested || code == 130;
              cancelRequested = false;
              if (!p)
                return;
              const QString err = QString::fromUtf8(p->readAllStandardError()).trimmed();
              p->deleteLater();
              if (wasCancelled) {
                renderResult(latestUpdate);
                renderError(ui::trUi("UpdateDownloadCancelled", japanese), false);
                return;
              }
              if (code != 0 || exitStatus != QProcess::NormalExit || stagedDir.isEmpty()) {
                renderResult(latestUpdate);
                renderError(
                    ui::trUi("UpdateInstallFailed", japanese)
                        .arg(err.isEmpty() ? QString::number(code) : err),
                    false);
                return;
              }
              launchApplyOnClose = true;
              dlg.accept();
            });
    connect(proc, &QProcess::errorOccurred, &dlg, [&](QProcess::ProcessError error) {
      if (error == QProcess::FailedToStart && proc) {
        const QString err = proc->errorString();
        proc->deleteLater();
        proc = nullptr;
        busy = false;
        downloading = false;
        renderResult(latestUpdate);
        renderError(ui::trUi("UpdateInstallFailed", japanese).arg(err), false);
      }
    });
    proc->start(helper, {"stage", "--progress"});
  };

  connect(secondaryBtn, &QPushButton::clicked, &dlg, [&] {
    if (busy && proc) {
      cancelRequested = true;
      secondaryBtn->setEnabled(false);
      proc->terminate();
      return;
    }
    dlg.reject();
  });

  connect(primaryBtn, &QPushButton::clicked, &dlg, [&] {
    if (busy)
      return;
    if (!latestUpdate.checked || !latestUpdate.hasUpdate) {
      startCheck();
      return;
    }
    if (!latestUpdate.canSelfUpdate) {
      if (!latestUpdate.releaseUrl.isEmpty())
        QDesktopServices::openUrl(QUrl(latestUpdate.releaseUrl));
      dlg.accept();
      return;
    }
    startStage();
  });

  connect(&dlg, &QDialog::finished, &dlg, [&] {
    if (proc && proc->state() != QProcess::NotRunning) {
      cancelRequested = true;
      proc->terminate();
      if (!proc->waitForFinished(400))
        proc->kill();
    }
  });

  QTimer::singleShot(0, &dlg, [&] {
    if (latestUpdate.checked && latestUpdate.hasUpdate)
      renderResult(latestUpdate);
    else
      startCheck();
  });

  dlg.exec();

  if (launchApplyOnClose && !stagedDir.isEmpty()) {
    saveNow();
    QProcess::startDetached(
        helper, {"apply", "--staged", stagedDir, "--relaunch", QCoreApplication::applicationFilePath()});
    close();
  }
}

} // namespace finput
