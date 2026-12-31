#include "ja_lm.hpp"
#include "zh_lm.hpp"
#include "../../third_party/shuntelligence/s9.hpp"
#include <array>
#include <limits>
#include <string_view>

namespace jaLm {
namespace {

constexpr size_t maxRightChars = 16, maxReading = 64, maxContext = 64, maxCandidates = 12;
constexpr size_t modelSize = 8264088;
constexpr double missingPath = std::numeric_limits<double>::infinity();
constexpr float dependentStartPenalty = 4000.0f;
constexpr float trailingPrefixPenalty = 4000.0f;
constexpr float leadingPunctPenalty = 2400.0f;
// S9 was trained with UniDic-style canonical readings where 私 is labeled
// わたくし, 何 is labeled なん, and 日本 is labeled にっぽん. For the everyday
// readings わたし / なに / にほん, S9 scores the bare hiragana edge strongly
// positive and the kanji edge negative, demoting natural kanji conversions
// (e.g. 私のことを気にしないでください -> わたしのことを気にしないでください).
// Clamp the primary kanji edge against the best bare-hiragana edge on the same
// span so S9 keeps the kanji form without inflating it over distinct homophones
// such as 二本 or 渡し船.
struct ReadingBiasPair {
  std::u32string_view reading, kanji;
};
constexpr ReadingBiasPair readingBiasPairs[] = {
    {U"わたし", U"私"},
    {U"なに", U"何"},
    {U"にほん", U"日本"},
};
constexpr float readingBiasMargin = 400.0f;
using shuntelligence::Edge;
using LatticeIndex = std::vector<std::unordered_map<char32_t, std::vector<size_t>>>;

bool dependentStart(int left) {
  return (left >= 29 && left <= 578) || (left >= 1936 && left <= 2041);
}

// Prefix POS IDs in dictionary_oss/id.def (2596..2644, 接頭詞) modify a
// following word and cannot terminate a multi-token split (e.g. 嘘で初 / 嘘で諸).
bool trailingPrefix(int right) {
  return right >= 2596 && right <= 2644;
}

// Functional dependent endings (auxiliary verbs, particles, verb suffixes).
bool functionalEnd(int left) {
  return left >= 29 && left <= 578;
}

bool isAsciiPunct(unsigned char ch) {
  return (ch >= 0x21 && ch <= 0x2f) || (ch >= 0x3a && ch <= 0x40) ||
         (ch >= 0x5b && ch <= 0x60) || (ch >= 0x7b && ch <= 0x7e);
}

std::u32string characters(std::string_view utf8) {
  std::u32string out;
  out.reserve(utf8.size());
  size_t i = 0, n = utf8.size();
  while (i < n) {
    unsigned char c = static_cast<unsigned char>(utf8[i]);
    uint32_t cp = 0;
    size_t len = 0;
    if (c < 0x80) {
      cp = c;
      len = 1;
    } else if ((c & 0xE0) == 0xC0) {
      cp = c & 0x1F;
      len = 2;
    } else if ((c & 0xF0) == 0xE0) {
      cp = c & 0x0F;
      len = 3;
    } else if ((c & 0xF8) == 0xF0) {
      cp = c & 0x07;
      len = 4;
    } else {
      return {};
    }
    if (i + len > n)
      return {};
    for (size_t k = 1; k < len; ++k) {
      unsigned char cc = static_cast<unsigned char>(utf8[i + k]);
      if ((cc & 0xC0) != 0x80)
        return {};
      cp = (cp << 6) | (cc & 0x3F);
    }
    if ((len == 2 && cp < 0x80) || (len == 3 && cp < 0x800) || (len == 4 && cp < 0x10000) ||
        cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))
      return {};
    out.push_back(static_cast<char32_t>(cp));
    i += len;
  }
  return out;
}

std::string utf8(const std::u32string &text) {
  std::string out;
  for (char32_t c : text) {
    if (c < 0x80) out += static_cast<char>(c);
    else if (c < 0x800) {
      out += static_cast<char>(0xC0 | (c >> 6));
      out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
      out += static_cast<char>(0xE0 | (c >> 12));
      out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
      out += static_cast<char>(0xF0 | (c >> 18));
      out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
      out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (c & 0x3F));
    }
  }
  return out;
}

class JapaneseLattice {
  const uint8_t *data = nullptr;
  size_t size = 0, groupStart = 0, wordStart = 0, poolStart = 0;
  uint32_t dimension = 0, groupCount = 0, wordCount = 0;
  // Lock-free lazy cache of [start, end) group ranges for U+3040..U+30FF
  // (hiragana, katakana, prolonged mark). Packed as (start << 32) | (end + 1);
  // 0 means uncomputed, avoiding a full-file scan of finput-ja-v1.bin at boot.
  mutable std::array<std::atomic<uint64_t>, 192> kanaRangeCache{};

  static int kanaSlot(std::string_view s) {
    if (s.size() < 3)
      return -1;
    const unsigned char b0 = static_cast<unsigned char>(s[0]);
    const unsigned char b1 = static_cast<unsigned char>(s[1]);
    const unsigned char b2 = static_cast<unsigned char>(s[2]);
    if (b0 != 0xE3 || b1 < 0x81 || b1 > 0x83 || b2 < 0x80 || b2 > 0xBF)
      return -1;
    return static_cast<int>(b1 - 0x81) * 64 + static_cast<int>(b2 - 0x80);
  }

  std::pair<uint32_t, uint32_t> rangeFor(std::string_view prefix) const {
    const int slot = kanaSlot(prefix);
    if (slot < 0)
      return {0, groupCount};
    uint64_t packed = kanaRangeCache[static_cast<size_t>(slot)].load(std::memory_order_relaxed);
    if (packed != 0)
      return {static_cast<uint32_t>(packed >> 32),
              static_cast<uint32_t>(packed & 0xFFFFFFFFu) - 1u};
    const std::string_view p3 = prefix.substr(0, 3);
    uint32_t lo = 0, hi = groupCount;
    while (lo < hi) {
      const uint32_t mid = lo + (hi - lo) / 2;
      if (key(mid) < p3) lo = mid + 1;
      else hi = mid;
    }
    const uint32_t start = lo;
    hi = groupCount;
    while (lo < hi) {
      const uint32_t mid = lo + (hi - lo) / 2;
      const std::string_view k = key(mid);
      if (k.size() >= 3 && k.compare(0, 3, p3) == 0) lo = mid + 1;
      else hi = mid;
    }
    const uint32_t end = lo;
    packed = (static_cast<uint64_t>(start) << 32) | static_cast<uint64_t>(end + 1u);
    kanaRangeCache[static_cast<size_t>(slot)].store(packed, std::memory_order_relaxed);
    return {start, end};
  }

  template<class T> T field(size_t offset) const {
    T value;
    std::memcpy(&value, data + offset, sizeof(value));
    return value;
  }

  std::string_view pooled(uint32_t offset) const {
    if (offset == 0 || offset > size - poolStart)
      return {};
    const auto first = reinterpret_cast<const char *>(data + poolStart + offset - 1);
    const auto end = static_cast<const char *>(std::memchr(first, 0, size - poolStart - offset + 1));
    return end ? std::string_view(first, end - first) : std::string_view();
  }

  std::string_view key(uint32_t group) const {
    return pooled(field<uint32_t>(groupStart + size_t(group) * 8));
  }

public:
  JapaneseLattice() = default;
  JapaneseLattice(const JapaneseLattice &) = delete;
  JapaneseLattice &operator=(const JapaneseLattice &) = delete;
  ~JapaneseLattice() { if (data) unmapResource(data, size); }

  uint32_t posDimension() const { return dimension; }

  void unmap() {
    if (data) {
      unmapResource(data, size);
      data = nullptr;
    }
    for (auto &slot : kanaRangeCache)
      slot.store(0, std::memory_order_relaxed);
    size = groupStart = wordStart = poolStart = 0;
    dimension = groupCount = wordCount = 0;
  }

  bool load(const fs::path &path) {
    unmap();
    if (!mapResource(path, 20, INT32_MAX, data, size) || std::memcmp(data, "FJA1", 4) != 0)
      return false;
    dimension = field<uint32_t>(4);
    groupCount = field<uint32_t>(8);
    wordCount = field<uint32_t>(12);
    const auto poolSize = field<uint32_t>(16);
    if (!dimension || dimension > 4096 || !groupCount || !wordCount)
      return false;
    groupStart = 20 + 2 * size_t(dimension) * dimension;
    wordStart = groupStart + 8 * (size_t(groupCount) + 1);
    poolStart = wordStart + 10 * size_t(wordCount);
    if (poolStart + poolSize != size) {
      unmap();
      return false;
    }
    return true;
  }

  int connection(int right, int left) const {
    return field<int16_t>(20 + 2 * (size_t(right) * dimension + left));
  }

