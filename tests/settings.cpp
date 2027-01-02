#include "immersive.hpp"
#include <sys/socket.h>
#include "CandidateCard.hpp"
#include "ImmersiveWindow.hpp"
#include "SeasonalEffect.hpp"
#include "SettingsWindow.hpp"
#include "ThemePlugin.hpp"
#include "engine.hpp"
#include "settings.hpp"
#include <QAbstractItemView>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFrame>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QStyle>
#include <QStyledItemDelegate>
#include <QTreeWidget>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <unistd.h>
#include <stdexcept>
#include <thread>

namespace fs = std::filesystem;

namespace {

void check(bool ok, const char *label) {
  if (!ok)
    throw std::runtime_error(label);
}

void testRoundTripAndLegacy(const fs::path &dir) {
  const auto path = dir / "roundtrip.json";
  finput::Settings s;
  s.uiLanguage = "ja";
  s.theme = "Dark";
  s.colorScheme = "Sakura";
  s.colorSeed = 0;
  s.effectId = "None";
  s.candidateFont = "Noto Sans CJK SC";
  s.candidateFontSize = 15;
  s.horizontal = false;
  s.candidateLines = 2;
  s.pageSize = 9;
  s.defaultInputLanguage = "ja";
  s.switchShortcut = "Ctrl+J";
  s.hotkey = "Ctrl+J";
  s.englishShortcut = "None";
  s.appInputModes = {{"foot", "en"}, {"code", "zh"}};
  s.candidateRerank = false;
  s.personalLearning = false;
  s.association = false;
  s.completion = false;
  s.englishMixed = false;
  s.uppercaseConversion = false;
  s.numericAssociation = true;
  s.emoji = false;
  s.vvRawMode = false;
  s.continuousPunctuation = false;
  s.autoPairSymbols = true;
  s.simplification = false;
  s.chineseCorrection = false;
  s.chineseDirectSymbols = false;
  s.fullShape = true;
  s.japaneseDirectSelect = true;
  s.japaneseCorrection = false;
  s.japaneseDirectSymbols = true;
  s.prevPage = ",";
  s.nextPage = ".";
  s.retroflex = true;
  s.initialNL = true;
  s.nasal = true;
  s.japaneseFuzzyVoicing = true;
  s.japaneseFuzzyLongVowel = true;
  s.japaneseFuzzyGeminate = true;
  s.japaneseFuzzyYoon = true;
  s.customWords = "zh xinghe 星河\nja hoshizora 星空";
  s.voiceEnabled = true;
  s.voiceLanguage = "ja";
  s.voiceOutputMode = "live";
  s.voiceOverlayPosition = "top";
  s.voiceIdleUnloadMinutes = 30;
  s.immersiveEnabled = false;
  s.immersiveFont = "Noto Serif CJK SC";
  s.immersiveFontSize = 26;
  s.themeOptions["neon-cyber"] = {{"variant", "1"}, {"glow", "1"}};

  std::string err;
  check(finput::saveSettings(path, s, &err), "save roundtrip settings");
  auto loaded = finput::loadSettings(path);
  check(loaded == s, "roundtrip settings match");

  const auto legacy = dir / "legacy.json";
  {
    std::ofstream out(legacy);
    out << R"({
      "ThemeOptions": {"green": {"variant": "1"}},
      "ColorScheme": "Blue",
      "ChineseRerank": false,
      "JapaneseContinuousPunctuation": false,
      "Emoji": null,
      "InputLanguages": "Invalid",
      "SwitchShortcut": "InvalidKey",
      "EnglishShortcut": "BadKey"
    })";
  }
  auto parsed = finput::loadSettings(legacy);
  check(parsed.colorScheme == "Indigo", "legacy Blue -> Indigo");
  check(parsed.themeOptions["green"]["variant"] == "1",
        "legacy ThemeOptions preserved");
  check(!parsed.candidateRerank, "legacy ChineseRerank");
  check(!parsed.continuousPunctuation, "legacy JapaneseContinuousPunctuation");
  check(parsed.emoji, "null keeps default");
  check(parsed.inputLanguages == "both", "invalid inputLanguages normalized");
  check(parsed.switchShortcut == "CapsLock", "invalid switchShortcut normalized");
  check(parsed.englishShortcut == "Shift", "invalid englishShortcut normalized");

  {
    finput::Settings zhOnly;
    zhOnly.inputLanguages = "zh";
    zhOnly.defaultInputLanguage = "ja";
    finput::normalizeSettings(zhOnly);
    check(zhOnly.defaultInputLanguage == "zh",
          "zh-only normalizes defaultInputLanguage ja -> zh");
    finput::Settings jaOnly;
    jaOnly.inputLanguages = "ja";
    jaOnly.defaultInputLanguage = "zh";
    finput::normalizeSettings(jaOnly);
    check(jaOnly.defaultInputLanguage == "ja",
          "ja-only normalizes defaultInputLanguage zh -> ja");
  }
}

