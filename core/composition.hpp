#pragma once
#include "unicode.hpp"
#include <algorithm>
#include <cstring>
#include <rime_api.h>
#include <string>
#include <vector>

namespace finput {
// Private raw-mode delimiters must never reach preedit, candidates or commits.
inline std::string compositionText(const char *value) {
  std::string text = value ? value : "";
  text.erase(std::remove_if(text.begin(), text.end(),
                            [](char c) { return c == 0x1e || c == 0x1f; }),
             text.end());
  return text;
}

inline bool rawModeActive(const char *raw) {
  if (!raw)
    return false;
  const char *open = std::strrchr(raw, '\x1e');
  if (!open)
    return false;
  const char *close = std::strrchr(raw, '\x1f');
  return !close || open > close;
}

inline bool setPinyinCompletionEditing(RimeApi *api, RimeSessionId session,
                                       bool editing) {
  char current[8]{};
  const bool active = api->get_property(session, "finput_zh_completion_editing",
                                        current, sizeof(current)) &&
                      std::strcmp(current, "1") == 0;
  if (active == editing)
    return false;
  api->set_property(session, "finput_zh_completion_editing",
                    editing ? "1" : "");
  return true;
}

template <class Char>
int updatePinyinStops(RimeApi *api, RimeSessionId session,
                      std::vector<int> &pinyinStops, size_t &pinyinCursor,
                      const char *raw, const std::basic_string<Char> &preedit,
                      bool editable) {
  pinyinStops.clear();
  if (!editable || !raw || !*raw || preedit.empty() ||
      !RIME_API_AVAILABLE(api, set_caret_pos) ||
      !RIME_API_AVAILABLE(api, get_caret_pos))
    return -1;
  size_t i = 0;
  int utf16Pos = 0;
  pinyinStops.push_back(0);
  for (size_t j = 0; j < preedit.size();) {
    uint32_t ch;
    if constexpr (sizeof(Char) == 1)
      ch = nextCodePoint(preedit, j);
    else
      ch = preedit[j++];
    if (ch == 0xfc) // ü is entered as v.
      ch = 'v';
    ++utf16Pos;
    if (utf16Pos > 65535) {
      pinyinStops.clear();
      return -1;
    }
    if (ch == ' ' && raw[i] != '\'')
      continue;
    if (ch == ' ')
      ch = '\'';
    if ((ch != '\'' && (ch < 'a' || ch > 'z')) ||
        static_cast<unsigned char>(raw[i]) != ch) {
      pinyinStops.clear();
      return -1;
    }
    ++i;
    pinyinStops.push_back(utf16Pos);
  }
  if (!i || raw[i] || api->get_caret_pos(session) != i) {
    pinyinStops.clear();
    return -1;
  }
  pinyinCursor = std::min(pinyinCursor, i);
  return pinyinStops[pinyinCursor];
}

inline bool editPinyin(RimeApi *api, RimeSessionId session,
                       std::vector<int> &pinyinStops, size_t &pinyinCursor,
                       uint32_t sym, uint32_t mask) {
  if (pinyinStops.empty())
    return false;
  const size_t length = pinyinStops.size() - 1;
  if (mask == 4 && (sym == 0xff51 || sym == 0xff53)) {
    const bool wasAtEnd = pinyinCursor == length;
    if (sym == 0xff51 && pinyinCursor)
      --pinyinCursor;
    if (sym == 0xff53 && pinyinCursor < length)
      ++pinyinCursor;
    if (wasAtEnd != (pinyinCursor == length))
      setPinyinCompletionEditing(api, session, pinyinCursor < length);
    return true;
  }
  if (pinyinCursor == length)
    return false;
  const bool back = sym == 0xff08 && (mask == 0 || mask == 4);
  const bool del = sym == 0xffff && !mask;
  const bool insert = !mask && ((sym >= 'a' && sym <= 'z') || sym == '\'');
  if (!back && !del && !insert)
    return false;
  if (back && !pinyinCursor)
    return true;
  api->set_caret_pos(session, pinyinCursor);
  api->process_key(session, static_cast<int>(sym), static_cast<int>(mask));
  pinyinCursor = api->get_caret_pos(session);
  const char *input = api->get_input(session);
  const size_t newLength = input ? std::strlen(input) : 0;
  if (newLength)
    api->set_caret_pos(session, newLength);
  if (pinyinCursor >= newLength)
    setPinyinCompletionEditing(api, session, false);
  return true;
}
} // namespace finput
