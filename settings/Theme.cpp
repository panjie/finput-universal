#include "Theme.hpp"
#ifdef Q_OS_LINUX
#include "../platforms/linux/GnomeAppearance.hpp"
#endif
#include <QApplication>
#include <QDateTime>
#include <QLocale>
#include <QPalette>
#include <QStyleHints>
#include <unordered_map>

namespace finput::ui {
namespace {

int localHour() {
  return static_cast<int>(QDateTime::currentSecsSinceEpoch() / 3600);
}

int drawHourly(int seed, int hour, int count) {
  if (count <= 1)
    return 0;
  uint32_t x = static_cast<uint32_t>(seed) +
               static_cast<uint32_t>(hour) * 0x9e3779b9u;
  x = (x ^ (x >> 16)) * 0x7feb352du;
  x = (x ^ (x >> 15)) * 0x846ca68bu;
  return static_cast<int>((x ^ (x >> 16)) % static_cast<uint32_t>(count));
}

int hourlyIndex(int seed, int hour, int count) {
  if (count <= 1)
    return 0;
  if (count == 2)
    return drawHourly(seed, hour, 2);
  if ((hour & 1) == 0)
    return drawHourly(seed, hour, count);
  int a = drawHourly(seed, hour - 1, count);
  int b = drawHourly(seed, hour + 1, count);
  int idx = drawHourly(seed, hour, count - (a == b ? 1 : 2));
  if (idx >= std::min(a, b))
    ++idx;
  if (a != b && idx >= std::max(a, b))
    ++idx;
  return idx;
}

Palette makePalette(bool dark, const char *canvas, const char *ink,
                    const char *card, const char *soft, const char *accent,
                    const char *onAccent, const char *line, const char *tint,
                    const char *stage, const char *gridDot, const char *rail,
                    const char *railOn, const char *railSoft,
                    const char *railActive, const char *railMark,
                    const char *candidateEdge, const char *mark) {
  Palette p;
  p.dark = dark;
  p.canvas = QColor(canvas);
  p.ink = QColor(ink);
  p.card = QColor(card);
  p.soft = QColor(soft);
  p.accent = QColor(accent);
  p.onAccent = QColor(onAccent);
  p.line = QColor(line);
  p.tint = QColor(tint);
  p.stage = QColor(stage);
  p.gridDot = QColor(gridDot);
  p.rail = QColor(rail);
  p.railOn = QColor(railOn);
  p.railSoft = QColor(railSoft);
  p.railActive = QColor(railActive);
  p.railMark = QColor(railMark);
  p.candidateEdge = QColor(candidateEdge);
  p.mark = QColor(mark);

  p.pillTrack = dark ? p.canvas : p.stage;
  p.pillActive = dark ? p.tint : p.card;
  p.pillHover = dark ? p.stage : p.canvas;
  p.pillActiveBorder = p.candidateEdge;
  p.pillActiveBorder.setAlpha(90);
  p.danger = QColor(dark ? "#F26B6B" : "#C23B3B");
  p.dangerTint = QColor(217, 56, 56, dark ? 42 : 26);
  return p;
}

QString rgba(const QColor &c) {
  return QString("rgba(%1,%2,%3,%4)")
      .arg(c.red())
      .arg(c.green())
      .arg(c.blue())
      .arg(c.alpha());
}

} // namespace

bool isSystemDark() {
#ifdef Q_OS_LINUX
  if (auto *desktop = GnomeAppearance::get(); desktop && desktop->dark)
    return *desktop->dark;
#endif
  if (auto *hints = QGuiApplication::styleHints()) {
    auto scheme = hints->colorScheme();
    if (scheme == Qt::ColorScheme::Dark)
      return true;
    if (scheme == Qt::ColorScheme::Light)
      return false;
  }
  return QApplication::palette().color(QPalette::Window).lightness() < 128;
}

bool isJapaneseUi(const std::string &uiLanguage) {
  if (uiLanguage == "ja")
    return true;
  if (uiLanguage == "zh")
    return false;
  return QLocale::system().language() == QLocale::Japanese;
}

QString effectiveColorScheme(const std::string &scheme, int seed) {
  if (seed > 0) {
    int idx = hourlyIndex(seed, localHour(),
                          static_cast<int>(kColorSchemes.size()));
    return QString::fromLatin1(kColorSchemes[idx].id);
  }
#ifdef Q_OS_LINUX
  if (scheme == "GNOME") {
    if (auto *desktop = GnomeAppearance::get())
      return "GNOME-" + desktop->accent;
  }
#endif
  QString q = QString::fromStdString(scheme);
  for (const auto &s : kColorSchemes) {
    if (q == s.id)
      return q;
  }
  return "Green";
}

Palette buildPalette(const QString &scheme, bool dark) {
#ifdef Q_OS_LINUX
  if (scheme.startsWith("GNOME-")) {
    // Use coordinated Finput surfaces and contrasting accent shades.
    struct Accent { const char *id, *base, *light, *dark; };
    static constexpr Accent accents[] = {
        {"blue", "Indigo", "#1c71d8", "#99c1f1"},
        {"teal", "Green", "#007d78", "#7bdad5"},
        {"green", "Green", "#187642", "#8ff0a4"},
        {"yellow", "Amber", "#906300", "#f9e06a"},
        {"orange", "Amber", "#b34b00", "#ffbe6f"},
        {"red", "Sakura", "#c01c28", "#ff9999"},
        {"pink", "Sakura", "#b51b68", "#ffa1cf"},
        {"purple", "Wisteria", "#813d9c", "#dc8add"},
        {"slate", "Ink", "#52616e", "#c0bfbc"}};
    for (const auto &a : accents) {
      if (scheme.mid(6) != a.id)
        continue;
      auto p = buildPalette(a.base, dark);
      p.mark = p.accent = QColor(dark ? a.dark : a.light);
      p.candidateEdge = p.accent;
      p.onAccent = QColor(dark ? "#151515" : "#ffffff");
      return p;
    }
    return buildPalette("Indigo", dark);
  }
#endif
  if (scheme == "Indigo") {
    return dark ? makePalette(true, "#151B24", "#EAEFF7", "#1D2634", "#A5B4C9",
                              "#9DC2F5", "#13233A", "#314054", "#2A3C54",
                              "#1F2C3D", "#344963", "#0F1622", "#EEF3FA",
                              "#9EB0C8", "#24354C", "#BBD6FA", "#7A93B5",
                              "#8FB2E0")
                : makePalette(false, "#F6F8FB", "#182436", "#FFFFFF", "#59687D",
                              "#274E8E", "#FFFFFF", "#DCE3EE", "#E4EDF9",
                              "#EBF1F9", "#CBD8EA", "#182842", "#EFF4FB",
                              "#AEBFD7", "#2B4166", "#BBD6FA", "#7B91AE",
                              "#4C70A8");
  }
  if (scheme == "Wisteria") {
    return dark ? makePalette(true, "#181722", "#EFEDF8", "#222030", "#B0ABC7",
                              "#C5B5F5", "#221A3D", "#3A364F", "#35304F",
                              "#252336", "#3F3B59", "#12111B", "#F3F1FA",
                              "#ABA5C4", "#2E2A44", "#D9CEFA", "#8F87B2",
                              "#A99CE0")
                : makePalette(false, "#F8F7FB", "#231E36", "#FFFFFF", "#665F7D",
                              "#5B4899", "#FFFFFF", "#E2DFEE", "#ECE8F8",
                              "#F0EDF9", "#D5CEEA", "#27203F", "#F4F2FA",
                              "#BDB5D6", "#3D345E", "#D9CEFA", "#8D84AE",
                              "#7765B3");
  }
  if (scheme == "Sakura") {
    return dark ? makePalette(true, "#231820", "#F9EDF5", "#30212B", "#CDB1C2",
                              "#FF9DCE", "#431330", "#533749", "#542A44",
                              "#352333", "#604057", "#1B1219", "#FBF0F7",
                              "#C2A6B7", "#48263E", "#FFC6E3", "#A97898",
                              "#F392C5")
                : makePalette(false, "#FFF7FB", "#341B2C", "#FFFFFF", "#775668",
                              "#B8327B", "#FFFFFF", "#F1DCE8", "#FBE1EF",
                              "#FBEAF3", "#EBC6DA", "#402039", "#FFF2F9",
                              "#E1B7D1", "#603553", "#FFC6E3", "#AC7897",
                              "#AF467F");
  }
  if (scheme == "Amber") {
    return dark ? makePalette(true, "#1B1815", "#F3EFE8", "#25211C", "#B8ACA0",
                              "#EFC07D", "#30210E", "#3E372F", "#3F3122",
                              "#29241E", "#473E34", "#13110F", "#F6F1EA",
                              "#B5A89A", "#342B21", "#F7D8A3", "#A18C73",
                              "#D6A86B")
                : makePalette(false, "#FAF8F4", "#2B2219", "#FFFFFF", "#736558",
                              "#A14F16", "#FFFFFF", "#EAE2D7", "#F5EAE0",
                              "#F5EFE6", "#DFD2C2", "#2F2217", "#FAF3EB",
                              "#CCB9A6", "#4A3625", "#F7D8A3", "#AB9177",
                              "#B26D38");
  }
  if (scheme == "Ink") {
    return dark ? makePalette(true, "#1A1A18", "#EDEAE4", "#232321", "#A8A49C",
                              "#D6C9B4", "#2A251F", "#3A3833", "#312D27",
                              "#292724", "#46423B", "#121211", "#F4F1EB",
                              "#A9A49B", "#302D28", "#D6EDAE", "#8B867C",
                              "#C4B8A5")
                : makePalette(false, "#FAF9F6", "#25231F", "#FFFFFF", "#6F6A62",
                              "#595046", "#FFFFFF", "#E5E1DA", "#EFECE6",
                              "#F4F1EB", "#D9D4CA", "#2C2926", "#F7F4EE",
                              "#BCB6AC", "#403C37", "#D6EDAE", "#9C968B",
                              "#6E655A");
  }
  // Default: Green
  return dark ? makePalette(true, "#17231F", "#EAF1E9", "#20322B", "#AEC2B4",
                            "#B8DCA4", "#173123", "#374A3F", "#304D3C",
                            "#223B30", "#385443", "#10291E", "#EDF5EB",
                            "#A2BEAA", "#2E4937", "#D6EDAE", "#84A192",
                            "#99BB9F")
              : makePalette(false, "#F8F8F4", "#182D25", "#FFFFFF", "#5B7066",
                            "#195F48", "#FFFFFF", "#DFE6DE", "#E4EFE7",
                            "#EAF1E7", "#CEDBCD", "#18382D", "#F0F6EE",
                            "#B1CABB", "#305341", "#D6EDAE", "#7D9787",
                            "#5B846C");
}

QString buildWindowStyleSheet(const Palette &p) {
  QColor softGrip = p.soft;
  softGrip.setAlpha(122);
  QColor disabledInk = p.soft;
  disabledInk.setAlphaF(0.45);
  QColor disabledSoft = p.soft;
  disabledSoft.setAlphaF(0.32);

  return QString(R"(
    * {
      font-family: "Noto Sans CJK SC", "Noto Sans SC", "Noto Sans", sans-serif;
    }
    QMainWindow, QWidget#ContentSurface {
      background-color: %1;
      color: %2;
      font-size: 14px;
    }
    QWidget#NavRail {
      background-color: %3;
    }
    QLabel#BrandTitle {
      color: %4;
      font-size: 23px;
      font-weight: 700;
      background: transparent;
    }
    QPushButton#VersionButton {
      background: transparent;
      border: none;
      border-radius: 7px;
      padding: 6px 8px;
      text-align: left;
      color: %5;
      font-size: 12px;
    }
    QPushButton#VersionButton:hover {
      background-color: %6;
      color: %4;
    }
    QLabel#SectionTitle {
      color: %2;
      font-size: 27px;
      font-weight: 700;
      background: transparent;
    }
    QLabel#SectionDescription {
      color: %7;
      font-size: 14px;
      background: transparent;
    }
    QLabel#GroupHeading {
      color: %2;
      font-size: 16px;
      font-weight: 700;
      background: transparent;
    }
    QLabel#GroupHeading:disabled {
      color: %17;
    }
    QLabel#RowTitle {
      color: %2;
      font-size: 14px;
      font-weight: 500;
      background: transparent;
    }
    QLabel#RowTitle:disabled {
      color: %17;
    }
    QLabel#RowHint {
      color: %7;
      font-size: 12px;
      background: transparent;
    }
    QLabel#RowHint:disabled {
      color: %18;
    }
    QLabel#AccentHint {
      color: %8;
      font-size: 12px;
      background: transparent;
    }
    QLabel#StatusText {
      color: %7;
      font-size: 12px;
      background: transparent;
    }
    QFrame#PanelCard {
      background-color: %9;
      border: 1px solid %10;
      border-radius: 12px;
    }
    QFrame#PanelCard:disabled {
      background-color: %1;
    }
    QFrame#RowDivider {
      background-color: %10;
      border: none;
      max-height: 1px;
      min-height: 1px;
    }
    QFrame#VerticalDivider {
      background-color: %10;
      border: none;
      max-width: 1px;
      min-width: 1px;
    }
    QLabel#KeycapBadge {
      background-color: %11;
      color: %8;
      border-radius: 5px;
      padding: 3px 9px;
      font-size: 13px;
      font-weight: 500;
    }
    QLabel#KeycapBadge:disabled {
      background-color: %1;
      color: %18;
    }
    QLabel#SpecTag {
      background-color: %11;
      color: %7;
      border-radius: 4px;
      padding: 2px 6px;
      font-size: 11px;
    }
    QLabel#StatusBadge {
      background-color: %11;
      color: %8;
      border-radius: 9px;
      padding: 2px 8px;
      font-size: 11px;
      font-weight: 500;
    }
    QPushButton#TintButton {
      background-color: %11;
      color: %8;
      border: none;
      border-radius: 8px;
      padding: 7px 14px;
      font-size: 13px;
      font-weight: 500;
    }
    QPushButton#TintButton:hover {
      background-color: %10;
    }
    QPushButton#TintButton:disabled {
      color: %7;
    }
    QPushButton#HeaderActionButton {
      background-color: %11;
      color: %8;
      border: none;
      border-radius: 7px;
      padding: 4px 11px;
      min-height: 20px;
      font-size: 12px;
      font-weight: 500;
    }
    QPushButton#HeaderActionButton:hover {
      background-color: %10;
    }
    QPushButton#DangerButton {
      background-color: %15;
      color: %14;
      border: none;
      border-radius: 7px;
      padding: 4px 11px;
      min-height: 20px;
      font-size: 12px;
      font-weight: 500;
    }
    QPushButton#DangerButton:hover {
      background-color: %14;
      color: %12;
    }
    QPushButton#DangerButton:disabled {
      background-color: %1;
      color: %7;
    }
    QPushButton#PrimaryButton {
      background-color: %8;
      color: %12;
      border: none;
      border-radius: 7px;
      padding: 6px 13px;
      font-size: 12.5px;
      font-weight: 500;
    }
    QPushButton#DropZoneButton {
      background: transparent;
      color: %7;
      border: 1px dashed %10;
      border-radius: 8px;
      padding: 14px 12px;
      font-size: 12.5px;
    }
    QPushButton#DropZoneButton:hover {
      background-color: %11;
      border-color: %8;
      color: %8;
    }
    QComboBox {
      background-color: %1;
      color: %2;
      border: 1px solid %10;
      border-radius: 6px;
      padding: 5px 24px 5px 10px;
      min-height: 20px;
      font-size: 13.5px;
      combobox-popup: 0;
    }
    QComboBox:hover {
      border-color: %7;
    }
    QComboBox:on {
      border-color: %8;
    }
    QComboBox:disabled {
      color: %17;
      border-color: %10;
    }
    QComboBox::drop-down {
      subcontrol-origin: padding;
      subcontrol-position: top right;
      width: 24px;
      border: none;
    }
    QComboBox QFrame {
      background: transparent;
      border: none;
    }
    QComboBox QAbstractItemView {
      background-color: %9;
      color: %2;
      border: 1px solid %10;
      border-radius: 8px;
      padding: 4px;
      selection-background-color: transparent;
      selection-color: %2;
      outline: none;
    }
    QComboBox QAbstractItemView::item {
      min-height: 28px;
      padding: 3px 10px;
      border-radius: 5px;
      border: none;
      color: %2;
      background-color: transparent;
    }
    QComboBox QAbstractItemView::item:hover {
      background-color: %11;
      color: %2;
    }
    QComboBox QAbstractItemView::item:selected {
      background-color: %11;
      color: %8;
    }
    QLineEdit, QPlainTextEdit {
      background-color: %1;
      color: %2;
      border: 1px solid %10;
      border-radius: 6px;
      padding: 6px 8px;
      selection-background-color: %8;
      selection-color: %12;
      font-size: 13.5px;
    }
    QLineEdit:focus, QPlainTextEdit:focus {
      border-color: %8;
    }
    QTreeWidget#LearnedWords {
      background-color: %1;
      color: %2;
      border: 1px solid %10;
      border-radius: 6px;
      selection-background-color: %8;
      selection-color: %12;
      font-size: 13px;
    }
    QTreeWidget#LearnedWords::item { padding: 5px 8px; }
    QTreeWidget#LearnedWords QHeaderView::section {
      background-color: %11;
      color: %2;
      border: none;
      padding: 6px 8px;
    }
    QListWidget {
      background-color: %1;
      color: %2;
      border: 1px solid %10;
      border-radius: 6px;
      padding: 4px;
      outline: none;
      font-size: 13px;
    }
    QListWidget::item {
      padding: 5px 6px;
      border-radius: 5px;
    }
    QListWidget::item:hover {
      background-color: %11;
    }
    QListWidget::item:selected {
      background-color: %11;
      color: %2;
    }
    QScrollArea {
      background: transparent;
      border: none;
    }
    QScrollArea > QWidget > QWidget {
      background: transparent;
    }
    QScrollBar:vertical {
      background: transparent;
      width: 10px;
      margin: 2px 0;
    }
    QScrollBar::handle:vertical {
      background: %13;
      border-radius: 2px;
      min-height: 28px;
      margin: 0 3px;
    }
    QScrollBar::handle:vertical:hover {
      background: %7;
    }
    QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical,
    QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical {
      background: transparent;
      height: 0px;
      border: none;
    }
    QToolTip {
      background-color: %9;
      color: %2;
      border: 1px solid %10;
      border-radius: 6px;
      padding: 5px 8px;
      font-size: 12px;
    }
    QPushButton#VoiceRowPrimaryButton {
      background-color: %8;
      color: %12;
      border: none;
      border-radius: 7px;
      padding: 0 11px;
      min-height: 30px;
      max-height: 30px;
      font-size: 12.5px;
      font-weight: 500;
    }
    QPushButton#VoiceRowPrimaryButton:hover {
      opacity: 0.86;
    }
    QPushButton#VoiceRowPrimaryButton:disabled {
      background-color: %11;
      color: %7;
    }
    QPushButton#VoiceRowSecondaryButton {
      background-color: %11;
      color: %8;
      border: none;
      border-radius: 7px;
      padding: 0 11px;
      min-height: 30px;
      max-height: 30px;
      font-size: 12.5px;
    }
    QPushButton#VoiceRowSecondaryButton:hover {
      background-color: %10;
    }
    QPushButton#VoiceRowSecondaryButton:disabled {
      color: %7;
    }
    QPushButton#VoiceRowIconButton {
      background-color: %11;
      color: %7;
      border: none;
      border-radius: 7px;
      padding: 0;
      min-width: 30px;
      max-width: 30px;
      min-height: 30px;
      max-height: 30px;
    }
    QPushButton#VoiceRowIconButton:hover {
      background-color: %10;
      color: %2;
    }
    QPushButton#VoiceRowIconButton:disabled {
      color: %10;
    }
    QPushButton#VoiceRowDangerButton {
      background-color: %11;
      color: %7;
      border: none;
      border-radius: 7px;
      padding: 0 10px;
      min-height: 30px;
      max-height: 30px;
      font-size: 12.5px;
    }
    QPushButton#VoiceRowDangerButton:hover {
      background-color: %15;
      color: %14;
    }
    QPushButton#VoiceRowDangerButton:disabled {
      color: %10;
    }
    QProgressBar#VoiceProgressBar {
      background-color: %10;
      border: none;
      border-radius: 2px;
      min-height: 4px;
      max-height: 4px;
    }
    QProgressBar#VoiceProgressBar::chunk {
      background-color: %8;
      border-radius: 2px;
    }
    QProgressBar#UpdateProgressBar {
      background-color: %11;
      border: none;
      border-radius: 3px;
      min-height: 6px;
      max-height: 6px;
    }
    QProgressBar#UpdateProgressBar::chunk {
      background-color: %8;
      border-radius: 3px;
    }
    QLabel#UpdateHeading {
      color: %2;
      font-size: 20px;
      font-weight: 600;
      background: transparent;
    }
    QLabel#UpdateMetaPill {
      background-color: %11;
      color: %8;
      border-radius: 6px;
      padding: 5px 10px;
      font-size: 12px;
      font-weight: 500;
    }
    QLabel#UpdateErrorText {
      color: %14;
      font-size: 12.5px;
      background: transparent;
    }
    QLabel#VersionLabel {
      color: %5;
      font-size: 12px;
      background: transparent;
    }
    QLabel#UpdateBadgeText {
      color: %16;
      font-size: 11px;
      font-weight: 500;
      background: transparent;
    }
    QFrame#VoiceStatusBadge {
      background-color: %11;
      border: none;
      border-radius: 9px;
    }
    QLabel#VoiceStatusBadgeText {
      color: %8;
      font-size: 11px;
      font-weight: 500;
      background: transparent;
    }
  )")
      .arg(p.canvas.name(),       // %1
           p.ink.name(),          // %2
           p.rail.name(),         // %3
           p.railOn.name(),       // %4
           p.railSoft.name(),     // %5
           p.railActive.name(),   // %6
           p.soft.name(),         // %7
           p.accent.name(),       // %8
           p.card.name(),         // %9
           p.line.name(),         // %10
           p.tint.name(),         // %11
           p.onAccent.name(),     // %12
           rgba(softGrip),        // %13
           p.danger.name(),       // %14
           rgba(p.dangerTint),    // %15
           p.railMark.name(),     // %16
           rgba(disabledInk),     // %17
           rgba(disabledSoft));   // %18
}