void testLiveEngineReload(const fs::path &dir) {
  const auto cfg = dir / "live.json";
  setenv("FINPUT_CONFIG", cfg.c_str(), 1);

  finput::Settings s;
  s.simplification = true;
  check(finput::saveSettings(cfg, s), "save initial live settings");

  const char *data = std::getenv("FINPUT_DATA");
  const char *profile = std::getenv("FINPUT_PROFILE");
  check(data && profile, "isolated FINPUT_DATA and FINPUT_PROFILE");

  finput::Engine engine(data, profile);

  auto typeAll = [&](finput::Language lang, const std::string &keys) {
    engine.process({1, lang, finput::Op::Drop});
    finput::Result r;
    for (unsigned char c : keys)
      r = engine.process({1, lang, finput::Op::Key, c});
    return r;
  };
  auto typeAndTop = [&](const std::string &keys) -> std::string {
    auto r = typeAll(finput::Language::Chinese, keys);
    return r.candidates.empty() ? std::string{} : r.candidates.front();
  };

  check(typeAndTop("huanying") == "欢迎", "simplified candidate expected");

  // 1. Live runtime option reload (Simplification: zh-Hans -> zh-Hant -> zh-Hans)
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  s.simplification = false;
  check(finput::saveSettings(cfg, s), "save traditional setting");
  check(typeAndTop("huanying") == "歡迎", "traditional candidate after live reload");

  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  s.simplification = true;
  check(finput::saveSettings(cfg, s), "restore simplified setting");
  check(typeAndTop("huanying") == "欢迎", "simplified restored after live reload");

  engine.process({2, finput::Language::Chinese, finput::Op::Key, 'n'});
  engine.process({2, finput::Language::Chinese, finput::Op::Key, 'i'});
  // 2. Live incremental schema compile: PageSize=5, CustomWords (zh + ja), Fuzzy (Retroflex), Paging ([/])
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  s.pageSize = 5;
  s.candidateLines = 1;
  s.prevPage = "[";
  s.nextPage = "]";
  s.retroflex = true;
  s.customWords = "zh finputcustom 测词星河\nja finputja テスト星空";
  check(finput::saveSettings(cfg, s), "save schema-level settings");

  // Both contexts must retain their pending input until the last commit.
  auto complete = engine.process({1, finput::Language::Chinese, finput::Op::Key, 32});
  check(complete.commit == "欢迎", "reload discarded composition");
  for (char c : std::string("hao"))
    engine.process({2, finput::Language::Chinese, finput::Op::Key, uint32_t(c)});
  check(engine.process({2, finput::Language::Chinese, finput::Op::Key, 32}).commit ==
        "你好", "second composition discarded during reload");
  auto customZh = typeAll(finput::Language::Chinese, "finputcustom");
  check(!customZh.candidates.empty() && customZh.candidates.front() == "测词星河",
        "custom Chinese word live after schema recompile");

  auto paged = typeAll(finput::Language::Chinese, "ni");
  check(paged.candidates.size() == 5, "pageSize=5 applied after schema recompile");
  auto page1First = paged.candidates.front();
  auto page2 = engine.process({1, finput::Language::Chinese, finput::Op::Key, ']'});
  check(page2.handled && !page2.candidates.empty() &&
            page2.candidates.front() != page1First,
        "custom next-page ']' works after schema recompile");
  auto backPage1 = engine.process({1, finput::Language::Chinese, finput::Op::Key, '['});
  check(backPage1.handled && !backPage1.candidates.empty() &&
            backPage1.candidates.front() == page1First,
        "custom prev-page '[' works after schema recompile");

  auto fuzzyZh = typeAll(finput::Language::Chinese, "zongguo");
  bool foundChina = std::find(fuzzyZh.candidates.begin(),
                              fuzzyZh.candidates.end(),
                              "中国") != fuzzyZh.candidates.end();
  if (!foundChina) {
    std::cerr << "fuzzyZh candidates:";
    for (const auto &c : fuzzyZh.candidates)
      std::cerr << ' ' << c;
    std::cerr << '\n';
  }
  check(foundChina, "Chinese retroflex fuzzy pinyin (zongguo -> 中国) works live");

  auto customJa = typeAll(finput::Language::Japanese, "finputja");
  check(!customJa.candidates.empty() && customJa.candidates.front() == "テスト星空",
        "custom Japanese word live after schema recompile");
}

