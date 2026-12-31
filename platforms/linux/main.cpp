#include "unicode.hpp"
#include "channel.hpp"
#include "engine.hpp"
#include "model/model.hpp"
#include <cstdlib>
#include <dlfcn.h>
#include <fcntl.h>
#include <filesystem>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <sys/file.h>
#include <unistd.h>
using namespace finput;
namespace fs = std::filesystem;
std::string env(const char *key, std::string fallback) {
  auto val = getenv(key);
  return val && *val ? val : fallback;
}
int main(int argc, char **argv) try {
  auto data = fs::absolute(env("FINPUT_DATA", FINPUT_DATA_DIR));
  auto base = env("XDG_DATA_HOME", env("HOME", "") + "/.local/share");
  bool worker = argc > 1 && std::string(argv[1]) == "--worker";
  bool manage = argc > 1 && std::string(argv[1]) == "--manage-words";
  if (manage) {
    if (argc < 4)
      throw std::runtime_error(
          "Usage: finput-cli --manage-words <zh|ja> <request|->");
    std::string langStr = argv[2];
    if (langStr != "zh" && langStr != "ja")
      throw std::runtime_error("Language must be zh or ja");
    std::string req = argv[3];
    if (req == "-") {
      std::ostringstream ss;
      ss << std::cin.rdbuf();
      req = ss.str();
      while (!req.empty() && (req.back() == '\n' || req.back() == '\r'))
        req.pop_back();
    }
    auto targetProfile = fs::absolute(
        env("FINPUT_PROFILE", base + "/finput/profile"));
    std::string reply;
    const bool listing = req == "list";
    std::string cursor;
    for (;;) {
      std::string page;
      if (!requestManageWords(targetProfile.string(), langStr,
                              listing ? "list\t" + cursor : req, page)) {
        if (!cursor.empty())
          throw std::runtime_error("Worker disconnected during word listing");
        break;
      }
      if (!listing) {
        std::cout << page << '\n';
        return 0;
      }
      auto nl = page.find('\n');
      auto next = page.substr(0, nl);
      if (nl != std::string::npos)
        std::cout << page.substr(nl + 1) << '\n';
      if (next.empty()) return 0;
      if (next <= cursor || next.size() > 80)
        throw std::runtime_error("Invalid word list cursor");
      cursor = next;
    }
    // Fallback when no worker daemon is running for this profile.
    fs::create_directories(targetProfile);
    int mfd = open((targetProfile / ".lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC,
                   0600);
    if (mfd < 0 || flock(mfd, LOCK_EX | LOCK_NB))
      throw std::runtime_error("Profile locked and manage socket unavailable");
    setenv("FINPUT_DATA", data.c_str(), 1);
    setenv("FINPUT_PROFILE", targetProfile.c_str(), 1);
    Dl_info info{};
    if (dladdr(reinterpret_cast<void *>(&model::start), &info)) {
      setenv("FINPUT_ZH_LM_HOST", info.dli_fname, 1);
      setenv("FINPUT_JA_LM_HOST", info.dli_fname, 1);
    }
    Engine engine(data, targetProfile);
    reply = engine.manageWords(
        langStr == "ja" ? Language::Japanese : Language::Chinese, req);
    std::cout << reply;
    if (!reply.empty() && reply.back() != '\n')
      std::cout << '\n';
    return 0;
  }
  auto profile = fs::absolute(
      env("FINPUT_PROFILE",
          base + (worker ? "/finput/profile" : "/finput/cli-profile")));
  fs::create_directories(profile);
  int fd =
      open((profile / ".lock").c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (fd < 0 || flock(fd, LOCK_EX | LOCK_NB))
    throw std::runtime_error("Profile locked or unavailable: " +
                             profile.string());
  setenv("FINPUT_DATA", data.c_str(), 1);
  setenv("FINPUT_PROFILE", profile.c_str(), 1);
  Dl_info info{};
  if (!dladdr(reinterpret_cast<void *>(&model::start), &info))
    throw std::runtime_error("Cannot locate libfinput-model");
  setenv("FINPUT_ZH_LM_HOST", info.dli_fname, 1);
  setenv("FINPUT_JA_LM_HOST", info.dli_fname, 1);
  bool inspect = argc > 1 && std::string(argv[1]) == "--models";
  model::start(data, inspect);
  struct Guard {
    ~Guard() { model::stop(); }
  } guard;
  if (inspect) {
    auto m = model::status();
    std::cout << "zh=" << m.chinese << " zh_rerank=" << m.reranker
              << " ja_lattice=" << m.lattice << " ja_s9=" << m.japanese << '\n';
    return (m.chinese && m.reranker && m.lattice && m.japanese) ? 0 : 2;
  }
  Engine engine(data, profile);
  if (worker)
    return serve(engine, STDIN_FILENO);
  Language lang = Language::Chinese;
  if (argc > 1 && std::string(argv[1]) == "ja")
    lang = Language::Japanese;
  std::string line;
  while (std::getline(std::cin, line)) {
    if (!line.empty() && line.back() == '\r')
      line.pop_back();
    if (line == ":ja" || line == ":zh" || line == ":en") {
      lang = line == ":ja"   ? Language::Japanese
             : line == ":zh" ? Language::Chinese
                             : Language::English;
      engine.process({1, lang, Op::Drop});
      continue;
    }
    Result r;
    if (line.starts_with(":")) {
      if (line == ":quit")
        break;
      const std::unordered_map<std::string, uint32_t> keys = {
          {":space", 32},    {":enter", 0xff0d}, {":esc", 0xff1b},
          {":back", 0xff08}, {":next", 0xff56},  {":prev", 0xff55},
          {":down", 0xff54}};
      if (line == ":forget")
        r = engine.process({1, lang, Op::Key, 'd', 4});
      else if (keys.contains(line))
        r = engine.process({1, lang, Op::Key, keys.at(line)});
      else if (line.size() == 2 && line[1] >= '1' && line[1] <= '9')
        r = engine.process({1, lang, Op::Select, uint32_t(line[1] - '1')});
      else
        throw std::runtime_error("Unknown command: " + line);
    } else {
      if (line.empty())
        r = engine.process({1, lang, Op::State});
      for (size_t i = 0; i < line.size();) {
        const size_t start = i;
        const auto cp = nextCodePoint(line, i);
        if (cp >= 0x80) {
          const auto glyph = std::string_view(line).substr(start, i - start);
          std::cout << "pass " << (cp == 0xfffd ? "�" : glyph) << '\n';
          if (i == line.size())
            r = engine.process({1, lang, Op::State});
          continue;
        }
        const auto c = static_cast<unsigned char>(cp);
        r = engine.process({1, lang, Op::Key, c});
        if (!r.commit.empty())
          std::cout << "commit " << r.commit << '\n';
        if (!r.handled)
          std::cout << "pass " << c << '\n';
      }
      r.commit.clear();
    }
    if (!r.commit.empty())
      std::cout << "commit " << r.commit << '\n';
    std::cout << "preedit " << r.preedit << " cursor " << r.cursor
              << " selected " << r.selected << '\n';
    int i = 1;
    for (auto &s : r.candidates)
      std::cout << i++ << ". " << s << '\n';
    std::cout.flush();
  }
  return 0;
} catch (const std::exception &e) {
  std::cerr << e.what() << '\n';
  return 1;
}
