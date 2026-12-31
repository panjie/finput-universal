#include "CandidateCard.hpp"
#include "settings.hpp"
#include <QFontMetrics>
#include <QPen>
#include <algorithm>
#include <cmath>
#include <numeric>

namespace finput::ui {
namespace {

constexpr const char kCandidateDigits[] = "1234567890";

bool isHalfwidthAsciiSymbol(QChar c) {
  const ushort u = c.unicode();
  return (u >= 0x21 && u <= 0x2F) || (u >= 0x3A && u <= 0x40) ||
         (u >= 0x5B && u <= 0x60) || (u >= 0x7B && u <= 0x7E) || u == 0x00A5;
}

bool hasFullwidthDigit(const QString &word) {
  for (QChar c : word)
    if (c.unicode() >= 0xFF10 && c.unicode() <= 0xFF19)
      return true;
  return false;
}

bool halfwidthBadgeWord(const QString &word, bool menuHasFullwidthDigits) {
  if (word.isEmpty())
    return false;
  bool allSymbol = true, hasDigit = false, hasLetter = false;
  for (QChar c : word) {
    if (!isHalfwidthAsciiSymbol(c))
      allSymbol = false;
    if (c >= QLatin1Char('0') && c <= QLatin1Char('9'))
      hasDigit = true;
    else if ((c >= QLatin1Char('A') && c <= QLatin1Char('Z')) ||
             (c >= QLatin1Char('a') && c <= QLatin1Char('z')))
      hasLetter = true;
  }
  if (allSymbol)
    return true;
  return menuHasFullwidthDigits && hasDigit && !hasLetter;
}

int caretOffsetForX(const QFontMetrics &fm, const QString &text, int relX) {
  if (text.isEmpty() || relX <= 0)
    return 0;
  int prev = 0;
  for (int i = 1; i <= text.size(); ++i) {
    int cur = fm.horizontalAdvance(text.left(i));
    if (relX < (prev + cur) / 2)
      return i - 1;
    prev = cur;
  }
  return text.size();
}

void parseLayout(const QString &layout, QList<ReadingPart> &parts,
                 StudioState &studio, QString &rebuiltReading) {
  if (layout.isEmpty())
    return;
  bool inStudio = false;
  const QStringList lines = layout.split(QLatin1Char('\n'));
  for (const QString &line : lines) {
    if (line.isEmpty())
      continue;
    if (!inStudio) {
      if (line == QLatin1String("---")) {
        inStudio = true;
        continue;
      }
      int colon = line.indexOf(QLatin1Char(':'));
      if (colon <= 0)
        break;
      QChar kind = line[0];
      int unit = line.mid(1, colon - 1).toInt();
      QString text = line.mid(colon + 1);
      parts.append({kind, unit, text});
      rebuiltReading += text;
    } else if (line.size() >= 2 && line[1] == QLatin1Char(':')) {
      const QChar tag = line[0];
      const QString body = line.mid(2);
      if (tag == QLatin1Char('S')) {
        const QStringList f = body.split(QLatin1Char(':'));
        if (f.size() >= 3) {
          studio.active = true;
          studio.activeClause = f[0].toInt();
          studio.spelling = f[1].toInt() != 0;
          studio.japanese = f[2].startsWith(QLatin1String("ja"));
        }
      } else if (tag == QLatin1Char('P')) {
        const QStringList f = body.split(QLatin1Char(':'));
        if (f.size() >= 2) {
          studio.page = std::max(0, f[0].toInt());
          studio.pageCount = std::max(1, f[1].toInt());
        }
      } else if (tag == QLatin1Char('C')) {
        int c1 = body.indexOf(QLatin1Char(':'));
        int c2 = c1 >= 0 ? body.indexOf(QLatin1Char(':'), c1 + 1) : -1;
        int c3 = c2 >= 0 ? body.indexOf(QLatin1Char(':'), c2 + 1) : -1;
        int c4 = c3 >= 0 ? body.indexOf(QLatin1Char(':'), c3 + 1) : -1;
        if (c4 >= 0) {
          StudioClause cl;
          cl.index = body.left(c1).toInt();
          cl.firstUnit = body.mid(c1 + 1, c2 - c1 - 1).toInt();
          cl.lastUnit = body.mid(c2 + 1, c3 - c2 - 1).toInt();
          const QString flags = body.mid(c3 + 1, c4 - c3 - 1);
          for (QChar fl : flags) {
            if (fl == QLatin1Char('A'))
              cl.active = true;
            else if (fl == QLatin1Char('L'))
              cl.locked = true;
            else if (fl == QLatin1Char('U'))
              cl.uncertain = true;
            else if (fl == QLatin1Char('T'))
              cl.literal = true;
            else if (fl == QLatin1Char('P'))
              cl.punct = true;
          }
          const QString rest = body.mid(c4 + 1);
          int tab = rest.indexOf(QLatin1Char('\t'));
          if (tab >= 0) {
            cl.text = rest.left(tab);
            cl.reading = rest.mid(tab + 1);
          } else {
            cl.text = rest;
          }
          studio.clauses.append(std::move(cl));
        }
      }
    }
  }
}

void buildStudioHeader(const StudioState &studio, bool jaUi, QString &badge,
                       QString &meta) {
  int editableTotal = 0, activeOrdinal = 0;
  for (const auto &cl : studio.clauses) {
    if (!cl.punct) {
      ++editableTotal;
      if (cl.active)
        activeOrdinal = editableTotal;
    }
  }
  if (!activeOrdinal)
    activeOrdinal = 1;
  const int total = std::max(1, editableTotal);
  badge = jaUi ? QStringLiteral("文節編集") : QStringLiteral("精修模式");
  if (studio.spelling) {
    meta = jaUi ? QStringLiteral("%1/%2 · 読み編集中").arg(activeOrdinal).arg(total)
                : QStringLiteral("第 %1/%2 段 · 行内改读音")
                      .arg(activeOrdinal)
                      .arg(total);
  } else {
    meta = jaUi ? QStringLiteral("%1/%2 文節").arg(activeOrdinal).arg(total)
                : QStringLiteral("第 %1/%2 段").arg(activeOrdinal).arg(total);
  }
}

QList<std::pair<QString, QString>> buildStudioKeyHints(const StudioState &studio,
                                                       bool jaUi) {
  if (studio.spelling) {
    return jaUi ? QList<std::pair<QString, QString>>{
                      {QStringLiteral("←/→"), QStringLiteral("移動")},
                      {QStringLiteral("入力/BS"), QStringLiteral("読み修正")},
                      {QStringLiteral("Enter"), QStringLiteral("一括確定")},
                      {QStringLiteral("Esc"), QStringLiteral("終了")}}
                : QList<std::pair<QString, QString>>{
                      {QStringLiteral("←/→"), QStringLiteral("移光标")},
                      {QStringLiteral("输入/退格"), QStringLiteral("改读音")},
                      {QStringLiteral("Enter"), QStringLiteral("整句上屏")},
                      {QStringLiteral("Esc"), QStringLiteral("返回")}};
  }
  if (studio.japanese) {
    return jaUi ? QList<std::pair<QString, QString>>{
                      {QStringLiteral("←/→"), QStringLiteral("文節")},
                      {QStringLiteral("Shift+←/→"), QStringLiteral("境界")},
                      {QStringLiteral("Ctrl+K"), QStringLiteral("仮名")},
                      {QStringLiteral("BS"), QStringLiteral("読み")},
                      {QStringLiteral("Enter"), QStringLiteral("確定")}}
                : QList<std::pair<QString, QString>>{
                      {QStringLiteral("←/→"), QStringLiteral("切段")},
                      {QStringLiteral("Shift+←/→"), QStringLiteral("调边界")},
                      {QStringLiteral("Ctrl+K"), QStringLiteral("假名")},
                      {QStringLiteral("BS"), QStringLiteral("改读音")},
                      {QStringLiteral("Enter"), QStringLiteral("上屏")}};
  }
  return jaUi ? QList<std::pair<QString, QString>>{
                    {QStringLiteral("←/→"), QStringLiteral("文節")},
                    {QStringLiteral("Shift+←/→"), QStringLiteral("境界")},
                    {QStringLiteral("BS/Ctrl+←/→"), QStringLiteral("読み")},
                    {QStringLiteral("↑/↓"), QStringLiteral("候補")},
                    {QStringLiteral("Enter"), QStringLiteral("確定")}}
              : QList<std::pair<QString, QString>>{
                    {QStringLiteral("←/→"), QStringLiteral("切段")},
                    {QStringLiteral("Shift+←/→"), QStringLiteral("调边界")},
                    {QStringLiteral("BS/Ctrl+←/→"), QStringLiteral("改读音")},
                    {QStringLiteral("↑/↓"), QStringLiteral("选词")},
                    {QStringLiteral("Enter"), QStringLiteral("上屏")}};
}

void drawMarkIcon(QPainter &p, uint8_t mark, QPointF center, qreal unit,
                  const QColor &color) {
  if (mark == NoMark || mark == CompletionMark)
    return;
  p.save();
  if (mark == ModelWordMark) {
    QPen pen(color, std::max(1.25, unit * 0.7), Qt::SolidLine, Qt::RoundCap,
             Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    QPointF top(center.x() + unit, center.y() - 2.0 * unit);
    QPointF left(center.x() - unit, center.y());
    QPointF right(center.x() + unit, center.y());
    QPointF bottom(center.x() - unit, center.y() + 2.0 * unit);
    p.drawLine(top, left);
    p.drawLine(left, right);
    p.drawLine(right, bottom);
  } else if (mark == LearnedWordMark) {
    QPen pen(color, std::max(1.25, unit * 0.7), Qt::SolidLine, Qt::RoundCap,
             Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);
    p.drawLine(QPointF(center.x(), center.y() + 2.0 * unit),
               QPointF(center.x(), center.y() - 2.0 * unit));
    p.drawLine(QPointF(center.x() - unit, center.y() - unit),
               QPointF(center.x(), center.y() - 2.0 * unit));
    p.drawLine(QPointF(center.x() + unit, center.y() - unit),
               QPointF(center.x(), center.y() - 2.0 * unit));
  } else {
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawEllipse(center, unit, unit);
  }
  p.restore();
}

void drawCaretLine(QPainter &p, const QFontMetrics &fm, const QString &text,
                   const QRect &rect, int offset, const QColor &color) {
  if (offset < 0 || offset > text.size())
    return;
  int x = rect.left() + fm.horizontalAdvance(text.left(offset));
  x = std::clamp(x, rect.left(), rect.right());
  int top = rect.center().y() - fm.height() / 2 + 1;
  int bottom = top + fm.height() - 2;
  p.save();
  p.setPen(QPen(color, 1.5));
  p.drawLine(x, top, x, bottom);
  p.restore();
}

} // namespace

CandidateCard::CandidateCard(const QStringList &words, const QString &family,
                             int points, bool horizontal, int perLine,
                             int available)
    : CandidateCard(CardOptions{.words = words,
                                .family = family,
                                .points = points,
                                .horizontal = horizontal,
                                .perLine = perLine,
                                .available = available}) {}

CandidateCard::CandidateCard(const CardOptions &opts)
    : font(opts.family, opts.points),
      indexFont(opts.family, std::max(8, opts.points - 2)),
      smallFont(opts.family, std::max(8, qRound(opts.points * 0.78))),
      badgeFont(opts.family, std::max(7, qRound(opts.points * 0.66))),
      reading(opts.reading), words(opts.words), marks(opts.marks),
      grid(opts.grid), pinyinCaret(opts.pinyinCaret),
      japaneseUi(opts.japaneseUi) {
  if (marks.size() < words.size())
    marks.resize(words.size(), NoMark);
  for (const QString &w : words) {
    if (hasFullwidthDigit(w)) {
      menuHasFullwidthDigits = true;
      break;
    }
  }

  QString rebuilt;
  parseLayout(opts.layout, parts, studio, rebuilt);
  if (!rebuilt.isEmpty())
    reading = rebuilt;

  int offset = 0;
  partStarts.reserve(parts.size());
  for (const auto &pt : parts) {
    partStarts.append(offset);
    offset += pt.text.size();
  }
  partRects.resize(parts.size());

  QFont bold = font;
  bold.setWeight(QFont::DemiBold);
  QFontMetrics fm(bold), im(indexFont), sm(smallFont), bm(badgeFont);

  const QString completionText =
      japaneseUi ? QStringLiteral("補完") : QStringLiteral("补全");
  const int badgeGap = 5;
  const int halfBadgeW = std::max(16, bm.horizontalAdvance(QStringLiteral("半")) + 6);
  const int compBadgeW = bm.horizontalAdvance(completionText) + 8;

  auto badgeWidthFor = [&](int i) -> int {
    if (i < marks.size() && marks[i] == CompletionMark)
      return compBadgeW;
    return halfwidthBadgeWord(words[i], menuHasFullwidthDigits) ? halfBadgeW : 0;
  };
  auto markExtraFor = [&](int i) -> int {
    uint8_t m = i < marks.size() ? marks[i] : NoMark;
    return (m != NoMark && m != CompletionMark) ? 10 : 0;
  };
  auto digitWidthFor = [&](int i) -> int {
    return i < 10 ? im.horizontalAdvance(QChar(QLatin1Char(kCandidateDigits[i])))
                  : im.horizontalAdvance(QChar(QLatin1Char('0')));
  };

  const int cellH = fm.height() + 10;
  const int available = std::max(180, opts.available);

  // --- Clause Studio 4-Zone Layout ---
  if (studio.active && !studio.clauses.isEmpty() && !grid) {
    localSelected =
        words.isEmpty() ? 0 : std::clamp(opts.selected, 0, int(words.size()) - 1);
    const int pad = 10;
    const int maxCardW = std::min(available, 640);
    const int minCardW = std::min(maxCardW, 340);
    const int innerMaxW = std::max(220, maxCardW - 2 * pad);
    const int mainH = std::max(22, fm.height() + 4);
    const int rubyH = std::max(16, sm.height() + 3);
    const int chipPadX = 8, chipPadY = 4, chipGapX = 6, chipGapY = 6;
    const int handleW = std::max(16, bm.horizontalAdvance(QStringLiteral("‹")) + 8);
    const int handleGap = 3;
    const int lockCheckW = 13;

    buildStudioHeader(studio, japaneseUi, studioBadgeText, studioMetaText);
    const int headerH = std::max(28, fm.height() + 8);
    const int badgeW = sm.horizontalAdvance(studioBadgeText) + 22;
    const int metaW = sm.horizontalAdvance(studioMetaText);
    int reqWidth = std::max(minCardW, badgeW + metaW + 4 * pad);

    const QString sep = studio.japanese ? QStringLiteral("・") : QStringLiteral("·");
    const int sepW = sm.horizontalAdvance(sep);

    struct MeasuredChip {
      int w = 0, h = 0, textW = 0, rubyW = 0;
      QList<int> partIdx;
      QList<int> unitW;
    };
    QList<MeasuredChip> measured(studio.clauses.size());
    for (int ci = 0; ci < studio.clauses.size(); ++ci) {
      const auto &cl = studio.clauses[ci];
      auto &m = measured[ci];
      m.textW = std::max(14, fm.horizontalAdvance(cl.text));
      if (cl.punct) {
        m.w = m.textW + 4;
        m.h = mainH + chipPadY * 2;
      } else if (cl.active) {
        for (int pi = 0; pi < parts.size(); ++pi) {
          if (parts[pi].kind == QLatin1Char('*')) {
            m.partIdx.append(pi);
            int uw = std::max(8, sm.horizontalAdvance(parts[pi].text));
            m.unitW.append(uw);
            m.rubyW += uw + (m.unitW.size() > 1 ? sepW : 0);
          }
        }
        if (m.partIdx.isEmpty() && !cl.reading.isEmpty())
          m.rubyW = sm.horizontalAdvance(cl.reading);
        int handlesW = 6 + handleW * 2 + handleGap;
        int topRowW = m.rubyW + handlesW;
        m.w = std::min(innerMaxW, std::max(m.textW, topRowW) + chipPadX * 2);
        m.h = rubyH + mainH + chipPadY * 2 + 4;
      } else {
        int extraLeft = cl.locked ? lockCheckW : 0;
        int extraRight = (cl.uncertain && !cl.locked) ? 6 : 0;
        m.w = std::min(innerMaxW, m.textW + chipPadX * 2 + extraLeft + extraRight);
        m.h = mainH + chipPadY * 2;
      }
    }

    struct RibbonRow {
      QList<int> items;
      int w = 0, h = 0;
    };
    QList<RibbonRow> ribbonRows;
    RibbonRow curRow;
    for (int ci = 0; ci < studio.clauses.size(); ++ci) {
      int nextW = curRow.items.isEmpty() ? measured[ci].w
                                         : (curRow.w + chipGapX + measured[ci].w);
      if (!curRow.items.isEmpty() && nextW > innerMaxW) {
        ribbonRows.append(curRow);
        curRow = {};
      }
      curRow.w = curRow.items.isEmpty() ? measured[ci].w
                                        : (curRow.w + chipGapX + measured[ci].w);
      curRow.h = std::max(curRow.h, measured[ci].h);
      curRow.items.append(ci);
    }
    if (!curRow.items.isEmpty())
      ribbonRows.append(curRow);

    int ribbonMaxW = 0;
    for (const auto &rr : ribbonRows)
      ribbonMaxW = std::max(ribbonMaxW, rr.w);
    reqWidth = std::max(reqWidth, std::min(maxCardW, ribbonMaxW + 2 * pad));

    for (int i = 0; i < words.size(); ++i) {
      int bw = badgeWidthFor(i);
      int w = digitWidthFor(i) + markExtraFor(i) + fm.horizontalAdvance(words[i]) +
              (bw > 0 ? bw + badgeGap : 0) + 44;
      reqWidth = std::max(reqWidth, std::min(maxCardW, w + 2 * pad));
    }

    const int width = std::clamp(reqWidth, minCardW, maxCardW);

    // Zone 1: Header
    studioHeaderRect = QRect(0, 0, width, headerH + 8);
    int hTop = 5;
    int hBot = studioHeaderRect.bottom() - 4;
    studioBadgeRect = QRect(pad, hTop, badgeW, hBot - hTop + 1);
    studioMetaRect = QRect(studioBadgeRect.right() + 8, hTop,
                           std::max(0, width - pad - (studioBadgeRect.right() + 8)),
                           hBot - hTop + 1);

    // Zone 2: Ribbon
    int ry = studioHeaderRect.bottom() + 8;
    studioRibbonRect = QRect(0, studioHeaderRect.bottom() + 1, width, 0);
    studioChips.reserve(studio.clauses.size());
    for (const auto &rr : ribbonRows) {
      int rx = pad;
      for (int ci : rr.items) {
        const auto &cl = studio.clauses[ci];
        const auto &m = measured[ci];
        StudioChip chip;
        chip.clauseIndex = cl.index;
        int chipTop = ry + (rr.h - m.h);
        chip.box = QRect(rx, chipTop, m.w, m.h);
        if (cl.punct) {
          chip.textBox = QRect(rx + 2, chipTop + chipPadY, m.w - 2,
                               m.h - chipPadY * 2);
        } else if (cl.active) {
          int rTop = chipTop + chipPadY;
          int hY1 = rTop + 1;
          int hH = std::max(12, rubyH - 2);
          chip.expandBox = QRect(chip.box.right() - chipPadX - handleW + 1, hY1,
                                 handleW, hH);
          chip.shrinkBox = QRect(chip.expandBox.left() - handleGap - handleW, hY1,
                                 handleW, hH);
          int maxReadingRight =
              std::max(rx + chipPadX, chip.shrinkBox.left() - 4);
          int ux = rx + chipPadX;
          chip.readingBox =
              QRect(ux, rTop, std::max(0, std::min(m.rubyW, maxReadingRight - ux)),
                    rubyH);
          chip.partIndices = m.partIdx;
          for (int k = 0; k < m.partIdx.size(); ++k) {
            int pi = m.partIdx[k];
            if (ux < maxReadingRight)
              partRects[pi] = QRect(ux, rTop,
                                    std::min(m.unitW[k], maxReadingRight - ux),
                                    rubyH);
            ux += m.unitW[k] + sepW;
          }
          if (m.partIdx.isEmpty() && !cl.reading.isEmpty() &&
              chip.readingBox.width() > 0) {
            activeLiteralReadingRect = chip.readingBox;
            activeLiteralReadingText = cl.reading;
            for (int pi = 0; pi < parts.size(); ++pi) {
              if (parts[pi].unit == cl.firstUnit) {
                activeLiteralStartOffset = partStarts[pi];
                break;
              }
            }
          }
          chip.textBox = QRect(rx + chipPadX, rTop + rubyH + 2,
                               m.w - chipPadX * 2, mainH);
        } else {
          int extraLeft = cl.locked ? lockCheckW : 0;
          chip.textBox = QRect(rx + chipPadX + extraLeft, chipTop + chipPadY,
                               m.w - chipPadX * 2 - extraLeft, m.h - chipPadY * 2);
        }
        studioChips.append(std::move(chip));
        rx += m.w + chipGapX;
      }
      ry += rr.h + chipGapY;
    }
    studioRibbonRect.setBottom(ry + 2);

    // Zone 3: Candidate Drawer
    totalPages = words.isEmpty() ? 1 : std::max(1, studio.pageCount);
    currentPage = std::clamp(studio.page, 0, totalPages - 1);
    const int drawerH = std::max(cellH, int(words.size()) * cellH);
    const int dotStep = 10;
    dotRows = std::min(totalPages, std::max(1, drawerH / dotStep));
    const int dotGutter =
        totalPages > 1 ? (1 + (totalPages - 1) / dotRows) * dotStep + 6 : 0;

    int cy = studioRibbonRect.bottom() + 6;
    for (int i = 0; i < words.size(); ++i) {
      cells.append(QRect(pad, cy, width - 2 * pad - dotGutter, cellH - 2));
      cy += cellH;
    }
    if (totalPages > 1)
      cy = std::max(cy, studioRibbonRect.bottom() + 6 + dotRows * dotStep);
    cy += 5;

    // Zone 4: Keybar
    studioKeyHints = buildStudioKeyHints(studio, japaneseUi);
    const int keybarH = std::max(24, rubyH + 8);
    studioKeybarRect = QRect(0, cy, width, keybarH);
    size = QSize(width, studioKeybarRect.bottom() + 3);
    return;
  }

  // --- Standard Compact / Expanded Grid Layout ---
  const int count = words.size();
  const int perLine = std::clamp(opts.perLine, 1, 9);
  int cols = 1, rows = 1;
  if (grid) {
    cols = opts.horizontal ? perLine : kGridExtent;
    const int gridRows = opts.horizontal ? kGridExtent : perLine;
    const int gridPageSize = cols * gridRows;
    localSelected = count > 0 ? std::clamp(opts.selected % gridPageSize, 0, count - 1) : 0;
    currentPage = opts.selected / gridPageSize;
    totalPages = count > 0 ? std::max(1, opts.gridPages) : 1;
    rows = std::max(1, (count + cols - 1) / cols);
    dotRows = std::min(totalPages, std::max(1, (gridRows * cellH) / 10));
  } else {
    localSelected = count > 0 ? std::clamp(opts.selected, 0, count - 1) : 0;
    totalPages = 1;
    currentPage = 0;
    dotRows = 1;
    const int effPerLine = std::clamp(perLine, 1, std::max(1, count));
    const int lines = std::max(1, (count + effPerLine - 1) / effPerLine);
    cols = opts.horizontal ? effPerLine : lines;
    rows = opts.horizontal ? lines : effPerLine;
  }

  const int dotStep = 10;
  const int dotGutter =
      totalPages > 1 ? (1 + (totalPages - 1) / dotRows) * dotStep + 6 : 0;

  // Build header hints
  auto addHint = [&](const QString &zh, const QString &ja, int unit = -1) {
    hints.append({japaneseUi ? ja : zh, QRect(), unit});
  };
  if (!parts.isEmpty()) {
    addHint(QStringLiteral("Shift+←/→ 调整分段"),
            QStringLiteral("Shift+←/→ で文節を調整"), 0);
  } else {
    switch (opts.hint) {
    case MenuHint::RawMode:
      addHint(QStringLiteral("非转换 · vv退出"), QStringLiteral("無変換 · vv解除"));
      break;
    case MenuHint::Numeric:
    case MenuHint::CtrlDigitOnly:
      if (count > 1)
        addHint(QStringLiteral("Ctrl+数字选词"), QStringLiteral("Ctrl+数字で選択"));
      break;
    case MenuHint::SegmentAndCtrlDigit:
      if (count > 1) {
        addHint(QStringLiteral("Ctrl+数字选词"), QStringLiteral("Ctrl+数字で選択"));
        hints.append({QStringLiteral("/"), QRect(), -1});
      }
      addHint(QStringLiteral("Tab 分段"), QStringLiteral("Tab で文節分割"), 0);
      break;
    case MenuHint::SegmentOnly:
      addHint(QStringLiteral("Tab 分段"), QStringLiteral("Tab で文節分割"), 0);
      break;
    case MenuHint::None:
      break;
    }
  }

  auto colOf = [&](int i) {
    if (grid || opts.horizontal)
      return i % cols;
    return i / rows;
  };
  auto rowOf = [&](int i) {
    if (grid || opts.horizontal)
      return i / cols;
    return i % rows;
  };

  std::vector<int> widths(cols, grid ? 72 : 52);
  for (int i = 0; i < count; ++i) {
    int bw = badgeWidthFor(i);
    int w = digitWidthFor(i) + markExtraFor(i) + fm.horizontalAdvance(words[i]) +
            (bw > 0 ? bw + badgeGap : 0) + 24;
    widths[colOf(i)] = std::max(widths[colOf(i)], w);
  }

  int budget = available - 20 - dotGutter - 4 * std::max(0, cols - 1);
  auto sorted = widths;
  std::sort(sorted.begin(), sorted.end());
  for (int i = 0; i < cols; ++i) {
    int cap = std::max(1, budget / (cols - i));
    if (sorted[i] > cap) {
      for (auto &w : widths)
        w = std::min(w, cap);
      break;
    }
    budget -= sorted[i];
  }

  int hintGroupW = 0;
  for (int i = 0; i < hints.size(); ++i)
    hintGroupW += sm.horizontalAdvance(hints[i].text) + (i > 0 ? 5 : 0);

  QFontMetrics rfm(font);
  int readingW = rfm.horizontalAdvance(reading);
  if (!parts.isEmpty()) {
    readingW = 0;
    for (int i = 0; i < parts.size(); ++i)
      readingW += rfm.horizontalAdvance(parts[i].text) + (i > 0 ? 4 : 0);
  }
  int headerMinW =
      std::min(available, readingW + (hintGroupW > 0 ? hintGroupW + 18 : 0) + 28);
  int gridW = count > 0
                  ? std::accumulate(widths.begin(), widths.end(),
                                    16 + 4 * cols + dotGutter)
                  : 0;
  int cardW = std::max({std::min(158, available), headerMinW, gridW});
  cardW = std::min(cardW, available);

  int headerH = rfm.height() + 6;
  int top = fm.height() + 14;
  int cardH = count > 0 ? top + rows * cellH + 8 : top + 6;
  if (totalPages > 1)
    cardH = std::max(cardH, top + dotRows * dotStep + 10);
  size = QSize(cardW, cardH);

  // Place hints right-aligned in header
  int hintLeft = cardW - 12;
  for (int i = hints.size() - 1; i >= 0; --i) {
    int hw = sm.horizontalAdvance(hints[i].text);
    hints[i].rect = QRect(hintLeft - hw, 5, hw, headerH);
    hintLeft = hints[i].rect.left() - 5;
  }
  int readingRight = hintGroupW > 0 ? std::max(14, hintLeft - 8) : (cardW - 14);
  readingRect = QRect(14, 5, std::max(0, readingRight - 14), headerH);

  if (!parts.isEmpty()) {
    int px = 14;
    for (int i = 0; i < parts.size(); ++i) {
      int pw = rfm.horizontalAdvance(parts[i].text);
      if (px < readingRight)
        partRects[i] = QRect(px, 5, std::min(pw, readingRight - px), headerH);
      px += pw + 4;
    }
  }

  for (int i = 0; i < count; ++i) {
    int c = colOf(i), r = rowOf(i);
    int x = std::accumulate(widths.begin(), widths.begin() + c, 10 + 4 * c);
    cells.append(QRect(x, top + cellH * r, widths[c], cellH - 2));
  }
}

int CandidateCard::hit(QPoint pos) const {
  for (int i = 0; i < cells.size(); ++i)
    if (cells[i].contains(pos))
      return i;
  return -1;
}

CardHit CandidateCard::hitTarget(QPoint pos) const {
  if (studio.active && !studioChips.isEmpty()) {
    QFontMetrics sm(smallFont);
    for (int ci = 0; ci < studioChips.size(); ++ci) {
      const auto &chip = studioChips[ci];
      if (!chip.shrinkBox.isEmpty() && chip.shrinkBox.contains(pos))
        return {CardHitKind::SegmentHit, StudioAction::Shrink, 2000};
      if (!chip.expandBox.isEmpty() && chip.expandBox.contains(pos))
        return {CardHitKind::SegmentHit, StudioAction::Expand, 2001};
      if (pinyinCaret >= 0) {
        if (!chip.partIndices.isEmpty()) {
          for (int pi : chip.partIndices) {
            if (partRects[pi].contains(pos)) {
              int off = partStarts[pi] +
                        caretOffsetForX(sm, parts[pi].text,
                                        pos.x() - partRects[pi].left());
              return {CardHitKind::MoveCaret, off, -1};
            }
          }
        } else if (!activeLiteralReadingRect.isEmpty() &&
                   activeLiteralReadingRect.contains(pos)) {
          int off = activeLiteralStartOffset +
                    caretOffsetForX(sm, activeLiteralReadingText,
                                    pos.x() - activeLiteralReadingRect.left());
          return {CardHitKind::MoveCaret, off, -1};
        }
      }
      if (chip.box.contains(pos)) {
        const int idx = chip.clauseIndex - 1;
        if (idx >= 0 && idx < studio.clauses.size() &&
            !studio.clauses[idx].punct && !studio.clauses[idx].active)
          return {CardHitKind::SegmentHit,
                  StudioAction::focusClause(chip.clauseIndex), 1000 + ci};
      }
    }
  } else {
    for (int i = 0; i < hints.size(); ++i) {
      if (hints[i].unit >= 0 && hints[i].rect.contains(pos))
        return {CardHitKind::SegmentHit, hints[i].unit, 3000 + i};
    }
    QFontMetrics rfm(font);
    if (!parts.isEmpty()) {
      for (int i = 0; i < parts.size(); ++i) {
        if (parts[i].unit >= 0 && partRects[i].contains(pos)) {
          if (pinyinCaret >= 0 && pos.y() < partRects[i].bottom() - 3) {
            int off = partStarts[i] +
                      caretOffsetForX(rfm, parts[i].text,
                                      pos.x() - partRects[i].left());
            return {CardHitKind::MoveCaret, off, -1};
          }
          return {CardHitKind::SegmentHit, parts[i].unit, -1};
        }
      }
    } else if (pinyinCaret >= 0 && !reading.isEmpty() &&
               readingRect.contains(pos)) {
      int textW = rfm.horizontalAdvance(reading);
      if (pos.x() <= readingRect.left() + textW + 4) {
        int off = caretOffsetForX(rfm, reading, pos.x() - readingRect.left());
        return {CardHitKind::MoveCaret, off, -1};
      }
    }
  }

  for (int i = 0; i < cells.size(); ++i)
    if (cells[i].contains(pos))
      return {CardHitKind::Candidate, i, i};
  return {};
}

QList<CardRegion> CandidateCard::nativeTargets(int maxCount) const {
  QList<CardRegion> priority;
  QList<CardRegion> caretBoxes;
  QList<CardRegion> secondary;

  auto appendCaretCharBoxes = [&](const QFontMetrics &fm, const QString &text,
                                  const QRect &rect, int baseOffset) {
    if (text.isEmpty() || rect.isEmpty())
      return;
    int prevX = 0;
    for (int i = 0; i < text.size(); ++i) {
      int nextX = fm.horizontalAdvance(text.left(i + 1));
      int midX = (prevX + nextX) / 2;
      int left = rect.left() + prevX;
      int right = std::min(rect.right() + 1, rect.left() + nextX);
      if (right <= left) {
        prevX = nextX;
        continue;
      }
      int mid = std::clamp(rect.left() + midX, left + 1, right);
      if (mid > left)
        caretBoxes.append({QRect(left, rect.top(), mid - left, rect.height()),
                           CardHitKind::MoveCaret, baseOffset + i});
      if (right > mid)
        caretBoxes.append({QRect(mid, rect.top(), right - mid, rect.height()),
                           CardHitKind::MoveCaret, baseOffset + i + 1});
      prevX = nextX;
    }
  };

  if (studio.active && !studioChips.isEmpty()) {
    QFontMetrics sm(smallFont);
    for (const auto &chip : studioChips) {
      if (!chip.shrinkBox.isEmpty())
        priority.append(
            {chip.shrinkBox, CardHitKind::SegmentHit, StudioAction::Shrink});
      if (!chip.expandBox.isEmpty())
        priority.append(
            {chip.expandBox, CardHitKind::SegmentHit, StudioAction::Expand});
      if (pinyinCaret >= 0) {
        if (!chip.partIndices.isEmpty()) {
          for (int pi : chip.partIndices)
            appendCaretCharBoxes(sm, parts[pi].text, partRects[pi],
                                 partStarts[pi]);
        } else if (!activeLiteralReadingRect.isEmpty()) {
          appendCaretCharBoxes(sm, activeLiteralReadingText,
                               activeLiteralReadingRect,
                               activeLiteralStartOffset);
        }
      }
      int idx = chip.clauseIndex - 1;
      if (idx >= 0 && idx < studio.clauses.size() &&
          !studio.clauses[idx].punct && !studio.clauses[idx].active)
        secondary.append({chip.box, CardHitKind::SegmentHit,
                          StudioAction::focusClause(chip.clauseIndex)});
    }
  } else {
    for (const auto &h : hints)
      if (h.unit >= 0 && !h.rect.isEmpty())
        priority.append({h.rect, CardHitKind::SegmentHit, h.unit});
    if (pinyinCaret >= 0) {
      QFontMetrics rfm(font);
      if (!parts.isEmpty()) {
        for (int i = 0; i < parts.size(); ++i)
          if (parts[i].unit >= 0 && !partRects[i].isEmpty())
            appendCaretCharBoxes(rfm, parts[i].text, partRects[i],
                                 partStarts[i]);
      } else if (!reading.isEmpty() && !readingRect.isEmpty()) {
        appendCaretCharBoxes(rfm, reading, readingRect, 0);
      }
    }
  }

  for (int i = 0; i < cells.size(); ++i)
    secondary.append({cells[i], CardHitKind::Candidate, i});

  QList<CardRegion> out;
  const int reserved = priority.size() + secondary.size();
  const bool includeCaret = reserved + caretBoxes.size() <= maxCount;
  for (const auto &r : priority)
    if (out.size() < maxCount)
      out.append(r);
  if (includeCaret) {
    for (const auto &r : caretBoxes)
      if (out.size() < maxCount)
        out.append(r);
  }
  for (const auto &r : secondary)
    if (out.size() < maxCount)
      out.append(r);
  return out;
}

void CandidateCard::paint(QPainter &p, const Palette &pal,
                          const QString &overrideReading,
                          const QStringList &overrideWords, int selected,
                          int hovered, SeasonalEffect effect,
                          double effectTime, ThemeRuntime *runtime,
                          QMargins outer) const {
  CandidateCard copy = *this;
  copy.reading = overrideReading;
  copy.words = overrideWords;
  copy.localSelected = selected;
  copy.paint(p, pal, hovered, effect, effectTime, runtime, outer);
}

void CandidateCard::paint(QPainter &p, const Palette &pal, int hoverId,
                          SeasonalEffect effect, double effectTime,
                          ThemeRuntime *runtime, QMargins outer) const {
  p.save();
  p.setRenderHint(QPainter::Antialiasing);
  const ThemeChrome chrome = runtime ? runtime->chrome() : ThemeChrome{};
  const qreal radius = chrome.cornerRadius;
  const qreal borderW = chrome.borderThickness;
  const QSizeF fullSize(totalSize(outer));
  const QRectF cardRect(QPointF(outer.left(), outer.top()), size);

  // External drop/glow shadow outside cardRect (matches Windows popup.hpp).
  if (runtime && !outer.isNull()) {
    const std::string &shadow = pal.dark ? chrome.darkShadow : chrome.lightShadow;
    if (!shadow.empty()) {
      const bool glow = (shadow == "glow");
      QColor tint = pal.accent;
      tint.setAlphaF(glow ? 0.09 : 0.85);
      p.setPen(Qt::NoPen);
      p.setBrush(tint);
      for (int ring = glow ? 4 : 1; ring > 0; --ring) {
        const qreal expand = glow ? ring * 1.5 : 0.0;
        const qreal shift = glow ? 0.0 : 4.0;
        QRectF r = cardRect.translated(shift, shift)
                       .adjusted(-expand, -expand, expand, expand);
        p.drawRoundedRect(r, radius + expand, radius + expand);
      }
    }
  }

  if (borderW > 0.0) {
    p.setPen(QPen(pal.candidateEdge, borderW));
  } else {
    p.setPen(Qt::NoPen);
  }
  p.setBrush(pal.card);
  const qreal inset = borderW * 0.5;
  p.drawRoundedRect(cardRect.adjusted(inset, inset, -inset, -inset), radius,
                    radius);

  if (runtime) {
    runtime->renderSurface(p, cardRect, radius, pal.dark, effectTime);
    const QRectF localCard(0.0, 0.0, cardRect.width(), cardRect.height());
    runtime->renderOverlay(p, cardRect, localCard, radius, "background",
                           pal.dark, japaneseUi, effectTime, true);
    runtime->renderOverlay(p, cardRect, localCard, radius, "foreground",
                           pal.dark, japaneseUi, effectTime, true);
    const qreal oh = runtime->overhangHeight();
    if (oh > 0.0 && runtime->hasLuaOverlay("overhang")) {
      const QRectF ohRect(cardRect.left(), cardRect.top() - oh,
                          cardRect.width(), oh);
      runtime->renderOverlay(p, ohRect, QRectF(0.0, 0.0, cardRect.width(), oh),
                             radius, "overhang", pal.dark, japaneseUi,
                             effectTime, false);
    }
    if (runtime->hasLuaOverlay("ambient")) {
      const QRectF fullRect(0.0, 0.0, fullSize.width(), fullSize.height());
      runtime->renderOverlay(p, fullRect, cardRect, radius, "ambient", pal.dark,
                             japaneseUi, effectTime, false);
    }
  } else if (effect != SeasonalEffect::None) {
    paintSeasonalEffect(p, cardRect, radius, effect, pal.dark, effectTime);
  }

  // Shift into card-local coordinates for all text, cells, chips, and indicators.
  p.translate(cardRect.topLeft());

  const auto align = Qt::AlignLeft | Qt::AlignVCenter | Qt::TextSingleLine;
  QFontMetrics rfm(font), im(indexFont), sm(smallFont), bm(badgeFont);

  auto drawHairline = [&](int y) {
    QColor lc = pal.line;
    lc.setAlphaF(pal.dark ? 0.55 : 0.70);
    p.setPen(QPen(lc, 1));
    p.drawLine(1, y, size.width() - 1, y);
  };

  const bool studioActive = studio.active && !studioChips.isEmpty() && !grid;
  if (studioActive) {
    const QColor warnCol = pal.dark ? QColor(242, 191, 107) : QColor(199, 117, 23);
    const QColor lockCol = pal.dark ? QColor(148, 224, 173) : QColor(31, 122, 77);

    // Zone 1: Header
    if (!studioBadgeRect.isEmpty()) {
      p.setPen(Qt::NoPen);
      p.setBrush(pal.tint);
      p.drawRoundedRect(studioBadgeRect, studioBadgeRect.height() / 2.0,
                        studioBadgeRect.height() / 2.0);
      p.setBrush(pal.accent);
      p.drawEllipse(QPointF(studioBadgeRect.left() + 8.5,
                            studioBadgeRect.center().y() + 0.5),
                    2.5, 2.5);
      p.setFont(smallFont);
      p.setPen(pal.ink);
      p.drawText(studioBadgeRect.adjusted(15, 0, -4, 0), align, studioBadgeText);
    }
    if (!studioMetaRect.isEmpty()) {
      p.setFont(smallFont);
      p.setPen(pal.soft);
      p.drawText(studioMetaRect, align,
                 sm.elidedText(studioMetaText, Qt::ElideRight,
                               studioMetaRect.width()));
    }
    drawHairline(studioHeaderRect.bottom());

    // Zone 2: Clause Ribbon
    const QString sep = studio.japanese ? QStringLiteral("・") : QStringLiteral("·");
    const int sepW = sm.horizontalAdvance(sep);
    for (int ci = 0; ci < studioChips.size(); ++ci) {
      const auto &chip = studioChips[ci];
      const int idx = chip.clauseIndex - 1;
      if (idx < 0 || idx >= studio.clauses.size())
        continue;
      const auto &cl = studio.clauses[idx];
      if (cl.punct) {
        p.setFont(font);
        p.setPen(pal.soft);
        p.drawText(chip.textBox, align, cl.text);
        continue;
      }
      if (cl.active) {
        p.setBrush(pal.tint);
        p.setPen(QPen(pal.accent, 1.4));
        p.drawRoundedRect(QRectF(chip.box).adjusted(.5, .5, -.5, -.5), 7, 7);
        p.setPen(Qt::NoPen);
        p.setBrush(pal.accent);
        p.drawRoundedRect(QRectF(chip.box.left() + 7, chip.box.bottom() - 2,
                                 std::max(4, chip.box.width() - 14), 2.5),
                          1.25, 1.25);

        if (studio.spelling && !chip.readingBox.isEmpty()) {
          QColor bg = pal.card;
          bg.setAlphaF(pal.dark ? 0.55 : 0.78);
          p.setBrush(bg);
          p.drawRoundedRect(chip.readingBox.adjusted(-3, 0, 3, 0), 3, 3);
        }

        p.setFont(smallFont);
        if (!chip.partIndices.isEmpty()) {
          for (int k = 0; k < chip.partIndices.size(); ++k) {
            int pi = chip.partIndices[k];
            const QRect pr = partRects[pi];
            p.setPen(studio.spelling ? pal.ink : pal.accent);
            p.drawText(pr, align, parts[pi].text);
            if (pinyinCaret >= 0) {
              int pStart = partStarts[pi];
              int pEnd = pStart + parts[pi].text.size();
              if ((k == 0 && pinyinCaret == pStart) ||
                  (pinyinCaret > pStart && pinyinCaret <= pEnd))
                drawCaretLine(p, sm, parts[pi].text, pr, pinyinCaret - pStart,
                              pal.accent);
            }
            if (k + 1 < chip.partIndices.size() && sepW > 0) {
              p.setPen(pal.soft);
              p.drawText(QRect(pr.right() + 1, pr.top(), sepW, pr.height()),
                         align, sep);
            }
          }
        } else if (!activeLiteralReadingRect.isEmpty()) {
          p.setPen(studio.spelling ? pal.ink : pal.accent);
          p.drawText(activeLiteralReadingRect, align, activeLiteralReadingText);
          int litEnd = activeLiteralStartOffset + activeLiteralReadingText.size();
          if (pinyinCaret >= activeLiteralStartOffset && pinyinCaret <= litEnd)
            drawCaretLine(p, sm, activeLiteralReadingText,
                          activeLiteralReadingRect,
                          pinyinCaret - activeLiteralStartOffset, pal.accent);
        }

        auto drawHandle = [&](const QRect &hr, const QString &sym, bool hovered) {
          if (hr.isEmpty())
            return;
          QColor bg = hovered ? pal.accent : pal.soft;
          bg.setAlphaF(hovered ? 0.25 : (pal.dark ? 0.22 : 0.14));
          p.setPen(Qt::NoPen);
          p.setBrush(bg);
          p.drawRoundedRect(hr, 3, 3);
          p.setFont(badgeFont);
          p.setPen(hovered ? pal.accent : pal.soft);
          p.drawText(hr, Qt::AlignCenter, sym);
        };
        drawHandle(chip.shrinkBox, QStringLiteral("‹"), hoverId == 2000);
        drawHandle(chip.expandBox, QStringLiteral("›"), hoverId == 2001);

        p.setFont(font);
        p.setPen(pal.ink);
        p.drawText(chip.textBox, align,
                   rfm.elidedText(cl.text, Qt::ElideRight, chip.textBox.width()));
      } else {
        const bool chipHover = hoverId == 1000 + ci;
        QColor fill = cl.locked ? lockCol : pal.soft;
        fill.setAlphaF(chipHover ? (pal.dark ? 0.24 : 0.16)
                                 : (cl.locked ? (pal.dark ? 0.18 : 0.12)
                                              : (pal.dark ? 0.12 : 0.06)));
        QColor stroke = cl.locked ? lockCol : pal.line;
        stroke.setAlphaF(cl.locked ? (pal.dark ? 0.45 : 0.35)
                                   : (pal.dark ? 0.50 : 0.65));
        p.setBrush(fill);
        p.setPen(QPen(stroke, 1));
        p.drawRoundedRect(QRectF(chip.box).adjusted(.5, .5, -.5, -.5), 7, 7);
        if (cl.locked) {
          QPointF c(chip.box.left() + 6.0, chip.box.center().y() + 0.5);
          p.setPen(QPen(lockCol, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
          p.drawLine(c, QPointF(c.x() + 2.3, c.y() + 2.3));
          p.drawLine(QPointF(c.x() + 2.3, c.y() + 2.3),
                     QPointF(c.x() + 6.5, c.y() - 3.2));
        }
        p.setFont(font);
        p.setPen(cl.literal ? pal.soft : pal.ink);
        p.drawText(chip.textBox, align,
                   rfm.elidedText(cl.text, Qt::ElideRight, chip.textBox.width()));
        if (cl.uncertain && !cl.locked) {
          p.setPen(Qt::NoPen);
          p.setBrush(warnCol);
          qreal yLine = chip.box.bottom() - 2.0;
          for (qreal ux = chip.textBox.left(); ux + 1.5 < chip.textBox.right();
               ux += 4.5)
            p.drawEllipse(QPointF(ux + 1.0, yLine), 1.0, 1.0);
          p.drawEllipse(QPointF(chip.box.right() - 4.5, chip.box.top() + 4.5),
                        2.1, 2.1);
        }
      }
    }
    drawHairline(studioRibbonRect.bottom());
  } else {
    // Standard Compact / Grid Header
    p.setFont(font);
    if (!parts.isEmpty()) {
      for (int i = 0; i < parts.size(); ++i) {
        const QRect pr = partRects[i];
        if (pr.isEmpty())
          continue;
        p.setPen(parts[i].kind == QLatin1Char('-') ? pal.soft : pal.ink);
        p.drawText(pr, align, parts[i].text);
        if (pinyinCaret >= 0 && pinyinCaret < reading.size()) {
          int pStart = partStarts[i];
          int pEnd = pStart + parts[i].text.size();
          if ((i == 0 && pinyinCaret == 0) ||
              (pinyinCaret > pStart && pinyinCaret <= pEnd))
            drawCaretLine(p, rfm, parts[i].text, pr, pinyinCaret - pStart,
                          pal.soft);
        }
        if (parts[i].kind == QLatin1Char('*')) {
          p.setPen(Qt::NoPen);
          p.setBrush(pal.accent);
          p.drawRoundedRect(QRectF(pr.left(), pr.bottom() - 1.5, pr.width(), 2.0),
                            1.0, 1.0);
        }
      }
    } else if (!readingRect.isEmpty()) {
      QRect rBox = readingRect;
      if (!chrome.prompt.empty()) {
        QString pr = QString::fromStdString(chrome.prompt) + QLatin1Char(' ');
        int pw = rfm.horizontalAdvance(pr);
        p.setPen(pal.mark);
        p.drawText(rBox, align, pr);
        rBox.setLeft(std::min(rBox.right(), rBox.left() + pw));
      }
      p.setPen(chrome.prompt.empty() ? pal.soft : pal.ink);
      QString shown = rfm.elidedText(reading, Qt::ElideMiddle, rBox.width());
      p.drawText(rBox, align, shown);
      if (pinyinCaret >= 0 && pinyinCaret < reading.size() && shown == reading)
        drawCaretLine(p, rfm, reading, rBox, pinyinCaret, pal.soft);
    }

    p.setFont(smallFont);
    for (int i = 0; i < hints.size(); ++i) {
      if (hints[i].rect.isEmpty())
        continue;
      bool hovered = hints[i].unit >= 0 && hoverId == 3000 + i;
      p.setPen(hovered ? pal.accent : pal.soft);
      p.drawText(hints[i].rect, align, hints[i].text);
    }
  }

  // Page indicator dots (Grid or Studio multi-page)
  if (totalPages > 1) {
    const int dotStep = 10;
    const int dotCols = 1 + (totalPages - 1) / dotRows;
    const qreal left = size.width() - 10.0 - (dotCols - 1) * dotStep;
    const qreal middle =
        studioActive
            ? (studioRibbonRect.bottom() + studioKeybarRect.top()) * 0.5
            : (readingRect.bottom() + size.height() - 8.0) * 0.5;
    p.setPen(Qt::NoPen);
    for (int i = 0; i < totalPages; ++i) {
      qreal x = left + (i / dotRows) * dotStep;
      qreal y = middle + (i % dotRows - (dotRows - 1) * 0.5) * dotStep;
      bool active = i == currentPage;
      QColor c = active ? pal.ink : pal.soft;
      c.setAlphaF(active ? 1.0 : 0.45);
      p.setBrush(c);
      qreal r = active ? 3.1 : 2.1;
      p.drawEllipse(QPointF(x, y), r, r);
    }
  }

  // Candidate cells
  const QString completionText =
      japaneseUi ? QStringLiteral("補完") : QStringLiteral("补全");
  const int badgeGap = 5;
  const int halfBadgeW = std::max(16, bm.horizontalAdvance(QStringLiteral("半")) + 6);
  const int compBadgeW = bm.horizontalAdvance(completionText) + 8;
  const int badgeH = std::max(14, bm.height() + 2);

  for (int i = 0; i < cells.size() && i < words.size(); ++i) {
    const QRect cell = cells[i];
    const bool active = i == localSelected;
    const bool invert = active && chrome.accentSelection;
    const QColor itemInk = invert ? pal.onAccent : (active ? pal.accent : pal.ink);
    const QColor itemSoft = invert ? pal.onAccent : (active ? pal.accent : pal.soft);
    const QColor itemMark = invert ? pal.onAccent : (active ? pal.accent : pal.mark);
    if (active || i == hoverId) {
      p.setPen(Qt::NoPen);
      p.setBrush(active ? (invert ? pal.accent : pal.tint) : pal.pillHover);
      p.drawRoundedRect(cell, 7, 7);
      if (active && studioActive) {
        p.setBrush(invert ? pal.onAccent : pal.accent);
        p.drawRoundedRect(QRectF(cell.left() + 2.0, cell.top() + 5.0, 3.0,
                                 std::max(4.0, cell.height() - 10.0)),
                          1.5, 1.5);
      }
    }

    int leftPad = 8 + (studioActive ? 3 : 0);
    int digitW = im.horizontalAdvance(QChar(QLatin1Char('0')));
    if (i < 10) {
      QString label(QLatin1Char(kCandidateDigits[i]));
      digitW = im.horizontalAdvance(label);
      p.setFont(indexFont);
      p.setPen(itemSoft);
      p.drawText(cell.adjusted(leftPad, 0, 0, 0), align, label);
    }
    int textLeft = cell.left() + leftPad + digitW + 6;
    uint8_t mark = i < marks.size() ? marks[i] : NoMark;
    if (mark != NoMark && mark != CompletionMark) {
      drawMarkIcon(p, mark, QPointF(textLeft + 3.0, cell.center().y() + 0.5),
                   2.2, itemMark);
      textLeft += 10;
    }

    const bool isComp = mark == CompletionMark;
    const int badgeW =
        isComp ? compBadgeW
               : (halfwidthBadgeWord(words[i], menuHasFullwidthDigits) ? halfBadgeW
                                                                       : 0);
    QFont f = font;
    if (active)
      f.setWeight(QFont::DemiBold);
    QFontMetrics wfm(f);

    QRect textRect(textLeft, cell.top(),
                   std::max(0, cell.right() - 6 - textLeft), cell.height());
    if (badgeW > 0 && textRect.width() > badgeW + badgeGap) {
      int wordW = wfm.horizontalAdvance(words[i]);
      int maxTextW = textRect.width() - badgeW - badgeGap;
      int usedW = std::min(wordW, maxTextW);
      QRect badgeRect(textLeft + usedW + badgeGap,
                      cell.center().y() - badgeH / 2 + 1, badgeW, badgeH);
      textRect.setWidth(usedW);

      QColor bg = itemSoft;
      bg.setAlphaF(pal.dark ? 0.22 : 0.14);
      QColor edge = itemSoft;
      edge.setAlphaF(pal.dark ? 0.42 : 0.30);
      p.setBrush(bg);
      p.setPen(QPen(edge, 1));
      p.drawRoundedRect(QRectF(badgeRect).adjusted(.5, .5, -.5, -.5), 3.5, 3.5);
      p.setFont(badgeFont);
      p.setPen(itemSoft);
      p.drawText(badgeRect, Qt::AlignCenter,
                 isComp ? completionText : QStringLiteral("半"));
    }

    p.setFont(f);
    p.setPen(itemInk);
    p.drawText(textRect, align,
               wfm.elidedText(words[i], Qt::ElideRight, textRect.width()));
  }

  // Zone 4: Studio Micro Keybar
  if (studioActive && !studioKeybarRect.isEmpty()) {
    drawHairline(studioKeybarRect.top());
    int kx = studioKeybarRect.left() + 10;
    const int kMax = studioKeybarRect.right() - 10;
    const int kyTop = studioKeybarRect.top() + 4;
    const int kyH = std::max(14, studioKeybarRect.height() - 8);
    for (const auto &[kcap, klabel] : studioKeyHints) {
      int capW = bm.horizontalAdvance(kcap) + 8;
      int lblW = sm.horizontalAdvance(klabel);
      int itemW = capW + 4 + lblW;
      if (kx + itemW > kMax)
        break;
      QColor kbg = pal.soft;
      kbg.setAlphaF(pal.dark ? 0.20 : 0.12);
      p.setPen(Qt::NoPen);
      p.setBrush(kbg);
      p.drawRoundedRect(QRect(kx, kyTop, capW, kyH), 3.5, 3.5);
      p.setFont(badgeFont);
      p.setPen(pal.ink);
      p.drawText(QRect(kx, kyTop, capW, kyH), Qt::AlignCenter, kcap);
      p.setFont(smallFont);
      p.setPen(pal.soft);
      p.drawText(QRect(kx + capW + 4, studioKeybarRect.top(), lblW + 2,
                       studioKeybarRect.height()),
                 align, klabel);
      kx += itemW + 10;
    }
  }

  p.restore();
}

QPoint popupPosition(QRect screen, QRect caret, QSize popup) {
  return popupPosition(screen, caret, popup, QMargins{});
}

QPoint popupPosition(QRect screen, QRect caret, QSize cardSize,
                     QMargins outer) {
  const QSize total(cardSize.width() + outer.left() + outer.right(),
                    cardSize.height() + outer.top() + outer.bottom());
  const int cardLeft = std::clamp(
      caret.left(), screen.left() + outer.left(),
      std::max(screen.left() + outer.left(),
               screen.right() + 1 - outer.right() - cardSize.width()));
  const int winLeft = std::clamp(
      cardLeft - outer.left(), screen.left(),
      std::max(screen.left(), screen.right() + 1 - total.width()));

  // Place below caret leaving room for top overhang artwork so it never covers
  // the typed line; flip above caret when near the bottom of the screen.
  int cardTop = caret.bottom() + 5 + outer.top();
  if (cardTop + cardSize.height() + outer.bottom() > screen.bottom() + 1)
    cardTop = caret.top() - 4 - cardSize.height();
  const int winTop = std::clamp(
      cardTop - outer.top(), screen.top(),
      std::max(screen.top(), screen.bottom() + 1 - total.height()));
  return {winLeft, winTop};
}

} // namespace finput::ui
