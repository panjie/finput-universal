#pragma once
#include "SeasonalEffect.hpp"
#include "Theme.hpp"
#include "ThemePlugin.hpp"
#include "engine.hpp"
#include <QFont>
#include <QList>
#include <QMargins>
#include <QPainter>
#include <QRect>
#include <QStringList>
#include <cstdint>
#include <utility>

namespace finput::ui {

enum class CardHitKind { None, Candidate, SegmentHit, MoveCaret };

struct CardHit {
  CardHitKind kind = CardHitKind::None;
  int index = 0;
  int hoverId = -1;
};

struct CardRegion {
  QRect rect;
  CardHitKind kind = CardHitKind::None;
  int index = 0;
};

struct ReadingPart {
  QChar kind; // '=', '-', '*', '?'
  int unit = -1;
  QString text;
};

struct StudioClause {
  int index = 0; // 1-based
  int firstUnit = 0;
  int lastUnit = 0;
  bool active = false;
  bool locked = false;
  bool uncertain = false;
  bool literal = false;
  bool punct = false;
  QString text;
  QString reading;
};

struct StudioState {
  bool active = false;
  bool spelling = false;
  bool japanese = false;
  int activeClause = 0;
  int page = 0;
  int pageCount = 1;
  QList<StudioClause> clauses;
};

struct CardOptions {
  QString reading;
  QStringList words;
  QList<uint8_t> marks;
  QString layout;
  QString family = QStringLiteral("Noto Sans CJK SC Light");
  int points = 12;
  bool horizontal = true;
  int perLine = 7;
  int available = 1200;
  int selected = 0;
  bool grid = false;
  int gridPages = 1;
  int pinyinCaret = -1;
  MenuHint hint = MenuHint::None;
  bool japaneseUi = false;
};

// Logical coordinates, shared by the settings preview and the live hit test.
struct CandidateCard {
  struct HintItem {
    QString text;
    QRect rect;
    int unit = -1; // >= 0 means clickable SegmentHit
  };
  struct StudioChip {
    int clauseIndex = 0;
    QRect box, textBox, readingBox, shrinkBox, expandBox;
    QList<int> partIndices;
  };

  QFont font, indexFont, smallFont, badgeFont;
  QSize size;
  QList<QRect> cells;

  // Rich state computed at construction for painting & hit-testing.
  QString reading;
  QStringList words;
  QList<uint8_t> marks;
  int localSelected = 0;
  bool grid = false;
  int totalPages = 1;
  int currentPage = 0;
  int dotRows = 1;
  int pinyinCaret = -1;
  bool japaneseUi = false;
  bool menuHasFullwidthDigits = false;

  QRect readingRect;
  QList<ReadingPart> parts;
  QList<QRect> partRects;
  QList<int> partStarts;
  QList<HintItem> hints;

  StudioState studio;
  QRect studioHeaderRect, studioRibbonRect, studioKeybarRect;
  QRect studioBadgeRect, studioMetaRect;
  QString studioBadgeText, studioMetaText;
  QList<StudioChip> studioChips;
  QList<std::pair<QString, QString>> studioKeyHints;
  QRect activeLiteralReadingRect;
  QString activeLiteralReadingText;
  int activeLiteralStartOffset = 0;

  CandidateCard(const QStringList &words, const QString &family, int points,
                bool horizontal, int perLine, int available);
  explicit CandidateCard(const CardOptions &opts);

  QSize totalSize(const QMargins &outer) const {
    return {size.width() + outer.left() + outer.right(),
            size.height() + outer.top() + outer.bottom()};
  }

  void paint(QPainter &p, const Palette &pal, const QString &reading,
             const QStringList &words, int selected, int hovered = -1,
             SeasonalEffect effect = SeasonalEffect::None,
             double effectTime = 0.0, ThemeRuntime *runtime = nullptr,
             QMargins outer = {}) const;
  void paint(QPainter &p, const Palette &pal, int hoverId = -1,
             SeasonalEffect effect = SeasonalEffect::None,
             double effectTime = 0.0, ThemeRuntime *runtime = nullptr,
             QMargins outer = {}) const;

  int hit(QPoint pos) const;
  CardHit hitTarget(QPoint pos) const;
  QList<CardRegion> nativeTargets(int maxCount) const;
};

QPoint popupPosition(QRect screen, QRect caret, QSize popup);
QPoint popupPosition(QRect screen, QRect caret, QSize cardSize, QMargins outer);

} // namespace finput::ui
