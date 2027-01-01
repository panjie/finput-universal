#include "voice_audio.hpp"
#include "voice_postprocess.hpp"
#include "voice_sound.hpp"
#include <cmath>
#include <cstring>
#include <iostream>
#include <stdexcept>
#include <vector>

using namespace finput::voice;

namespace {
void check(bool ok, const char *label) {
  if (!ok)
    throw std::runtime_error(label);
}
} // namespace

int main() {
  // 1. Voice commands (Chinese, Japanese, English + punctuation trimming)
  check(detectVoiceCommandUtf8("换行。") == VoiceCommand::Newline, "zh newline");
  check(detectVoiceCommandUtf8("  回车！ ") == VoiceCommand::Newline, "zh enter");
  check(detectVoiceCommandUtf8("改行。") == VoiceCommand::Newline, "ja newline");
  check(detectVoiceCommandUtf8("New Line!") == VoiceCommand::Newline, "en newline");
  check(detectVoiceCommandUtf8("撤回上一句。") == VoiceCommand::UndoLast, "zh undo");
  check(detectVoiceCommandUtf8("取り消し") == VoiceCommand::UndoLast, "ja undo");
  check(detectVoiceCommandUtf8("undo last") == VoiceCommand::UndoLast, "en undo");
  check(detectVoiceCommandUtf8("清空本次") == VoiceCommand::ClearSession, "zh clear");
  check(detectVoiceCommandUtf8("やり直し。") == VoiceCommand::ClearSession, "ja clear");
  check(detectVoiceCommandUtf8("CLEAR ALL") == VoiceCommand::ClearSession, "en clear");
  check(detectVoiceCommandUtf8("请帮我换行一下") == VoiceCommand::None, "non-command sentence");

  // 2. Filler removal + stutter dedup
  check(postProcessVoiceText("嗯，那个，今天天气不错", nullptr, {}, true) == "今天天气不错",
        "leading zh fillers");
  check(postProcessVoiceText("えーと、今日は晴れです", nullptr, {}, true) == "今日は晴れです",
        "leading ja fillers");
  check(postProcessVoiceText("我们，那个，明天去开会", nullptr, {}, true) == "我们，明天去开会",
        "mid-sentence filler");
  check(postProcessVoiceText("我我我觉得很好", nullptr, {}, true) == "我觉得很好",
        "stutter collapse");

  // 3. Chinese ITN (years, percentages, dates, duplicate punctuation)
  check(postProcessVoiceText("二零二六年十二月六日完成了百分之九十九点五", nullptr, {}, true) ==
            "2026年12月6日完成了99.5%",
        "zh year/date/percent ITN");
  check(postProcessVoiceText("，，你好。。世界，，", nullptr, {}, true) == "你好。世界，",
        "punctuation cleanup");

  // 4. VoiceLexicon (custom words, Japanese kana replacement, Qwen3 hotwords, homophone biasing)
  VoiceLexicon lex;
  lex.addCharPinyin(U'星', "xing");
  lex.addCharPinyin(U'河', "he");
  lex.addCharPinyin(U'系', "xi");
  lex.addCharPinyin(U'统', "tong");
  lex.addCharPinyin(U'行', "xing");
  lex.addCharPinyin(U'合', "he");
  lex.addCharPinyin(U'溪', "xi");
  lex.addCustomWord(false, "xinghexi", U"星河系");
  lex.addCustomWord(true, "hoshizora", U"星空");
  check(postProcessVoiceText("行合溪很美", &lex, {}, true) == "星河系很美",
        "zh 3-char custom homophone correction");
  check(postProcessVoiceText("ほしぞらを見上げる", &lex, {}, true) == "星空を見上げる",
        "ja custom kana replacement");
  auto csv = lex.customHotwordsCsv(128, "zh", false);
  check(csv.find("星河系") != std::string::npos, "qwen3 hotwords csv");

  // 5. OpenCC Traditional -> Simplified
  auto simp = toSimplifiedChineseUtf8("語音輸入測試");
  check(simp == "语音输入测试", "opencc t2s conversion");

  // 6. Spectrum bands & loudness
  std::vector<float> sine(512);
  for (size_t i = 0; i < sine.size(); ++i)
    sine[i] = 0.25f * std::sin(2.0f * 3.14159265f * 400.0f * float(i) / 16000.0f);
  std::array<float, kSpectrumBands> bands{};
  float rms = computeSpectrumBands(sine.data(), sine.size(), bands);
  check(rms > 0.3f && rms <= 1.0f, "spectrum rms positive");
  check(bands[4] > 0.2f, "400Hz band active");

  std::vector<float> silence(512, 0.0f);
  float silentRms = computeSpectrumBands(silence.data(), silence.size(), bands);
  check(silentRms == 0.0f, "silence rms zero");

  // 7. Crisp beep WAV synthesis
  auto readyWav = buildCrispBeepWav(860.0f, 940.0f, 68, 0.24f);
  check(readyWav.size() > 44 && std::memcmp(readyWav.data(), "RIFF", 4) == 0 &&
            std::memcmp(readyWav.data() + 8, "WAVE", 4) == 0,
        "valid RIFF/WAVE beep");

  std::cout << "voice-core-test: PASS\n";
  return 0;
}
