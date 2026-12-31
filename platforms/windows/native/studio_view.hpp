#pragma once
#include "common.hpp"
#include <algorithm>
#include <cmath>
#include <d2d1.h>
#include <dwrite.h>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

struct StudioChipLayout {
  int clauseIndex = 0; // 1-based
  RECT box{};
  RECT textBox{};
  RECT readingBox{};
  RECT shrinkBox{};
  RECT expandBox{};
  std::vector<size_t> partIndices; // indices into CandidateWindow::parts for active * units
};

struct StudioLayout {
  std::vector<StudioChipLayout> chips;
  RECT headerRect{}, ribbonRect{}, keybarRect{};
  RECT badgeRect{}, metaRect{};
  std::wstring badgeText, metaText;
  std::vector<std::pair<std::wstring, std::wstring>> keyHints;
  std::shared_ptr<IDWriteTextLayout> activeLiteralReadingLayout;
  RECT activeLiteralReadingBox{};
  int activeLiteralStartOffset = 0;

  void clear() {
    chips.clear();
    headerRect = ribbonRect = keybarRect = {};
    badgeRect = metaRect = {};
    badgeText.clear();
    metaText.clear();
    keyHints.clear();
    activeLiteralReadingLayout.reset();
    activeLiteralReadingBox = {};
    activeLiteralStartOffset = 0;
  }

  void offset(int dx, int dy) {
    if (!dx && !dy) return;
    OffsetRect(&headerRect, dx, dy);
    OffsetRect(&ribbonRect, dx, dy);
    OffsetRect(&keybarRect, dx, dy);
    OffsetRect(&badgeRect, dx, dy);
    OffsetRect(&metaRect, dx, dy);
    if (activeLiteralReadingBox.right > activeLiteralReadingBox.left)
      OffsetRect(&activeLiteralReadingBox, dx, dy);
    for (auto &chip : chips) {
      OffsetRect(&chip.box, dx, dy);
      OffsetRect(&chip.textBox, dx, dy);
      OffsetRect(&chip.readingBox, dx, dy);
      OffsetRect(&chip.shrinkBox, dx, dy);
      OffsetRect(&chip.expandBox, dx, dy);
    }
  }
};

