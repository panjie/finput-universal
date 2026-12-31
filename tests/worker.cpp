#include "channel.hpp"
#include "wire.hpp"
#include <chrono>
#include <cstdlib>
#include <fstream>
#include <iostream>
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
} // namespace
int main(int argc, char **argv) try {
  if (argc == 2 && std::string_view(argv[1]) == "--worker")
    return brokenWorker();
  check(std::getenv("FINPUT_ENGINE") && std::getenv("FINPUT_PROFILE"),
        "run via isolated.py");
  faults(argv[0], std::getenv("FINPUT_ENGINE"));
  coldSentence(Language::Chinese, "yebuzhidaonenghuachengshenmeyangzi");
  coldSentence(Language::Japanese,
               "henjigaokureteshimattemoushiwakegozaimasen");
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
