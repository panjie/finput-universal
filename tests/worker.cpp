#include "channel.hpp"
#include "wire.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <random>
#include <stdexcept>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

using namespace finput;
using Clock = std::chrono::steady_clock;
namespace {
void check(bool ok, const char *message) {
  if (!ok)
    throw std::runtime_error(message);
}

// Spawn this test in place of the worker. Log the request before breaking
// the reply path so an accidental retry is observable.
int brokenWorker() {
  Request req{};
  if (transfer(0, &req, sizeof req, false) != sizeof req)
    return 2;
  std::ofstream(std::getenv("FINPUT_TEST_LOG"), std::ios::app) << char(req.key);
  if (req.key == 't')
    std::this_thread::sleep_for(std::chrono::seconds(10));
  if (req.key == 'm') {
    char invalid[] = "bad";
    transfer(0, invalid, sizeof invalid, true);
  }
  return 1;
}

void faults(const char *self, const std::string &worker) {
  auto log = std::string(std::getenv("HOME")) + "/received";
  setenv("FINPUT_TEST_LOG", log.c_str(), 1);
  std::string sent;
  for (char key : std::string_view("xtm")) {
    Channel channel;
    setenv("FINPUT_ENGINE", self, 1);
    sent += key;
    auto start = Clock::now();
    auto r = channel.request({1, Language::Chinese, Op::Key, uint32_t(key)});
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                       Clock::now() - start)
                       .count();
    check(!r, "accepted a broken worker reply");
    check(elapsed < 3000 && (key != 't' || elapsed >= 900),
          "worker timeout outside expected bounds");
    check(waitpid(-1, nullptr, WNOHANG) == -1 && errno == ECHILD,
          "worker not reaped");
    std::string received;
    std::ifstream(log) >> received;
    check(sent == received, "request lost or replayed after ambiguous failure");
    setenv("FINPUT_ENGINE", worker.c_str(), 1);
    auto recovered = channel.request({1, Language::Chinese, Op::Key, 'n'});
    check(recovered && recovered->handled && recovered->preedit == "n",
          "first key lost on restart");
    std::cout << "fault=" << key << " elapsed=" << elapsed << "ms, recovered\n";
  }
}

void coldSentence(Language lang, std::string_view keys) {
  Channel channel;
  std::string first;
  for (size_t i = 0; i < keys.size(); ++i) {
    auto start = Clock::now();
    auto r = channel.request({1, lang, Op::Key, uint32_t(keys[i])});
    check(r && r->handled && !r->preedit.empty() && r->commit.empty(),
          "composition interrupted");
    if (!i) {
      check(r->preedit == keys.substr(0, 1), "first key changed");
      std::cout << "cold " << keys.size() << " keys, first key "
                << std::chrono::duration<double, std::milli>(Clock::now() -
                                                             start)
                       .count()
                << "ms\n";
    }
    if (i + 1 == keys.size()) {
      check(!r->candidates.empty(), "empty long sentence");
      first = r->candidates.front();
    }
  }
  auto r = channel.request({1, lang, Op::Select, 0});
  check(r && r->handled && r->commit == first,
        "long sentence selected incorrectly");
}

// Leave a page open in one window while composing in another.
void pagedSelection() {
  Channel channel;
  for (auto c : std::string_view("shi"))
    channel.request({1, Language::Chinese, Op::Key, uint32_t(c)});
  auto page = channel.request({1, Language::Chinese, Op::Key, 0xff56});
  check(page && page->handled && page->candidates.size() >= 2,
        "missing second page");
  for (auto c : std::string_view("kikai"))
    channel.request({2, Language::Japanese, Op::Key, uint32_t(c)});
  auto other = channel.request({2, Language::Japanese, Op::State});
  check(other && !other->candidates.empty(), "missing Japanese candidates");
  auto selected = channel.request({1, Language::Chinese, Op::Select, 1});
  check(selected && selected->commit == page->candidates[1],
        "selection changed after switching windows");
  auto current = channel.request({2, Language::Japanese, Op::State});
  check(current && current->preedit == other->preedit &&
            current->candidates == other->candidates && current->commit.empty(),
        "selection affected the other window");
}

// Check every public worker reply, including
// transient states between edits, without relying on a specific dictionary.
void editSequences() {
  Channel channel;
  std::mt19937 rng(722);
  constexpr std::string_view starts[] = {"nhao",    "nihao", "vvabc",
                                         "nihongo", "shi",   "toukyou",
                                         "shurufa", "kikai", "vvabcvvnihao"};
  struct Stroke {
    uint32_t key, modifiers;
  };
  constexpr Stroke edits[] = {{0xff51, 4}, {0xff53, 4}, // Ctrl+Left, Ctrl+Right
                              {0xff08, 0}, {0xff09, 0}, {0xff1b, 0},
                              {0xff56, 0}, {0xff55, 0}, {' ', 0},
                              {'a', 0},    {'i', 0},    {0xffff, 0}};
  for (uint32_t n = 0; n < 180; ++n) {
    auto lang = n % 2 ? Language::Japanese : Language::Chinese;
    uint32_t id = 1 + n % 2;
    auto start = starts[rng() % std::size(starts)];
    auto reset = channel.request({id, lang, Op::Reset});
    check(reset && reset->preedit.empty() && reset->commit.empty() &&
              reset->candidates.empty(),
          "reset left a composition");
    auto send = [&](Stroke stroke) {
      auto r =
          channel.request({id, lang, Op::Key, stroke.key, stroke.modifiers});
      if (!r || r->cursor < 0 || size_t(r->cursor) > r->preedit.size() ||
          (size_t(r->cursor) < r->preedit.size() &&
           (r->preedit[r->cursor] & 0xc0) == 0x80) ||
          (!r->candidates.empty() &&
           size_t(r->selected) >= r->candidates.size()))
        throw std::runtime_error("invalid worker state in sequence " +
                                 std::to_string(n) + " starting with " +
                                 std::string(start));
    };
    for (unsigned char c : start)
      send({c, 0});
    for (int i = 0; i < 12; ++i)
      send(edits[rng() % std::size(edits)]);
  }
}
} // namespace
int main(int argc, char **argv) try {
  if (argc == 2 && std::string_view(argv[1]) == "--worker")
    return brokenWorker();
  check(std::getenv("FINPUT_ENGINE") && std::getenv("FINPUT_PROFILE"),
        "run via isolated.py");
  pagedSelection();
  editSequences();
  faults(argv[0], std::getenv("FINPUT_ENGINE"));
  coldSentence(Language::Chinese, "yebuzhidaonenghuachengshenmeyangzi");
  coldSentence(Language::Japanese,
               "henjigaokureteshimattemoushiwakegozaimasen");
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