  // Detect high-cost Mozc colloquial katakana-only entries (e.g. デスネ, ダネ,
  // ダヨ, マスネ, デシタ) on short readings that already parse cleanly as a
  // pure-hiragana grammatical phrase without dependent-start penalties.
  std::string colloquialKatakana(std::string_view kana) const {
    if (!data || kana.size() < 6 || kana.size() > 15 || (kana.size() % 3) != 0)
      return {};
    const size_t nk = kana.size() / 3;
    std::string kata;
    kata.reserve(kana.size());
    for (size_t i = 0; i < kana.size(); i += 3) {
      const unsigned char b0 = static_cast<unsigned char>(kana[i]);
      const unsigned char b1 = static_cast<unsigned char>(kana[i + 1]);
      const unsigned char b2 = static_cast<unsigned char>(kana[i + 2]);
      if ((b0 & 0xF0) != 0xE0 || (b1 & 0xC0) != 0x80 || (b2 & 0xC0) != 0x80)
        return {};
      const uint32_t cp =
          (uint32_t(b0 & 0x0F) << 12) | (uint32_t(b1 & 0x3F) << 6) | uint32_t(b2 & 0x3F);
      if (cp < 0x3041 || cp > 0x3096)
        return {};
      const uint32_t kcp = cp + 0x60;
      kata.push_back(static_cast<char>(0xE0 | (kcp >> 12)));
      kata.push_back(static_cast<char>(0x80 | ((kcp >> 6) & 0x3F)));
      kata.push_back(static_cast<char>(0x80 | (kcp & 0x3F)));
    }
    auto findExactGroup = [&](std::string_view target, uint32_t &firstTok, uint32_t &endTok) -> bool {
      auto [lo, rangeHi] = rangeFor(target.substr(0, 3));
      uint32_t hi = rangeHi;
      while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (key(mid) < target)
          lo = mid + 1;
        else
          hi = mid;
      }
      if (lo >= rangeHi || key(lo) != target)
        return false;
      const size_t group = groupStart + size_t(lo) * 8;
      firstTok = field<uint32_t>(group + 4);
      endTok = std::min(field<uint32_t>(group + 12), wordCount);
      return firstTok < endTok;
    };
    uint32_t firstTok = 0, endTok = 0;
    if (!findExactGroup(kana, firstTok, endTok))
      return {};
    int bestKataWord = std::numeric_limits<int>::max();
    int bestKataTotal = std::numeric_limits<int>::max();
    for (uint32_t i = firstTok; i < endTok; ++i) {
      const size_t word = wordStart + size_t(i) * 10;
      if (pooled(field<uint32_t>(word)) != kata)
        continue;
      const int left = field<uint16_t>(word + 4), right = field<uint16_t>(word + 6);
      const int wcost = field<int16_t>(word + 8);
      if (left >= static_cast<int>(dimension) || right >= static_cast<int>(dimension))
        continue;
      if (wcost < bestKataWord)
        bestKataWord = wcost;
      const int tr0 = connection(0, left), tr1 = connection(right, 0);
      if (tr0 < 30000 && tr1 < 30000 && tr0 + wcost + tr1 < bestKataTotal)
        bestKataTotal = tr0 + wcost + tr1;
    }
    if (bestKataWord == std::numeric_limits<int>::max() || bestKataWord < 6000)
      return {};

