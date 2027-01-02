#pragma once
#include <QColor>
#include <QString>
#include <array>
#include <string_view>

namespace finput::ui {

struct Palette {
  QColor canvas;
  QColor ink;
  QColor card;
  QColor soft;
  QColor accent;
  QColor onAccent;
  QColor line;
  QColor tint;
  QColor stage;
  QColor gridDot;
  QColor rail;
  QColor railOn;
  QColor railSoft;
  QColor railActive;
  QColor railMark;
  QColor candidateEdge;
  QColor mark;

  // Derived colors for pill controls and status indicators.
  QColor pillTrack;
  QColor pillActive;
  QColor pillHover;
  QColor pillActiveBorder;
  QColor danger;
  QColor dangerTint;
  bool dark = false;
};

struct SwatchInfo {
  const char *id;
  const char *labelKey;
  const char *lightHex;
  const char *darkHex;
};

inline constexpr std::array<SwatchInfo, 6> kColorSchemes = {{
    {"Green", "Green", "#195F48", "#B8DCA4"},
    {"Indigo", "Indigo", "#274E8E", "#9DC2F5"},
    {"Wisteria", "Wisteria", "#5B4899", "#C5B5F5"},
    {"Sakura", "Sakura", "#B8327B", "#FF9DCE"},
    {"Amber", "Amber", "#A14F16", "#EFC07D"},
    {"Ink", "Ink", "#595046", "#D6C9B4"},
}};

bool isSystemDark();
bool isJapaneseUi(const std::string &uiLanguage);
QString effectiveColorScheme(const std::string &scheme, int seed);
Palette buildPalette(const QString &scheme, bool dark);
QString buildWindowStyleSheet(const Palette &p);

// Exact bilingual (Simplified Chinese / Japanese) copy from Windows Finput.
QString trUi(std::string_view key, bool japanese);

} // namespace finput::ui