void testQtWindowOffscreen(const fs::path &dir) {
  setenv("QT_QPA_PLATFORM", "offscreen", 1);
  int argc = 1;
  char arg0[] = "settings-test";
  char *argv[] = {arg0, nullptr};
  QApplication app(argc, argv);

  const auto cfg = dir / "ui.json";
  const auto seed = fs::path(getenv("FINPUT_PROFILE")) / "rime.lua";
  std::ofstream(seed) << R"lua(
do
  local db = LevelDb("finput_words")
  assert(db:open())
  assert(db:update("finput_zh/worda", "\t自造词甲"))
  assert(db:update("finput_zh/wordb", "\t自造词乙"))
end
collectgarbage("collect")
)lua";
  finput::SettingsWindow win(cfg);

  // Verify all 8 Windows-replica pages switch cleanly and no redundant bottom footer exists.
  for (int i = 0; i < 8; ++i)
    win.selectPage(i);
  check(win.findChild<QLabel *>("StatusText") == nullptr,
        "redundant bottom status footer removed");

  auto *wordsEdit = win.findChild<QPlainTextEdit *>();
  auto *wordsList = win.findChild<QTreeWidget *>("LearnedWords");
  const bool japanese = finput::ui::isJapaneseUi(win.currentSettings().uiLanguage);
  auto findWordButton = [&](const char *key) -> QPushButton * {
    for (auto *button : win.findChildren<QPushButton *>())
      if (button->text() == finput::ui::trUi(key, japanese))
        return button;
    return nullptr;
  };
  auto *manageWords = findWordButton("ManageLearnedWords");
  auto *reloadWords = findWordButton("LearnedWordsRefresh");
  auto *deleteWords = findWordButton("LearnedWordsDelete");
  check(wordsEdit && wordsList && manageWords && reloadWords && deleteWords,
        "custom editor and learned words controls available");
  check(!wordsList->isVisibleTo(&win) && !wordsEdit->isReadOnly(),
        "learned words panel starts collapsed and custom editor is ready");

  auto waitFor = [&](const auto &done, const char *message) {
    for (int i = 0; i < 400 && !done(); ++i) {
      app.processEvents();
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    check(done(), message);
  };
  manageWords->click();
  check(wordsList->isVisibleTo(&win), "manage button opens learned words panel");
  waitFor([&] { return reloadWords->isEnabled(); }, "learned words finished loading");
  fs::remove(seed);
  const auto wordA = wordsList->findItems("自造词甲", Qt::MatchExactly);
  check(wordA.size() == 1 && wordsList->findItems("自造词乙", Qt::MatchExactly).size() == 1,
        "both assembled words loaded into the learned words list");
  check(wordsEdit->toPlainText().isEmpty(), "learned words stay out of the custom editor");

  wordsList->setCurrentItem(wordA.front());
  check(deleteWords->isEnabled(), "a learned word is selected for deletion");
  deleteWords->click();
  wordsEdit->setPlainText("zh xinghe 星河");
  waitFor([&] { return reloadWords->isEnabled(); }, "learned words reloaded after deletion");
  check(wordsList->findItems("自造词甲", Qt::MatchExactly).isEmpty() &&
            wordsList->findItems("自造词乙", Qt::MatchExactly).size() == 1,
        "deletion removed only the selected learned word from the database");
  waitFor([&] { return finput::loadSettings(cfg).customWords == "zh xinghe 星河"; },
          "only the custom word is stored in settings");

  auto boxes = win.findChildren<QCheckBox *>();
  check(boxes.size() >= 25, "expected Windows-replica toggle switches");

  QCheckBox *simpBox = nullptr;
  for (auto *box : boxes) {
    if (box->accessibleName() == "简体中文输出") {
      simpBox = box;
      break;
    }
  }
  check(simpBox != nullptr && simpBox->isChecked(), "Simplification toggle default checked");
  simpBox->setChecked(false);
  check(!finput::loadSettings(cfg).simplification, "toggle saved Simplification=false");

  auto darkStyle = finput::ui::buildWindowStyleSheet(finput::ui::buildPalette("Green", true));
  check(darkStyle.contains("rgba(217,56,56,42)"),
        "DangerButton uses translucent dangerTint rgba instead of opaque hex");
  check(finput::Settings{}.candidateFont == "Noto Sans CJK SC Light",
        "default candidate font is Noto Sans CJK SC Light");
  // Switch shortcut combo on Input page.
  win.selectPage(0);
  auto *sectionTitle = win.findChild<QLabel *>("SectionTitle");
  auto *rowTitle = win.findChild<QLabel *>("RowTitle");
  check(sectionTitle && rowTitle, "settings page has section and row titles");
  sectionTitle->ensurePolished();
  rowTitle->ensurePolished();
  const QStringList settingsFonts = {"Noto Sans CJK SC", "Noto Sans SC"};
  check(sectionTitle->font().families().mid(0, 2) == settingsFonts &&
            sectionTitle->font().weight() == QFont::Bold,
        "settings section titles request Noto Sans SC families with bold weight");
  check(rowTitle->font().families().mid(0, 2) == settingsFonts,
        "settings row titles request the same Noto Sans SC families");

  QComboBox *switchBox = nullptr;
  for (auto *cb : win.findChildren<QComboBox *>()) {
    if (cb->findData("Ctrl+J") >= 0) {
      switchBox = cb;
      break;
    }
  }
  check(switchBox != nullptr, "SwitchShortcut combo present");
  for (auto *cb : win.findChildren<QComboBox *>()) {
    check(cb->findData("Ctrl+'") < 0, "redundant EnglishShortcut combo removed");
  }
  switchBox->setCurrentIndex(switchBox->findData("Ctrl+J"));
  check(finput::loadSettings(cfg).switchShortcut == "Ctrl+J",
        "combo saved SwitchShortcut=Ctrl+J");

  // InputLanguages pill selector disables inactive language options across pages.
  finput::ui::PillSegmentGroup *inputLangPill = nullptr;
  finput::ui::PillSegmentGroup *defaultLangPill = nullptr;
  for (auto *pg : win.findChildren<finput::ui::PillSegmentGroup *>()) {
    if (pg->isOptionEnabled("both") && pg->isOptionEnabled("zh") &&
        pg->isOptionEnabled("ja")) {
      inputLangPill = pg;
    } else if (pg->isOptionEnabled("system") && pg->isOptionEnabled("en")) {
      defaultLangPill = pg;
    }
  }
  check(inputLangPill != nullptr, "InputLanguages pill present");
  check(defaultLangPill != nullptr, "DefaultInputLanguage pill present");
  auto selectInputLang = [&](const QString &id) {
    inputLangPill->setSelectedId(id);
    emit inputLangPill->activated(id);
  };
  auto findToggle = [&](const QString &name) -> QCheckBox * {
    for (auto *box : win.findChildren<QCheckBox *>()) {
      if (box->accessibleName() == name)
        return box;
    }
    return nullptr;
  };
  QCheckBox *jaDirectBox = findToggle("空格上屏与数字选词");
  QCheckBox *zhFuzzyBox = findToggle("平翘舌");
  QCheckBox *jaFuzzyBox = findToggle("清音／浊音");
  check(jaDirectBox && zhFuzzyBox && jaFuzzyBox,
        "language-specific toggles present");

  selectInputLang("zh");
  check(finput::loadSettings(cfg).inputLanguages == "zh",
        "pill saved InputLanguages=zh");
  check(!switchBox->isEnabled(), "SwitchShortcut disabled in zh-only mode");
  check(defaultLangPill->isOptionEnabled("zh") &&
            !defaultLangPill->isOptionEnabled("ja"),
        "DefaultInputLanguage disables ja pill in zh-only mode");
  check(simpBox->isEnabled() && zhFuzzyBox->isEnabled(),
        "Chinese options remain enabled in zh-only mode");
  check(!jaDirectBox->isEnabled() && !jaFuzzyBox->isEnabled(),
        "Japanese options disabled in zh-only mode");

  selectInputLang("ja");
  check(finput::loadSettings(cfg).inputLanguages == "ja",
        "pill saved InputLanguages=ja");
  check(!switchBox->isEnabled(), "SwitchShortcut disabled in ja-only mode");
  check(!defaultLangPill->isOptionEnabled("zh") &&
            defaultLangPill->isOptionEnabled("ja"),
        "DefaultInputLanguage disables zh pill in ja-only mode");
  check(!simpBox->isEnabled() && !zhFuzzyBox->isEnabled(),
        "Chinese options disabled in ja-only mode");
  check(jaDirectBox->isEnabled() && jaFuzzyBox->isEnabled(),
        "Japanese options enabled in ja-only mode");

  selectInputLang("both");
  check(finput::loadSettings(cfg).inputLanguages == "both",
        "pill restored InputLanguages=both");
  check(switchBox->isEnabled() && defaultLangPill->isOptionEnabled("zh") &&
            defaultLangPill->isOptionEnabled("ja") && simpBox->isEnabled() &&
            jaDirectBox->isEnabled() && zhFuzzyBox->isEnabled() &&
            jaFuzzyBox->isEnabled(),
        "all language options re-enabled in bilingual mode");

  // App default input mode uses the same PillSegmentGroup style and disables inactive language.
  {
    QLineEdit *appEdit = nullptr;
    QPushButton *addBtn = nullptr;
    for (auto *le : win.findChildren<QLineEdit *>()) {
      if (le->isVisibleTo(&win)) {
        appEdit = le;
        break;
      }
    }
    for (auto *btn : win.findChildren<QPushButton *>()) {
      if (btn->text() == "添加") {
        addBtn = btn;
        break;
      }
    }
    check(appEdit && addBtn, "app input mode add controls present");
    appEdit->setText("foot");
    addBtn->click();
    auto findAppRulePill = [&]() -> finput::ui::PillSegmentGroup * {
      for (auto *pg : win.findChildren<finput::ui::PillSegmentGroup *>()) {
        if (pg != inputLangPill && pg != defaultLangPill &&
            pg->isVisibleTo(&win) && pg->isOptionEnabled("en"))
          return pg;
      }
      return nullptr;
    };
    auto *appPill = findAppRulePill();
    check(appPill != nullptr && appPill->currentId() == "en",
          "app rule uses PillSegmentGroup defaulting to en");
    appPill->setSelectedId("zh");
    emit appPill->activated("zh");
    auto savedRules = finput::loadSettings(cfg).appInputModes;
    check(savedRules.size() == 1 && savedRules[0].first == "foot" &&
              savedRules[0].second == "zh",
          "app rule pill saves mode change");
    selectInputLang("zh");
    appPill = findAppRulePill();
    check(appPill != nullptr && appPill->isOptionEnabled("zh") &&
              !appPill->isOptionEnabled("ja"),
          "app rule pill disables ja in zh-only mode");
    selectInputLang("both");
  }

  // Voice page Windows-parity controls (models, trigger, overlay, mutual exclusion)
  win.selectPage(3);
  auto radios = win.findChildren<finput::ui::VoiceRadioButton *>();
  check(radios.size() == 2, "two offline voice model rows with radio rings");
  QComboBox *voiceHold = nullptr;
  QComboBox *voiceToggle = nullptr;
  QComboBox *voiceOutput = nullptr;
  QComboBox *voicePos = nullptr;
  QComboBox *voiceIdle = nullptr;
  for (auto *cb : win.findChildren<QComboBox *>()) {
    if (cb->findData("Right Alt") >= 0) voiceHold = cb;
    if (cb->findData("Ctrl+Alt+Space") >= 0) voiceToggle = cb;
    if (cb->findData("segment") >= 0 && cb->findData("live") >= 0) voiceOutput = cb;
    if (cb->findData("bottom") >= 0 && cb->findData("top") >= 0) voicePos = cb;
    if (cb->findData("30") >= 0 && cb->findData("0") >= 0) voiceIdle = cb;
  }
  check(voiceHold && voiceToggle && voiceOutput && voicePos && voiceIdle,
        "all Windows-parity voice combos present on Linux");
  voiceOutput->setCurrentIndex(voiceOutput->findData("live"));
  voicePos->setCurrentIndex(voicePos->findData("top"));
  voiceIdle->setCurrentIndex(voiceIdle->findData("30"));
  voiceHold->setCurrentIndex(voiceHold->findData("F9"));
  voiceToggle->setCurrentIndex(voiceToggle->findData("F9"));
  {
    auto saved = finput::loadSettings(cfg);
    check(saved.voiceOutputMode == "live", "saved VoiceOutputMode=live");
    check(saved.voiceOverlayPosition == "top", "saved VoiceOverlayPosition=top");
    check(saved.voiceIdleUnloadMinutes == 30, "saved VoiceIdleUnloadMinutes=30");
    check(saved.voiceHoldKey == "None" && saved.voiceToggleKey == "F9",
          "voice hold/toggle mutual exclusion");
  }

  win.resetToDefaults();
  check(finput::loadSettings(cfg) == finput::Settings{},
        "resetToDefaults restored all settings");

  // Seasonal effect resolution tests
  check(finput::ui::resolveSeasonalEffect("Sakura", 0) ==
            finput::ui::SeasonalEffect::Sakura,
        "resolve Sakura");
  check(finput::ui::resolveSeasonalEffect("Firefly", 0) ==
            finput::ui::SeasonalEffect::Firefly,
        "resolve Firefly");
  check(finput::ui::resolveSeasonalEffect("Ginkgo", 0) ==
            finput::ui::SeasonalEffect::Ginkgo,
        "resolve Ginkgo");
  check(finput::ui::resolveSeasonalEffect("Christmas", 0) ==
            finput::ui::SeasonalEffect::Christmas,
        "resolve Christmas");
  check(finput::ui::resolveSeasonalEffect("None", 0) ==
            finput::ui::SeasonalEffect::None,
        "resolve None");
  check(finput::ui::resolveSeasonalEffect("", 12345) !=
            finput::ui::SeasonalEffect::None,
        "resolve Random seed yields active seasonal effect");

  {
    auto src = dir / "example-effect-src";
    auto folder = dir / "example-effects";
    fs::remove_all(src);
    fs::remove_all(folder);
    fs::create_directories(src);
    {
      std::ofstream out(src / "theme.json");
      out << R"({
        "apiVersion": 1,
        "id": "test-glow-effect",
        "kind": "effect",
        "version": "1.0.0",
        "author": "Test",
        "name": { "zh": "测试光效", "en": "Test Glow" },
        "overlay": { "script": "overlay.lua", "layers": ["background", "window"], "fps": 30 },
        "options": [
          { "key": "warm", "type": "bool", "default": false, "doubleClick": "right",
            "label": { "zh": "暖色" } }
        ]
      })";
    }
    {
      std::ofstream out(src / "overlay.lua");
      out << R"lua(
function on_draw(ctx)
  local warm = ctx.options and (ctx.options.warm == 1 or ctx.options.warm == true)
  local x = 40 + math.floor(ctx.time * 40) % 200
  local color = warm and 0xFFAA44 or 0x44CCFF
  ctx:fillEllipse(x, 50, 12, 12, color, 0.9)
end
)lua";
    }
    std::string error;
    check(finput::ui::installThemePackage(src, folder, nullptr, &error),
          ("install synthetic effect " + error).c_str());
    finput::Settings prefs;
    prefs.effectId = "test-glow-effect";
    finput::ui::ThemeRuntime runtime;
    runtime.sync(prefs, folder, true);
    check(runtime.hasWindowEffect() && runtime.handlesDoubleClick(true) &&
              runtime.applyDoubleClick(true, prefs), "effect gesture without custom palette");
    check(prefs.themeOptions["test-glow-effect"]["warm"] == "1", "toggle warm option");
    auto render = [&](double t) {
      QImage image(480, 100, QImage::Format_ARGB32_Premultiplied);
      image.fill(Qt::transparent);
      QPainter painter(&image);
      runtime.renderOverlay(painter, image.rect(), image.rect(), 8, "background", true, false, t);
      painter.end();
      return image;
    };
    auto first = render(0);
    check(first != render(2), "effect changes with time");
    runtime.sync(prefs, folder, true);
    check(first != render(0), "effect option changes color");
  }

  // Custom .finput-theme plugin: shader + Lua overlay + variants + options +
  // double-click gesture + ZIP export/install + sandbox rejection + uninstall
  {
    const auto srcDir = dir / "sample-theme-src";
    const auto themesDir = finput::userThemesDir(cfg);
    fs::remove_all(srcDir);
    fs::remove_all(themesDir);
    fs::create_directories(srcDir);

    {
      std::ofstream out(srcDir / "theme.json");
      out << R"({
        "apiVersion": 1,
        "id": "cyber-neon",
        "kind": "theme",
        "version": "1.2.0",
        "author": "TestAuthor",
        "name": { "zh": "赛博霓虹", "ja": "サイバーネオン", "en": "Cyber Neon" },
        "description": { "zh": "自定义着色器与 Lua 叠层测试主题" },
        "swatch": { "light": ["#00B4D8", "#90E0EF"], "dark": ["#0B1020", "#00F5D4"] },
        "chrome": {
          "cornerRadius": 10,
          "borderThickness": 2,
          "prompt": "›",
          "accentSelection": true
        },
        "palettes": {
          "dark": {
            "canvas": "#0B1020", "ink": "#E6F4FF", "card": "#111A30",
            "soft": "#86A4C8", "accent": "#00F5D4", "onAccent": "#08121A",
            "line": "#1E3054", "tint": "#17324A", "stage": "#0E172A",
            "gridDot": "#1E3356", "rail": "#090E1B", "railOn": "#E6F4FF",
            "railSoft": "#7E9EC4", "railActive": "#162A48", "railMark": "#00F5D4",
            "candidateEdge": "#00F5D4", "mark": "#FF5EA8"
          },
          "light": {
            "canvas": "#EEF5FA", "ink": "#0E2036", "card": "#FFFFFF",
            "soft": "#536F8C", "accent": "#0077B6", "onAccent": "#FFFFFF",
            "line": "#C8DCEB", "tint": "#D9EEF9", "stage": "#E4F1FA",
            "gridDot": "#C2D8E8", "rail": "#0F2740", "railOn": "#F2F8FC",
            "railSoft": "#9BBAD4", "railActive": "#1C3F63", "railMark": "#48CAE4",
            "candidateEdge": "#0077B6", "mark": "#E63973"
          }
        },
        "variants": [
          { "key": "cyan", "label": { "zh": "青电" }, "dark": { "accent": "#00F5D4" } },
          { "key": "magenta", "label": { "zh": "品红" }, "dark": { "accent": "#FF5EA8" } }
        ],
        "surface": { "shader": "bg.fshader", "fps": 30 },
        "overlay": { "script": "overlay.lua", "layers": ["foreground"], "fps": 30, "enabledBy": "scanline" },
        "options": [
          { "key": "palette_mode", "type": "variant", "default": "0", "doubleClick": "left", "label": { "zh": "霓虹色系" } },
          { "key": "scanline", "type": "bool", "default": true, "doubleClick": "right", "label": { "zh": "扫描线叠加" } }
        ]
      })";
    }
    {
      std::ofstream out(srcDir / "bg.fshader");
      out << R"(
        vec4 main(vec2 uv) {
          float wave = 0.5 + 0.5 * sin(uv.x * 6.28318 + u_time);
          vec3 col = mix(u_card.rgb, u_tint.rgb, wave * 0.45);
          return vec4(col, 1.0);
        }
      )";
    }
    {
      std::ofstream out(srcDir / "overlay.lua");
      out << R"(
        function on_draw(ctx)
          if ctx.layer ~= "foreground" then return end
          for y = 4, ctx.height - 4, 6 do
            ctx:drawLine(4, y, ctx.width - 4, y, 0x00F5D4, 0.5, 0.08)
          end
          ctx:fillEllipse(ctx.width - 14, 14, 4, 4, 0xFF5EA8, 0.65)
        end
      )";
    }

    auto loadedSrc = finput::ui::loadThemePluginFromDir(srcDir, true);
    check(loadedSrc.valid && loadedSrc.plugin.has_value(),
          ("load sample theme: " + loadedSrc.error).c_str());

    const auto zipPkg = dir / "cyber-neon.finput-theme";
    std::string err, installedId;
    check(finput::ui::exportThemePackage(*loadedSrc.plugin, zipPkg, &err),
          ("export .finput-theme: " + err).c_str());
    check(finput::ui::installThemePackage(zipPkg, themesDir, &installedId, &err),
          ("install .finput-theme: " + err).c_str());
    check(installedId == "cyber-neon", "installed theme id matches");

    // Verify sandbox rejects malicious infinite-loop / os access Lua plugin
    const auto badDir = dir / "bad-theme-src";
    fs::remove_all(badDir);
    fs::create_directories(badDir);
    fs::copy_file(srcDir / "theme.json", badDir / "theme.json");
    fs::copy_file(srcDir / "bg.fshader", badDir / "bg.fshader");
    {
      std::ofstream out(badDir / "overlay.lua");
      out << "function on_draw(ctx) while true do end end\n";
    }
    std::string badErr;
    check(!finput::ui::installThemePackage(badDir, themesDir, nullptr, &badErr),
          "sandbox rejects infinite loop overlay.lua");

    // Exercise ThemeRuntime: palette, surface shader, Lua overlay, double-click gesture
    finput::Settings ts = finput::loadSettings(cfg);
    ts.theme = "Dark";
    ts.colorScheme = "cyber-neon";
    ts.colorSeed = 0;
    finput::ui::ThemeRuntime rt;
    rt.sync(ts, themesDir, true);
    check(rt.themePlugin() != nullptr && rt.hasSurfaceShader() &&
              rt.hasAnyOverlay() && rt.handlesDoubleClick(false) &&
              rt.handlesDoubleClick(true),
          "ThemeRuntime loaded shader, overlay, and double-click bindings");
    check(rt.palette().accent == QColor("#00F5D4"), "variant 0 accent #00F5D4");
    check(rt.themePlugin()->swatchColors(true).size() == 2 &&
              rt.themePlugin()->swatchColors(true)[0] == QColor("#0B1020") &&
              rt.themePlugin()->swatchColors(true)[1] == QColor("#00F5D4"),
          "multi-stop swatchColors preserves full gradient stops");

    std::ofstream(rt.themePlugin()->directory / "overlay.lua", std::ios::app) << "\n-- change";
    check(rt.resourcesChanged(themesDir), "Lua hot reload without editing manifest");
    rt.sync(ts, themesDir, true);
    check(rt.hasLuaOverlay() && rt.wantsAnimation(), "plugin animations remain active after hot reload");

    // Render CandidateCard with custom theme shader + Lua overlay + prompt + accentSelection
    finput::ui::CardOptions co;
    co.reading = "nihao";
    co.words = {"你好", "拟好", "尼好", "你号", "逆浩"};
    co.marks = {finput::ModelWordMark, finput::NoMark, finput::UserWordMark,
                finput::NoMark, finput::NoMark};
    co.available = 800;
    co.hint = finput::MenuHint::SegmentOnly;
    finput::ui::CandidateCard card(co);
    QImage img(card.size * 2, QImage::Format_ARGB32_Premultiplied);
    img.setDevicePixelRatio(2);
    img.fill(Qt::transparent);
    {
      QPainter painter(&img);
      card.paint(painter, rt.palette(), -1, finput::ui::SeasonalEffect::None,
                 1.2, &rt);
    }
    check(img.save("candidate-custom-theme.png"), "save custom theme card PNG");

    // Left double-click cycles variant 0 -> 1 (#FF5EA8)
    check(rt.applyDoubleClick(false, ts), "left double-click cycled variant");
    rt.sync(ts, themesDir, true);
    check(rt.palette().accent == QColor("#FF5EA8"), "variant 1 accent #FF5EA8");

    // Right double-click toggles scanline overlay off
    check(rt.applyDoubleClick(true, ts), "right double-click toggled overlay");
    rt.sync(ts, themesDir, true);
    check(!rt.hasAnyOverlay(), "overlay disabled by right double-click option");

    // Verify SettingsWindow shows installed plugin & dynamic options without crash
    check(finput::saveSettings(cfg, ts), "save custom theme settings");
    win.reloadFromDisk();
    win.selectPage(1);
    app.processEvents();
    check(win.grab().save("settings-custom-theme.png"),
          "save settings appearance page with custom theme PNG");

    // Regression: rebuilding non-empty themeOptionsLayout & themePluginsLayout
    // (via reloadFromDisk and clicking "卸载") must not double-free
    // QLayout items or leave orphaned widgets from nested layouts.
    win.reloadFromDisk();
    app.processEvents();
    auto findBtnByText = [&win](const QString &txt) -> QPushButton * {
      for (auto *b : win.findChildren<QPushButton *>()) {
        if (!b->isHidden() && b->text() == txt)
          return b;
      }
      return nullptr;
    };
    win.reloadFromDisk();
    app.processEvents();
    check(!findBtnByText(QStringLiteral("启用")) &&
              !findBtnByText(QStringLiteral("导出")) &&
              !findBtnByText(QStringLiteral("导入")) &&
              !findBtnByText(QStringLiteral("主题目录")),
          "plugin section omits enable, export, import, and theme-folder actions");

    QPushButton *delBtn = findBtnByText(QStringLiteral("卸载"));
    check(delBtn != nullptr, "theme plugin 卸载 button found");
    delBtn->click();
    app.processEvents();
    check(finput::ui::loadUserThemes(themesDir).empty(),
          "user themes dir empty after clicking 卸载");
    check(win.currentSettings().colorScheme == "Green",
          "colorScheme reset to Green after uninstalling active theme");
    check(findBtnByText(QStringLiteral("卸载")) == nullptr,
          "no orphaned plugin 卸载 button after uninstall");

    // Verify direct importThemeFromFile() (used when double-clicking .finput-theme)
    auto visibleAccentHintText = [&win]() -> QString {
      for (auto *lbl : win.findChildren<QLabel *>("AccentHint")) {
        if (!lbl->isHidden() && !lbl->text().isEmpty())
          return lbl->text();
      }
      return {};
    };
    win.importThemeFromFile(QString::fromStdString(badDir.string()));
    app.processEvents();
    check(!visibleAccentHintText().isEmpty(),
          "failed importThemeFromFile surfaces error status");
    win.importThemeFromFile(QString::fromStdString(zipPkg.string()));
    app.processEvents();
    check(visibleAccentHintText().isEmpty(),
          "successful importThemeFromFile hides status banner without install-complete notice");
    check(win.currentSettings().colorScheme == "cyber-neon",
          "importThemeFromFile installed and enabled cyber-neon");
    check(finput::loadSettings(cfg).colorScheme == "cyber-neon",
          "importThemeFromFile persisted colorScheme");
    QPushButton *delBtn2 = findBtnByText(QStringLiteral("卸载"));
    check(delBtn2 != nullptr, "re-imported plugin 卸载 button found");
    delBtn2->click();
    app.processEvents();
    check(finput::ui::loadUserThemes(themesDir).empty(),
          "cleanup after importThemeFromFile test");

    // Verify QComboBox dropdown popups use single-layer frameless translucent containers
    // (no nested Fusion menu frame) and QStyledItemDelegate for clean item QSS.
    {
      auto combos = win.findChildren<QComboBox *>();
      check(!combos.isEmpty(), "SettingsWindow has QComboBox controls");
      QComboBox *cb = combos.front();
      check(cb->style()->styleHint(QStyle::SH_ComboBox_Popup, nullptr, cb) == 0,
            "QComboBox disables Fusion menu-style overlay popup");
      check(qobject_cast<QStyledItemDelegate *>(cb->itemDelegate()) != nullptr,
            "QComboBox uses QStyledItemDelegate");
      auto *popup = qobject_cast<QFrame *>(cb->view()->parentWidget());
      check(popup != nullptr && popup->frameShape() == QFrame::NoFrame &&
                popup->testAttribute(Qt::WA_TranslucentBackground) &&
                (popup->windowFlags() & Qt::NoDropShadowWindowHint),
            "QComboBox popup container is frameless and translucent");
    }

    // Platform gating: themes restricted to unsupported platforms stay hidden and
    // cannot be installed on the wrong OS/distro.
    check(finput::ui::isPlatformSupported({}, false),
          "empty platforms list is supported everywhere");
    check(finput::ui::isPlatformSupported({"linux"}, false),
          "linux platform supported on Linux");
    check(finput::ui::isPlatformSupported({"omarchy"}, true),
          "omarchy platform supported on Omarchy Linux");
    check(!finput::ui::isPlatformSupported({"omarchy"}, false),
          "omarchy platform hidden on non-Omarchy Linux");
    check(!finput::ui::isPlatformSupported({"windows"}, true),
          "windows-only platform hidden on Linux");
    {
      const auto winOnlyDir = themesDir / "win-only-test";
      fs::create_directories(winOnlyDir);
      std::ofstream out(winOnlyDir / "theme.json");
      out << R"({
        "apiVersion": 1,
        "id": "win-only-test",
        "kind": "theme",
        "platforms": ["windows"],
        "palettes": {
          "dark": { "card": "#101010", "ink": "#EEEEEE", "accent": "#7AA2F7" }
        }
      })";
      out.close();
      check(finput::ui::loadUserThemes(themesDir).empty(),
            "windows-only theme filtered out by loadUserThemes on Linux");
      std::string platErr;
      check(!finput::ui::installThemePackage(winOnlyDir, themesDir, nullptr,
                                             &platErr),
            "installThemePackage rejects unsupported platform theme");
      fs::remove_all(winOnlyDir);
    }

    // Mechanism test: overhang + ambient + shadow outer canvas & card clipping
    const auto ovDir = dir / "overhang-theme-src";
    fs::remove_all(ovDir);
    fs::create_directories(ovDir);
    {
      std::ofstream out(ovDir / "theme.json");
      out << R"({
        "apiVersion": 1,
        "id": "overhang-test",
        "kind": "theme",
        "version": "1.0.0",
        "name": { "zh": "外延测试" },
        "chrome": {
          "cornerRadius": 12,
          "borderThickness": 1,
          "lightShadow": "offset",
          "darkShadow": "glow"
        },
        "palettes": {
          "dark": { "card": "#1B1C20", "ink": "#F5F1EA", "accent": "#E9C092", "candidateEdge": "#8A7258" },
          "light": { "card": "#FFF9E9", "ink": "#132F3A", "accent": "#086369", "candidateEdge": "#447572" }
        },
        "overlay": {
          "script": "overlay.lua",
          "layers": ["overhang", "ambient", "foreground"],
          "overhangHeight": 32,
          "fps": 20
        }
      })";
    }
    {
      std::ofstream out(ovDir / "overlay.lua");
      out << R"(
        function on_draw(ctx)
          if ctx.layer == "overhang" then
            -- Draw a red roof bar sitting above the card top border
            ctx:fillRect(20, 10, ctx.width - 40, 16, 0xFF3322, 1.0)
          elseif ctx.layer == "ambient" then
            -- Draw a blue dot strictly outside the card's left margin
            ctx:fillRect(2, ctx.cardY + 4, 4, 4, 0x2266FF, 1.0)
          elseif ctx.layer == "foreground" then
            -- Deliberately draw far above y=0 to verify foreground stays clipped to card
            ctx:fillRect(0, -30, ctx.width, 20, 0x00FF00, 1.0)
          end
        end
      )";
    }
    std::string ovId;
    check(finput::ui::installThemePackage(ovDir, themesDir, &ovId, &err),
          ("install overhang theme: " + err).c_str());
    finput::Settings ovs = finput::loadSettings(cfg);
    ovs.theme = "Dark";
    ovs.colorScheme = "overhang-test";
    ovs.colorSeed = 0;
    finput::ui::ThemeRuntime ovRt;
    ovRt.sync(ovs, themesDir, true);
    check(ovRt.overhangHeight() == 32.0, "overhangHeight == 32");
    const QMargins ovOuter = ovRt.outerMargins(true);
    check(ovOuter.top() >= 40 && ovOuter.left() >= 12 && ovOuter.bottom() >= 16,
          "outerMargins reserves space for overhang, ambient, and shadow");

    finput::ui::CardOptions ovCo;
    ovCo.reading = "huoche";
    ovCo.words = {"火车", "货车", "获撤"};
    ovCo.available = 800;
    finput::ui::CandidateCard ovCard(ovCo);
    const QSize ovTotal = ovCard.totalSize(ovOuter);
    check(ovTotal.width() == ovCard.size.width() + ovOuter.left() + ovOuter.right() &&
              ovTotal.height() == ovCard.size.height() + ovOuter.top() + ovOuter.bottom(),
          "totalSize expands card size by outerMargins");

    QImage ovImg(ovTotal, QImage::Format_ARGB32_Premultiplied);
    ovImg.fill(Qt::transparent);
    {
      QPainter p(&ovImg);
      ovCard.paint(p, ovRt.palette(), -1, finput::ui::SeasonalEffect::None, 0.5,
                   &ovRt, ovOuter);
    }
    // Overhang red pixel sits ABOVE the card box (y = ovOuter.top() - 32 + 16)
    const QColor ohPx = ovImg.pixelColor(ovOuter.left() + ovCard.size.width() / 2,
                                         ovOuter.top() - 16);
    check(ohPx.alpha() > 200 && ohPx.red() > 200 && ohPx.green() < 80,
          "overhang artwork rendered outside & above card box");
    // Ambient blue pixel sits in outer left margin (x = 3, y = ovOuter.top() + 5)
    const QColor ambPx = ovImg.pixelColor(3, ovOuter.top() + 5);
    check(ambPx.alpha() > 200 && ambPx.blue() > 200 && ambPx.red() < 80,
          "ambient overlay rendered in outer margin using ctx.cardY");
    // Foreground green overflow at y=-20 must NOT bleed above card box (left edge of overhang at x=ovOuter.left()+4)
    const QColor clipPx = ovImg.pixelColor(ovOuter.left() + 4, ovOuter.top() - 20);
    check(clipPx.green() < 100,
          "foreground layer remains clipped inside card interior");

    // Caret anchoring with outer margins: below caret keeps overhang clear of typed line
    const QRect screen(0, 0, 1920, 1080);
    const QRect caretBelow(300, 200, 1, 20);
    const QPoint posBelow =
        finput::ui::popupPosition(screen, caretBelow, ovCard.size, ovOuter);
    check(posBelow.y() == caretBelow.bottom() + 5,
          "popupPosition below caret keeps overhang top below caret.bottom");
    check(posBelow.x() + ovOuter.left() == caretBelow.left(),
          "popupPosition aligns card left edge to caret.left");
    const QRect caretBottom(300, 1040, 1, 20);
    const QPoint posAbove =
        finput::ui::popupPosition(screen, caretBottom, ovCard.size, ovOuter);
    check(posAbove.y() + ovOuter.top() + ovCard.size.height() <= caretBottom.top() - 4,
          "popupPosition flips above caret keeping card above caret.top");

    check(finput::ui::uninstallThemePlugin("overhang-test", themesDir, &err),
          "uninstall overhang-test theme");

    // Window effect overlay: seasonal effects + theme "window" Lua layer
    // render over SettingsWindow without capturing mouse events.
    auto *overlay = win.findChild<QWidget *>("WindowEffectOverlay");
    check(overlay != nullptr &&
              overlay->testAttribute(Qt::WA_TransparentForMouseEvents),
          "WindowEffectOverlay exists and is click-through");

    finput::Settings ws = finput::loadSettings(cfg);
    ws.theme = "Dark";
    ws.colorScheme = "Green";
    ws.colorSeed = 0;
    ws.effectId = "None";
    ws.effectSeed = 0;
    check(finput::saveSettings(cfg, ws), "save baseline window settings");
    win.reloadFromDisk();
    win.selectPage(1);
    app.processEvents();
    check(overlay->isHidden(), "overlay hidden when no window effect active");
    const QImage baseShot = win.grab().toImage();

    ws.effectId = "Christmas";
    check(finput::saveSettings(cfg, ws), "save Christmas window settings");
    win.reloadFromDisk();
    app.processEvents();
    check(!overlay->isHidden(), "overlay visible for Christmas seasonal effect");
    const QImage snowShot = win.grab().toImage();
    check(snowShot != baseShot, "Christmas effect renders onto SettingsWindow");

    // Theme plugin with "window" overlay layer (like Matrix code rain)
    const auto winThemeDir = dir / "window-fx-theme-src";
    fs::remove_all(winThemeDir);
    fs::create_directories(winThemeDir);
    {
      std::ofstream out(winThemeDir / "theme.json");
      out << R"({
        "apiVersion": 1,
        "id": "window-fx-test",
        "kind": "theme",
        "version": "1.0.0",
        "name": { "zh": "窗口特效测试" },
        "palettes": {
          "dark": { "canvas": "#070D0A", "card": "#0A140E", "ink": "#C4FFD9", "accent": "#39FF88" },
          "light": { "canvas": "#EAE6DC", "card": "#F3F0E7", "ink": "#11261B", "accent": "#136B42" }
        },
        "options": [
          { "key": "rain", "type": "bool", "scope": "window", "default": false, "label": { "zh": "代码雨" } }
        ],
        "overlay": { "script": "overlay.lua", "layers": ["background", "window"], "enabledBy": "rain", "fps": 18 }
      })";
    }
    {
      std::ofstream out(winThemeDir / "overlay.lua");
      out << R"(
        function on_draw(ctx)
          if ctx.layer == "window" then
            ctx:fillRect(24, 24, 18, 18, 0x39FF88, 0.85)
          end
        end
      )";
    }
    std::string winFxId;
    check(finput::ui::installThemePackage(winThemeDir, themesDir, &winFxId, &err),
          ("install window-fx theme: " + err).c_str());

    ws.colorScheme = "window-fx-test";
    ws.effectId = "None";
    ws.themeOptions["window-fx-test"]["rain"] = "0";
    check(finput::saveSettings(cfg, ws), "save window-fx off");
    win.reloadFromDisk();
    app.processEvents();
    check(overlay->isHidden(), "window layer overlay hidden when option off");
    const QImage rainOffShot = win.grab().toImage();

    ws.themeOptions["window-fx-test"]["rain"] = "1";
    check(finput::saveSettings(cfg, ws), "save window-fx on");
    win.reloadFromDisk();
    app.processEvents();
    check(!overlay->isHidden(), "window layer overlay visible when option on");
    const QImage rainOnShot = win.grab().toImage();
    check(rainOnShot != rainOffShot,
          "theme window-layer Lua overlay renders onto SettingsWindow");

    check(finput::ui::uninstallThemePlugin("window-fx-test", themesDir, &err),
          "uninstall window-fx-test theme");
  }

  // Immersive A4 editor offscreen render, preview toggle, and acknowledged Esc commit
  {
    int pipes[2]{-1, -1};
    check(socketpair(AF_UNIX, SOCK_STREAM, 0, pipes) == 0, "immersive commit socket");
    finput::ImmersiveWindow imm(cfg, pipes[1]);
    imm.resize(1100, 820);
    imm.show();
    app.processEvents();
    {
      auto *ed = imm.findChild<QPlainTextEdit *>();
      const auto immCfg = finput::loadSettings(cfg);
      check(ed != nullptr &&
                ed->viewport()->font().family() ==
                    QString::fromStdString(immCfg.immersiveFont) &&
                ed->viewport()->font().pointSize() == immCfg.immersiveFontSize,
            "immersive editor viewport keeps configured font after show");
    }
    imm.setEditorText("# 标题\n这是一段沉浸式写作测试。");
    app.processEvents();
    check(imm.grab().save("immersive-editor.png"), "save immersive editor PNG");

    QKeyEvent previewKey(QEvent::KeyPress, Qt::Key_P, Qt::ControlModifier);
    app.sendEvent(&imm, &previewKey);
    check(imm.isPreviewMode(), "Ctrl+P enters Markdown preview");
    QKeyEvent editKey(QEvent::KeyPress, Qt::Key_P, Qt::ControlModifier);
    app.sendEvent(&imm, &editKey);
    check(!imm.isPreviewMode(), "Ctrl+P returns to editor");

    QKeyEvent esc(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    app.sendEvent(&imm, &esc);
    app.processEvents();

    char buf[256]{};
    ssize_t n = recv(pipes[0], buf, sizeof(buf), MSG_DONTWAIT);
    const auto draft = fs::path(getenv("XDG_STATE_HOME")) / "finput/immersive-draft.txt";
    check(n > 1 && buf[n-1] == 0 && std::string(buf, size_t(n-1)) ==
          "# 标题\n这是一段沉浸式写作测试。" && fs::exists(draft),
          "preserve draft until dispatch acknowledgement");
    check(write(pipes[0], &finput::immersiveAck, 1) == 1, "send immersive ACK");
    app.processEvents();
    close(pipes[0]);
    check(!fs::exists(draft), "delete draft after acknowledgement");

    check(socketpair(AF_UNIX, SOCK_STREAM, 0, pipes) == 0, "broken commit socket");
    finput::ImmersiveWindow broken(cfg, pipes[1]);
    broken.show();
    broken.setEditorText(QString(int(finput::immersiveLimit / 3 + 1), QChar(0x4e2d)));
    app.sendEvent(&broken, &esc);
    check(broken.isVisible() && fs::file_size(draft) > finput::immersiveLimit &&
          recv(pipes[0], buf, sizeof(buf), MSG_DONTWAIT) < 0,
          "oversized text must not be partially sent");
    close(pipes[0]);
    broken.setEditorText("留存草稿");
    app.sendEvent(&broken, &esc);
    app.processEvents();
    check(broken.isVisible() && fs::exists(draft), "broken link preserves draft");
    finput::ImmersiveWindow restored(cfg);
    check(restored.editorText() == "留存草稿", "restore failed commit");
  }
}