    std::array<std::unordered_map<int, int>, 6> dp;
    dp[0][0] = 0;
    for (size_t s = 0; s < nk; ++s) {
      if (dp[s].empty())
        continue;
      for (size_t e = s + 1; e <= nk; ++e) {
        if (s == 0 && e == nk)
          continue;
        const std::string_view sub = kana.substr(s * 3, (e - s) * 3);
        uint32_t f0 = 0, f1 = 0;
        if (!findExactGroup(sub, f0, f1))
          continue;
        for (uint32_t i = f0; i < f1; ++i) {
          const size_t word = wordStart + size_t(i) * 10;
          if (pooled(field<uint32_t>(word)) != sub)
            continue;
          const int left = field<uint16_t>(word + 4), right = field<uint16_t>(word + 6);
          const int wcost = field<int16_t>(word + 8);
          if (left >= static_cast<int>(dimension) || right >= static_cast<int>(dimension))
            continue;
          int best = std::numeric_limits<int>::max();
          for (const auto &[pr, pc] : dp[s]) {
            const int tr = connection(pr, left);
            if (tr < 30000 && pc + tr + wcost < best)
              best = pc + tr + wcost;
          }
          if (best < std::numeric_limits<int>::max()) {
            auto it = dp[e].find(right);
            if (it == dp[e].end() || best < it->second)
              dp[e][right] = best;
          }
        }
      }
    }
    int bestHiraSplit = std::numeric_limits<int>::max();
    for (const auto &[pr, pc] : dp[nk]) {
      const int tr = connection(pr, 0);
      if (tr < 30000 && pc + tr < bestHiraSplit)
        bestHiraSplit = pc + tr;
    }
    if (bestHiraSplit < 5500 && bestHiraSplit + 2000 < bestKataTotal)
      return kata;
    return {};
  }

  std::vector<Edge> edges(std::string_view kana) const {
    std::vector<Edge> result;
    const int count = static_cast<int>(kana.size() / 3);
    const std::string hiddenKata = colloquialKatakana(kana);
    const std::u32string hiddenKata32 = hiddenKata.empty() ? std::u32string{} : characters(hiddenKata);
    result.reserve(static_cast<size_t>(count) * 16);
    for (int start = 0; start < count; ++start) {
      auto [low, rangeHi] = rangeFor(kana.substr(size_t(start) * 3, 3));
      if (low >= rangeHi)
        continue;
      for (int end = start + 1; end <= count; ++end) {
        const auto span = kana.substr(size_t(start) * 3, size_t(end - start) * 3);
        uint32_t lo = low, hi = rangeHi;
        while (lo < hi) {
          const auto mid = lo + (hi - lo) / 2;
          if (key(mid) < span) lo = mid + 1;
          else hi = mid;
        }
        low = lo;
        if (low == rangeHi)
          break;
        const auto found = key(low);
        if (found.substr(0, span.size()) != span)
          break;
        if (found != span)
          continue;
        const size_t group = groupStart + size_t(low) * 8;
        const auto first = field<uint32_t>(group + 4), last = field<uint32_t>(group + 12);
        if (first > last || last > wordCount)
          return {};
        for (auto i = first; i < last; ++i) {
          const size_t word = wordStart + size_t(i) * 10;
          const auto left = field<uint16_t>(word + 4), right = field<uint16_t>(word + 6);
          if (left >= dimension || right >= dimension)
            continue;
          auto surface = characters(pooled(field<uint32_t>(word)));
          if (surface.empty())
            continue;
          if (start == 0 && end == count && !hiddenKata32.empty() && surface == hiddenKata32)
            continue;
          // Match finput_sentence.lua when rescoring or respelling a split.
          if ((start != 0 || end != count) &&
              std::all_of(surface.begin(), surface.end(), [](char32_t c) { return c >= U'0' && c <= U'9'; }))
            for (auto &c : surface) c = U"〇一二三四五六七八九"[c - U'0'];
          result.push_back({start, end, std::move(surface), left, right, field<int16_t>(word + 8)});
        }
      }
    }
    return result;
  }

  struct SentenceResult {
    std::vector<std::string> results, exact;
    bool hasExact = false;
    bool suppressKatakana = false;
    int exactCost = 0;
  };

  // Bounded N-best Viterbi sharing the mapped FJA1 lattice.
  SentenceResult sentence(std::string_view kana) const {
    SentenceResult out;
    if (!data || kana.empty() || (kana.size() % 3) != 0)
      return out;
    static constexpr int pathLimit = 8, costWindow = 2400, shortMultiWindow = 1200;
    struct PathNode {
      int prev = -1;
      uint32_t textOffset = 0;
      int cost = 0;
      int tokens = 0;
      int lastLeft = 0;
      std::string output;
    };
    struct StatePath {
      int nodeIdx = -1;
      int cost = 0;
      std::string_view hint;
    };
    struct StateSlot {
      int right = 0;
      std::vector<int> nodes;
    };
    using StateList = std::vector<StateSlot>;
    std::vector<PathNode> pool;
    pool.reserve(512);
    pool.push_back(PathNode{});

    // Reusable stamp-indexed tables avoid per-group hash map allocations.
    std::vector<int> prevStamp(dimension, 0);
    std::vector<std::vector<StatePath>> prevBuf(dimension);
    int curPrevStamp = 0;

    std::vector<int> destStamp(dimension, 0);
    std::vector<int> destSlotIdx(dimension, 0);
    int curDestStamp = 0;

    auto insertCandidate = [&](std::vector<StatePath> &paths, StatePath item) {
      if (paths.size() >= pathLimit && item.cost >= paths.back().cost)
        return;
      const auto &itemOut = pool[item.nodeIdx].output;
      for (size_t i = 0; i < paths.size(); ++i) {
        if (pool[paths[i].nodeIdx].output == itemOut) {
          if (paths[i].cost <= item.cost)
            return;
          paths.erase(paths.begin() + static_cast<ptrdiff_t>(i));
          break;
        }
      }
      size_t at = paths.size();
      while (at > 0 && item.cost < paths[at - 1].cost)
        --at;
      if (at >= pathLimit)
        return;
      paths.insert(paths.begin() + static_cast<ptrdiff_t>(at), item);
      if (paths.size() > pathLimit)
        paths.pop_back();
    };
    auto insertNode = [&](std::vector<int> &slot, int prevIdx, uint32_t textOffset, int total,
                          int lastLeft, std::string_view label) {
      if (slot.size() >= pathLimit && total >= pool[slot.back()].cost)
        return;
      // Read pool[prevIdx] fields BEFORE pool.push_back() can reallocate pool.
      const int tokenCount = pool[prevIdx].tokens + 1;
      const std::string_view edgeOutput = pool[prevIdx].output;
      const size_t fullLen = edgeOutput.size() + label.size();
      for (size_t i = 0; i < slot.size(); ++i) {
        const auto &existing = pool[slot[i]].output;
        if (existing.size() == fullLen &&
            existing.compare(0, edgeOutput.size(), edgeOutput) == 0 &&
            existing.compare(edgeOutput.size(), label.size(), label) == 0) {
          if (pool[slot[i]].cost <= total)
            return;
          slot.erase(slot.begin() + static_cast<ptrdiff_t>(i));
          break;
        }
      }
      size_t at = slot.size();
      while (at > 0 && total < pool[slot[at - 1]].cost)
        --at;
      if (at >= pathLimit)
        return;
      PathNode node;
      node.prev = prevIdx;
      node.textOffset = textOffset;
      node.cost = total;
      node.tokens = tokenCount;
      node.lastLeft = lastLeft;
      node.output.reserve(fullLen);
      node.output.append(edgeOutput);
      node.output.append(label);
      int idx = static_cast<int>(pool.size());
      pool.push_back(std::move(node));
      slot.insert(slot.begin() + static_cast<ptrdiff_t>(at), idx);
      if (slot.size() > pathLimit)
        slot.pop_back();
    };
    auto predecessorsInto = [&](const StateList &states, int left, bool pastClause,
                                std::vector<StatePath> &paths) {
      paths.clear();
      if (left < 0 || static_cast<uint32_t>(left) >= dimension)
        return;
      for (const auto &entry : states) {
        const int right = entry.right;
        if (right < 0 || static_cast<uint32_t>(right) >= dimension)
          continue;
        const int transition = connection(right, left);
        if (transition >= 30000)
          continue;
        const bool maybeClause = pastClause && right >= 1909 && right <= 1918 &&
                                 left >= 1851 && left <= 1929;
        for (int nodeIdx : entry.nodes) {
          const auto &node = pool[nodeIdx];
          int total = node.cost + transition;
          if (maybeClause && node.prev >= 0) {
            const uint32_t prevText = pool[node.prev].textOffset;
            const std::string_view before = prevText ? pooled(prevText) : std::string_view();
            if (before.empty() || before == "\xe3\x81\xaf" || before == "\xe3\x82\x82") {
              const int clauseStart = connection(0, left);
              total = node.cost + std::min(transition, clauseStart) - 1800;
            }
          }
          if (paths.size() >= pathLimit && total >= paths.back().cost)
            continue;
          insertCandidate(paths, StatePath{nodeIdx, total, {}});
        }
      }
    };
    auto verbHint = [&](int nodeIdx) -> std::string_view {
      const auto &node = pool[nodeIdx];
      if (node.prev < 0 || !pool[node.prev].textOffset || !node.textOffset)
        return {};
      const std::string_view particle = pooled(node.textOffset);
      const std::string_view noun = pooled(pool[node.prev].textOffset);
      if (particle == "\xe3\x81\x8c") {
        if (noun == "\xe9\x9b\xa8" || noun == "\xe9\x9b\xaa" ||
            noun == "\xe9\x9c\x9c" || noun == "\xe9\x9b\xb9")
          return "\xe9\x99\x8d";
      } else if (particle == "\xe3\x82\x92") {
        if (noun == "\xe6\x89\x8b" || noun == "\xe6\x97\x97")
          return "\xe6\x8c\xaf";
        if (noun == "\xe5\x86\x99\xe7\x9c\x9f" || noun == "\xe5\x8b\x95\xe7\x94\xbb")
          return "\xe6\x92\xae";
      }
      return {};
    };
    auto isAllDigits = [](std::string_view label) {
      if (label.empty())
        return false;
      for (char c : label)
        if (c < '0' || c > '9')
          return false;
      return true;
    };
    auto compoundPiece = [](std::string_view label, std::string &scratch) -> std::string_view {
      static const char *kanji[10] = {
          "\xe3\x80\x87", "\xe4\xb8\x80", "\xe4\xba\x8c", "\xe4\xb8\x89", "\xe5\x9b\x9b",
          "\xe4\xba\x94", "\xe5\x85\xad", "\xe4\xb8\x83", "\xe5\x85\xab", "\xe4\xb9\x9d"};
      scratch.clear();
      scratch.reserve(label.size() * 3);
      for (char c : label)
        scratch += kanji[c - '0'];
      return scratch;
    };
    auto findGroupIn = [&](std::string_view prefix, uint32_t lo, uint32_t hi) -> uint32_t {
      while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (key(mid) < prefix)
          lo = mid + 1;
        else
          hi = mid;
      }
      return lo;
    };
    std::string digitScratch;
    auto extend = [&](const StateList &states, StateList &dest, uint32_t firstTok, uint32_t endTok,
                      bool pastClause, bool wholeWord, bool partialStart, bool partialEnd) {
      ++curDestStamp;
      for (size_t s = 0; s < dest.size(); ++s) {
        destStamp[dest[s].right] = curDestStamp;
        destSlotIdx[dest[s].right] = static_cast<int>(s);
      }
      const uint32_t clampedEnd = std::min(endTok, wordCount);
      for (uint32_t i = firstTok; i < clampedEnd; ++i) {
        const size_t word = wordStart + size_t(i) * 10;
        const uint32_t textOffset = field<uint32_t>(word);
        const int left = field<uint16_t>(word + 4), right = field<uint16_t>(word + 6);
        const int cost = field<int16_t>(word + 8);
        if (left >= static_cast<int>(dimension) || right >= static_cast<int>(dimension))
          continue;
        if (prevStamp[left] != curPrevStamp) {
          prevStamp[left] = curPrevStamp;
          predecessorsInto(states, left, pastClause, prevBuf[left]);
          for (auto &edge : prevBuf[left])
            edge.hint = verbHint(edge.nodeIdx);
        }
        const auto &edges = prevBuf[left];
        if (edges.empty())
          continue;
        std::vector<int> *slotPtr = nullptr;
        if (destStamp[right] == curDestStamp) {
          slotPtr = &dest[destSlotIdx[right]].nodes;
        }
        const std::string_view rawLabel = pooled(textOffset);
        const std::string_view label =
            (!wholeWord && isAllDigits(rawLabel)) ? compoundPiece(rawLabel, digitScratch) : rawLabel;
        const bool depStart = partialStart && dependentStart(left);
        const int trailPen = (partialEnd && trailingPrefix(right)) ? 4000 : 0;
        const bool punctLeft = left == 2011 && !label.empty() &&
                               isAsciiPunct(static_cast<unsigned char>(label[0]));
        for (const auto &edge : edges) {
          int total = edge.cost + cost + trailPen;
          if (depStart) {
            total += 4000;
          } else if (punctLeft && pool[edge.nodeIdx].prev < 0) {
            total += 2400;
          }
          if (!edge.hint.empty() && label.size() >= edge.hint.size() &&
              label.compare(0, edge.hint.size(), edge.hint) == 0)
            total -= 1000;
          if (slotPtr && slotPtr->size() >= pathLimit && total >= pool[slotPtr->back()].cost)
            continue;
          if (!slotPtr) {
            destStamp[right] = curDestStamp;
            destSlotIdx[right] = static_cast<int>(dest.size());
            dest.push_back(StateSlot{right, {}});
            slotPtr = &dest.back().nodes;
            slotPtr->reserve(pathLimit);
          }
          insertNode(*slotPtr, edge.nodeIdx, textOffset, total, left, label);
        }
      }
    };

    const bool pastClause =
        kana.size() >= 3 &&
        (kana.compare(kana.size() - 3, 3, "\xe3\x81\x9f") == 0 ||
         kana.compare(kana.size() - 3, 3, "\xe3\x81\xa0") == 0);
    const size_t n = kana.size();
    std::vector<StateList> lattice(n + 1);
    lattice[0].push_back(StateSlot{0, {0}});
    bool hasExactGroup = false;
    uint32_t exactFirst = 0, exactEnd = 0;

    for (size_t start = 0; start < n; start += 3) {
      if (lattice[start].empty())
        continue;
      ++curPrevStamp;
      auto [lo, rangeHi] = rangeFor(kana.substr(start, 3));
      if (lo >= rangeHi)
        continue;
      for (size_t finish = start + 3; finish <= n; finish += 3) {
        const std::string_view prefix = kana.substr(start, finish - start);
        const uint32_t idx = findGroupIn(prefix, lo, rangeHi);
        lo = idx;
        if (idx == rangeHi)
          break;
        const std::string_view found = key(idx);
        if (found.size() < prefix.size() || found.compare(0, prefix.size(), prefix) != 0)
          break;
        if (found == prefix) {
          const size_t group = groupStart + size_t(idx) * 8;
          const uint32_t firstTok = field<uint32_t>(group + 4);
          const uint32_t endTok = field<uint32_t>(group + 12);
          if (start == 0 && finish == n) {
            hasExactGroup = true;
            exactFirst = firstTok;
            exactEnd = endTok;
          }
          extend(lattice[start], lattice[finish], firstTok, endTok, pastClause,
                 start == 0 && finish == n, start == 0 && finish < n,
                 start > 0 && finish == n);
        }
      }
    }

    std::vector<StatePath> exactPaths;
    predecessorsInto(lattice[n], 0, false, exactPaths);
    if (!exactPaths.empty()) {
      const bool shortReading = n <= 18;
      const std::string hiddenKata = hasExactGroup ? colloquialKatakana(kana) : std::string{};
      auto collect = [&](bool filterKata) {
        bool singleLeader = false;
        for (const auto &path : exactPaths) {
          const auto &node = pool[path.nodeIdx];
          if (filterKata && node.output == hiddenKata)
            continue;
          if (!out.hasExact) {
            out.hasExact = true;
            out.exactCost = path.cost;
            singleLeader = node.tokens == 1;
          }
          if (path.cost > out.exactCost + costWindow)
            break;
          // On short readings, drop speculative multi-token splits that outrank
          // dictionary homophones (e.g. きかい -> き会/き階/き回, まじか -> マジ化,
          // やばいね -> ヤバい音, しょうがない -> 生姜内), while preserving
          // close grammatical particle/auxiliary endings (e.g. まじか -> マジか).
          if (shortReading && node.tokens > 1) {
            if (singleLeader) {
              if (!functionalEnd(node.lastLeft) || path.cost > out.exactCost + shortMultiWindow)
                continue;
            } else if (path.cost > out.exactCost + shortMultiWindow) {
              continue;
            }
          }
          out.results.push_back(node.output);
        }
      };
      bool filteredAny = false;
      if (!hiddenKata.empty()) {
        collect(true);
        filteredAny = out.hasExact;
        out.suppressKatakana = filteredAny;
      }
      if (!filteredAny) {
        out.hasExact = false;
        out.results.clear();
        collect(false);
      }
      if (hasExactGroup) {
        const uint32_t clampedEnd = std::min(exactEnd, wordCount);
        for (uint32_t i = exactFirst; i < clampedEnd; ++i) {
          const auto surface = pooled(field<uint32_t>(wordStart + size_t(i) * 10));
          if (!surface.empty() && (!out.suppressKatakana || surface != hiddenKata))
            out.exact.emplace_back(surface);
        }
      }
    }
    return out;
  }

  struct BestSpan {
    int startKana = 0, endKana = 0, stepCost = 0;
    std::string text;
    bool dependent = false;
  };

  struct FastPathResult {
    bool ok = false, hasExactGroup = false;
    int totalCost = 0;
    std::string surface;
    std::vector<BestSpan> spans;
  };

  struct FastScratch {
    struct Node {
      int prev = -1;
      int startKana = 0, endKana = 0;
      uint32_t textOffset = 0;
      int stepCost = 0, totalCost = 0;
      uint16_t left = 0;
      bool wholeWord = false;
    };
    std::vector<int> prevStamp, prevNode, prevCost;
    std::vector<std::string_view> prevHint;
    std::vector<int> destStamp, destSlotIdx;
    int curPrevStamp = 0, curDestStamp = 0;
    std::vector<Node> pool;
    std::vector<std::vector<std::pair<int, int>>> states;
    std::string digitScratch;

    void ensureDim(uint32_t dim) {
      if (prevStamp.size() == dim)
        return;
      prevStamp.assign(dim, 0);
      prevNode.assign(dim, -1);
      prevCost.assign(dim, 0);
      prevHint.assign(dim, {});
      destStamp.assign(dim, 0);
      destSlotIdx.assign(dim, 0);
      curPrevStamp = 0;
      curDestStamp = 0;
    }
  };

  // Single-best Viterbi over the FJA1 lattice with reusable scratch buffers for
  // fast typo-window diagnosis and variant evaluation (no N-best search).
  FastPathResult fastBestPath(std::string_view kana, FastScratch &sc, bool wantSpans) const {
    FastPathResult out;
    if (!data || kana.empty() || (kana.size() % 3) != 0)
      return out;
    const size_t n = kana.size();
    const size_t nk = n / 3;
    sc.ensureDim(dimension);
    sc.pool.clear();
    sc.pool.reserve(nk * 16 + 16);
    sc.pool.push_back(FastScratch::Node{}); // 0 = BOS
    if (sc.states.size() < nk + 1)
      sc.states.resize(nk + 1);
    for (size_t i = 0; i <= nk; ++i)
      sc.states[i].clear();
    sc.states[0].push_back({0, 0});

    const bool pastClause =
        n >= 3 && (kana.compare(n - 3, 3, "\xe3\x81\x9f") == 0 ||
                   kana.compare(n - 3, 3, "\xe3\x81\xa0") == 0);

    auto findGroupIn = [&](std::string_view prefix, uint32_t lo, uint32_t hi) -> uint32_t {
      while (lo < hi) {
        const uint32_t mid = lo + (hi - lo) / 2;
        if (key(mid) < prefix)
          lo = mid + 1;
        else
          hi = mid;
      }
      return lo;
    };
    auto verbHint = [&](int nodeIdx) -> std::string_view {
      const auto &node = sc.pool[nodeIdx];
      if (node.prev < 0 || !sc.pool[node.prev].textOffset || !node.textOffset)
        return {};
      const std::string_view particle = pooled(node.textOffset);
      const std::string_view noun = pooled(sc.pool[node.prev].textOffset);
      if (particle == "\xe3\x81\x8c") {
        if (noun == "\xe9\x9b\xa8" || noun == "\xe9\x9b\xaa" ||
            noun == "\xe9\x9c\x9c" || noun == "\xe9\x9b\xb9")
          return "\xe9\x99\x8d";
      } else if (particle == "\xe3\x82\x92") {
        if (noun == "\xe6\x89\x8b" || noun == "\xe6\x97\x97")
          return "\xe6\x8c\xaf";
        if (noun == "\xe5\x86\x99\xe7\x9c\x9f" || noun == "\xe5\x8b\x95\xe7\x94\xbb")
          return "\xe6\x92\xae";
      }
      return {};
    };
    auto isAllDigits = [](std::string_view label) {
      if (label.empty())
        return false;
      for (char c : label)
        if (c < '0' || c > '9')
          return false;
      return true;
    };
    auto compoundPiece = [](std::string_view label, std::string &scratch) -> std::string_view {
      static const char *kanji[10] = {
          "\xe3\x80\x87", "\xe4\xb8\x80", "\xe4\xba\x8c", "\xe4\xb8\x89", "\xe5\x9b\x9b",
          "\xe4\xba\x94", "\xe5\x85\xad", "\xe4\xb8\x83", "\xe5\x85\xab", "\xe4\xb9\x9d"};
      scratch.clear();
      scratch.reserve(label.size() * 3);
      for (char c : label)
        scratch += kanji[c - '0'];
      return scratch;
    };

    const std::string hiddenKata = colloquialKatakana(kana);
    constexpr int kInf = 1000000000;
    for (size_t s = 0; s < nk; ++s) {
      const auto &src = sc.states[s];
      if (src.empty())
        continue;
      auto [lo, rangeHi] = rangeFor(kana.substr(s * 3, 3));
      if (lo >= rangeHi)
        continue;
      // Bump prevStamp once per start position so best predecessor per `left` is shared
      // across all matching spans opening at `s`.
      if (++sc.curPrevStamp == 0) {
        std::fill(sc.prevStamp.begin(), sc.prevStamp.end(), 0);
        sc.curPrevStamp = 1;
      }
      for (size_t e = s + 1; e <= nk; ++e) {
        const std::string_view prefix = kana.substr(s * 3, (e - s) * 3);
        const uint32_t idx = findGroupIn(prefix, lo, rangeHi);
        lo = idx;
        if (idx == rangeHi)
          break;
        const std::string_view found = key(idx);
        if (found.size() < prefix.size() || found.compare(0, prefix.size(), prefix) != 0)
          break;
        if (found != prefix)
          continue;
        const size_t group = groupStart + size_t(idx) * 8;
        const uint32_t firstTok = field<uint32_t>(group + 4);
        const uint32_t clampedEnd = std::min(field<uint32_t>(group + 12), wordCount);
        const bool wholeWord = (s == 0 && e == nk);
        const bool partialStart = (s == 0 && e < nk);
        const bool partialEnd = (s > 0 && e == nk);
        if (wholeWord)
          out.hasExactGroup = true;

        auto &dest = sc.states[e];
        if (++sc.curDestStamp == 0) {
          std::fill(sc.destStamp.begin(), sc.destStamp.end(), 0);
          sc.curDestStamp = 1;
        }
        for (size_t di = 0; di < dest.size(); ++di) {
          sc.destStamp[dest[di].first] = sc.curDestStamp;
          sc.destSlotIdx[dest[di].first] = static_cast<int>(di);
        }

        for (uint32_t i = firstTok; i < clampedEnd; ++i) {
          const size_t word = wordStart + size_t(i) * 10;
          const uint32_t textOffset = field<uint32_t>(word);
          const int left = field<uint16_t>(word + 4), right = field<uint16_t>(word + 6);
          const int wcost = field<int16_t>(word + 8);
          if (left >= static_cast<int>(dimension) || right >= static_cast<int>(dimension))
            continue;
          if (sc.prevStamp[left] != sc.curPrevStamp) {
            sc.prevStamp[left] = sc.curPrevStamp;
            int bestPrev = -1, bestCost = kInf;
            for (const auto &[prevRight, prevIdx] : src) {
              const int tr = connection(prevRight, left);
              if (tr >= 30000)
                continue;
              const auto &pnode = sc.pool[prevIdx];
              int tot = pnode.totalCost + tr;
              if (pastClause && prevRight >= 1909 && prevRight <= 1918 &&
                  left >= 1851 && left <= 1929 && pnode.prev >= 0) {
                const uint32_t prevText = sc.pool[pnode.prev].textOffset;
                const std::string_view before = prevText ? pooled(prevText) : std::string_view();
                if (before.empty() || before == "\xe3\x81\xaf" || before == "\xe3\x82\x82") {
                  const int clauseStart = connection(0, left);
                  tot = pnode.totalCost + std::min(tr, clauseStart) - 1800;
                }
              }
              if (tot < bestCost) {
                bestCost = tot;
                bestPrev = prevIdx;
              }
            }
            sc.prevNode[left] = bestPrev;
            sc.prevCost[left] = bestCost;
            sc.prevHint[left] = bestPrev >= 0 ? verbHint(bestPrev) : std::string_view{};
          }
          const int prevIdx = sc.prevNode[left];
          if (prevIdx < 0)
            continue;
          const std::string_view rawLabel = pooled(textOffset);
          if (wholeWord && !hiddenKata.empty() && rawLabel == hiddenKata)
            continue;
          int total = sc.prevCost[left] + wcost + ((partialEnd && trailingPrefix(right)) ? 4000 : 0);
          if (partialStart && dependentStart(left)) {
            total += 4000;
          } else if (left == 2011 && !rawLabel.empty() &&
                     isAsciiPunct(static_cast<unsigned char>(rawLabel[0])) &&
                     sc.pool[prevIdx].prev < 0) {
            total += 2400;
          }
          const std::string_view hint = sc.prevHint[left];
          if (!hint.empty() && rawLabel.size() >= hint.size() &&
              rawLabel.compare(0, hint.size(), hint) == 0) {
            total -= 1000;
          }
          const int stepCost = total - sc.pool[prevIdx].totalCost;
          if (sc.destStamp[right] == sc.curDestStamp) {
            const int slotIdx = sc.destSlotIdx[right];
            const int existing = dest[slotIdx].second;
            if (total >= sc.pool[existing].totalCost)
              continue;
            const int newIdx = static_cast<int>(sc.pool.size());
            sc.pool.push_back(FastScratch::Node{prevIdx, static_cast<int>(s), static_cast<int>(e),
                                                textOffset, stepCost, total, static_cast<uint16_t>(left), wholeWord});
            dest[slotIdx].second = newIdx;
          } else {
            const int newIdx = static_cast<int>(sc.pool.size());
            sc.pool.push_back(FastScratch::Node{prevIdx, static_cast<int>(s), static_cast<int>(e),
                                                textOffset, stepCost, total, static_cast<uint16_t>(left), wholeWord});
            sc.destStamp[right] = sc.curDestStamp;
            sc.destSlotIdx[right] = static_cast<int>(dest.size());
            dest.push_back({right, newIdx});
          }
        }
      }
    }

    int bestEnd = -1, bestCost = kInf, bestEos = 0;
    for (const auto &[prevRight, prevIdx] : sc.states[nk]) {
      const int tr = connection(prevRight, 0);
      if (tr >= 30000)
        continue;
      const int tot = sc.pool[prevIdx].totalCost + tr;
      if (tot < bestCost) {
        bestCost = tot;
        bestEnd = prevIdx;
        bestEos = tr;
      }
    }
    if (bestEnd < 0)
      return out;

    out.ok = true;
    out.totalCost = bestCost;
    std::vector<int> chain;
    for (int cur = bestEnd; cur > 0; cur = sc.pool[cur].prev)
      chain.push_back(cur);
    std::reverse(chain.begin(), chain.end());
    if (wantSpans)
      out.spans.reserve(chain.size());
    for (size_t i = 0; i < chain.size(); ++i) {
      const auto &nd = sc.pool[chain[i]];
      const std::string_view rawLabel = pooled(nd.textOffset);
      const std::string_view label =
          (!nd.wholeWord && isAllDigits(rawLabel)) ? compoundPiece(rawLabel, sc.digitScratch)
                                                   : rawLabel;
      out.surface.append(label);
      if (wantSpans) {
        const int effStep = nd.stepCost + (i + 1 == chain.size() ? bestEos : 0);
        out.spans.push_back(BestSpan{nd.startKana + 1, nd.endKana, effStep,
                                     std::string(label), dependentStart(nd.left)});
      }
    }
    return out;
  }
};

