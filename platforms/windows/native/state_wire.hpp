#pragma once
#include "common.hpp"

struct Snapshot {
  bool eaten = false, ja = false, en = false, grid = false, numeric = false, ctrlDigit = false;
  bool rawPlaceholder = false; // Popup only, never document text.
  LANGID commitLanguage = chineseLanguage;
  LONG commitBack = 0; // UTF-16 units from the end of the committed text
  int pinyinCaret = -1; // UTF-16 offset in reading, -1 when not editable
  int index = 0;
  int gridPages = 1;
  std::vector<ReadingPart> parts;
  StudioState studio;
  std::wstring commit, reading;
  std::vector<std::wstring> words;
  std::vector<int> wordMarks;
};

enum class MenuHint { None, SegmentOnly, SegmentAndCtrlDigit, Numeric, CtrlDigitOnly, RawMode };

struct MenuMetaWire {
  int pinyinCaret = -1;
  int index = 0;
  int gridPages = 1;
  LONG commitBack = 0;
  std::wstring customFlags;
  std::wstring modelFlags;
  std::wstring layout;
  MenuHint hint = MenuHint::None;
};

inline std::wstring encodeMenuMeta(const MenuMetaWire &wire) {
  std::wstring encoded = std::to_wstring(wire.index);
  if (wire.gridPages > 1)
    encoded += L"/" + std::to_wstring(wire.gridPages);
  if (wire.commitBack > 0)
    encoded += L"^" + std::to_wstring(wire.commitBack);
  if (wire.pinyinCaret >= 0)
    encoded += L"@" + std::to_wstring(wire.pinyinCaret);
  if (!wire.customFlags.empty())
    encoded += L" " + wire.customFlags;
  if (wire.modelFlags.find(L'1') != std::wstring::npos)
    encoded += L" " + wire.modelFlags;

  if (!wire.layout.empty()) {
    encoded += L"\n" + wire.layout;
    return encoded;
  }

  switch (wire.hint) {
  case MenuHint::Numeric:
    encoded += L"\n?-n";
    break;
  case MenuHint::SegmentAndCtrlDigit:
    encoded += L"\n??";
    break;
  case MenuHint::SegmentOnly:
    encoded += L"\n?";
    break;
  case MenuHint::CtrlDigitOnly:
    encoded += L"\n?-c";
    break;
  case MenuHint::RawMode:
    encoded += L"\n?-r";
    break;
  case MenuHint::None:
    break;
  }
  return encoded;
}

