#include "composition.hpp"
#include <iostream>
#include <stdexcept>

using namespace finput;

void check(bool ok, const char *message) {
  if (!ok)
    throw std::runtime_error(message);
}

int main() try {
  RIME_STRUCT(RimeApi, api);
  api.get_caret_pos = [](RimeSessionId length) { return size_t(length); };
  api.set_caret_pos = [](RimeSessionId, size_t) {};
  auto verify = [&](const char *raw, auto preedit, std::vector<int> expected) {
    std::vector<int> stops;
    size_t cursor = std::string::npos;
    int pos = updatePinyinStops(&api, std::strlen(raw), stops, cursor, raw,
                                preedit, true);
    check(expected == stops, "wrong mapping from pinyin to display positions");
    check(pos == (expected.empty() ? -1 : expected.back()), "wrong caret");
  };
  verify("nvhao", std::string("nü hao"), {0, 1, 2, 4, 5, 6});
  verify("nvhao", std::wstring(L"nü hao"), {0, 1, 2, 4, 5, 6});
  verify("xi'an", std::wstring(L"xi an"), {0, 1, 2, 3, 4, 5});
  verify("ni", std::string("你"), {});
  verify("ni", std::wstring(L"你"), {});
  check(rawModeActive("\x1e" "abc"), "raw input not detected");
  check(!rawModeActive("\x1e" "abc\x1f"), "closed raw input still active");
  check(compositionText("你\x1e" "abc\x1f") == "你abc", "private markers leaked");
  return 0;
} catch (const std::exception &error) {
  std::cerr << error.what() << '\n';
  return 1;
}