// The dictionary lattice of one reading with every edge priced by the model.
struct Scored {
  std::vector<Edge> edges;
  std::vector<float> costs;
  LatticeIndex byFirst;
  std::u32string kana;
};

struct ReadOnlyView {
  const uint8_t *data = nullptr;
  size_t size = 0;
  ReadOnlyView() = default;
  ReadOnlyView(const ReadOnlyView &) = delete;
  ReadOnlyView &operator=(const ReadOnlyView &) = delete;
  ~ReadOnlyView() { reset(); }
  void reset() {
    if (data) {
      unmapResource(data, size);
      data = nullptr;
    }
    size = 0;
  }
  bool map(const fs::path &path, size_t expectedSize) {
    reset();
    return mapResource(path, expectedSize, expectedSize, data, size);
  }
};

class Reranker {
  std::shared_ptr<const JapaneseLattice> lattice;
  // Declared before `model` so `model` is destroyed before the mapped file is unmapped.
  ReadOnlyView modelView;
  shuntelligence::Runtime model;

  struct CachedRescore {
    std::string reading;
    std::string context;
    std::u32string draft;
    Scored scored;
    bool directDraft = false;
    bool hasBest = false;
    std::u32string bestSurface;
    double bestCost = missingPath;
  };
  static constexpr size_t maxRescoreCache = 64;
  std::vector<std::unique_ptr<CachedRescore>> rescoreCache;

