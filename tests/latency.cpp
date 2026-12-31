#include "channel.hpp"
#include <algorithm>
#include <chrono>
#include <iostream>
#include <stdexcept>

using namespace finput;
using Clock = std::chrono::steady_clock;
int main() try {
  Channel channel;
  auto measure = [&](const char *label, Language lang, std::string keys,
                     std::string expected) {
    std::vector<double> times;
    for (int round = 0; round <= 30; ++round) {
      for (char k : keys) {
        Request req{1, lang, k ? Op::Key : Op::Ping, uint32_t(k)};
        auto start = Clock::now();
        auto r = channel.request(req);
        auto elapsed =
            std::chrono::duration<double, std::milli>(Clock::now() - start)
                .count();
        if (!r || !r->handled)
          throw std::runtime_error("worker request failed");
        if (round)
          times.push_back(elapsed);
      }
      if (!expected.empty()) {
        auto r = channel.request({1, lang, Op::Select, 0});
        if (!r || r->commit != expected)
          throw std::runtime_error("unexpected commit");
      }
    }
    std::sort(times.begin(), times.end());
    std::cout << label << " n=" << times.size() << " ms";
    for (int pct : {50, 95, 99})
      std::cout << " P" << pct << "=" << times[(pct * times.size() - 1) / 100];
    std::cout << '\n';
  };
  measure("ping", Language::Chinese, std::string(10, '\0'), "");
  measure("shurufa", Language::Chinese, "shurufa", "输入法");
  measure("nihongo", Language::Japanese, "nihongo", "日本語");
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