void testSchemaRecovery(const fs::path &tmp) {
  using namespace finput;
  const auto cfg = tmp / "recovery.json";
  const auto profile = tmp / "schema-profile";
  setenv("FINPUT_CONFIG", cfg.c_str(), 1);
  Settings s;
  s.pageSize = 3;
  check(saveSettings(cfg, s), "configure small page");
  auto page = [](Engine &engine) {
    engine.process({1, Language::Chinese, Op::Drop});
    for (char c : std::string("sh"))
      engine.process({1, Language::Chinese, Op::Key, uint32_t(c)});
    return engine.process({1, Language::Chinese, Op::Key, 'i'}).candidates.size();
  };
  const auto data = getenv("FINPUT_DATA");
  {
    Engine engine(data, profile);
    check(page(engine) == 3, "initial cached page");
  }
  const auto backup = profile / ".finput-rollback";
  fs::create_directories(backup);
  fs::copy(profile / "build", backup / "build", fs::copy_options::recursive);
  fs::copy_file(profile / "finput_options.yaml", backup / "finput_options.yaml");
  std::ofstream(backup / "ready") << "1";
  std::ofstream(profile / "build/finput_zh.schema.yaml") << "incomplete";
  {
    Engine engine(data, profile);
    check(page(engine) == 3 && !fs::exists(backup / "ready"), "restore interrupted update");
  }
  // A non-file at a managed path must abort installation before any swap.
  const auto sig = profile / "build/.finput_schema.sig";
  fs::remove(sig);
  fs::create_directory(sig);
  s.pageSize = 5;
  check(saveSettings(cfg, s), "configure new page after failure");
  {
    Engine engine(data, profile);
    check(page(engine) == 3, "failed deployment must retain previous page");
    fs::remove(sig);
    std::this_thread::sleep_for(std::chrono::milliseconds(2100));
    check(page(engine) == 5, "retry deployment without another config edit");
  }
  fs::remove(cfg);
  {
    Engine engine(data, profile);
    check(page(engine) == 7 && !fs::exists(profile / "build/.finput_schema.sig"),
          "reset stale schemas after offline config deletion");
  }
}