namespace StudioView {

inline void buildHeaderText(const StudioState &studio, bool jaUi,
                            std::wstring &badgeOut, std::wstring &metaOut) {
  int editableTotal = 0, activeOrdinal = 0;
  for (const auto &cl : studio.clauses) {
    if (!cl.punct) {
      ++editableTotal;
      if (cl.active) activeOrdinal = editableTotal;
    }
  }
  if (!activeOrdinal) activeOrdinal = 1;
  const int total = std::max(1, editableTotal);
  badgeOut = jaUi ? L"文節編集" : L"精修模式";
  if (studio.spelling) {
    metaOut = jaUi
        ? (std::to_wstring(activeOrdinal) + L"/" + std::to_wstring(total) + L" · 読み編集中")
        : (L"第 " + std::to_wstring(activeOrdinal) + L"/" + std::to_wstring(total) + L" 段 · 行内改读音");
  } else {
    metaOut = jaUi
        ? (std::to_wstring(activeOrdinal) + L"/" + std::to_wstring(total) + L" 文節")
        : (L"第 " + std::to_wstring(activeOrdinal) + L"/" + std::to_wstring(total) + L" 段");
  }
}

inline std::vector<std::pair<std::wstring, std::wstring>> buildKeyHints(
    const StudioState &studio, bool jaUi) {
  if (studio.spelling) {
    return jaUi
        ? std::vector<std::pair<std::wstring, std::wstring>>{
            {L"←/→", L"移動"}, {L"入力/BS", L"読み修正"}, {L"Enter", L"一括確定"}, {L"Esc", L"終了"}}
        : std::vector<std::pair<std::wstring, std::wstring>>{
            {L"←/→", L"移光标"}, {L"输入/退格", L"改读音"}, {L"Enter", L"整句上屏"}, {L"Esc", L"返回"}};
  }
  if (studio.japanese) {
    return jaUi
        ? std::vector<std::pair<std::wstring, std::wstring>>{
            {L"←/→", L"文節"}, {L"Shift+←/→", L"境界"}, {L"Ctrl+K", L"仮名"},
            {L"BS", L"読み"}, {L"Enter", L"確定"}}
        : std::vector<std::pair<std::wstring, std::wstring>>{
            {L"←/→", L"切段"}, {L"Shift+←/→", L"调边界"}, {L"Ctrl+K", L"假名"},
            {L"BS", L"改读音"}, {L"Enter", L"上屏"}};
  }
  return jaUi
      ? std::vector<std::pair<std::wstring, std::wstring>>{
          {L"←/→", L"文節"}, {L"Shift+←/→", L"境界"}, {L"BS/Ctrl+←/→", L"読み"},
          {L"↑/↓", L"候補"}, {L"Enter", L"確定"}}
      : std::vector<std::pair<std::wstring, std::wstring>>{
          {L"←/→", L"切段"}, {L"Shift+←/→", L"调边界"}, {L"BS/Ctrl+←/→", L"改读音"},
          {L"↑/↓", L"选词"}, {L"Enter", L"上屏"}};
}

template <typename MeasureFn, typename ScaleFn, typename EmojiWordFn, typename BadgeExtraFn>
inline void measureAndPlace(
    StudioLayout &out, const StudioState &studio, bool jaUi,
    const Appearance &ui, UINT dpi, int screen, int pad, int topPad, int row, int header,
    const std::vector<ReadingPart> &parts, size_t hintStart,
    std::vector<RECT> &partBoxes,
    const std::vector<std::wstring> &words, std::vector<RECT> &boxes,
    int &width, int &height, int &gridPages, int &currentPage, int &dotRows,
    IDWriteTextFormat *mainFormat, IDWriteTextFormat *smallFormat,
    IDWriteTextFormat *badgeFormat, IDWriteTextFormat *emojiFormat,
    MeasureFn &&measureText, ScaleFn &&scale,
    EmojiWordFn &&emojiWord, BadgeExtraFn &&badgeExtra) {
  const int maxCardW = std::min(screen - 2 * pad, scale(640));
  const int minCardW = std::min(maxCardW, scale(360));
  const int innerMaxW = std::max(scale(220), maxCardW - 2 * pad);
  const int mainH = std::max(scale(22), static_cast<int>(std::ceil(ui.fontSize * float(dpi) / 72.f * 1.35f)));
  const int rubyH = std::max(scale(16), static_cast<int>(std::ceil(ui.fontSize * float(dpi) / 72.f * 1.05f)));
  const int chipPadX = std::max(scale(8), pad * 4 / 5);
  const int chipPadY = std::max(scale(4), pad / 2);
  const int chipGapX = std::max(scale(6), pad * 3 / 5);
  const int chipGapY = std::max(scale(6), pad * 3 / 5);
  const int handleW = std::max(scale(16), measureText(badgeFormat, L"‹") + scale(8));
  const int handleGap = scale(3);
  const int lockCheckW = std::max(scale(12), pad + scale(2));

  buildHeaderText(studio, jaUi, out.badgeText, out.metaText);

  const int headerH = std::max(scale(28), header);
  const int badgeW = measureText(smallFormat, out.badgeText) + pad * 2 + scale(6);
  const int metaW = measureText(smallFormat, out.metaText);
  int reqWidth = std::max(minCardW, badgeW + metaW + pad * 4);

  const std::wstring sep = studio.japanese ? L"・" : L"·";
  const int sepW = measureText(smallFormat, sep);
  struct MeasuredChip {
    int w = 0, h = 0, textW = 0, rubyW = 0;
    std::vector<size_t> partIdx;
    std::vector<int> unitW;
  };
  std::vector<MeasuredChip> measured(studio.clauses.size());
  for (size_t ci = 0; ci < studio.clauses.size(); ++ci) {
    const auto &cl = studio.clauses[ci];
    auto &m = measured[ci];
    m.textW = std::max(scale(14), measureText(mainFormat, cl.text));
    if (cl.punct) {
      m.w = m.textW + scale(4);
      m.h = mainH + chipPadY * 2;
    } else if (cl.active) {
      for (size_t pi = 0; pi < hintStart; ++pi) {
        if (parts[pi].kind == L'*') {
          m.partIdx.push_back(pi);
          const int uw = std::max(scale(8), measureText(smallFormat, parts[pi].text));
          m.unitW.push_back(uw);
          m.rubyW += uw + (m.unitW.size() > 1 ? sepW : 0);
        }
      }
      if (m.partIdx.empty() && !cl.reading.empty())
        m.rubyW = measureText(smallFormat, cl.reading);
      const int handlesW = scale(6) + handleW * 2 + handleGap;
      const int topRowW = m.rubyW + handlesW;
      m.w = std::min(innerMaxW, std::max(m.textW, topRowW) + chipPadX * 2);
      m.h = rubyH + mainH + chipPadY * 2 + scale(4);
    } else {
      const int extraLeft = cl.locked ? lockCheckW : 0;
      const int extraRight = (cl.uncertain && !cl.locked) ? scale(6) : 0;
      m.w = std::min(innerMaxW, m.textW + chipPadX * 2 + extraLeft + extraRight);
      m.h = mainH + chipPadY * 2;
    }
  }

  struct RibbonRow {
    std::vector<size_t> items;
    int w = 0, h = 0;
  };
  std::vector<RibbonRow> ribbonRows;
  RibbonRow curRow;
  for (size_t ci = 0; ci < studio.clauses.size(); ++ci) {
    const int nextW = curRow.items.empty() ? measured[ci].w : (curRow.w + chipGapX + measured[ci].w);
    if (!curRow.items.empty() && nextW > innerMaxW) {
      ribbonRows.push_back(std::move(curRow));
      curRow = {};
    }
    curRow.w = curRow.items.empty() ? measured[ci].w : (curRow.w + chipGapX + measured[ci].w);
    curRow.h = std::max(curRow.h, measured[ci].h);
    curRow.items.push_back(ci);
  }
  if (!curRow.items.empty())
    ribbonRows.push_back(std::move(curRow));

  int ribbonMaxRowW = 0;
  for (const auto &rr : ribbonRows) ribbonMaxRowW = std::max(ribbonMaxRowW, rr.w);
  reqWidth = std::max(reqWidth, std::min(maxCardW, ribbonMaxRowW + 2 * pad));

  for (size_t i = 0; i < words.size(); ++i) {
    const auto &w = words[i];
    int ww = measureText(emojiWord(w) ? emojiFormat : mainFormat, w);
    if (emojiWord(w)) ww = std::max(ww, scale(24));
    ww += badgeExtra(i);
    reqWidth = std::max(reqWidth, std::min(maxCardW, ww + 5 * pad));
  }
  width = std::clamp(reqWidth, minCardW, maxCardW);

  // Zone 1: Header
  out.headerRect = {0, 0, width, topPad / 2 + headerH + topPad / 2};
  const int hTop = topPad / 2 + scale(3);
  const int hBot = out.headerRect.bottom - scale(3);
  out.badgeRect = {pad, hTop, pad + badgeW, hBot};
  out.metaRect = {out.badgeRect.right + pad * 3 / 4, hTop,
                  std::min<int>(width - pad,
                                static_cast<int>(out.badgeRect.right) + pad * 3 / 4 + metaW + scale(4)),
                  hBot};

  // Place hint partBoxes right-aligned inside header for test compatibility (segmentHintSeparated).
  for (size_t i = parts.size(); i-- > hintStart;) {
    partBoxes[i] = {width - pad, hTop, width - pad, hBot};
  }

  // Zone 2: Multi-line Wrapped Clause Ribbon
  int ry = out.headerRect.bottom + pad * 3 / 4;
  out.ribbonRect = {0, out.headerRect.bottom, width, 0};
  out.chips.reserve(studio.clauses.size());
  for (const auto &rr : ribbonRows) {
    int rx = pad;
    for (size_t ci : rr.items) {
      const auto &cl = studio.clauses[ci];
      const auto &m = measured[ci];
      StudioChipLayout chip;
      chip.clauseIndex = cl.index;
      const int chipTop = ry + (rr.h - m.h);
      chip.box = {rx, chipTop, rx + m.w, chipTop + m.h};
      if (cl.punct) {
        chip.textBox = {rx + scale(2), chipTop + chipPadY, rx + m.w, chipTop + m.h - chipPadY};
      } else if (cl.active) {
        const int rTop = chipTop + chipPadY;
        const int rBot = rTop + rubyH;
        const int hY1 = rTop + scale(1);
        const int hY2 = rBot - scale(1);
        chip.expandBox = {chip.box.right - chipPadX - handleW, hY1, chip.box.right - chipPadX, hY2};
        chip.shrinkBox = {chip.expandBox.left - handleGap - handleW, hY1, chip.expandBox.left - handleGap, hY2};
        const int maxReadingRight = std::max<int>(rx + chipPadX, static_cast<int>(chip.shrinkBox.left) - scale(4));
        int ux = rx + chipPadX;
        chip.readingBox = {ux, rTop, std::min(ux + m.rubyW, maxReadingRight), rBot};
        chip.partIndices = m.partIdx;
        for (size_t k = 0; k < m.partIdx.size(); ++k) {
          const size_t pi = m.partIdx[k];
          if (ux < maxReadingRight)
            partBoxes[pi] = {ux, rTop, std::min(ux + m.unitW[k], maxReadingRight), rBot};
          else
            partBoxes[pi] = {};
          ux += m.unitW[k] + sepW;
        }
        chip.textBox = {rx + chipPadX, rBot + scale(2), chip.box.right - chipPadX, chip.box.bottom - chipPadY};
      } else {
        const int extraLeft = cl.locked ? lockCheckW : 0;
        chip.textBox = {rx + chipPadX + extraLeft, chipTop + chipPadY, chip.box.right - chipPadX, chipTop + m.h - chipPadY};
      }
      out.chips.push_back(std::move(chip));
      rx += m.w + chipGapX;
    }
    ry += rr.h + chipGapY;
  }
  out.ribbonRect.bottom = ry + pad / 4;

  // Zone 3: Candidate Drawer
  gridPages = !words.empty() ? std::max(1, studio.pageCount) : 1;
  currentPage = std::clamp(studio.page, 0, gridPages - 1);
  const int drawerRowsH = std::max(row, static_cast<int>(words.size()) * row);
  dotRows = std::min(gridPages, std::max(1, drawerRowsH / pad));
  const int studioDotGutter = gridPages > 1 ? (1 + (gridPages - 1) / dotRows) * pad + pad / 2 : 0;
  int cy = out.ribbonRect.bottom + pad / 2;
  for (size_t i = 0; i < words.size(); ++i) {
    boxes.push_back({pad, cy, width - pad - studioDotGutter, cy + row});
    cy += row;
  }
  if (gridPages > 1)
    cy = std::max<int>(cy, static_cast<int>(out.ribbonRect.bottom) + pad / 2 + dotRows * pad);
  cy += pad / 2;

  // Zone 4: Adaptive Micro Keybar
  out.keyHints = buildKeyHints(studio, jaUi);
  const int keybarH = std::max(scale(24), rubyH + scale(8));
  out.keybarRect = {0, cy, width, cy + keybarH};
  height = out.keybarRect.bottom + scale(2);
}

template <typename ClickTargetT>
inline std::optional<ClickTargetT> hitTest(
    POINT p, const StudioState &studio, const StudioLayout &layout,
    int pinyinCaret, bool canMoveCaret,
    const std::vector<ReadingPart> &parts,
    const std::vector<RECT> &partBoxes,
    const std::vector<std::shared_ptr<IDWriteTextLayout>> &partLayouts,
    const std::vector<RECT> &boxes, int firstCandidate) {
  for (const auto &chip : layout.chips) {
    if (chip.shrinkBox.right > chip.shrinkBox.left && PtInRect(&chip.shrinkBox, p))
      return ClickTargetT{StudioAction::Shrink, true};
    if (chip.expandBox.right > chip.expandBox.left && PtInRect(&chip.expandBox, p))
      return ClickTargetT{StudioAction::Expand, true};
    if (pinyinCaret >= 0 && canMoveCaret) {
      if (!chip.partIndices.empty()) {
        int offset = 0;
        for (size_t i = 0; i < parts.size(); ++i) {
          if (parts[i].kind == L'?')
            break;
          if (partBoxes[i].right > partBoxes[i].left && PtInRect(&partBoxes[i], p) && partLayouts[i]) {
            BOOL trailing = FALSE, inside = FALSE;
            DWRITE_HIT_TEST_METRICS hit{};
            if (SUCCEEDED(partLayouts[i]->HitTestPoint(float(p.x - partBoxes[i].left),
                                                       float(p.y - partBoxes[i].top),
                                                       &trailing, &inside, &hit)))
              return ClickTargetT{offset + int(hit.textPosition + (trailing ? hit.length : 0)), false, true};
          }
          offset += static_cast<int>(parts[i].text.size());
        }
      } else if (layout.activeLiteralReadingLayout &&
                 layout.activeLiteralReadingBox.right > layout.activeLiteralReadingBox.left &&
                 PtInRect(&layout.activeLiteralReadingBox, p)) {
        BOOL trailing = FALSE, inside = FALSE;
        DWRITE_HIT_TEST_METRICS hit{};
        if (SUCCEEDED(layout.activeLiteralReadingLayout->HitTestPoint(
                float(p.x - layout.activeLiteralReadingBox.left),
                float(p.y - layout.activeLiteralReadingBox.top),
                &trailing, &inside, &hit))) {
          return ClickTargetT{
              layout.activeLiteralStartOffset + int(hit.textPosition + (trailing ? hit.length : 0)),
              false, true};
        }
      }
    }
    if (PtInRect(&chip.box, p)) {
      const size_t ci = static_cast<size_t>(chip.clauseIndex - 1);
      if (ci < studio.clauses.size() && !studio.clauses[ci].punct && !studio.clauses[ci].active)
        return ClickTargetT{StudioAction::focusClause(chip.clauseIndex), true};
    }
  }
  for (size_t i = 0; i < boxes.size(); ++i)
    if (PtInRect(&boxes[i], p))
      return ClickTargetT{firstCandidate + static_cast<int>(i), false};
  return std::nullopt;
}

template <typename PaletteT, typename D2dColorFn, typename DrawFn, typename DrawCaretFn, typename MeasureFn>
inline void paintHeaderAndRibbon(
    StudioLayout &layout, const StudioState &studio,
    ID2D1RenderTarget *target, ID2D1SolidColorBrush *brush, ID2D1StrokeStyle *roundStroke,
    const PaletteT &colors, bool dark, bool hasSurface, float dpiScale, int pad,
    float cardL, float cardR, float inset,
    const std::vector<ReadingPart> &parts, const std::vector<RECT> &partBoxes,
    std::vector<std::shared_ptr<IDWriteTextLayout>> &partLayouts,
    std::vector<std::shared_ptr<IDWriteTextLayout>> &textLayouts, size_t &slot, int pinyinCaret,
    IDWriteTextFormat *mainFormat, IDWriteTextFormat *smallFormat, IDWriteTextFormat *badgeFormat,
    D2dColorFn &&d2dColor, DrawFn &&draw, DrawCaretFn &&drawCaret, MeasureFn &&measureText) {
  auto hairline = [&](float yPos) {
    auto lc = d2dColor(colors.line);
    lc.a = hasSurface ? 0.30f : (dark ? 0.55f : 0.70f);
    brush->SetColor(lc);
    target->DrawLine(D2D1::Point2F(cardL + inset, yPos),
                     D2D1::Point2F(cardR - inset, yPos), brush, 1.f);
  };
  auto accentCol = d2dColor(colors.mark);
  auto warnCol = dark ? D2D1::ColorF(0.95f, 0.75f, 0.42f, 1.f)
                      : D2D1::ColorF(0.78f, 0.46f, 0.09f, 1.f);
  auto lockCol = dark ? D2D1::ColorF(0.58f, 0.88f, 0.68f, 1.f)
                      : D2D1::ColorF(0.12f, 0.48f, 0.30f, 1.f);

  // Zone 1: Slim Studio Header
  if (layout.badgeRect.right > layout.badgeRect.left) {
    const float bh = float(layout.badgeRect.bottom - layout.badgeRect.top);
    auto pillBg = d2dColor(colors.tint);
    if (hasSurface) pillBg.a = dark ? 0.76f : 0.72f;
    brush->SetColor(pillBg);
    target->FillRoundedRectangle(
        D2D1::RoundedRect(D2D1::RectF(float(layout.badgeRect.left), float(layout.badgeRect.top),
                                      float(layout.badgeRect.right), float(layout.badgeRect.bottom)),
                          bh * 0.5f, bh * 0.5f),
        brush);
    brush->SetColor(accentCol);
    const float dotR = std::max(2.f, 2.5f * dpiScale);
    target->FillEllipse(D2D1::Ellipse(
        D2D1::Point2F(float(layout.badgeRect.left) + pad * 0.75f,
                      (layout.badgeRect.top + layout.badgeRect.bottom) * 0.5f),
        dotR, dotR), brush);
    RECT badgeTextR = layout.badgeRect;
    badgeTextR.left += pad + static_cast<int>(dotR * 1.5f);
    draw(smallFormat, layout.badgeText, badgeTextR, colors.ink);
  }
  if (layout.metaRect.right > layout.metaRect.left)
    draw(smallFormat, layout.metaText, layout.metaRect, colors.soft);
  hairline(float(layout.headerRect.bottom));

  // Precompute UTF-16 start offsets per legacy part and per active literal clause.
  std::vector<int> partStarts(parts.size(), 0);
  int runningOff = 0;
  for (size_t i = 0; i < parts.size(); ++i) {
    if (parts[i].kind == L'?') break;
    partStarts[i] = runningOff;
    runningOff += static_cast<int>(parts[i].text.size());
  }
  layout.activeLiteralReadingLayout.reset();
  layout.activeLiteralReadingBox = {};
  layout.activeLiteralStartOffset = 0;

  // Zone 2: Multi-line Wrapped Clause Ribbon
  const float chipRadius = std::max(6.f, 7.f * dpiScale);
  for (const auto &chip : layout.chips) {
    const size_t ci = static_cast<size_t>(chip.clauseIndex - 1);
    if (ci >= studio.clauses.size()) continue;
    const auto &cl = studio.clauses[ci];
    const D2D1_RECT_F boxF = D2D1::RectF(float(chip.box.left), float(chip.box.top),
                                         float(chip.box.right), float(chip.box.bottom));
    if (cl.punct) {
      draw(mainFormat, cl.text, chip.textBox, colors.soft);
      continue;
    }
    if (cl.active) {
      auto fill = d2dColor(colors.tint);
      if (hasSurface) fill.a = dark ? 0.80f : 0.74f;
      brush->SetColor(fill);
      target->FillRoundedRectangle(D2D1::RoundedRect(boxF, chipRadius, chipRadius), brush);
      brush->SetColor(accentCol);
      target->DrawRoundedRectangle(D2D1::RoundedRect(boxF, chipRadius, chipRadius), brush,
                                   std::max(1.25f, 1.4f * dpiScale));
      const float barH = std::max(2.f, 2.5f * dpiScale);
      target->FillRoundedRectangle(
          D2D1::RoundedRect(D2D1::RectF(boxF.left + chipRadius, boxF.bottom - barH,
                                        boxF.right - chipRadius, boxF.bottom),
                            barH * 0.5f, barH * 0.5f),
          brush);

      if (studio.spelling && chip.readingBox.right > chip.readingBox.left) {
        auto spellBg = d2dColor(colors.background);
        spellBg.a = dark ? 0.55f : 0.75f;
        brush->SetColor(spellBg);
        target->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(float(chip.readingBox.left - 3), float(chip.readingBox.top),
                                          float(chip.readingBox.right + 3), float(chip.readingBox.bottom)),
                              3.f, 3.f),
            brush);
      }

      if (!chip.partIndices.empty()) {
        const std::wstring sep = studio.japanese ? L"・" : L"·";
        const int sepW = measureText(smallFormat, sep);
        for (size_t k = 0; k < chip.partIndices.size(); ++k) {
          const size_t pi = chip.partIndices[k];
          const RECT pr = partBoxes[pi];
          const auto partSlot = slot;
          draw(smallFormat, parts[pi].text, pr, studio.spelling ? colors.ink : colors.mark);
          if (pinyinCaret >= 0 && slot > partSlot && textLayouts[partSlot]) {
            partLayouts[pi] = textLayouts[partSlot];
            const int pStart = partStarts[pi];
            const int pEnd = pStart + static_cast<int>(parts[pi].text.size());
            const bool caretAtStart = (k == 0 && pinyinCaret == pStart);
            const bool caretInside = (pinyinCaret > pStart && pinyinCaret <= pEnd);
            if (caretAtStart || caretInside) {
              drawCaret(textLayouts[partSlot].get(), pr, pinyinCaret - pStart, colors.mark, true);
            }
          }
          if (k + 1 < chip.partIndices.size() && sepW > 0) {
            RECT sepR{pr.right, pr.top, pr.right + sepW, pr.bottom};
            draw(smallFormat, sep, sepR, colors.soft);
          }
        }
      } else if (!cl.reading.empty() && chip.readingBox.right > chip.readingBox.left) {
        // Active literal clause: render ruby reading directly and draw caret/hit-test layout on it.
        int litStart = 0;
        for (size_t pi = 0; pi < parts.size(); ++pi) {
          if (parts[pi].kind == L'?') break;
          if (parts[pi].unit == cl.firstUnit) {
            litStart = partStarts[pi];
            break;
          }
        }
        const auto litSlot = slot;
        draw(smallFormat, cl.reading, chip.readingBox, studio.spelling ? colors.ink : colors.mark);
        if (slot > litSlot && textLayouts[litSlot]) {
          layout.activeLiteralReadingLayout = textLayouts[litSlot];
          layout.activeLiteralReadingBox = chip.readingBox;
          layout.activeLiteralStartOffset = litStart;
          const int litEnd = litStart + static_cast<int>(cl.reading.size());
          if (pinyinCaret >= litStart && pinyinCaret <= litEnd) {
            drawCaret(textLayouts[litSlot].get(), chip.readingBox, pinyinCaret - litStart,
                      colors.mark, true);
          }
        }
      }

      auto drawHandle = [&](RECT hr, const wchar_t *sym) {
        if (hr.right <= hr.left) return;
        auto hbg = d2dColor(colors.soft);
        hbg.a = dark ? 0.22f : 0.14f;
        brush->SetColor(hbg);
        const float hrad = std::max(2.5f, 3.f * dpiScale);
        target->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(float(hr.left), float(hr.top),
                                          float(hr.right), float(hr.bottom)),
                              hrad, hrad),
            brush);
        draw(badgeFormat, sym, hr, colors.soft);
      };
      drawHandle(chip.shrinkBox, L"‹");
      drawHandle(chip.expandBox, L"›");

      draw(mainFormat, cl.text, chip.textBox, colors.ink);
    } else {
      auto fill = cl.locked ? lockCol : d2dColor(colors.soft);
      fill.a = cl.locked ? (dark ? 0.18f : 0.12f) : (hasSurface ? 0.11f : (dark ? 0.12f : 0.06f));
      brush->SetColor(fill);
      target->FillRoundedRectangle(D2D1::RoundedRect(boxF, chipRadius, chipRadius), brush);
      auto stroke = cl.locked ? lockCol : d2dColor(colors.line);
      stroke.a = cl.locked ? (dark ? 0.45f : 0.35f) : (hasSurface ? 0.30f : (dark ? 0.50f : 0.65f));
      brush->SetColor(stroke);
      target->DrawRoundedRectangle(D2D1::RoundedRect(boxF, chipRadius, chipRadius), brush, 1.f);
      if (cl.locked) {
        const float cx = float(chip.box.left) + pad * 0.55f;
        const float cy = (boxF.top + boxF.bottom) * 0.5f;
        const float u = std::max(2.f, 2.5f * dpiScale);
        brush->SetColor(lockCol);
        target->DrawLine(D2D1::Point2F(cx, cy), D2D1::Point2F(cx + u, cy + u),
                         brush, std::max(1.25f, 1.4f * dpiScale), roundStroke);
        target->DrawLine(D2D1::Point2F(cx + u, cy + u), D2D1::Point2F(cx + 2.8f * u, cy - 1.4f * u),
                         brush, std::max(1.25f, 1.4f * dpiScale), roundStroke);
      }
      draw(mainFormat, cl.text, chip.textBox, cl.literal ? colors.soft : colors.ink);
      if (cl.uncertain && !cl.locked) {
        brush->SetColor(warnCol);
        const float yLine = boxF.bottom - std::max(2.f, 2.5f * dpiScale);
        const float step = std::max(3.5f, 4.5f * dpiScale);
        for (float ux = float(chip.textBox.left); ux + 1.5f < float(chip.textBox.right); ux += step) {
          target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(ux + 1.f, yLine),
                                            std::max(0.9f, 1.0f * dpiScale),
                                            std::max(0.9f, 1.0f * dpiScale)), brush);
        }
        const float dr = std::max(2.f, 2.3f * dpiScale);
        target->FillEllipse(D2D1::Ellipse(D2D1::Point2F(boxF.right - dr * 2.f, boxF.top + dr * 2.f),
                                          dr, dr), brush);
      }
    }
  }
  hairline(float(layout.ribbonRect.bottom));
}

