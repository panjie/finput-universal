#pragma once
#include "common.hpp"
#include <cstring>

namespace voice {

// WM_COPYDATA marshals this fixed-width header and UTF-16 payload between
// the broker and the focused TIP, including across 32/64-bit processes.
enum class DraftAction : DWORD { Begin, Revise, Finish, Discard, EraseSuffix };
struct DraftHeader {
  DraftAction action;
  DWORD session;
  DWORD focus;
};
inline constexpr ULONG_PTR draftMessage = 0x46564431;
inline constexpr size_t maxDraftChars = 8192;
inline constexpr wchar_t inputLanguageProperty[] = L"Finput.InputLanguage";

inline LANGID inputLanguage(HWND host) {
  return static_cast<LANGID>(HandleToULong(GetPropW(host, inputLanguageProperty)));
}

inline HWND draftWindow(DWORD thread, DWORD pid) {
  HWND window = nullptr;
  while ((window = FindWindowExW(HWND_MESSAGE, window, L"Finput.ProfileSwitch", nullptr))) {
    DWORD owner = 0;
    if (GetWindowThreadProcessId(window, &owner) == thread && owner == pid)
      return window;
  }
  return nullptr;
}

enum class DraftReply { Unavailable, Applied, Uncertain, Mismatch };
inline DraftReply sendDraft(HWND window, HWND sender, DraftAction action, DWORD session,
                            HWND focus, std::wstring_view text) {
  if (!window || text.size() > maxDraftChars)
    return DraftReply::Unavailable;
  DraftHeader header{action, session, HandleToULong(focus)};
  std::vector<BYTE> payload(sizeof(header) + text.size() * sizeof(wchar_t));
  memcpy(payload.data(), &header, sizeof(header));
  if (!text.empty())
    memcpy(payload.data() + sizeof(header), text.data(), text.size() * sizeof(wchar_t));
  COPYDATASTRUCT data{draftMessage, static_cast<DWORD>(payload.size()), payload.data()};
  DWORD_PTR reply = 0;
  if (!SendMessageTimeoutW(window, WM_COPYDATA, reinterpret_cast<WPARAM>(sender),
                           reinterpret_cast<LPARAM>(&data), SMTO_ABORTIFHUNG |
                           SMTO_ERRORONEXIT, 400, &reply))
    return DraftReply::Uncertain;
  return static_cast<DraftReply>(reply);
}

// Matching focus alone cannot establish that the caret still follows our text.
// Only a host edit session can compare and erase the suffix atomically.
inline bool eraseVerifiedSuffix(HWND host, HWND sender, DWORD session, HWND focus,
                                std::wstring_view suffix) {
  return sendDraft(host, sender, DraftAction::EraseSuffix, session, focus, suffix) == DraftReply::Applied;
}

} // namespace voice