QString trUi(std::string_view key, bool ja) {
  static const std::unordered_map<std::string_view,
                                  std::pair<const char *, const char *>>
      table = {
          {"Title", {"Finput · 设置", "Finput · 設定"}},
          {"Input", {"输入与切换", "入力と切り替え"}},
          {"InputDescription",
           {"设置默认输入语言、切换快捷键和各应用的默认输入模式。",
            "既定の入力言語、入力の切り替えキー、アプリごとの既定入力モードを設定します。"}},
          {"InputMode", {"输入模式", "入力モード"}},
          {"InputLanguages", {"启用输入语言", "有効な入力言語"}},
          {"InputLanguagesHint",
           {"仅启用一种语言时，切换键与另一语言的相关设置将停用。",
            "片方のみ有効にした場合、切り替えキーともう一方の言語設定は無効になります。"}},
          {"InputLangBoth", {"中日双语", "中国語・日本語"}},
          {"InputLangZh", {"仅中文", "中国語のみ"}},
          {"InputLangJa", {"仅日文", "日本語のみ"}},
          {"DefaultInputLanguage", {"默认输入语言", "既定の入力言語"}},
          {"Switch", {"中日切换键", "中日切り替えキー"}},
          {"English", {"临时英文", "一時的な英数入力"}},
          {"EnglishHint",
           {"轻按 Shift 进入英文，再轻按 Shift 或切换键返回。",
            "Shift を押すと英数入力になり、Shift または切り替えキーで元に戻ります。"}},
          {"AppInputModes", {"应用默认输入模式", "アプリ別の既定入力モード"}},
          {"AppInputHint",
           {"应用获得焦点时优先采用此处的语言，之后仍可手动切换。",
            "フォーカス時にアプリ別の言語を優先します。その後も手動で切り替えられます。"}},
          {"AppExecutable", {"应用标识或程序名（如 foot、code、chrome）",
                             "アプリ名（例：foot、code、chrome）"}},
          {"AppInputAdd", {"添加", "追加"}},
          {"AppInputRemove", {"删除", "削除"}},
          {"AppInputChinese", {"中文", "中国語"}},
          {"AppInputJapanese", {"日文", "日本語"}},
          {"AppInputEnglish", {"英文", "英数"}},

          {"Appearance", {"外观与语言", "外観と表示言語"}},
          {"AppearanceDescription",
           {"明暗模式、主题配色与界面语言实时应用于设置窗口，并同步写入共享配置。",
            "外観モード・テーマ・表示言語を設定画面へ即座に反映し、共通設定に保存します。"}},
          {"Language", {"界面语言", "表示言語"}},
          {"Theme", {"明暗模式", "外観モード"}},
          {"ColorScheme", {"主题", "テーマ"}},
          {"SeasonEffect", {"四季特效", "四季のエフェクト"}},
          {"NoneEffect", {"无效果", "なし"}},
          {"RandomColor", {"随机主题", "ランダムテーマ"}},
          {"RandomColorHint",
           {"每个整点随机更换内置主题，点击可立即切换。",
            "毎正時に標準テーマがランダムに変わります。クリックすると今すぐ変更できます。"}},
          {"RandomEffect", {"随机效果", "ランダム"}},
          {"RandomEffectHint",
           {"每个整点更换四季特效，点击可立即切换。",
            "毎正時に四季の演出が変わります。クリックすると今すぐ変更できます。"}},
          {"ThemePlugins", {"主题插件", "テーマプラグイン"}},
          {"ImportTheme", {"导入", "インポート"}},
          {"OpenThemesFolder", {"打开配置目录", "設定フォルダを開く"}},
          {"NoUserPlugins",
           {"Linux 端主题插件支持规划中 · 点击打开配置目录",
            "Linux 向けテーマプラグインは準備中 · クリックして設定フォルダを開く"}},
          {"Green", {"绿色", "緑"}},
          {"Indigo", {"靛蓝", "藍"}},
          {"Wisteria", {"藤紫", "藤"}},
          {"Sakura", {"樱粉", "桜"}},
          {"Amber", {"琥珀", "琥珀"}},
          {"Ink", {"墨色", "墨"}},
          {"System", {"跟随系统", "システムに従う"}},
          {"Light", {"浅色", "ライト"}},
          {"Dark", {"深色", "ダーク"}},

          {"CandidateWindow", {"候选窗", "候補ウィンドウ"}},
          {"CandidateWindowDescription",
           {"调整中日文候选窗的字体、字号和排版，下方可实时预览。",
            "中国語・日本語の候補ウィンドウのフォント、文字サイズ、配置をプレビューで確認しながら調整できます。"}},
          {"CandidateLayout", {"字体与排版", "フォントと配置"}},
          {"Font", {"候选窗字体", "候補のフォント"}},
          {"CandidateFontSize", {"候选窗字号（pt）", "候補の文字サイズ（pt）"}},
          {"HorizontalName", {"横向排列候选词", "候補を横に並べる"}},
          {"LinesRows", {"每页行数", "1ページの行数"}},
          {"LinesColumns", {"每页列数", "1ページの列数"}},
          {"Count", {"每页候选数", "1ページの候補数"}},
          {"CountRows", {"每行候选数", "1行あたりの候補数"}},
          {"CountColumns", {"每列候选数", "1列あたりの候補数"}},
          {"Preview", {"候选窗预览", "候補ウィンドウのプレビュー"}},

          {"Voice", {"语音输入", "音声入力"}},
          {"VoiceDescription",
           {"本地离线语音识别，无需联网。可按设备性能选用模型，按住说话或快捷键开关。",
            "ローカル処理のオフライン音声入力。端末性能に合わせてモデルを選び、長押しまたはショートカットで入力できます。"}},
          {"VoiceModel", {"离线语音模型", "オフライン音声モデル"}},
          {"VoiceTrigger", {"触发与语言", "操作と認識言語"}},
          {"VoiceOverlay", {"悬浮窗与内存", "オーバーレイとメモリ"}},
          {"VoiceEnabled", {"启用本地语音输入", "オフライン音声入力を有効にする"}},
          {"VoiceEnabledHint",
           {"开启后可在任意应用中按快捷键说话，识别结果在本地直接上屏。",
            "オンにすると任意のアプリで音声入力でき、認識結果はローカル処理でそのまま確定されます。"}},
          {"VoiceHoldKey", {"按住说话键", "長押しで録音するキー"}},
          {"VoiceHoldKeyHint", {"按住说话，松开结束听写。", "押している間録音し、離すと音声入力を終了します。"}},
          {"VoiceToggleKey", {"开关听写快捷键", "連続入力の切り替えキー"}},
          {"VoiceToggleKeyHint",
           {"按一次开始连续听写，再按一次结束。按 Esc 可取消。",
            "1回押すと音声入力を開始し、もう1回で終了します。Esc で取り消せます。"}},
          {"VoiceLanguage", {"识别语言", "認識言語"}},
          {"VoiceOutputMode", {"上屏方式", "入力方式"}},
          {"VoiceLangAuto", {"自动识别（中/日/英混说）", "自動判定（日・中・英混在）"}},
          {"VoiceLangFollow", {"跟随 Finput 当前语言", "Finput の現在の言語に合わせる"}},
          {"VoiceLangZh", {"仅中文", "中国語のみ"}},
          {"VoiceLangJa", {"仅日语", "日本語のみ"}},
          {"VoiceLangEn", {"仅英文", "英語のみ"}},
          {"VoiceLive", {"实时上屏", "リアルタイム入力"}},
          {"VoiceSegment", {"分段上屏", "区切りごとに入力"}},
          {"VoiceFinal", {"结束后一次性上屏", "終了時にまとめて入力"}},
          {"VoicePostProcess", {"智能整理听写文本", "音声入力テキストを整える"}},
          {"VoicePostProcessHint",
           {"自动去除口语填充词、规范中文日期与百分比，并结合自定义词与 IT 词库纠正同音错别字。",
            "「えーと」「あのー」等のフィラー除去、中国語の日付・割合表記の正規化、辞書による同音異義語補正を行います。"}},
          {"VoiceCommands", {"语音微指令", "音声コマンド"}},
          {"VoiceCommandsHint",
           {"单独说出「换行」「撤回上一句」「清空本次」（日文「改行」「取り消し」「やり直し」）可执行对应编辑操作。",
            "単独で「改行」「取り消し」「やり直し」（中国語「换行」「撤回上一句」「清空本次」）と話すと編集操作を実行します。"}},
          {"VoicePosition", {"悬浮窗位置", "オーバーレイ位置"}},
          {"VoicePosBottom", {"屏幕底部居中", "画面下部に中央表示"}},
          {"VoicePosTop", {"屏幕顶部居中", "画面上部に中央表示"}},
          {"VoicePreview", {"上屏后短暂显示识别结果", "確定後に認識結果を一時表示"}},
          {"VoiceSoundCue", {"可以说话时播放提示音", "録音開始時に効果音を鳴らす"}},
          {"VoiceIdleUnload", {"空闲后自动释放模型内存", "待機時のモデル自動解放"}},
          {"VoiceIdle5", {"5 分钟", "5 分"}},
          {"VoiceIdle10", {"10 分钟", "10 分"}},
          {"VoiceIdle30", {"30 分钟", "30 分"}},
          {"VoiceIdleNever", {"不自动释放", "解放しない"}},
          {"VoiceImport", {"本地导入…", "ローカルから読み込む…"}},
          {"VoiceStatusFailed", {"无法读取语音模型状态，请重新打开设置后重试。", "音声モデルの状態を読み取れません。設定を開き直してください。"}},
          {"VoiceImportHint",
           {"从本地目录导入模型与运行库文件",
            "ローカルフォルダーからモデルとランタイムを読み込みます"}},
          {"VoiceChooseImport", {"选择要导入的模型", "読み込むモデルを選択"}},
          {"VoiceSwitchFailed",
           {"模型切换失败，请检查文件是否被占用。",
            "モデルの切り替えに失敗しました。ファイルの使用状況を確認してください。"}},
          {"VoiceBadgeReady", {"已就绪", "準備完了"}},
          {"VoiceBadgeActive", {"使用中", "使用中"}},
          {"VoiceBadgeInstalled", {"已安装", "導入済み"}},
          {"VoiceTierLight", {"纯 CPU 轻量", "CPU 軽量"}},
          {"VoiceTierAccurate", {"高精度多语", "高精度・多言語"}},
          {"VoiceLangsSenseVoice", {"中 / 日 / 英 / 粤 / 韩", "日・中・英・韓・広東語"}},
          {"VoiceLangsQwen3Asr",
           {"中 / 日 / 英 / 多方言 · 支持热词",
            "日・中・英・多言語・ホットワード"}},
          {"VoiceModelSummaryInstalled",
           {"%1 · %2 · 约 %3 MB", "%1 · %2 · 約 %3 MB"}},
          {"VoiceModelSummaryMissing",
           {"%1 · %2 · 下载约 %3 MB", "%1 · %2 · 約 %3 MB"}},
          {"VoiceDownloadShort", {"下载", "ダウンロード"}},
          {"VoiceRedownload", {"重新下载模型", "モデルを再ダウンロード"}},
          {"VoiceCancelShort", {"取消", "中止"}},
          {"VoiceSelectModel", {"切换使用此模型", "このモデルを使用"}},
          {"VoiceSelectShort", {"选用", "使用"}},
          {"VoiceDelete", {"删除模型", "モデルを削除"}},
          {"VoiceDeleteShort", {"删除", "削除"}},
          {"VoiceDownloadingRuntime",
           {"正在下载语音推理运行库（sherpa-onnx）… %1%",
            "音声ランタイムをダウンロードしています（sherpa-onnx）… %1%"}},
          {"VoiceDownloadingModel",
           {"正在下载 %1 模型… %2%",
            "%1 モデルをダウンロードしています… %2%"}},
          {"VoiceDownloadingVad",
           {"正在下载 Silero VAD 模型… %1%",
            "Silero VAD モデルをダウンロードしています… %1%"}},
          {"VoiceExtracting",
           {"正在解压并安装离线语音模型…",
            "音声モデルを展開してインストールしています…"}},
          {"VoiceDownloadDone",
           {"离线语音模型安装完成，已自动开启语音输入。",
            "オフライン音声モデルのインストールが完了し、音声入力を有効にしました。"}},
          {"VoiceDownloadFailed",
           {"下载或安装失败：%1", "ダウンロードまたはインストールに失敗しました：%1"}},
          {"VoiceDownloadCancelled", {"已取消下载。", "ダウンロードを中止しました。"}},
          {"VoiceImportDone",
           {"已成功导入本地语音模型，已自动开启语音输入。",
            "ローカルの音声モデルを読み込み、音声入力を有効にしました。"}},
          {"VoiceImportFailed",
           {"导入失败，请确认目录内包含完整的模型与运行库文件：%1",
            "読み込みに失敗しました。必要なモデルとランタイムファイルを確認してください：%1"}},
          {"VoiceDeleteDone", {"已删除离线语音模型。", "オフライン音声モデルを削除しました。"}},
          {"VoiceDeletePending", {"模型已从列表移除，文件将在释放后清理。", "モデルを一覧から削除しました。使用終了後にファイルが削除されます。"}},
          {"VoiceDeleteFailed",
           {"无法删除正在使用中的模型文件，请先关闭语音输入或稍后重试。",
            "使用中のモデルを削除できませんでした。音声入力をオフにしてから再試行してください。"}},
          {"VoiceMissingPwRecord",
           {"录音需要安装 pw-record（pipewire-audio）。",
            "録音には pw-record（pipewire-audio）が必要です。"}},

          {"Immersive", {"沉浸编辑", "没入編集"}},
          {"ImmersiveDescription",
           {"在输入时按住 Caps Lock 超过 1 秒，进入全屏深色 A4 信纸写作，享受安静专注的写信体验。",
            "入力中に Caps Lock を 1 秒以上長押しすると、全画面のダーク A4 便箋モードに入り、静かに集中して文章を書けます。"}},
          {"ImmersiveTrigger", {"触发与快捷操作", "起動とショートカット"}},
          {"ImmersiveEnabled", {"启用沉浸式编辑模式", "没入編集モードを有効にする"}},
          {"ImmersiveEnabledHint",
           {"长按 Caps Lock ≥ 1 秒进入全屏 A4 信纸；轻按仍保持中日文切换。",
            "Caps Lock を 1 秒以上長押しで全画面の A4 便箋を開きます。"}},
          {"ImmersiveKeyCommit", {"完成并自动回填到原输入框", "完了して元の入力欄へ自動挿入"}},
          {"ImmersiveKeyCancel", {"放弃退出", "破棄して閉じる"}},
          {"ImmersiveTypography", {"信纸字体与字号", "便箋のフォントとサイズ"}},
          {"ImmersiveFont", {"信纸字体", "便箋のフォント"}},
          {"ImmersiveFontSize", {"信纸字号（pt）", "便箋の文字サイズ（pt）"}},
          {"ImmersivePreview", {"信纸预览", "便箋のプレビュー"}},
          {"ImmersiveStamp", {"信 笺", "便 箋"}},
          {"ImmersivePreviewSample",
           {"见字如晤：\n夜色沉静，展开一方深色信纸，落笔从容，心无旁骛。",
            "拝啓\n静かな夜、深い色合いの便箋を広げて、落ち着いて言葉を綴ります。"}},

          {"Candidates", {"候选与变换", "候補と変換"}},
          {"CandidatesDescription",
           {"选择显示哪些候选、如何排序，以及转换和翻页的方式。所有开关实时生效。",
            "表示する候補やその順序、変換方法、ページ送りのキーを設定します。変更は即座に反映されます。"}},
          {"CandidateContent", {"候选内容", "表示する候補"}},
          {"Emoji", {"显示 Emoji 候选", "絵文字を候補に表示"}},
          {"Association", {"显示联想候选", "連想候補を表示"}},
          {"AssociationHint",
           {"输入「今天」「明天」「时间」「一」「三角」等词时联想日期、时间、带圈数字与中文常用符号。",
            "「今日」「明日」「今」から日付・時刻、「一」などから丸数字（①など）を連想します。"}},
          {"NumericAssociation", {"数字联想", "数字の連想候補"}},
          {"NumericAssociationHint",
           {"数字暂不上屏；输入 12/1 等可选计算结果和日期。",
            "数字はすぐに確定せず、12/1 などから計算結果や日付を選べます。"}},
          {"CandidateRanking", {"排序与学习", "並び順と学習"}},
          {"CandidateRerank", {"候选智能排序", "候補のスマート並び替え"}},
          {"CandidateRerankHint",
           {"结合正在输入的整句和已上屏文字，优先显示符合文意的中日文候选。仅当智能排序改变首选时，才给新首选加上闪电标记（⚡）。",
            "入力中の文や確定済みの文字をもとに、文脈に合う中国語・日本語の候補を優先します。第1候補が変わった場合のみ⚡を付けます。"}},
          {"PersonalLearning", {"个性化学习", "個人学習"}},
          {"PersonalLearningHint",
           {"在本机记住选词、造词和符号偏好。关闭后保留已有记录。",
            "単語や記号の選択、組み合わせた語をこの端末で学習します。オフにしても履歴は残ります。"}},
          {"CommonConversion", {"通用转换", "共通の変換設定"}},
          {"Completion", {"词句补全", "定型句・語句補完"}},
          {"CompletionHint",
           {"根据前缀自动补全常用词组与固定短语。",
            "入力途中からよく使う語句や定型表現を補完します。"}},
          {"EnglishMixed", {"中英 / 日英混输", "英単語混在入力"}},
          {"EnglishMixedHint",
           {"在中文或日文模式下直接识别常见英文词。",
            "中国語・日本語モードのまま一般的な英単語を変換候補に出します。"}},
          {"UppercaseConversion", {"大写字母参与转换", "大文字変換"}},
          {"UppercaseConversionHint",
           {"允许首字母大写或驼峰输入参与候选转换，关闭则保持直出。",
            "大文字を含む入力を変換対象にします。オフの場合はそのまま入力します。"}},
          {"VvRawMode", {"按 vv 进入行内非转换", "vv で無変換入力"}},
          {"VvRawModeHint",
           {"中日文输入时，按 vv 原样输入字母、数字和符号，再按 vv 或 Tab 恢复转换。",
            "中国語・日本語の入力中に vv を押すと英数字や記号をそのまま入力できます。再度 vv または Tab で戻ります。"}},
          {"ContinuousPunctuation", {"含标点连续转换", "句読点を含めてまとめて変換"}},
          {"ContinuousPunctuationHint",
           {"适用于中文和日文。输入标点时不提前上屏，可以输完整段后再确认。",
            "中国語と日本語に適用します。句読点を入力しても確定せず、続けて入力してからまとめて確定できます。"}},
          {"AutoPairSymbols", {"自动补全成对符号", "括弧・引用符を自動で閉じる"}},
          {"AutoPairSymbolsHint",
           {"自动补全配对符号，并将光标放在中间。",
            "閉じ記号を自動で補い、カーソルを間に置きます。"}},
          {"ChineseConversion", {"中文变换", "中国語変換"}},
          {"Simplification", {"简体中文输出", "簡体字で出力"}},
          {"SimplificationHint",
           {"开启输出简体中文，关闭则通过 OpenCC 自动转为繁体中文。",
            "オンで簡体字、オフで OpenCC により繁体字に変換して出力します。"}},
          {"ChineseCorrection", {"中文拼音纠错", "ピンイン誤入力補正"}},
          {"ChineseCorrectionHint",
           {"自动纠正相邻键位误触与常见拼写笔误。",
            "隣接キーの打ち間違いや一般的なピンインの誤入力を自動補正します。"}},
          {"FullShape", {"全角字符模式", "全角モード"}},
          {"FullShapeHint",
           {"开启后字母与标点按全角形式输出。",
            "オンにすると英数字や記号を全角で出力します。"}},
          {"DirectSymbols", {"直接输入首选符号", "記号の第1候補を直接入力"}},
          {"DirectSymbolsHint",
           {"按符号键时直接上屏首选符号，不弹出符号候选窗。",
            "記号キーを押すと、候補を表示せずに第1候補を確定します。"}},
          {"Conversion", {"日文变换", "日本語変換"}},
          {"JapaneseDirectSelect", {"空格上屏与数字选词", "スペース確定・数字選択"}},
          {"JapaneseDirectSelectHint",
           {"与中文输入一致：按空格直接确认当前候选，按数字键直接选词；空闲时按数字键直接输入数字。",
            "中国語入力と同じ操作にします。スペースで選択中の候補を確定し、数字キーで候補を直接選べます。"}},
          {"JapaneseCorrection", {"日文误输入纠错", "ローマ字誤入力補正"}},
          {"JapaneseCorrectionHint",
           {"自动纠正罗马字输入时的常见拼写误差。",
            "ローマ字入力時のよくある打ち間違いを自動補正します。"}},
          {"Space", {"空格", "スペース"}},
          {"Cycle", {"变换与轮选", "変換・次の候補"}},
          {"Commit", {"确认上屏", "確定"}},
          {"DigitSelect", {"数字选词", "数字で選択"}},
          {"Paging", {"候选翻页", "候補のページ送り"}},
          {"PrevPage", {"候选上一页", "候補の前のページ"}},
          {"NextPage", {"候选下一页", "候補の次のページ"}},

          {"Fuzzy", {"模糊音", "あいまい変換"}},
          {"FuzzyDescription",
           {"分别选择中文拼音和日语读音的匹配规则。",
            "中国語のピンインと日本語の読みについて、あいまい変換のルールを選びます。"}},
          {"FuzzyChinese", {"中文", "中国語"}},
          {"FuzzyJapanese", {"日语", "日本語"}},
          {"Retroflex", {"平翘舌", "そり舌音の区別"}},
          {"NL", {"鼻边音", "n と l の区別"}},
          {"Nasal", {"前后鼻音", "鼻音語尾の区別"}},
          {"JapaneseFuzzyVoicing", {"清音／浊音", "清音と濁音"}},
          {"JapaneseFuzzyLongVowel", {"短音／长音", "短音と長音"}},
          {"JapaneseFuzzyGeminate", {"有无促音", "促音の有無"}},
          {"JapaneseFuzzyYoon", {"拗音与两拍", "拗音と直音二拍"}},

          {"Words", {"自定义词", "単語登録"}},
          {"WordsDescription",
           {"添加常用词、人名或专有名词，输入读音时即可选用。",
            "よく使う言葉や人名、固有名詞を登録し、読みから変換できます。"}},
          {"WordHint",
           {"每行填写语言、读音和词，用空格分隔。例如 zh xinghe 星河 或 ja hoshizora 星空。",
            "1行に言語・読み（ローマ字）・単語をスペース区切りで入力します。例：ja hoshizora 星空"}},
          {"ImportWords", {"从文件导入…", "ファイルから読み込む…"}},
          {"ManageLearnedWords", {"管理已学习自造词", "学習済み単語を管理"}},
          {"LearnedWordsTitle", {"已学习自造词", "学習済み単語"}},
          {"LearnedWordText", {"词条", "単語"}},
          {"LearnedWordReading", {"读音", "読み"}},
          {"LearnedWordLanguage", {"语言", "言語"}},
          {"LearnedWordChinese", {"中文", "中国語"}},
          {"LearnedWordJapanese", {"日文", "日本語"}},
          {"LearnedWordsRefresh", {"刷新", "更新"}},
          {"LearnedWordsDelete", {"删除所选", "選択項目を削除"}},
          {"LearnedWordsLoading", {"正在读取已学习词条…", "学習済み単語を読み込み中…"}},
          {"LearnedWordsDeleting", {"正在删除所选词条…", "選択した単語を削除中…"}},
          {"LearnedWordsDeleted", {"已处理所选词条。", "選択した単語の削除が完了しました。"}},
          {"LearnedWordsEmpty", {"暂无已学习自造词。", "学習済み単語はありません。"}},
          {"LearnedWordsCount", {"共 %1 条", "%1 件"}},
          {"LearnedWordsLoadFailed", {"无法读取已学习自造词，请刷新重试。", "学習済み単語を読み込めませんでした。更新して再試行してください。"}},
          {"LearnedWordsDeleteFailed", {"部分词条可能未删除，请核对列表后重试。", "削除できなかった単語がある可能性があります。一覧を確認して再試行してください。"}},
          {"WordImportHint",
           {"可直接增删、修改每一行，或导入同格式的 UTF-8 文本文件。",
            "行を追加・編集・削除するか、同じ形式の UTF-8 ファイルを読み込んでください。"}},

          {"SavedLive", {"已保存 · 实时生效", "保存済み · 即時反映"}},
          {"ResetDefaults", {"恢复默认", "既定に戻す"}},
          {"ModelStatusTitle", {"模型与运行状态", "モデルと稼働状況"}},
          {"CheckForUpdates", {"检查更新", "アップデートを確認"}},
          {"UpdateAvailableShort", {"有新版本", "更新あり"}},
          {"UpdateAvailableTooltip",
           {"发现新版本 v%1，点击查看并更新", "新しいバージョン v%1 があります（クリックして更新）"}},
          {"UpdateDialogTitle", {"检查更新", "アップデート"}},
          {"UpdateChecking", {"正在检查更新…", "アップデートを確認しています…"}},
          {"UpdateCheckingDetail",
           {"正在连接 GitHub 获取正式版本信息…", "GitHub から最新リリース情報を取得しています…"}},
          {"UpdateCurrentVersion", {"当前版本：v%1", "現在のバージョン：v%1"}},
          {"UpdateUpToDate", {"已是最新版本", "最新のバージョンです"}},
          {"UpdateFound", {"发现新版本 v%1", "新しいバージョン v%1 が利用可能です"}},
          {"UpdateRecheck", {"重新检查", "再確認"}},
          {"UpdateNow", {"立即更新", "今すぐ更新"}},
          {"UpdateOpenDownload", {"打开下载页面", "ダウンロードページを開く"}},
          {"UpdateLater", {"稍后再说", "あとで"}},
          {"UpdateClose", {"关闭", "閉じる"}},
          {"UpdateCancel", {"取消", "キャンセル"}},
          {"UpdateRetry", {"重试", "再試行"}},
          {"UpdateRetryInstall", {"重试更新", "もう一度更新"}},
          {"UpdateCancelled", {"已取消检查。", "確認をキャンセルしました。"}},
          {"UpdateDownloadCancelled", {"已取消下载。", "ダウンロードをキャンセルしました。"}},
          {"UpdateCheckFailed", {"检查更新失败：%1", "アップデートの確認に失敗しました：%1"}},
          {"UpdateInstallFailed", {"下载或校验失败：%1", "ダウンロードまたは検証に失敗しました：%1"}},
          {"UpdateManualHint",
           {"此版本请前往 GitHub 发布页下载安装",
            "このバージョンは GitHub リリースページから更新してください"}},
          {"UpdateMetaPackage",
           {"GitHub 正式发布 · %1 · 约 %2", "GitHub 公式リリース · %1 · 約 %2"}},
          {"UpdateMetaPackageNoSize",
           {"GitHub 正式发布 · %1", "GitHub 公式リリース · %1"}},
          {"UpdatePreparing", {"正在准备下载更新…", "アップデートのダウンロードを準備しています…"}},
          {"UpdateDownloading", {"正在下载 %1… %2%", "%1 をダウンロード中… %2%"}},
          {"UpdateDownloadingSize", {"正在下载 %1… %2 / %3", "%1 をダウンロード中… %2 / %3"}},
          {"UpdateVerifying", {"正在校验安装包完整性…", "パッケージの整合性を検証しています…"}},
          {"UpdateExtracting", {"正在解包并验证更新…", "パッケージを展開して検証しています…"}},
          {"UpdateApplying", {"正在应用更新并重启输入法…", "アップデートを適用して再起動しています…"}},
      };

  auto it = table.find(key);
  if (it == table.end())
    return QString::fromUtf8(key.data(), static_cast<int>(key.size()));
  return QString::fromUtf8(ja ? it->second.second : it->second.first);
}

} // namespace finput::ui