  CachedRescore *lookupOrRescore(std::string_view reading, std::string_view context,
                                 const std::u32string &draft, bool skipDirectEmptyContext) {
    for (size_t i = 0; i < rescoreCache.size(); ++i) {
      auto &item = rescoreCache[i];
      if (item->reading == reading && item->context == context && item->draft == draft) {
        if (skipDirectEmptyContext && context.empty() && item->directDraft)
          return nullptr;
        if (i > 0) {
          auto hit = std::move(rescoreCache[i]);
          rescoreCache.erase(rescoreCache.begin() + static_cast<ptrdiff_t>(i));
          rescoreCache.insert(rescoreCache.begin(), std::move(hit));
        }
        return rescoreCache.front().get();
      }
    }
    auto entry = std::make_unique<CachedRescore>();
    if (!edges(reading, entry->scored))
      return nullptr;
    const bool isDirect = std::any_of(entry->scored.edges.begin(), entry->scored.edges.end(), [&](const Edge &edge) {
      return edge.start == 0 && edge.end == static_cast<int>(entry->scored.kana.size()) &&
             edge.surface == draft;
    });
    if (skipDirectEmptyContext && context.empty() && isDirect)
      return nullptr;
    if (!rescore(context, draft, entry->scored))
      return nullptr;
    entry->reading.assign(reading.data(), reading.size());
    entry->context.assign(context.data(), context.size());
    entry->draft = draft;
    entry->directDraft = isDirect;
    if (rescoreCache.size() >= maxRescoreCache)
      rescoreCache.pop_back();
    rescoreCache.insert(rescoreCache.begin(), std::move(entry));
    return rescoreCache.front().get();
  }

  bool edges(std::string_view reading, Scored &scored) {
    scored.kana = characters(reading);
    if (scored.kana.empty() || scored.kana.size() > maxReading ||
        std::any_of(scored.kana.begin(), scored.kana.end(), [](char32_t c) {
          return (c < 0x3041 || c > 0x3096) && c != 0x30fc;
        }))
      return false;
    scored.edges = lattice->edges(reading);
    return !scored.edges.empty();
  }

  bool rescore(std::string_view context, const std::u32string &draft, Scored &scored) {
    const auto prior = characters(context);
    std::vector<int> tokens, segments;
    auto append = [&](int token, int segment) { tokens.push_back(token); segments.push_back(segment); };
    const size_t start = prior.size() > maxContext ? prior.size() - maxContext : 0;
    for (size_t i = start; i < prior.size(); ++i)
      append(model.m.vid(prior[i]), 0);
    append(shuntelligence::separator, 0);
    const auto readingStart = static_cast<int>(tokens.size());
    for (const auto c : scored.kana)
      append(model.m.vid(c), 1);
    append(shuntelligence::separator, 2);
    // Guard the context bound here rather than rely on the header's fixed max_len.
    if (tokens.size() > size_t(model.m.max_len))
      return false;
    const size_t room = size_t(model.m.max_len) - tokens.size();
    const auto draftLimit = std::min({size_t(model.m.draft_max), draft.size(), room});
    for (size_t i = 0; i < draftLimit; ++i)
      append(model.m.vid(draft[i]), 2);

    shuntelligence::encode(&model, tokens, segments);
    std::vector<float> scores;
    shuntelligence::scores(&model, readingStart, static_cast<int>(scored.kana.size()), scored.edges, scores);
    scored.byFirst.assign(scored.kana.size(), {});
    scored.costs.resize(scored.edges.size());
    const int count = static_cast<int>(scored.kana.size());
    for (size_t i = 0; i < scored.edges.size(); ++i) {
      const auto &edge = scored.edges[i];
      float penalty = 0.0f;
      if (edge.start == 0 && prior.empty()) {
        // Mirror sentence(): dependent suffixes/particles cannot open a
        // standalone multi-token split (e.g. suffix 風[1949] + 致命 beating
        // 風致名), while non-empty left context allows clause continuations
        // (e.g. 東京 + に行きます, 田中 + さんは, 本 + を読む).
        if (edge.end < count && dependentStart(edge.left))
          penalty = dependentStartPenalty;
        else if (edge.left == 2011 && !edge.surface.empty() && edge.surface.front() < 0x80 &&
                 isAsciiPunct(static_cast<unsigned char>(edge.surface.front())))
          penalty = leadingPunctPenalty;
      }
      if (edge.start > 0 && edge.end == count && trailingPrefix(edge.right))
        penalty += trailingPrefixPenalty;
      scored.costs[i] = model.m.beta * edge.cost - 1000.0f * scores[i] + penalty;
      scored.byFirst[edge.start][edge.surface.front()].push_back(i);
    }
    const std::u32string_view kanaView(scored.kana);
    for (const auto &pair : readingBiasPairs) {
      const int length = static_cast<int>(pair.reading.size());
      for (int start = 0; start + length <= count; ++start) {
        if (kanaView.substr(static_cast<size_t>(start), static_cast<size_t>(length)) != pair.reading)
          continue;
        const int end = start + length;
        float bestKanaCost = std::numeric_limits<float>::infinity();
        const auto kanaGroup = scored.byFirst[start].find(pair.reading.front());
        if (kanaGroup != scored.byFirst[start].end()) {
          for (const size_t i : kanaGroup->second) {
            if (scored.edges[i].end == end && scored.edges[i].surface == pair.reading &&
                scored.costs[i] < bestKanaCost)
              bestKanaCost = scored.costs[i];
          }
        }
        if (!std::isfinite(bestKanaCost))
          continue;
        float bestOtherCost = std::numeric_limits<float>::infinity();
        for (const auto &[firstCh, group] : scored.byFirst[start]) {
          for (const size_t i : group) {
            if (scored.edges[i].end == end &&
                scored.edges[i].surface != pair.reading &&
                scored.edges[i].surface != pair.kanji &&
                scored.costs[i] < bestOtherCost)
              bestOtherCost = scored.costs[i];
          }
        }
        // If another distinct homophone (e.g. 二本 under 鉛筆を) already beats bare
        // hiragana on this span, do not inflate the primary kanji above it.
        if (bestOtherCost < bestKanaCost)
          continue;
        size_t primaryKanji = scored.edges.size();
        int primaryKanjiWeight = std::numeric_limits<int>::max();
        const auto kanjiGroup = scored.byFirst[start].find(pair.kanji.front());
        if (kanjiGroup != scored.byFirst[start].end()) {
          for (const size_t i : kanjiGroup->second) {
            if (scored.edges[i].end == end && scored.edges[i].surface == pair.kanji &&
                scored.edges[i].cost < primaryKanjiWeight) {
              primaryKanjiWeight = scored.edges[i].cost;
              primaryKanji = i;
            }
          }
        }
        if (primaryKanji < scored.edges.size()) {
          const float clamped = bestKanaCost - readingBiasMargin;
          if (scored.costs[primaryKanji] > clamped)
            scored.costs[primaryKanji] = clamped;
        }
      }
    }
    return true;
  }