template <typename PaletteT, typename D2dColorFn, typename DrawFn, typename MeasureFn>
inline void paintKeybar(
    const StudioLayout &layout, ID2D1RenderTarget *target, ID2D1SolidColorBrush *brush,
    const PaletteT &colors, bool dark, bool hasSurface, float dpiScale, int pad,
    float cardL, float cardR, float inset,
    IDWriteTextFormat *smallFormat, IDWriteTextFormat *badgeFormat,
    D2dColorFn &&d2dColor, DrawFn &&draw, MeasureFn &&measureText) {
  if (layout.keybarRect.bottom <= layout.keybarRect.top) return;
  auto sepCol = d2dColor(colors.line);
  sepCol.a = hasSurface ? 0.28f : (dark ? 0.50f : 0.65f);
  brush->SetColor(sepCol);
  target->DrawLine(D2D1::Point2F(cardL + inset, float(layout.keybarRect.top)),
                   D2D1::Point2F(cardR - inset, float(layout.keybarRect.top)), brush, 1.f);
  int kx = layout.keybarRect.left + pad;
  const int kMax = layout.keybarRect.right - pad;
  const int kyTop = layout.keybarRect.top + std::max(2, pad / 4);
  const int kyBot = layout.keybarRect.bottom - std::max(2, pad / 4);
  const auto pscale = [dpiScale](int px) { return static_cast<int>(std::lround(px * dpiScale)); };
  for (const auto &[kcap, klabel] : layout.keyHints) {
    const int capTextW = measureText(badgeFormat, kcap);
    const int capW = capTextW + std::max(pscale(8), pad);
    const int lblW = measureText(smallFormat, klabel);
    const int itemW = capW + pscale(4) + lblW;
    if (kx + itemW > kMax) break;
    auto kbg = d2dColor(colors.soft);
    kbg.a = dark ? 0.20f : 0.12f;
    brush->SetColor(kbg);
    const D2D1_RECT_F capF = D2D1::RectF(float(kx), float(kyTop), float(kx + capW), float(kyBot));
    const float cr = std::max(3.f, 3.5f * dpiScale);
    target->FillRoundedRectangle(D2D1::RoundedRect(capF, cr, cr), brush);
    RECT capR{kx, kyTop, kx + capW, kyBot};
    draw(badgeFormat, kcap, capR, colors.ink);
    RECT lblR{kx + capW + pscale(4), layout.keybarRect.top, kx + itemW + pscale(2), layout.keybarRect.bottom};
    draw(smallFormat, klabel, lblR, colors.soft);
    kx += itemW + pad;
  }
}

} // namespace StudioView
