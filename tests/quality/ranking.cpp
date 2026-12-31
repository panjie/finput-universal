// Replay Windows engine cases through the deployed schemas and Lua filters.
#include "engine.hpp"
#include "model/model.hpp"
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <rime_api.h>
#include <stdexcept>
#include <string_view>

namespace {
auto *api = rime_get_api();
struct Session {
  RimeSessionId id = api->create_session();
  ~Session() {
    if (id)
      api->destroy_session(id);
  }
};

std::string commit(RimeSessionId id) {
  RIME_STRUCT(RimeCommit, c);
  if (!api->get_commit(id, &c))
    return {};
  std::string text = c.text;
  api->free_commit(&c);
  return text;
}

bool type(RimeSessionId id, const std::string &keys) {
  for (unsigned char key : keys) {
    int shift = (key >= 'A' && key <= 'Z') || key == '(';
    if (!api->process_key(id, key, shift) || !commit(id).empty())
      return false;
    // Force lazy menu evaluation as the frontend does on each keystroke.
    RIME_STRUCT(RimeContext, frame);
    if (api->get_context(id, &frame))
      api->free_context(&frame);
  }
  return true;
}

struct Result {
  int rank = 0;
  std::string first;
};

Result measure(RimeSessionId id, const std::vector<std::string> &accepted,
               int limit) {
  Result result;
  RimeCandidateListIterator it{};
  if (!api->candidate_list_begin(id, &it))
    return result;
  for (int i = 1; i <= limit && api->candidate_list_next(&it); ++i) {
    std::string text = it.candidate.text;
    if (i == 1)
      result.first = text;
    if (std::ranges::find(accepted, text) != accepted.end()) {
      result.rank = i;
      break;
    }
  }
  api->candidate_list_end(&it);
  return result;
}

std::vector<std::string> split(const std::string &s, char sep) {
  std::vector<std::string> fields;
  size_t start = 0;
  while (true) {
    auto end = s.find(sep, start);
    fields.push_back(s.substr(start, end - start));
    if (end == s.npos)
      return fields;
    start = end + 1;
  }
}

void replay(const std::vector<std::string> &row, bool rerank) {
  if (row.size() != 7)
    throw std::runtime_error("Invalid case");
  const auto &kind = row[2], &context = row[4];
  Session session;
  auto id = session.id;
  if (!id || !api->select_schema(id, ("finput_" + row[1]).c_str()))
    throw std::runtime_error("Failed to open schema");
  api->set_option(id, "finput_hide_emoji", true);
  api->set_option(id, "finput_learning", false);
  api->set_option(id, "finput_uppercase_conversion",
                  kind == "mixed" || kind == "mixed-language");
  api->set_option(id, "finput_rerank", false);
  if (!row[3].empty()) {
    if (!type(id, row[3]))
      throw std::runtime_error(row[0] + ": context input failed");
    int rank = measure(id, {context}, 100).rank;
    if (!rank || !api->select_candidate(id, rank - 1))
      throw std::runtime_error(row[0] + ": missing context " + context);
    api->commit_composition(id);
    if (commit(id) != context)
      throw std::runtime_error(row[0] + ": wrong context commit");
  } else {
    api->set_property(id, "finput_surrounding_context",
                      context.empty() ? "\x01" : context.c_str());
  }
  api->set_option(id, "finput_rerank", rerank);
  Result result;
  if (type(id, row[5])) {
    // Continuous punctuation candidates already include their opening mark.
    result = measure(id, split(row[6], '|'), 30);
  }
  std::cout << row[0] << '\t' << result.rank << '\t' << result.first << '\n';
}
// Windows regression cases for filtering low-quality sentence variations.
void checkSentences() {
  auto list = [](const char *keys) {
    Session session;
    auto id = session.id;
    if (!id || !api->select_schema(id, "finput_ja"))
      throw std::runtime_error("Japanese schema unavailable");
    api->set_option(id, "finput_rerank", true);
    api->set_option(id, "finput_learning", false);
    if (!type(id, keys))
      throw std::runtime_error(keys);
    RimeCandidateListIterator it{};
    std::vector<std::string> words;
    if (api->candidate_list_begin(id, &it)) {
      while (words.size() < 30 && api->candidate_list_next(&it))
        words.emplace_back(it.candidate.text);
      api->candidate_list_end(&it);
    }
    return words;
  };
  auto quoted = list("[kishanokishagakishadekishashita]");
  if (quoted.empty() || quoted.front() != "「貴社の記者が汽車で帰社した」")
    throw std::runtime_error("Closing bracket lost Japanese clause ranking");
  auto apology = list("henjigaokureteshimattemoushiwakegozaimasen");
  if (apology.empty() ||
      apology.front() != "返事が遅れてしまって申し訳ございません")
    throw std::runtime_error("Japanese apology leader changed");
  for (auto noise : {"返事が送れてしまって申し訳ございません",
                     "返事がおくれてしまって申し訳ございません",
                     "片時が遅れてしまって申し訳ございません"})
    if (std::ranges::find(apology, noise) != apology.end())
      throw std::runtime_error(noise);
  auto weather = list("kyouhaiitenkidesune");
  if (weather.empty() || weather.size() > 3 ||
      weather.front() != "今日はいい天気ですね" ||
      std::ranges::find(weather, "きょうはいい天気ですね") != weather.end())
    throw std::runtime_error("Weather sentence filtering changed");
  auto ack = list("shouchiitashimashita");
  if (ack.empty() || ack.front() != "承知いたしました" ||
      std::ranges::find(ack, "承知致しました") == ack.end())
    throw std::runtime_error("Missing Japanese acknowledgment spelling");
}

// Match Windows tests/engine/chinese.cpp:checkCorrection. Corrected text is
// selectable, but must not replace or reorder the ordinary candidates.
void checkCorrections() {
  constexpr std::string_view prefix = "finput_model_word/finput_correction:";
  auto check = [&](std::string keys, bool simplified, std::string expected,
                   std::string code) {
    std::vector<std::string> normal;
    for (bool enabled : {false, true}) {
      Session session;
      auto id = session.id;
      if (!id || !api->select_schema(id, "finput_zh") ||
          !api->get_option(id, "finput_zh_correction"))
        throw std::runtime_error("Chinese correction should default to on");
      api->set_option(id, "simplification", simplified);
      api->set_option(id, "finput_learning", false);
      api->set_option(id, "finput_rerank", true);
      api->set_option(id, "finput_zh_correction", enabled);
      if (!type(id, keys))
        throw std::runtime_error(keys + ": unexpected commit");
      std::vector<std::string> texts, comments;
      RimeCandidateListIterator it{};
      if (api->candidate_list_begin(id, &it)) {
        while (api->candidate_list_next(&it)) {
          texts.emplace_back(it.candidate.text);
          comments.emplace_back(it.candidate.comment ? it.candidate.comment : "");
        }
        api->candidate_list_end(&it);
      }
      if (texts.empty())
        throw std::runtime_error(keys + ": empty candidate list");
      auto marked = [&](const std::string &s) { return s.starts_with(prefix); };
      if (!enabled || expected.empty()) {
        if (std::ranges::any_of(comments, marked) || (enabled && texts != normal))
          throw std::runtime_error(keys + ": unexpected correction");
        normal = texts;
        continue;
      }
      const auto index = std::ranges::find_if(comments, marked) - comments.begin();
      if (std::ranges::count_if(comments, marked) != 1 || index == 0 ||
          index >= 5 || texts[index] != expected ||
          comments[index] != std::string(prefix) + code)
        throw std::runtime_error(keys + ": wrong correction, code or position");
      texts.erase(texts.begin() + index);
      if (texts != normal)
        throw std::runtime_error(keys + ": ordinary candidates changed");
      if (!api->select_candidate(id, index))
        throw std::runtime_error(keys + ": cannot select correction");
      api->commit_composition(id);
      if (commit(id) != expected)
        throw std::runtime_error(keys + ": incorrect commit");
    }
  };
  check("najiazhong", true, "哪几种", "najizhong");
  check("najiazhong", false, "哪幾種", "najizhong");
  check("shuruaf", true, "输入法", "shurufa");
  for (auto keys : {"najizhong", "najiazhongcanguan", "caiwuhech",
                    "ruguomeiyougezhongqingkdepudian"})
    check(keys, true, "", "");
}

// Accept 東京, then remove the pending と without losing the confirmed piece.
void segmentation(finput::Engine &engine) {
  auto key = [&](uint32_t code, uint32_t mask = 0) {
    auto r = engine.process(
        {1, finput::Language::Japanese, finput::Op::Key, code, mask});
    if (!r.handled || (code != 0xff0d && !r.commit.empty()))
      throw std::runtime_error("Unexpected segmentation result at key " +
                               std::to_string(code));
    return r;
  };
  for (char c : std::string_view("toukyouto"))
    key(c);
  auto menu = key(0xff09); // Tab
  if (menu.candidates.empty() || menu.candidates.front() != "東京")
    throw std::runtime_error("Expected 東京 as the first piece");
  key('1', 4);    // Ctrl+1
  key(0xff51, 4); // Ctrl+Left
  key(0xffff);    // Delete
  if (key(0xff0d).commit != "東京")
    throw std::runtime_error("Wrong commit after deleting pending と");
}
} // namespace

int main(int argc, char **argv) try {
  if (argc != 3 || !std::getenv("FINPUT_DATA") ||
      !std::getenv("FINPUT_PROFILE"))
    return 2;
  setenv("FINPUT_ZH_LM_HOST", argv[1], 1);
  setenv("FINPUT_JA_LM_HOST", argv[1], 1);
  auto data = std::getenv("FINPUT_DATA");
  finput::model::start(data, true);
  struct Guard {
    ~Guard() { finput::model::stop(); }
  } guard;
  auto m = finput::model::status();
  if (!(m.chinese && m.reranker && m.lattice && m.japanese))
    throw std::runtime_error("Quality regression requires all four models");
  finput::Engine engine(data, std::getenv("FINPUT_PROFILE"));
  if (std::string_view(argv[2]) == "sentences") {
    checkSentences();
    checkCorrections();
    return 0;
  }
  if (std::string_view(argv[2]) == "segmentation") {
    segmentation(engine);
    return 0;
  }
  for (std::string line; std::getline(std::cin, line);)
    replay(split(line, '\t'), std::string_view(argv[2]) == "on");
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