void testManageWords(const fs::path &tmp) {
  const auto cfg = tmp / "manage_settings.json";
  setenv("FINPUT_CONFIG", cfg.c_str(), 1);
  finput::Settings s;
  s.personalLearning = true;
  check(finput::saveSettings(cfg, s), "save manage words config");

  const auto profile = tmp / "manage-profile";
  fs::create_directories(profile);
  setenv("FINPUT_PROFILE", profile.c_str(), 1);
  using namespace finput;
  const auto data = std::getenv("FINPUT_DATA");
  const auto zh = Language::Chinese;
  const std::string row = "maotouyinghecha\t猫头鹰核查";
  {
    Engine engine(data, profile);
    Result r;
    for (char c : std::string("maotouyinghecha"))
      r = engine.process({1, zh, Op::Key, uint32_t(c)});
    auto choose = [&](const std::string &word) {
      auto it = std::find(r.candidates.begin(), r.candidates.end(), word);
      check(it != r.candidates.end(), "expected phrase component");
      r = engine.process({1, zh, Op::Select, uint32_t(it - r.candidates.begin())});
    };
    choose("猫头鹰");
    choose("核查");
    check(r.commit == "猫头鹰核查", "assembled phrase committed");
    check(engine.manageWords(zh, "list") == row, "assembled word must be listed");
  }
  {
    Engine engine(data, profile);
    check(engine.manageWords(zh, "list\t") == "\n" + row, "page after restart");
    check(engine.manageWords(zh, "delete_batch\n" + row) == "1", "delete one");
    check(engine.manageWords(zh, "delete_batch\n" + row) == "0", "no duplicate delete");
    bool failed = false;
    try { engine.manageWords(zh, "invalid"); }
    catch (const std::runtime_error &) { failed = true; }
    check(failed, "invalid management request must fail");
  }
  Engine engine(data, profile);
  check(engine.manageWords(zh, "list").empty(), "deletion survives restart");
}

} // namespace

int main() try {
  const auto tmp = fs::path(std::getenv("XDG_CONFIG_HOME")) / "finput-test";
  fs::create_directories(tmp);
  testRoundTripAndLegacy(tmp);
  testLiveEngineReload(tmp);
  testSchemaRecovery(tmp);
  testManageWords(tmp);
  testQtWindowOffscreen(tmp);
  return 0;
} catch (const std::exception &e) {
  std::cerr << "FAIL: " << e.what() << '\n';
  return 1;
}