  // Restrict Viterbi to paths whose surfaces spell this Finput candidate.
  double pathCost(const Scored &scored, const std::u32string &surface) const {
    std::vector<std::unordered_map<uint64_t, double>> states(scored.byFirst.size() + 1);
    states.front().emplace(0, 0);
    for (size_t start = 0; start < scored.byFirst.size(); ++start) {
      for (const auto &[state, cost] : states[start]) {
        const size_t offset = state >> 32;
        const int previous = static_cast<uint32_t>(state);
        if (offset >= surface.size())
          continue;
        const auto group = scored.byFirst[start].find(surface[offset]);
        if (group == scored.byFirst[start].end())
          continue;
        for (const auto i : group->second) {
          const auto &edge = scored.edges[i];
          if (surface.compare(offset, edge.surface.size(), edge.surface) != 0)
            continue;
          const int transition = lattice->connection(previous, edge.left);
          if (transition >= 30000)
            continue;
          const double total = cost + scored.costs[i] + model.m.gamma * transition;
          const uint64_t key = (uint64_t(offset + edge.surface.size()) << 32) | uint32_t(edge.right);
          auto [found, added] = states[edge.end].emplace(key, total);
          if (!added && total < found->second)
            found->second = total;
        }
      }
    }
    double best = missingPath;
    for (const auto &[state, cost] : states.back()) {
      if ((state >> 32) != surface.size())
        continue;
      const int transition = lattice->connection(static_cast<uint32_t>(state), 0);
      if (transition < 30000)
        best = std::min(best, cost + model.m.gamma * transition);
    }
    return best;
  }

  // The unrestricted counterpart: whatever the model considers the reading's
  // best conversion, which for a kana-only dictionary entry is its kanji form.
  std::u32string bestPath(const Scored &scored, double &best) const {
    const size_t count = scored.kana.size();
    const uint32_t dim = lattice->posDimension();
    struct ActiveState {
      int right;
      double cost;
      int edgeIdx;
      int prevRight;
    };
    std::vector<std::vector<ActiveState>> layers(count + 1);
    layers[0].push_back({0, 0.0, -1, -1});
    std::vector<int> stamp(dim, 0), destStamp(dim, 0), slotIdx(dim, 0);
    std::vector<double> bestLeftCost(dim);
    std::vector<int> bestLeftPrev(dim);
    int curStamp = 0, curDestStamp = 0;

    // Group edges by start once (avoid iterating unordered_map buckets).
    std::vector<std::vector<size_t>> byStart(count);
    for (size_t i = 0; i < scored.edges.size(); ++i)
      byStart[scored.edges[i].start].push_back(i);

    std::vector<std::vector<size_t>> byEnd(count + 1);
    std::vector<size_t> touchedEnds;
    for (size_t start = 0; start < count; ++start) {
      const auto &cur = layers[start];
      if (cur.empty() || byStart[start].empty())
        continue;
      // Pre-compute best predecessor for each distinct edge.left at this start.
      ++curStamp;
      touchedEnds.clear();
      for (size_t i : byStart[start]) {
        const auto &edge = scored.edges[i];
        const int left = edge.left;
        if (byEnd[edge.end].empty())
          touchedEnds.push_back(edge.end);
        byEnd[edge.end].push_back(i);
        if (stamp[left] == curStamp)
          continue;
        stamp[left] = curStamp;
        double minC = missingPath;
        int minPrev = -1;
        for (const auto &st : cur) {
          const int transition = lattice->connection(st.right, left);
          if (transition >= 30000)
            continue;
          const double c = st.cost + model.m.gamma * transition;
          if (c < minC) {
            minC = c;
            minPrev = st.right;
          }
        }
        bestLeftCost[left] = minC;
        bestLeftPrev[left] = minPrev;
      }
      // Relax edges grouped by end position using a flat stamp table per end in O(1).
      for (size_t endPos : touchedEnds) {
        auto &dst = layers[endPos];
        ++curDestStamp;
        for (size_t di = 0; di < dst.size(); ++di) {
          destStamp[dst[di].right] = curDestStamp;
          slotIdx[dst[di].right] = static_cast<int>(di);
        }
        for (size_t i : byEnd[endPos]) {
          const auto &edge = scored.edges[i];
          if (bestLeftPrev[edge.left] < 0)
            continue;
          const double total = bestLeftCost[edge.left] + scored.costs[i];
          if (destStamp[edge.right] == curDestStamp) {
            auto &st = dst[slotIdx[edge.right]];
            if (total < st.cost) {
              st.cost = total;
              st.edgeIdx = static_cast<int>(i);
              st.prevRight = bestLeftPrev[edge.left];
            }
          } else {
            destStamp[edge.right] = curDestStamp;
            slotIdx[edge.right] = static_cast<int>(dst.size());
            dst.push_back({edge.right, total, static_cast<int>(i), bestLeftPrev[edge.left]});
          }
        }
        byEnd[endPos].clear();
      }
    }
    best = missingPath;
    int right = -1;
    for (const auto &st : layers.back()) {
      const int transition = lattice->connection(st.right, 0);
      if (transition >= 30000)
        continue;
      const double total = st.cost + model.m.gamma * transition;
      if (total < best) {
        best = total;
        right = st.right;
      }
    }
    std::u32string text;
    for (size_t position = count; right >= 0 && position > 0;) {
      int edgeIdx = -1, prevRight = -1;
      for (const auto &st : layers[position]) {
        if (st.right == right) {
          edgeIdx = st.edgeIdx;
          prevRight = st.prevRight;
          break;
        }
      }
      if (edgeIdx < 0)
        break;
      const auto &edge = scored.edges[edgeIdx];
      text.insert(0, edge.surface);
      position = edge.start;
      right = prevRight;
    }
    return text;
  }

public:
  bool load(const fs::path &modelPath, std::shared_ptr<const JapaneseLattice> sharedLattice) {
    if (!sharedLattice)
      return false;
    if (!modelView.map(modelPath, modelSize) || !model.load(modelView.data, modelView.size)) {
      modelView.reset();
      return false;
    }
    lattice = std::move(sharedLattice);
    rescoreCache.clear();
    return true;
  }

  std::vector<double> score(std::string_view reading, std::string_view context,
                            const std::vector<std::u32string> &candidates,
                            std::u32string *bestSurface = nullptr,
                            double *bestCost = nullptr,
                            bool skipDirectEmptyContext = true, std::u32string_view right = {}) {
    if (candidates.empty())
      return {};
    // The draft is an encoder hint only. Keep the lattice and output
    // restricted to the actual reading, including for synthesized paths.
    auto *cached = right.empty()
        ? lookupOrRescore(reading, context, candidates.front(), skipDirectEmptyContext)
        : lookupOrRescore(reading, context, candidates.front() + std::u32string(right), false);
    if (!cached)
      return {};
    std::vector<double> result;
    result.reserve(candidates.size());
    for (const auto &candidate : candidates)
      result.push_back(pathCost(cached->scored, candidate));
    if (bestSurface && bestCost) {
      if (!cached->hasBest) {
        cached->bestSurface = bestPath(cached->scored, cached->bestCost);
        cached->hasBest = true;
      }
      *bestSurface = cached->bestSurface;
      *bestCost = cached->bestCost;
    }
    return result;
  }

  bool convert(std::string_view reading, std::string_view context, const std::u32string &draft,
               std::u32string &text, double &best, double &draftCost) {
    auto *cached = lookupOrRescore(reading, context, draft, false);
    if (!cached)
      return false;
    if (!cached->hasBest) {
      cached->bestSurface = bestPath(cached->scored, cached->bestCost);
      cached->hasBest = true;
    }
    text = cached->bestSurface;
    best = cached->bestCost;
    draftCost = pathCost(cached->scored, draft);
    return !text.empty();
  }

  bool diagnose(std::string_view reading, std::string_view context,
                const std::u32string &firstSurface, const std::u32string &expectedSurface,
                Diagnosis &out) {
    auto *cached = lookupOrRescore(reading, context, firstSurface, false);
    if (!cached)
      return false;
    if (!cached->hasBest) {
      cached->bestSurface = bestPath(cached->scored, cached->bestCost);
      cached->hasBest = true;
    }
    out.bestSurface = utf8(cached->bestSurface);
    out.bestCost = cached->bestCost;
    out.firstCost = pathCost(cached->scored, firstSurface);
    out.expectedCost = pathCost(cached->scored, expectedSurface);
    if (!context.empty()) {
      auto *neutral = lookupOrRescore(reading, "", firstSurface, false);
      if (neutral) {
        out.neutralFirstCost = pathCost(neutral->scored, firstSurface);
        out.neutralExpectedCost = pathCost(neutral->scored, expectedSurface);
      } else {
        out.neutralFirstCost = missingPath;
        out.neutralExpectedCost = missingPath;
      }
    } else {
      out.neutralFirstCost = out.firstCost;
      out.neutralExpectedCost = out.expectedCost;
    }
    return true;
  }
};