template <class IsJapaneseUI>
inline void decodeMenuMeta(const wchar_t *field5, IsJapaneseUI &&japaneseUI, Snapshot &state) {
  state.index = _wtoi(field5);
  const wchar_t *extra = wcschr(field5, L'\n');
  const std::wstring_view metadata(field5, extra ? extra - field5 : wcslen(field5));
  std::wstring_view custom, model;
  const auto firstSpace = metadata.find(L' ');
  auto indexField = metadata.substr(0, firstSpace);
  state.pinyinCaret = -1;
  const auto pinyinMark = indexField.find(L'@');
  if (pinyinMark != std::wstring_view::npos) {
    wchar_t *end = nullptr;
    const wchar_t *start = field5 + pinyinMark + 1;
    const long pos = wcstol(start, &end, 10);
    if (end > start && end == field5 + indexField.size() && pos >= 0 && pos <= 65535)
      state.pinyinCaret = static_cast<int>(pos);
    indexField = indexField.substr(0, pinyinMark);
  }
  const auto caretMark = indexField.find(L'^');
  const auto pageMark = indexField.find(L'/');
  state.gridPages = 1;
  if (pageMark != std::wstring_view::npos) {
    wchar_t *end = nullptr;
    const long pages = wcstol(field5 + pageMark + 1, &end, 10);
    if (end == field5 + std::min(caretMark, indexField.size()) && pages > 1)
      state.gridPages = pages;
  }
  state.commitBack = 0;
  if (caretMark != std::wstring_view::npos) {
    wchar_t *end = nullptr;
    const long back = wcstol(field5 + caretMark + 1, &end, 10);
    if (end == field5 + indexField.size() && back > 0 && static_cast<size_t>(back) < state.commit.size())
      state.commitBack = back;
  }
  if (firstSpace != std::wstring_view::npos) {
    custom = metadata.substr(firstSpace + 1);
    const auto secondSpace = custom.find(L' ');
    if (secondSpace != std::wstring_view::npos) {
      model = custom.substr(secondSpace + 1);
      custom = custom.substr(0, secondSpace);
    }
  }
  state.wordMarks.clear();
  state.wordMarks.reserve(state.words.size());
  for (size_t index = 0; index < state.words.size(); ++index) {
    CandidateMark mark = NoMark;
    if (index < custom.size() &&
        ((custom[index] >= L'0' && custom[index] <= L'0' + LearnedWordMark) ||
         custom[index] == L'0' + CompletionMark))
      mark = static_cast<CandidateMark>(custom[index] - L'0');
    if (index < model.size() && model[index] == L'1')
      mark = ModelWordMark;
    state.wordMarks.push_back(mark);
  }
  const bool jaHint = extra && japaneseUI();
  auto hint = [&](int unit, const wchar_t *chinese, const wchar_t *japanese) {
    state.parts.push_back({L'?', unit, jaHint ? japanese : chinese});
  };
  state.numeric = false;
  state.ctrlDigit = false;
  state.rawPlaceholder = false;
  if (extra && extra[1] == L'?') {
    state.numeric = extra[2] == L'-' && extra[3] == L'n';
    const bool ctrlDigitOnly = extra[2] == L'-' && extra[3] == L'c';
    const bool rawMode = extra[2] == L'-' && extra[3] == L'r';
    state.rawPlaceholder = rawMode && state.words.empty() && state.reading == L"\u00b7";
    const bool segmentAndCtrlDigit = extra[2] == L'?';
    state.ctrlDigit = state.numeric || ctrlDigitOnly || rawMode || segmentAndCtrlDigit;
    if (rawMode)
      hint(-1, L"非转换 · vv退出", L"無変換 · vv解除");
    if ((state.numeric || ctrlDigitOnly) && state.words.size() > 1)
      hint(-1, L"Ctrl+数字选词", L"Ctrl+数字で選択");
    if (segmentAndCtrlDigit) {
      hint(-1, L"Ctrl+数字选词", L"Ctrl+数字で選択");
      state.parts.push_back({L'?', -1, L"/"});
    }
    if (extra[2] != L'-')
      hint(0, L"Tab 分段", L"Tab で文節分割");
  } else if (extra) {
    state.reading.clear();
    state.studio = {};
    bool editing = false;
    bool inStudio = false;
    while (*extra) {
      const wchar_t *start = extra + 1, *end = wcschr(start, L'\n');
      if (!end)
        end = start + wcslen(start);
      if (!inStudio) {
        if (end - start == 3 && wcsncmp(start, L"---", 3) == 0) {
          inStudio = true;
          extra = end;
          continue;
        }
        const wchar_t *colon = std::find(start, end, L':');
        if (colon == end)
          break;
        std::wstring text(colon + 1, end);
        state.parts.push_back({*start, _wtoi(start + 1), text});
        state.reading += text;
        editing |= *start == L'*';
      } else if (end - start >= 2 && start[1] == L':') {
        if (start[0] == L'S') {
          const wchar_t *p1 = start + 2;
          const wchar_t *c1 = std::find(p1, end, L':');
          const wchar_t *c2 = c1 < end ? std::find(c1 + 1, end, L':') : end;
          if (c1 < end && c2 < end) {
            state.studio.active = true;
            state.studio.activeClause = _wtoi(p1);
            state.studio.spelling = _wtoi(c1 + 1) != 0;
            state.studio.japanese = (end - (c2 + 1) >= 2 && wcsncmp(c2 + 1, L"ja", 2) == 0);
          }
        } else if (start[0] == L'P') {
          const wchar_t *p1 = start + 2;
          const wchar_t *c1 = std::find(p1, end, L':');
          if (c1 < end) {
            state.studio.page = std::max(0, _wtoi(p1));
            state.studio.pageCount = std::max(1, _wtoi(c1 + 1));
          }
        } else if (start[0] == L'C') {
          const wchar_t *p1 = start + 2;
          const wchar_t *c1 = std::find(p1, end, L':');
          const wchar_t *c2 = c1 < end ? std::find(c1 + 1, end, L':') : end;
          const wchar_t *c3 = c2 < end ? std::find(c2 + 1, end, L':') : end;
          const wchar_t *c4 = c3 < end ? std::find(c3 + 1, end, L':') : end;
          if (c1 < end && c2 < end && c3 < end && c4 < end) {
            StudioClause cl;
            cl.index = _wtoi(p1);
            cl.firstUnit = _wtoi(c1 + 1);
            cl.lastUnit = _wtoi(c2 + 1);
            for (const wchar_t *f = c3 + 1; f < c4; ++f) {
              if (*f == L'A') cl.active = true;
              else if (*f == L'L') cl.locked = true;
              else if (*f == L'U') cl.uncertain = true;
              else if (*f == L'T') cl.literal = true;
              else if (*f == L'P') cl.punct = true;
            }
            const wchar_t *tab = std::find(c4 + 1, end, L'\t');
            cl.text.assign(c4 + 1, tab);
            if (tab < end)
              cl.reading.assign(tab + 1, end);
            state.studio.clauses.push_back(std::move(cl));
          }
        }
      }
      extra = end;
    }
    if (!editing && !state.studio.active) {
      state.words.clear();
      state.wordMarks.clear();
    }
    if (editing || state.studio.active)
      hint(0, L"Shift+←/→ 调整分段", L"Shift+←/→ で文節を調整");
  }
  if (state.pinyinCaret > static_cast<int>(state.reading.size())) state.pinyinCaret = -1;
}