struct CachedSentence {
  std::string kana;
  std::shared_ptr<const JapaneseLattice::SentenceResult> result;
};

struct Manager {
  std::mutex lifecycleMutex;
  std::atomic<bool> latticeReady{false}, ready{false};
  // The broker may serve keys before its deferred startup task runs.
  std::atomic<bool> latticePending{true};
  std::mutex mutex;
  std::shared_ptr<const JapaneseLattice> lattice;
  std::unique_ptr<Reranker> reranker;
  static constexpr size_t maxSentenceCache = 32;
  std::vector<CachedSentence> sentenceCache;
  zhLm::detail::FileStamp latticeStamp, modelStamp;
  std::thread loader;
  ~Manager() { if (loader.joinable()) loader.join(); }
};

Manager &manager() {
  static Manager state;
  return state;
}

int luaReady(lua_State *L) {
  zhLm::detail::luaApi().pushboolean(L, isReady());
  return 1;
}

int luaLatticePending(lua_State *L) {
  zhLm::detail::luaApi().pushboolean(L, manager().latticePending.load(std::memory_order_acquire));
  return 1;
}

int luaLatticeReady(lua_State *L) {
  zhLm::detail::luaApi().pushboolean(L, isLatticeReady());
  return 1;
}

int luaSentence(lua_State *L) {
  auto &lua = zhLm::detail::luaApi();
  if (!isLatticeReady() || lua.gettop(L) < 1 || lua.type(L, 1) != zhLm::detail::kLuaTString)
    return 0;
  size_t length = 0;
  const char *raw = lua.tolstring(L, 1, &length);
  std::shared_ptr<const JapaneseLattice> lattice;
  std::shared_ptr<const JapaneseLattice::SentenceResult> cached;
  const std::string_view kana(raw ? raw : "", length);
  {
    auto &state = manager();
    std::lock_guard<std::mutex> lock(state.mutex);
    lattice = state.lattice;
    if (lattice) {
      for (size_t i = 0; i < state.sentenceCache.size(); ++i) {
        auto &entry = state.sentenceCache[i];
        if (entry.kana == kana) {
          cached = entry.result;
          if (i > 0) {
            auto hit = std::move(state.sentenceCache[i]);
            state.sentenceCache.erase(state.sentenceCache.begin() + static_cast<ptrdiff_t>(i));
            state.sentenceCache.insert(state.sentenceCache.begin(), std::move(hit));
          }
          break;
        }
      }
    }
  }
  if (!lattice)
    return 0;
  try {
    if (!cached) {
      auto computed = std::make_shared<JapaneseLattice::SentenceResult>(lattice->sentence(kana));
      auto &state = manager();
      std::lock_guard<std::mutex> lock(state.mutex);
      if (state.lattice == lattice) {
        for (size_t i = 0; i < state.sentenceCache.size(); ++i) {
          if (state.sentenceCache[i].kana == kana) {
            state.sentenceCache.erase(state.sentenceCache.begin() + static_cast<ptrdiff_t>(i));
            break;
          }
        }
        if (state.sentenceCache.size() >= Manager::maxSentenceCache)
          state.sentenceCache.pop_back();
        state.sentenceCache.insert(state.sentenceCache.begin(),
                                   CachedSentence{std::string(kana), computed});
      }
      cached = std::move(computed);
    }
    const auto &out = *cached;
    if (out.hasExact) {
      lua.createtable(L, static_cast<int>(out.results.size()), 0);
      for (size_t i = 0; i < out.results.size(); ++i) {
        lua.pushlstring(L, out.results[i].data(), out.results[i].size());
        lua.rawseti(L, -2, static_cast<long long>(i + 1));
      }
      lua.createtable(L, 0, static_cast<int>(out.exact.size()));
      for (const auto &surface : out.exact) {
        lua.pushlstring(L, surface.data(), surface.size());
        lua.pushboolean(L, 1);
        lua.rawset(L, -3);
      }
    } else {
      lua.pushnil(L);
      lua.pushnil(L);
    }
    if (out.hasExact)
      lua.pushnumber(L, out.exactCost);
    else
      lua.pushnil(L);
    lua.pushboolean(L, out.suppressKatakana ? 1 : 0);
    return 4;
  } catch (...) { return 0; }
}

int luaScore(lua_State *L) {
  auto &lua = zhLm::detail::luaApi();
  if (!isReady() || lua.gettop(L) < 3 || lua.type(L, 1) != zhLm::detail::kLuaTString ||
      lua.type(L, 2) != zhLm::detail::kLuaTString || lua.type(L, 3) != zhLm::detail::kLuaTTable)
    return 0;
  try {
    auto stringAt = [&](int index) {
      size_t length = 0;
      const auto *text = lua.tolstring(L, index, &length);
      return std::string_view(text ? text : "", length);
    };
    const auto reading = stringAt(1), prior = stringAt(2);
    const auto count = std::min<size_t>(lua.rawlen(L, 3), maxCandidates);
    const auto right = lua.gettop(L) >= 5 && lua.type(L, 5) == zhLm::detail::kLuaTString
                           ? stringAt(5) : std::string_view{};
    if (right.size() > 4 * maxRightChars) return 0;
    const bool skipDirect = lua.gettop(L) < 4 || lua.toboolean(L, 4) != 0;
    if (reading.size() > 3 * maxReading || prior.size() > 16 * maxContext)
      return 0;
    std::vector<std::u32string> candidates;
    candidates.reserve(count);
    for (size_t i = 1; i <= count; ++i) {
      lua.rawgeti(L, 3, static_cast<long long>(i));
      const auto text = stringAt(-1);
      candidates.push_back(text.size() <= 1024 ? characters(text) : std::u32string());
      lua.settop(L, -2);
    }
    std::vector<double> scores;
    std::u32string bestSurface;
    double bestCost = missingPath;
    {
      auto &state = manager();
      std::lock_guard<std::mutex> lock(state.mutex);
      if (!state.reranker)
        return 0;
      scores = state.reranker->score(reading, prior, candidates, &bestSurface, &bestCost, skipDirect, characters(right));
    }
    if (scores.empty())
      return 0;
    lua.createtable(L, static_cast<int>(scores.size()), 0);
    for (size_t i = 0; i < scores.size(); ++i) {
      lua.pushnumber(L, scores[i]);
      lua.rawseti(L, -2, static_cast<long long>(i + 1));
    }
    if (!bestSurface.empty() && std::isfinite(bestCost)) {
      const auto bestText = utf8(bestSurface);
      lua.pushlstring(L, bestText.data(), bestText.size());
      lua.pushnumber(L, bestCost);
      return 3;
    }
    return 1;
  } catch (...) { return 0; }
}

// convert(kana, context, draft) -> text, best cost, draft cost
int luaConvert(lua_State *L) {
  auto &lua = zhLm::detail::luaApi();
  if (!isReady() || lua.gettop(L) < 3 || lua.type(L, 1) != zhLm::detail::kLuaTString ||
      lua.type(L, 2) != zhLm::detail::kLuaTString || lua.type(L, 3) != zhLm::detail::kLuaTString)
    return 0;
  try {
    auto stringAt = [&](int index) {
      size_t length = 0;
      const auto *text = lua.tolstring(L, index, &length);
      return std::string_view(text ? text : "", length);
    };
    const auto reading = stringAt(1), prior = stringAt(2), draft = stringAt(3);
    std::u32string surface;
    double best = missingPath, draftCost = missingPath;
    bool ok;
    {
      auto &state = manager();
      std::lock_guard<std::mutex> lock(state.mutex);
      if (!state.reranker)
        return 0;
      ok = state.reranker->convert(reading, prior, characters(draft), surface, best, draftCost);
    }
    if (!ok)
      return 0;
    const auto text = utf8(surface);
    lua.pushlstring(L, text.data(), text.size());
    lua.pushnumber(L, best);
    lua.pushnumber(L, draftCost);
    return 3;
  } catch (...) { return 0; }
}

// sentence_spans(kana) -> totalCost, surface, hasExactGroup, spans
// Each span is {start = 1-based kana index, finish = 1-based inclusive end, cost = stepCost}.
int luaSentenceSpans(lua_State *L) {
  auto &lua = zhLm::detail::luaApi();
  if (!isLatticeReady() || lua.gettop(L) < 1 || lua.type(L, 1) != zhLm::detail::kLuaTString)
    return 0;
  size_t length = 0;
  const char *raw = lua.tolstring(L, 1, &length);
  if (!raw || length == 0 || length > 3 * maxReading || (length % 3) != 0)
    return 0;
  std::shared_ptr<const JapaneseLattice> lattice;
  {
    auto &state = manager();
    std::lock_guard<std::mutex> lock(state.mutex);
    lattice = state.lattice;
  }
  if (!lattice)
    return 0;
  try {
    thread_local JapaneseLattice::FastScratch scratch;
    const auto res = lattice->fastBestPath(std::string_view(raw, length), scratch, true);
    if (!res.ok)
      return 0;
    lua.pushnumber(L, res.totalCost);
    lua.pushlstring(L, res.surface.data(), res.surface.size());
    lua.pushboolean(L, res.hasExactGroup ? 1 : 0);
    lua.createtable(L, static_cast<int>(res.spans.size()), 0);
    for (size_t i = 0; i < res.spans.size(); ++i) {
      const auto &sp = res.spans[i];
      lua.createtable(L, 0, 5);
      lua.pushinteger(L, sp.startKana);
      lua.setfield(L, -2, "start");
      lua.pushinteger(L, sp.endKana);
      lua.setfield(L, -2, "finish");
      lua.pushnumber(L, sp.stepCost);
      lua.setfield(L, -2, "cost");
      lua.pushlstring(L, sp.text.data(), sp.text.size());
      lua.setfield(L, -2, "text");
      lua.pushboolean(L, sp.dependent ? 1 : 0);
      lua.setfield(L, -2, "dependent");
      lua.rawseti(L, -2, static_cast<long long>(i + 1));
    }
    return 4;
  } catch (...) { return 0; }
}

// eval_variants(kanas, penalties, max_score[, max_raw_cost]) -> best_index, best_raw_cost, best_surface
int luaEvalVariants(lua_State *L) {
  auto &lua = zhLm::detail::luaApi();
  if (!isLatticeReady() || lua.gettop(L) < 3 ||
      lua.type(L, 1) != zhLm::detail::kLuaTTable ||
      lua.type(L, 2) != zhLm::detail::kLuaTTable)
    return 0;
  int okNum = 0;
  const double maxScore = lua.tonumberx(L, 3, &okNum);
  if (!okNum)
    return 0;
  int okRaw = 0;
  const double maxRawCost = lua.gettop(L) >= 4 ? lua.tonumberx(L, 4, &okRaw) : 0.0;
  const size_t count = std::min<size_t>(lua.rawlen(L, 1), 32);
  if (count == 0)
    return 0;
  std::shared_ptr<const JapaneseLattice> lattice;
  {
    auto &state = manager();
    std::lock_guard<std::mutex> lock(state.mutex);
    lattice = state.lattice;
  }
  if (!lattice)
    return 0;
  try {
    thread_local JapaneseLattice::FastScratch scratch;
    size_t bestIdx = 0;
    double bestScore = maxScore;
    int bestRawCost = 0;
    std::string bestSurface;
    for (size_t i = 1; i <= count; ++i) {
      lua.rawgeti(L, 1, static_cast<long long>(i));
      size_t len = 0;
      const char *str = lua.type(L, -1) == zhLm::detail::kLuaTString
                            ? lua.tolstring(L, -1, &len) : nullptr;
      std::string_view kana(str ? str : "", len);
      lua.settop(L, -2);
      if (kana.empty() || kana.size() > 3 * maxReading || (kana.size() % 3) != 0)
        continue;
      lua.rawgeti(L, 2, static_cast<long long>(i));
      int okPen = 0;
      const double pen = lua.tonumberx(L, -1, &okPen);
      lua.settop(L, -2);
      const double penalty = okPen ? pen : 0.0;
      const auto res = lattice->fastBestPath(kana, scratch, false);
      if (!res.ok)
        continue;
      if (okRaw && static_cast<double>(res.totalCost) > maxRawCost)
        continue;
      const double score = static_cast<double>(res.totalCost) + penalty;
      if (score < bestScore) {
        bestScore = score;
        bestIdx = i;
        bestRawCost = res.totalCost;
        bestSurface = res.surface;
      }
    }
    if (bestIdx == 0)
      return 0;
    lua.pushinteger(L, static_cast<long long>(bestIdx));
    lua.pushnumber(L, bestRawCost);
    lua.pushlstring(L, bestSurface.data(), bestSurface.size());
    return 3;
  } catch (...) { return 0; }
}

} // namespace

void joinLoader(Manager &state) {
  if (state.loader.joinable())
    state.loader.join();
}

void shutdown() {
  auto &state = manager();
  std::lock_guard<std::mutex> lifecycleLock(state.lifecycleMutex);
  joinLoader(state);
  state.latticePending = false;
  std::lock_guard<std::mutex> lock(state.mutex);
  state.ready.store(false, std::memory_order_release);
  state.latticeReady.store(false, std::memory_order_release);
  state.reranker.reset();
  state.lattice.reset();
  state.sentenceCache.clear();
  state.modelStamp = {};
  state.latticeStamp = {};
}

void startLoad(const fs::path &directory, bool synchronous) {
  auto &state = manager();
  std::lock_guard<std::mutex> lifecycleLock(state.lifecycleMutex);
  joinLoader(state);

  const auto latticePath = directory / L"finput-ja-v1.bin";
  const auto modelPath = directory / L"finput-ja-s9.bin";
  const auto newLatticeStamp = zhLm::detail::stampFile(latticePath);
  const auto newModelStamp = zhLm::detail::stampFile(modelPath);

  std::shared_ptr<const JapaneseLattice> currentLattice;
  bool latticeSame = false;
  bool modelSame = false;
  {
    std::lock_guard<std::mutex> lock(state.mutex);
    if (state.lattice && newLatticeStamp.valid && state.latticeStamp == newLatticeStamp) {
      latticeSame = true;
      currentLattice = state.lattice;
      modelSame = state.reranker && state.ready.load(std::memory_order_acquire) &&
                  newModelStamp.valid && state.modelStamp == newModelStamp;
    } else {
      state.latticePending = newLatticeStamp.valid;
      state.ready.store(false, std::memory_order_release);
      state.latticeReady.store(false, std::memory_order_release);
      state.reranker.reset();
      state.lattice.reset();
      state.sentenceCache.clear();
      state.modelStamp = {};
      state.latticeStamp = {};
    }
  }

  if (!newLatticeStamp.valid)
    return;
  if (latticeSame && (!newModelStamp.valid || modelSame)) {
    if (!newModelStamp.valid) {
      std::lock_guard<std::mutex> lock(state.mutex);
      state.ready.store(false, std::memory_order_release);
      state.reranker.reset();
      state.modelStamp = {};
    }
    return;
  }

  if (!modelSame) {
    std::lock_guard<std::mutex> lock(state.mutex);
    state.ready.store(false, std::memory_order_release);
    state.reranker.reset();
    state.modelStamp = {};
  }
  auto load = [latticePath, modelPath, newLatticeStamp, newModelStamp, latticeSame, modelSame,
               currentLattice, &state]() mutable {
    try {
      if (!latticeSame) {
        auto mapped = std::make_shared<JapaneseLattice>();
        if (!mapped->load(latticePath)) {
          state.latticePending = false;
          return;
        }
        {
          std::lock_guard<std::mutex> lock(state.mutex);
          state.lattice = mapped;
          state.latticeStamp = newLatticeStamp;
          state.latticeReady.store(true, std::memory_order_release);
          state.latticePending = false;
        }
        currentLattice = std::move(mapped);
      }
      if (!currentLattice || !newModelStamp.valid || modelSame)
        return;
      auto reranker = std::make_unique<Reranker>();
      if (reranker->load(modelPath, currentLattice)) {
        std::lock_guard<std::mutex> lock(state.mutex);
        state.reranker = std::move(reranker);
        state.modelStamp = newModelStamp;
        state.ready.store(true, std::memory_order_release);
      }
    } catch (...) { state.latticePending = false; }
  };
  if (synchronous) load();
  else {
    try { state.loader = std::thread(std::move(load)); }
    catch (...) { state.latticePending = false; }
  }
}

bool isReady() {
  return manager().ready.load(std::memory_order_acquire);
}

bool isLatticeReady() {
  return manager().latticeReady.load(std::memory_order_acquire);
}

bool convert(const std::string &reading, const std::string &context, const std::string &draft,
             std::string &text, double &best, double &draftCost) {
  auto &state = manager();
  if (!isReady())
    return false;
  std::lock_guard<std::mutex> lock(state.mutex);
  if (!state.reranker)
    return false;
  std::u32string surface;
  if (!state.reranker->convert(reading, context, characters(draft), surface, best, draftCost))
    return false;
  text = utf8(surface);
  return true;
}

bool diagnose(const std::string &reading, const std::string &context,
              const std::string &firstSurface, const std::string &expectedSurface,
              Diagnosis &out) {
  auto &state = manager();
  if (!isReady())
    return false;
  std::lock_guard<std::mutex> lock(state.mutex);
  if (!state.reranker)
    return false;
  return state.reranker->diagnose(reading, context, characters(firstSurface),
                                  characters(expectedSurface), out);
}

} // namespace jaLm

extern "C"
#ifdef _WIN32
__declspec(dllexport)
#endif
int luaopen_finput_ja_lm(lua_State *L) {
  auto &lua = zhLm::detail::luaApi();
  if (!lua.ensure())
    return 0;
  lua.createtable(L, 0, 8);
  lua.pushcclosure(L, jaLm::luaLatticePending, 0);
  lua.setfield(L, -2, "lattice_pending");
  lua.pushcclosure(L, jaLm::luaReady, 0);
  lua.setfield(L, -2, "ready");
  lua.pushcclosure(L, jaLm::luaLatticeReady, 0);
  lua.setfield(L, -2, "lattice_ready");
  lua.pushcclosure(L, jaLm::luaSentence, 0);
  lua.setfield(L, -2, "sentence");
  lua.pushcclosure(L, jaLm::luaScore, 0);
  lua.setfield(L, -2, "score");
  lua.pushcclosure(L, jaLm::luaConvert, 0);
  lua.setfield(L, -2, "convert");
  lua.pushcclosure(L, jaLm::luaSentenceSpans, 0);
  lua.setfield(L, -2, "sentence_spans");
  lua.pushcclosure(L, jaLm::luaEvalVariants, 0);
  lua.setfield(L, -2, "eval_variants");
  return 1;
}

#include "model.hpp"
namespace finput::model {
void start(const fs::path &dir, bool synchronous) {
  zhLm::startLoad(dir / "finput-zh-v1.safetensors");
  jaLm::startLoad(dir, synchronous);
  if(synchronous) zhLm::waitLoad();
}
Status status() {
  return {zhLm::isReady(), zhLm::isRerankerReady(), jaLm::isLatticeReady(), jaLm::isReady()};
}
void stop() {
  jaLm::shutdown();
  zhLm::reset();
}
}
