#pragma once
#pragma push_macro("emit")
#undef emit
#include <algorithm>
#include <array>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <vector>

// Zero-dependency GLSL-like fragment shader compiler + fast Vec4 register bytecode VM.
// Shared across CandidateWindow (tip*.dll), VoiceOverlayWindow (FinputEngine.exe),
// and SettingsWindow (via FinputTheme.dll).
namespace finputTheme {

struct Vec4 {
  float x = 0.f, y = 0.f, z = 0.f, w = 0.f;
  Vec4() = default;
  explicit Vec4(float s) : x(s), y(s), z(s), w(s) {}
  Vec4(float a, float b, float c = 0.f, float d = 0.f) : x(a), y(b), z(c), w(d) {}
  float &operator[](int i) { return (&x)[i]; }
  float operator[](int i) const { return (&x)[i]; }
};

struct ShaderUniforms {
  float width = 144.f;
  float height = 64.f;
  float time = 0.f;
  float dark = 0.f;
  float sheen = 1.f;
  Vec4 palette[6];
  Vec4 waves[3];
  Vec4 card, ink, soft, accent, tint, line, mark;
  std::map<std::string, float> options;
};

class ShaderProgram {
public:
  enum class Opcode : uint8_t {
    Const,      // dst = consts[imm]
    LoadU,      // dst = uniform slot imm
    LoadOpt,    // dst = Vec4(optVals[imm])
    LoadPal,    // dst = palette[clamp(int(a.x), 0, 5)]
    LoadWave,   // dst = waves[clamp(int(a.x), 0, 2)]
    Mov,        // dst = a
    Swizzle,    // dst = swizzle(a, imm) (packed 4x2-bit indices + lane count)
    Pack2,      // dst = (a.x, b.x, 0, 0)
    Pack3,      // dst = (a.x, b.x, c.x, 0)
    Pack4,      // dst = (a.x, b.x, c.x, d.x)
    Neg,        // dst = -a
    Not,        // dst = (a.x == 0 ? 1 : 0)
    Add, Sub, Mul, Div, Mod,
    Lt, Le, Gt, Ge, Eq, Ne,
    And, Or,
    Select,     // dst = (a.x != 0) ? b : c
    Sin, Cos, Tan, Abs, Floor, Ceil, Fract, Sqrt, Exp, Log, Sign,
    Gauss, ExpNeg,
    Min, Max, Pow, Step,
    Clamp, Mix, SmoothStep, Screen,
    Len2, Len3, Len4,
    Dot2, Dot3, Dot4,
    Norm2, Norm3, Norm4,
    Hash11, Hash21, Noise2, Fbm2, Hsv2Rgb, Field6,
    Jmp,        // pc = imm
    JmpFalse,   // if (a.x == 0) pc = imm
    Ret,        // return a
  };

  struct Inst {
    Opcode op = Opcode::Const;
    uint8_t dst = 0, a = 0, b = 0, c = 0, d = 0;
    uint8_t lanes = 1; // 1..4
    int32_t imm = 0;
  };

  static constexpr int kMaxRegs = 96;
  static constexpr int kMaxInsts = 2048;
  static constexpr int kMaxOpsPerPixel = 4096;

  bool valid() const { return compiled; }
  const std::string &error() const { return errMsg; }

  bool compile(const std::string &source) {
    compiled = false;
    errMsg.clear();
    code.clear();
    consts.clear();
    optNames.clear();
    Compiler comp(*this, source);
    if (!comp.run()) {
      errMsg = comp.err;
      code.clear();
      return false;
    }
    compiled = true;
    return true;
  }

  void bindOptions(const std::map<std::string, float> &opts) {
    boundOpts.resize(optNames.size());
    for (size_t i = 0; i < optNames.size(); ++i) {
      auto it = opts.find(optNames[i]);
      boundOpts[i] = (it != opts.end() && std::isfinite(it->second)) ? it->second : 0.f;
    }
  }

  // Render width*height BGRA (0xAARRGGBB) pixels.
  void render(uint32_t *outPixels, uint32_t width, uint32_t height,
              const ShaderUniforms &u, bool *timedOut = nullptr) const {
    if (!compiled || !outPixels || width == 0 || height == 0)
      return;
    if (timedOut) *timedOut = false;

    const float invW = 1.f / static_cast<float>(width);
    const float invH = 1.f / static_cast<float>(height);
    const float aspect = static_cast<float>(width) * invH;

    // Pre-resolve uniforms table:
    // 0: u_uv (per-pixel), 1: u_size, 2: u_aspect, 3: u_time, 4: u_dark, 5: u_sheen,
    // 6: u_card, 7: u_ink, 8: u_soft, 9: u_accent, 10: u_tint, 11: u_line, 12: u_mark
    Vec4 uni[13];
    uni[1] = Vec4(static_cast<float>(width), static_cast<float>(height), 0.f, 0.f);
    uni[2] = Vec4(aspect);
    uni[3] = Vec4(u.time);
    uni[4] = Vec4(u.dark);
    uni[5] = Vec4(u.sheen);
    uni[6] = u.card;
    uni[7] = u.ink;
    uni[8] = u.soft;
    uni[9] = u.accent;
    uni[10] = u.tint;
    uni[11] = u.line;
    uni[12] = u.mark;

    // Resolve options (use passed u.options if boundOpts wasn't pre-bound)
    std::vector<float> localOpts;
    const float *optPtr = boundOpts.data();
    size_t optCount = boundOpts.size();
    if (optCount != optNames.size()) {
      localOpts.resize(optNames.size(), 0.f);
      for (size_t i = 0; i < optNames.size(); ++i) {
        auto it = u.options.find(optNames[i]);
        if (it != u.options.end() && std::isfinite(it->second))
          localOpts[i] = it->second;
      }
      optPtr = localOpts.data();
      optCount = localOpts.size();
    }

    // Precompute field6 centers once per frame (instead of per pixel!)
    const float f6cx[6] = {
        0.05f + 0.045f * fastSin(u.time * 0.22f),
        0.23f + 0.050f * fastSin(u.time * 0.19f + 0.9f + 1.5707963f),
        0.48f + 0.055f * fastSin(u.time * 0.17f + 2.1f),
        0.91f + 0.040f * fastSin(u.time * 0.21f + 0.5f + 1.5707963f),
        0.74f + 0.055f * fastSin(u.time * 0.24f + 3.2f),
        0.12f + 0.050f * fastSin(u.time * 0.20f + 4.0f + 1.5707963f)};
    const float f6cy[6] = {
        0.04f + 0.035f * fastSin(u.time * 0.18f + 1.5707963f),
        0.30f + 0.045f * fastSin(u.time * 0.23f + 0.7f),
        0.16f + 0.045f * fastSin(u.time * 0.16f + 1.8f + 1.5707963f),
        0.18f + 0.050f * fastSin(u.time * 0.22f + 2.6f),
        0.68f + 0.050f * fastSin(u.time * 0.19f + 1.2f + 1.5707963f),
        0.79f + 0.045f * fastSin(u.time * 0.21f + 3.8f)};
    static constexpr float f6invRx2[6] = {
        1.f / (0.29f * 0.29f), 1.f / (0.24f * 0.24f), 1.f / (0.28f * 0.28f),
        1.f / (0.31f * 0.31f), 1.f / (0.33f * 0.33f), 1.f / (0.33f * 0.33f)};
    static constexpr float f6invRy2[6] = {
        1.f / (0.26f * 0.26f), 1.f / (0.23f * 0.23f), 1.f / (0.29f * 0.29f),
        1.f / (0.30f * 0.30f), 1.f / (0.31f * 0.31f), 1.f / (0.32f * 0.32f)};

    Vec4 regs[kMaxRegs];
    const Inst *insts = code.data();
    const int instCount = static_cast<int>(code.size());
    int budgetHits = 0;

    for (uint32_t y = 0; y < height; ++y) {
      const float v = (static_cast<float>(y) + 0.5f) * invH;
      uint32_t *row = outPixels + static_cast<size_t>(y) * width;
      for (uint32_t x = 0; x < width; ++x) {
        const float uu = (static_cast<float>(x) + 0.5f) * invW;
        uni[0] = Vec4(uu, v, 0.f, 0.f);
        regs[0] = uni[0]; // parameter uv in reg 0

        Vec4 ret(0.f, 0.f, 0.f, 1.f);
        int pc = 0;
        int ops = 0;
        while (pc >= 0 && pc < instCount) {
          if (++ops > kMaxOpsPerPixel) {
            ++budgetHits;
            break;
          }
          const Inst &in = insts[pc++];
          switch (in.op) {
          case Opcode::Const:
            regs[in.dst] = consts[in.imm];
            break;
          case Opcode::LoadU:
            regs[in.dst] = uni[in.imm];
            break;
          case Opcode::LoadOpt:
            regs[in.dst] = Vec4(in.imm < static_cast<int>(optCount) ? optPtr[in.imm] : 0.f);
            break;
          case Opcode::LoadPal: {
            int idx = std::clamp(static_cast<int>(std::floor(regs[in.a].x + 0.5f)), 0, 5);
            regs[in.dst] = u.palette[idx];
            break;
          }
          case Opcode::LoadWave: {
            int idx = std::clamp(static_cast<int>(std::floor(regs[in.a].x + 0.5f)), 0, 2);
            regs[in.dst] = u.waves[idx];
            break;
          }
          case Opcode::Mov:
            regs[in.dst] = regs[in.a];
            break;
          case Opcode::Swizzle: {
            const Vec4 &s = regs[in.a];
            const int m = in.imm;
            if (in.lanes == 1) {
              regs[in.dst] = Vec4(s[m & 3]);
            } else {
              Vec4 r;
              r.x = s[m & 3];
              r.y = s[(m >> 2) & 3];
              r.z = s[(m >> 4) & 3];
              r.w = s[(m >> 6) & 3];
              regs[in.dst] = r;
            }
            break;
          }
          case Opcode::Pack2:
            regs[in.dst] = Vec4(regs[in.a].x, regs[in.b].x, 0.f, 0.f);
            break;
          case Opcode::Pack3:
            regs[in.dst] = Vec4(regs[in.a].x, regs[in.b].x, regs[in.c].x, 0.f);
            break;
          case Opcode::Pack4:
            regs[in.dst] = Vec4(regs[in.a].x, regs[in.b].x, regs[in.c].x, regs[in.d].x);
            break;
          case Opcode::Neg: {
            const Vec4 &a = regs[in.a];
            regs[in.dst] = Vec4(-a.x, -a.y, -a.z, -a.w);
            break;
          }
          case Opcode::Not:
            regs[in.dst] = Vec4(regs[in.a].x == 0.f ? 1.f : 0.f);
            break;
          case Opcode::Add: {
            const Vec4 &a = regs[in.a], &b = regs[in.b];
            regs[in.dst] = Vec4(a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w);
            break;
          }
          case Opcode::Sub: {
            const Vec4 &a = regs[in.a], &b = regs[in.b];
            regs[in.dst] = Vec4(a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w);
            break;
          }
          case Opcode::Mul: {
            const Vec4 &a = regs[in.a], &b = regs[in.b];
            regs[in.dst] = Vec4(a.x * b.x, a.y * b.y, a.z * b.z, a.w * b.w);
            break;
          }
          case Opcode::Div: {
            const Vec4 &a = regs[in.a], &b = regs[in.b];
            auto sdiv = [](float p, float q) { return std::fabs(q) > 1e-8f ? p / q : 0.f; };
            regs[in.dst] = Vec4(sdiv(a.x, b.x), sdiv(a.y, b.y), sdiv(a.z, b.z), sdiv(a.w, b.w));
            break;
          }
          case Opcode::Mod: {
            const Vec4 &a = regs[in.a], &b = regs[in.b];
            auto smod = [](float p, float q) {
              if (std::fabs(q) <= 1e-8f) return 0.f;
              return p - q * std::floor(p / q);
            };
            regs[in.dst] = Vec4(smod(a.x, b.x), smod(a.y, b.y), smod(a.z, b.z), smod(a.w, b.w));
            break;
          }
          case Opcode::Lt: regs[in.dst] = Vec4(regs[in.a].x < regs[in.b].x ? 1.f : 0.f); break;
          case Opcode::Le: regs[in.dst] = Vec4(regs[in.a].x <= regs[in.b].x ? 1.f : 0.f); break;
          case Opcode::Gt: regs[in.dst] = Vec4(regs[in.a].x > regs[in.b].x ? 1.f : 0.f); break;
          case Opcode::Ge: regs[in.dst] = Vec4(regs[in.a].x >= regs[in.b].x ? 1.f : 0.f); break;
          case Opcode::Eq: regs[in.dst] = Vec4(regs[in.a].x == regs[in.b].x ? 1.f : 0.f); break;
          case Opcode::Ne: regs[in.dst] = Vec4(regs[in.a].x != regs[in.b].x ? 1.f : 0.f); break;
          case Opcode::And: regs[in.dst] = Vec4((regs[in.a].x != 0.f && regs[in.b].x != 0.f) ? 1.f : 0.f); break;
          case Opcode::Or: regs[in.dst] = Vec4((regs[in.a].x != 0.f || regs[in.b].x != 0.f) ? 1.f : 0.f); break;
          case Opcode::Select:
            regs[in.dst] = (regs[in.a].x != 0.f) ? regs[in.b] : regs[in.c];
            break;
          case Opcode::Sin: {
            const Vec4 &a = regs[in.a];
            regs[in.dst] = in.lanes == 1 ? Vec4(fastSin(a.x))
                : Vec4(fastSin(a.x), fastSin(a.y), fastSin(a.z), fastSin(a.w));
            break;
          }
          case Opcode::Cos: {
            const Vec4 &a = regs[in.a];
            regs[in.dst] = in.lanes == 1 ? Vec4(fastSin(a.x + 1.5707963f))
                : Vec4(fastSin(a.x + 1.5707963f), fastSin(a.y + 1.5707963f),
                       fastSin(a.z + 1.5707963f), fastSin(a.w + 1.5707963f));
            break;
          }
          case Opcode::Tan: {
            const Vec4 &a = regs[in.a];
            regs[in.dst] = in.lanes == 1 ? Vec4(std::tan(a.x))
                : Vec4(std::tan(a.x), std::tan(a.y), std::tan(a.z), std::tan(a.w));
            break;
          }
          case Opcode::Abs: {
            const Vec4 &a = regs[in.a];
            regs[in.dst] = in.lanes == 1 ? Vec4(std::fabs(a.x))
                : Vec4(std::fabs(a.x), std::fabs(a.y), std::fabs(a.z), std::fabs(a.w));
            break;
          }
          case Opcode::Floor: {
            const Vec4 &a = regs[in.a];
            regs[in.dst] = in.lanes == 1 ? Vec4(std::floor(a.x))
                : Vec4(std::floor(a.x), std::floor(a.y), std::floor(a.z), std::floor(a.w));
            break;
          }
          case Opcode::Ceil: {
            const Vec4 &a = regs[in.a];
            regs[in.dst] = in.lanes == 1 ? Vec4(std::ceil(a.x))
                : Vec4(std::ceil(a.x), std::ceil(a.y), std::ceil(a.z), std::ceil(a.w));
            break;
          }
          case Opcode::Fract: {
            const Vec4 &a = regs[in.a];
            regs[in.dst] = in.lanes == 1 ? Vec4(a.x - std::floor(a.x))
                : Vec4(a.x - std::floor(a.x), a.y - std::floor(a.y),
                       a.z - std::floor(a.z), a.w - std::floor(a.w));
            break;
          }
          case Opcode::Sqrt: {
            const Vec4 &a = regs[in.a];
            regs[in.dst] = in.lanes == 1 ? Vec4(std::sqrt(std::max(0.f, a.x)))
                : Vec4(std::sqrt(std::max(0.f, a.x)), std::sqrt(std::max(0.f, a.y)),
                       std::sqrt(std::max(0.f, a.z)), std::sqrt(std::max(0.f, a.w)));
            break;
          }
          case Opcode::Exp: {
            const Vec4 &a = regs[in.a];
            regs[in.dst] = in.lanes == 1 ? Vec4(std::exp(std::clamp(a.x, -40.f, 40.f)))
                : Vec4(std::exp(std::clamp(a.x, -40.f, 40.f)), std::exp(std::clamp(a.y, -40.f, 40.f)),
                       std::exp(std::clamp(a.z, -40.f, 40.f)), std::exp(std::clamp(a.w, -40.f, 40.f)));
            break;
          }
          case Opcode::Log: {
            const Vec4 &a = regs[in.a];
            regs[in.dst] = in.lanes == 1 ? Vec4(std::log(std::max(1e-7f, a.x)))
                : Vec4(std::log(std::max(1e-7f, a.x)), std::log(std::max(1e-7f, a.y)),
                       std::log(std::max(1e-7f, a.z)), std::log(std::max(1e-7f, a.w)));
            break;
          }
          case Opcode::Sign: {
            const Vec4 &a = regs[in.a];
            auto sg = [](float f) { return f > 0.f ? 1.f : (f < 0.f ? -1.f : 0.f); };
            regs[in.dst] = in.lanes == 1 ? Vec4(sg(a.x))
                : Vec4(sg(a.x), sg(a.y), sg(a.z), sg(a.w));
            break;
          }
          case Opcode::Gauss: {
            const Vec4 &a = regs[in.a];
            regs[in.dst] = in.lanes == 1 ? Vec4(fastGauss(a.x))
                : Vec4(fastGauss(a.x), fastGauss(a.y), fastGauss(a.z), fastGauss(a.w));
            break;
          }
          case Opcode::ExpNeg: {
            const Vec4 &a = regs[in.a];
            regs[in.dst] = in.lanes == 1 ? Vec4(fastExpNeg(a.x))
                : Vec4(fastExpNeg(a.x), fastExpNeg(a.y), fastExpNeg(a.z), fastExpNeg(a.w));
            break;
          }
          case Opcode::Min: {
            const Vec4 &a = regs[in.a], &b = regs[in.b];
            regs[in.dst] = Vec4(std::min(a.x, b.x), std::min(a.y, b.y), std::min(a.z, b.z), std::min(a.w, b.w));
            break;
          }
          case Opcode::Max: {
            const Vec4 &a = regs[in.a], &b = regs[in.b];
            regs[in.dst] = Vec4(std::max(a.x, b.x), std::max(a.y, b.y), std::max(a.z, b.z), std::max(a.w, b.w));
            break;
          }
          case Opcode::Pow: {
            const Vec4 &a = regs[in.a], &b = regs[in.b];
            regs[in.dst] = Vec4(std::pow(std::max(1e-7f, a.x), b.x), std::pow(std::max(1e-7f, a.y), b.y),
                                std::pow(std::max(1e-7f, a.z), b.z), std::pow(std::max(1e-7f, a.w), b.w));
            break;
          }
          case Opcode::Step: {
            const Vec4 &a = regs[in.a], &b = regs[in.b];
            regs[in.dst] = Vec4(b.x < a.x ? 0.f : 1.f, b.y < a.y ? 0.f : 1.f,
                                b.z < a.z ? 0.f : 1.f, b.w < a.w ? 0.f : 1.f);
            break;
          }
          case Opcode::Clamp: {
            const Vec4 &a = regs[in.a], &lo = regs[in.b], &hi = regs[in.c];
            regs[in.dst] = Vec4(std::clamp(a.x, lo.x, hi.x), std::clamp(a.y, lo.y, hi.y),
                                std::clamp(a.z, lo.z, hi.z), std::clamp(a.w, lo.w, hi.w));
            break;
          }
          case Opcode::Mix: {
            const Vec4 &a = regs[in.a], &b = regs[in.b], &t = regs[in.c];
            regs[in.dst] = Vec4(a.x + (b.x - a.x) * t.x, a.y + (b.y - a.y) * t.y,
                                a.z + (b.z - a.z) * t.z, a.w + (b.w - a.w) * t.w);
            break;
          }
          case Opcode::SmoothStep: {
            const Vec4 &e0 = regs[in.a], &e1 = regs[in.b], &xv = regs[in.c];
            regs[in.dst] = Vec4(smoothStep(e0.x, e1.x, xv.x), smoothStep(e0.y, e1.y, xv.y),
                                smoothStep(e0.z, e1.z, xv.z), smoothStep(e0.w, e1.w, xv.w));
            break;
          }
          case Opcode::Screen: {
            const Vec4 &a = regs[in.a], &b = regs[in.b];
            auto scr = [](float p, float q) { return 1.f - (1.f - p) * (1.f - std::clamp(q, 0.f, 1.f)); };
            regs[in.dst] = Vec4(scr(a.x, b.x), scr(a.y, b.y), scr(a.z, b.z), scr(a.w, b.w));
            break;
          }
          case Opcode::Len2: {
            const Vec4 &a = regs[in.a];
            regs[in.dst] = Vec4(std::sqrt(a.x * a.x + a.y * a.y));
            break;
          }
          case Opcode::Len3: {
            const Vec4 &a = regs[in.a];
            regs[in.dst] = Vec4(std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z));
            break;
          }
          case Opcode::Len4: {
            const Vec4 &a = regs[in.a];
            regs[in.dst] = Vec4(std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z + a.w * a.w));
            break;
          }
          case Opcode::Dot2: {
            const Vec4 &a = regs[in.a], &b = regs[in.b];
            regs[in.dst] = Vec4(a.x * b.x + a.y * b.y);
            break;
          }
          case Opcode::Dot3: {
            const Vec4 &a = regs[in.a], &b = regs[in.b];
            regs[in.dst] = Vec4(a.x * b.x + a.y * b.y + a.z * b.z);
            break;
          }
          case Opcode::Dot4: {
            const Vec4 &a = regs[in.a], &b = regs[in.b];
            regs[in.dst] = Vec4(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
            break;
          }
          case Opcode::Norm2: {
            const Vec4 &a = regs[in.a];
            float l = std::sqrt(a.x * a.x + a.y * a.y);
            float il = l > 1e-7f ? 1.f / l : 0.f;
            regs[in.dst] = Vec4(a.x * il, a.y * il, 0.f, 0.f);
            break;
          }
          case Opcode::Norm3: {
            const Vec4 &a = regs[in.a];
            float l = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z);
            float il = l > 1e-7f ? 1.f / l : 0.f;
            regs[in.dst] = Vec4(a.x * il, a.y * il, a.z * il, 0.f);
            break;
          }
          case Opcode::Norm4: {
            const Vec4 &a = regs[in.a];
            float l = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z + a.w * a.w);
            float il = l > 1e-7f ? 1.f / l : 0.f;
            regs[in.dst] = Vec4(a.x * il, a.y * il, a.z * il, a.w * il);
            break;
          }
          case Opcode::Hash11:
            regs[in.dst] = Vec4(hash11(regs[in.a].x));
            break;
          case Opcode::Hash21:
            regs[in.dst] = Vec4(hash21(regs[in.a].x, regs[in.a].y));
            break;
          case Opcode::Noise2:
            regs[in.dst] = Vec4(noise2(regs[in.a].x, regs[in.a].y));
            break;
          case Opcode::Fbm2:
            regs[in.dst] = Vec4(fbm2(regs[in.a].x, regs[in.a].y));
            break;
          case Opcode::Hsv2Rgb:
            regs[in.dst] = hsv2rgb(regs[in.a]);
            break;
          case Opcode::Field6: {
            const float wx = regs[in.a].x, wy = regs[in.a].y;
            float sumW = 0.0001f, r = 0.f, g = 0.f, b = 0.f;
            for (int i = 0; i < 6; ++i) {
              const float dx = wx - f6cx[i], dy = wy - f6cy[i];
              const float w = fastExpNeg(dx * dx * f6invRx2[i] + dy * dy * f6invRy2[i]);
              sumW += w;
              r += u.palette[i].x * w;
              g += u.palette[i].y * w;
              b += u.palette[i].z * w;
            }
            const float invW = 1.f / sumW;
            regs[in.dst] = Vec4(r * invW, g * invW, b * invW, 1.f);
            break;
          }
          case Opcode::Jmp:
            pc = in.imm;
            break;
          case Opcode::JmpFalse:
            if (regs[in.a].x == 0.f) pc = in.imm;
            break;
          case Opcode::Ret:
            ret = regs[in.a];
            pc = instCount;
            break;
          }
        }
        const float rr = std::isfinite(ret.x) ? std::clamp(ret.x, 0.f, 1.f) : 0.f;
        const float gg = std::isfinite(ret.y) ? std::clamp(ret.y, 0.f, 1.f) : 0.f;
        const float bb = std::isfinite(ret.z) ? std::clamp(ret.z, 0.f, 1.f) : 0.f;
        const float aa = (inLanesOut == 4 && std::isfinite(ret.w)) ? std::clamp(ret.w, 0.f, 1.f) : 1.f;
        const uint32_t ri = static_cast<uint32_t>(rr * 255.f + 0.5f);
        const uint32_t gi = static_cast<uint32_t>(gg * 255.f + 0.5f);
        const uint32_t bi = static_cast<uint32_t>(bb * 255.f + 0.5f);
        const uint32_t ai = static_cast<uint32_t>(aa * 255.f + 0.5f);
        row[x] = (ai << 24) | (ri << 16) | (gi << 8) | bi;
      }
      if (budgetHits > 64) {
        if (timedOut) *timedOut = true;
        return;
      }
    }
    if (budgetHits > 0 && timedOut) *timedOut = true;
  }

private:
  bool compiled = false;
  uint8_t inLanesOut = 4;
  std::string errMsg;
  std::vector<Inst> code;
  std::vector<Vec4> consts;
  std::vector<std::string> optNames;
  std::vector<float> boundOpts;

  static inline float fastSin(float x) {
    x -= std::floor(x * 0.15915494f + 0.5f) * 6.2831853f;
    const float y = 1.27323954f * x - 0.405284735f * x * std::fabs(x);
    return 0.225f * (y * std::fabs(y) - y) + y;
  }
  static inline float fastGauss(float z) {
    const float z2 = z * z;
    return 1.f / (1.f + z2 * (1.f + z2 * (0.5f + z2 * 0.1666667f)));
  }
  static inline float fastExpNeg(float x) {
    if (x <= 0.f) return 1.f;
    return 1.f / (1.f + x * (1.f + x * (0.5f + x * 0.1666667f)));
  }
  static inline float smoothStep(float e0, float e1, float x) {
    const float d = e1 - e0;
    if (std::fabs(d) <= 1e-8f) return x < e0 ? 0.f : 1.f;
    const float t = std::clamp((x - e0) / d, 0.f, 1.f);
    return t * t * (3.f - 2.f * t);
  }
  static inline float hash11(float p) {
    p = p - std::floor(p * 0.1031f) * (1.f / 0.1031f);
    p *= p + 33.33f;
    p *= p + p;
    return p - std::floor(p);
  }
  static inline float hash21(float x, float y) {
    float p = std::sin(x * 127.1f + y * 311.7f) * 43758.5453f;
    return p - std::floor(p);
  }
  static inline float noise2(float x, float y) {
    const float ix = std::floor(x), iy = std::floor(y);
    const float fx = x - ix, fy = y - iy;
    const float ux = fx * fx * (3.f - 2.f * fx);
    const float uy = fy * fy * (3.f - 2.f * fy);
    const float a = hash21(ix, iy);
    const float b = hash21(ix + 1.f, iy);
    const float c = hash21(ix, iy + 1.f);
    const float d = hash21(ix + 1.f, iy + 1.f);
    return a + (b - a) * ux + (c - a) * uy + (a - b - c + d) * ux * uy;
  }
  static inline float fbm2(float x, float y) {
    float v = 0.f, amp = 0.5f;
    for (int i = 0; i < 3; ++i) {
      v += amp * noise2(x, y);
      x = x * 2.02f + 13.7f;
      y = y * 2.02f - 7.3f;
      amp *= 0.5f;
    }
    return v;
  }
  static inline Vec4 hsv2rgb(const Vec4 &c) {
    const float h = (c.x - std::floor(c.x)) * 6.f;
    const float s = std::clamp(c.y, 0.f, 1.f);
    const float v = std::clamp(c.z, 0.f, 1.f);
    const float p = std::clamp(std::fabs(std::fmod(h + 0.f, 6.f) - 3.f) - 1.f, 0.f, 1.f);
    const float q = std::clamp(std::fabs(std::fmod(h + 4.f, 6.f) - 3.f) - 1.f, 0.f, 1.f);
    const float r = std::clamp(std::fabs(std::fmod(h + 2.f, 6.f) - 3.f) - 1.f, 0.f, 1.f);
    return Vec4(v * (1.f - s + s * p), v * (1.f - s + s * q), v * (1.f - s + s * r), 1.f);
  }

  // Recursive-descent GLSL-subset compiler -> flat Vec4 register bytecode.
  struct Compiler {
    enum class TokKind {
      Eof, Ident, Number,
      LParen, RParen, LBrace, RBrace, LBracket, RBracket,
      Comma, Semi, Dot, Question, Colon,
      Plus, Minus, Star, Slash, Percent, Bang,
      Assign, PlusEq, MinusEq, StarEq, SlashEq, PlusPlus, MinusMinus,
      Lt, Le, Gt, Ge, Eq, Ne, AndAnd, OrOr
    };
    struct Tok { TokKind kind = TokKind::Eof; std::string text; float num = 0.f; int line = 1; };
    struct ExprVal { uint8_t reg = 0; uint8_t lanes = 1; bool temp = true; };
    struct VarInfo { uint8_t reg = 0; uint8_t lanes = 1; };

    ShaderProgram &prog;
    const std::string &src;
    std::vector<Tok> toks;
    size_t pos = 0;
    std::string err;
    std::vector<std::map<std::string, VarInfo>> scopes;
    int nextReg = 1; // reg 0 reserved for main(vec2 uv)
    int tempFloor = 1;

    Compiler(ShaderProgram &p, const std::string &s) : prog(p), src(s) {}

    bool fail(const std::string &msg, int line = -1) {
      if (err.empty()) {
        int ln = line > 0 ? line : (pos < toks.size() ? toks[pos].line : 1);
        err = "surface.fshader:" + std::to_string(ln) + ": " + msg;
      }
      return false;
    }

    bool lex() {
      size_t i = 0, n = src.size();
      int line = 1;
      while (i < n) {
        char c = src[i];
        if (c == '\n') { ++line; ++i; continue; }
        if (std::isspace(static_cast<unsigned char>(c))) { ++i; continue; }
        if (c == '/' && i + 1 < n && src[i + 1] == '/') {
          while (i < n && src[i] != '\n') ++i;
          continue;
        }
        if (c == '/' && i + 1 < n && src[i + 1] == '*') {
          i += 2;
          while (i + 1 < n && !(src[i] == '*' && src[i + 1] == '/')) {
            if (src[i] == '\n') ++line;
            ++i;
          }
          if (i + 1 < n) i += 2;
          continue;
        }
        if (std::isalpha(static_cast<unsigned char>(c)) || c == '_') {
          size_t start = i;
          while (i < n && (std::isalnum(static_cast<unsigned char>(src[i])) || src[i] == '_')) ++i;
          toks.push_back({TokKind::Ident, src.substr(start, i - start), 0.f, line});
          continue;
        }
        if (std::isdigit(static_cast<unsigned char>(c)) || (c == '.' && i + 1 < n && std::isdigit(static_cast<unsigned char>(src[i + 1])))) {
          size_t start = i;
          while (i < n && (std::isdigit(static_cast<unsigned char>(src[i])) || src[i] == '.')) ++i;
          if (i < n && (src[i] == 'e' || src[i] == 'E')) {
            ++i;
            if (i < n && (src[i] == '+' || src[i] == '-')) ++i;
            while (i < n && std::isdigit(static_cast<unsigned char>(src[i]))) ++i;
          }
          if (i < n && (src[i] == 'f' || src[i] == 'F')) ++i;
          std::string t = src.substr(start, i - start);
          toks.push_back({TokKind::Number, t, std::strtof(t.c_str(), nullptr), line});
          continue;
        }
        auto two = [&](char next, TokKind k2, TokKind k1) {
          if (i + 1 < n && src[i + 1] == next) { toks.push_back({k2, "", 0.f, line}); i += 2; }
          else { toks.push_back({k1, "", 0.f, line}); ++i; }
        };
        switch (c) {
        case '(': toks.push_back({TokKind::LParen, "", 0.f, line}); ++i; break;
        case ')': toks.push_back({TokKind::RParen, "", 0.f, line}); ++i; break;
        case '{': toks.push_back({TokKind::LBrace, "", 0.f, line}); ++i; break;
        case '}': toks.push_back({TokKind::RBrace, "", 0.f, line}); ++i; break;
        case '[': toks.push_back({TokKind::LBracket, "", 0.f, line}); ++i; break;
        case ']': toks.push_back({TokKind::RBracket, "", 0.f, line}); ++i; break;
        case ',': toks.push_back({TokKind::Comma, "", 0.f, line}); ++i; break;
        case ';': toks.push_back({TokKind::Semi, "", 0.f, line}); ++i; break;
        case '.': toks.push_back({TokKind::Dot, "", 0.f, line}); ++i; break;
        case '?': toks.push_back({TokKind::Question, "", 0.f, line}); ++i; break;
        case ':': toks.push_back({TokKind::Colon, "", 0.f, line}); ++i; break;
        case '%': toks.push_back({TokKind::Percent, "", 0.f, line}); ++i; break;
        case '+':
          if (i + 1 < n && src[i + 1] == '+') { toks.push_back({TokKind::PlusPlus, "", 0.f, line}); i += 2; }
          else two('=', TokKind::PlusEq, TokKind::Plus);
          break;
        case '-':
          if (i + 1 < n && src[i + 1] == '-') { toks.push_back({TokKind::MinusMinus, "", 0.f, line}); i += 2; }
          else two('=', TokKind::MinusEq, TokKind::Minus);
          break;
        case '*': two('=', TokKind::StarEq, TokKind::Star); break;
        case '/': two('=', TokKind::SlashEq, TokKind::Slash); break;
        case '<': two('=', TokKind::Le, TokKind::Lt); break;
        case '>': two('=', TokKind::Ge, TokKind::Gt); break;
        case '=': two('=', TokKind::Eq, TokKind::Assign); break;
        case '!': two('=', TokKind::Ne, TokKind::Bang); break;
        case '&':
          if (i + 1 < n && src[i + 1] == '&') { toks.push_back({TokKind::AndAnd, "", 0.f, line}); i += 2; }
          else return fail("unexpected '&'", line);
          break;
        case '|':
          if (i + 1 < n && src[i + 1] == '|') { toks.push_back({TokKind::OrOr, "", 0.f, line}); i += 2; }
          else return fail("unexpected '|'", line);
          break;
        default:
          return fail(std::string("unexpected character '") + c + "'", line);
        }
      }
      toks.push_back({TokKind::Eof, "", 0.f, line});
      return true;
    }

    const Tok &peek(size_t off = 0) const {
      return pos + off < toks.size() ? toks[pos + off] : toks.back();
    }
    bool match(TokKind k) {
      if (peek().kind == k) { ++pos; return true; }
      return false;
    }
    bool expect(TokKind k, const char *what) {
      if (match(k)) return true;
      return fail(std::string("expected ") + what);
    }

    int emit(Inst in) {
      if (static_cast<int>(prog.code.size()) >= kMaxInsts) {
        fail("shader exceeds instruction limit");
        return -1;
      }
      int idx = static_cast<int>(prog.code.size());
      prog.code.push_back(in);
      return idx;
    }

    int addConst(const Vec4 &v) {
      int idx = static_cast<int>(prog.consts.size());
      prog.consts.push_back(v);
      return idx;
    }

    uint8_t allocReg() {
      if (nextReg >= kMaxRegs) {
        fail("shader register limit exceeded (simplify expressions or reduce local variables)");
        return kMaxRegs - 1;
      }
      return static_cast<uint8_t>(nextReg++);
    }

    static uint8_t typeLanes(const std::string &t) {
      if (t == "float" || t == "int" || t == "bool") return 1;
      if (t == "vec2") return 2;
      if (t == "vec3") return 3;
      if (t == "vec4") return 4;
      return 0;
    }

    VarInfo *findVar(const std::string &name) {
      for (int i = static_cast<int>(scopes.size()) - 1; i >= 0; --i) {
        auto it = scopes[i].find(name);
        if (it != scopes[i].end()) return &it->second;
      }
      return nullptr;
    }

    int getOptSlot(const std::string &name) {
      for (size_t i = 0; i < prog.optNames.size(); ++i)
        if (prog.optNames[i] == name) return static_cast<int>(i);
      prog.optNames.push_back(name);
      return static_cast<int>(prog.optNames.size() - 1);
    }

    bool run() {
      if (!lex()) return false;
      scopes.emplace_back();
      // Top-level: allow global const declarations before main(vec2 uv)
      bool foundMain = false;
      while (peek().kind != TokKind::Eof) {
        if (peek().kind == TokKind::Ident && peek().text == "const") {
          ++pos;
          if (!parseVarDecl()) return false;
          continue;
        }
        uint8_t retLanes = peek().kind == TokKind::Ident ? typeLanes(peek().text) : 0;
        if (!retLanes) return fail("expected type name (float/vec2/vec3/vec4)");
        ++pos;
        if (peek().kind != TokKind::Ident) return fail("expected identifier");
        std::string name = peek().text;
        ++pos;
        if (name == "main" && peek().kind == TokKind::LParen) {
          foundMain = true;
          prog.inLanesOut = retLanes;
          ++pos; // '('
          scopes.emplace_back();
          if (peek().kind != TokKind::RParen) {
            uint8_t pLanes = peek().kind == TokKind::Ident ? typeLanes(peek().text) : 0;
            if (pLanes != 2) return fail("main parameter must be 'vec2 uv'");
            ++pos;
            if (peek().kind != TokKind::Ident) return fail("expected parameter name");
            scopes.back()[peek().text] = {0, 2};
            ++pos;
          }
          if (!expect(TokKind::RParen, "')'")) return false;
          if (!parseBlock()) return false;
          scopes.pop_back();
          // Ensure shader terminates cleanly if no explicit return at end
          uint8_t defReg = allocReg();
          emit({Opcode::Const, defReg, 0, 0, 0, 0, 4, addConst(Vec4(0.f, 0.f, 0.f, 1.f))});
          emit({Opcode::Ret, 0, defReg});
          break;
        } else {
          // Top-level variable declaration
          --pos; --pos;
          if (!parseVarDecl()) return false;
        }
      }
      if (!foundMain) return fail("missing entrypoint 'vec4 main(vec2 uv)'");
      return err.empty();
    }

    bool parseBlock() {
      if (!expect(TokKind::LBrace, "'{'")) return false;
      scopes.emplace_back();
      int savedNext = nextReg;
      while (peek().kind != TokKind::RBrace && peek().kind != TokKind::Eof) {
        if (!parseStmt()) return false;
      }
      nextReg = savedNext;
      scopes.pop_back();
      return expect(TokKind::RBrace, "'}'");
    }

    bool parseStmt() {
      if (match(TokKind::Semi)) return true;
      if (peek().kind == TokKind::LBrace) return parseBlock();
      if (peek().kind == TokKind::Ident) {
        if (peek().text == "return") {
          ++pos;
          int savedTemp = nextReg;
          ExprVal v;
          if (!parseExpr(v)) return false;
          emit({Opcode::Ret, 0, v.reg});
          nextReg = savedTemp;
          return expect(TokKind::Semi, "';'");
        }
        if (peek().text == "if") {
          ++pos;
          if (!expect(TokKind::LParen, "'('")) return false;
          int savedTemp = nextReg;
          ExprVal cond;
          if (!parseExpr(cond)) return false;
          if (!expect(TokKind::RParen, "')'")) return false;
          int jf = emit({Opcode::JmpFalse, 0, cond.reg, 0, 0, 0, 1, 0});
          nextReg = savedTemp;
          if (!parseStmt()) return false;
          if (peek().kind == TokKind::Ident && peek().text == "else") {
            ++pos;
            int je = emit({Opcode::Jmp, 0, 0, 0, 0, 0, 1, 0});
            prog.code[jf].imm = static_cast<int32_t>(prog.code.size());
            if (!parseStmt()) return false;
            prog.code[je].imm = static_cast<int32_t>(prog.code.size());
          } else {
            prog.code[jf].imm = static_cast<int32_t>(prog.code.size());
          }
          return true;
        }
        if (peek().text == "for") {
          ++pos;
          if (!expect(TokKind::LParen, "'('")) return false;
          scopes.emplace_back();
          int savedReg = nextReg;
          if (peek().kind != TokKind::Semi) {
            if (peek().kind == TokKind::Ident && typeLanes(peek().text) > 0) {
              if (!parseVarDecl()) return false;
            } else {
              ExprVal ignored;
              if (!parseExpr(ignored)) return false;
              if (!expect(TokKind::Semi, "';'")) return false;
            }
          } else {
            ++pos;
          }
          int loopStart = static_cast<int>(prog.code.size());
          int jf = -1;
          if (peek().kind != TokKind::Semi) {
            int st = nextReg;
            ExprVal cond;
            if (!parseExpr(cond)) return false;
            jf = emit({Opcode::JmpFalse, 0, cond.reg, 0, 0, 0, 1, 0});
            nextReg = st;
          }
          if (!expect(TokKind::Semi, "';'")) return false;
          // Record step tokens and parse after body
          size_t stepStart = pos;
          int parenDepth = 0;
          while (peek().kind != TokKind::Eof) {
            if (peek().kind == TokKind::LParen) ++parenDepth;
            else if (peek().kind == TokKind::RParen) {
              if (parenDepth == 0) break;
              --parenDepth;
            }
            ++pos;
          }
          size_t stepEnd = pos;
          if (!expect(TokKind::RParen, "')'")) return false;
          if (!parseStmt()) return false;
          if (stepStart < stepEnd) {
            size_t afterBody = pos;
            pos = stepStart;
            int st = nextReg;
            ExprVal ignored;
            if (!parseExpr(ignored)) return false;
            nextReg = st;
            pos = afterBody;
          }
          emit({Opcode::Jmp, 0, 0, 0, 0, 0, 1, loopStart});
          if (jf >= 0) prog.code[jf].imm = static_cast<int32_t>(prog.code.size());
          nextReg = savedReg;
          scopes.pop_back();
          return true;
        }
        if (peek().text == "const") {
          ++pos;
          return parseVarDecl();
        }
        if (typeLanes(peek().text) > 0 && peek(1).kind == TokKind::Ident) {
          return parseVarDecl();
        }
      }
      int savedTemp = nextReg;
      ExprVal v;
      if (!parseExpr(v)) return false;
      nextReg = savedTemp;
      return expect(TokKind::Semi, "';'");
    }

    bool parseVarDecl() {
      uint8_t lanes = peek().kind == TokKind::Ident ? typeLanes(peek().text) : 0;
      if (!lanes) return fail("expected variable type");
      ++pos;
      do {
        if (peek().kind != TokKind::Ident) return fail("expected variable name");
        std::string name = peek().text;
        ++pos;
        uint8_t r = allocReg();
        scopes.back()[name] = {r, lanes};
        if (match(TokKind::Assign)) {
          int st = nextReg;
          ExprVal rhs;
          if (!parseAssign(rhs)) return false;
          emit({Opcode::Mov, r, rhs.reg, 0, 0, 0, lanes});
          nextReg = st;
        } else {
          emit({Opcode::Const, r, 0, 0, 0, 0, lanes, addConst(Vec4(0.f))});
        }
      } while (match(TokKind::Comma));
      return expect(TokKind::Semi, "';'");
    }

    bool parseExpr(ExprVal &out) { return parseAssign(out); }

    bool parseAssign(ExprVal &out) {
      if (peek().kind == TokKind::Ident) {
        auto k = peek(1).kind;
        if (k == TokKind::Assign || k == TokKind::PlusEq || k == TokKind::MinusEq ||
            k == TokKind::StarEq || k == TokKind::SlashEq) {
          VarInfo *v = findVar(peek().text);
          if (!v) return fail("unknown variable '" + peek().text + "'");
          pos += 2;
          ExprVal rhs;
          if (!parseAssign(rhs)) return false;
          if (k == TokKind::Assign) {
            emit({Opcode::Mov, v->reg, rhs.reg, 0, 0, 0, v->lanes});
          } else {
            Opcode op = k == TokKind::PlusEq ? Opcode::Add :
                        k == TokKind::MinusEq ? Opcode::Sub :
                        k == TokKind::StarEq ? Opcode::Mul : Opcode::Div;
            emit({op, v->reg, v->reg, rhs.reg, 0, 0, v->lanes});
          }
          out = {v->reg, v->lanes, false};
          return true;
        }
      }
      return parseTernary(out);
    }

    bool parseTernary(ExprVal &out) {
      if (!parseOr(out)) return false;
      if (match(TokKind::Question)) {
        ExprVal tVal, fVal;
        if (!parseExpr(tVal)) return false;
        if (!expect(TokKind::Colon, "':'")) return false;
        if (!parseTernary(fVal)) return false;
        uint8_t dst = allocReg();
        uint8_t lanes = std::max(tVal.lanes, fVal.lanes);
        emit({Opcode::Select, dst, out.reg, tVal.reg, fVal.reg, 0, lanes});
        out = {dst, lanes, true};
      }
      return true;
    }

    bool parseOr(ExprVal &out) {
      if (!parseAnd(out)) return false;
      while (match(TokKind::OrOr)) {
        ExprVal r;
        if (!parseAnd(r)) return false;
        uint8_t dst = allocReg();
        emit({Opcode::Or, dst, out.reg, r.reg, 0, 0, 1});
        out = {dst, 1, true};
      }
      return true;
    }

    bool parseAnd(ExprVal &out) {
      if (!parseEq(out)) return false;
      while (match(TokKind::AndAnd)) {
        ExprVal r;
        if (!parseEq(r)) return false;
        uint8_t dst = allocReg();
        emit({Opcode::And, dst, out.reg, r.reg, 0, 0, 1});
        out = {dst, 1, true};
      }
      return true;
    }

    bool parseEq(ExprVal &out) {
      if (!parseRel(out)) return false;
      while (peek().kind == TokKind::Eq || peek().kind == TokKind::Ne) {
        Opcode op = peek().kind == TokKind::Eq ? Opcode::Eq : Opcode::Ne;
        ++pos;
        ExprVal r;
        if (!parseRel(r)) return false;
        uint8_t dst = allocReg();
        emit({op, dst, out.reg, r.reg, 0, 0, 1});
        out = {dst, 1, true};
      }
      return true;
    }

    bool parseRel(ExprVal &out) {
      if (!parseAdd(out)) return false;
      while (peek().kind == TokKind::Lt || peek().kind == TokKind::Le ||
             peek().kind == TokKind::Gt || peek().kind == TokKind::Ge) {
        Opcode op = peek().kind == TokKind::Lt ? Opcode::Lt :
                    peek().kind == TokKind::Le ? Opcode::Le :
                    peek().kind == TokKind::Gt ? Opcode::Gt : Opcode::Ge;
        ++pos;
        ExprVal r;
        if (!parseAdd(r)) return false;
        uint8_t dst = allocReg();
        emit({op, dst, out.reg, r.reg, 0, 0, 1});
        out = {dst, 1, true};
      }
      return true;
    }

    bool parseAdd(ExprVal &out) {
      if (!parseMul(out)) return false;
      while (peek().kind == TokKind::Plus || peek().kind == TokKind::Minus) {
        Opcode op = peek().kind == TokKind::Plus ? Opcode::Add : Opcode::Sub;
        ++pos;
        ExprVal r;
        if (!parseMul(r)) return false;
        uint8_t dst = allocReg();
        uint8_t lanes = std::max(out.lanes, r.lanes);
        emit({op, dst, out.reg, r.reg, 0, 0, lanes});
        out = {dst, lanes, true};
      }
      return true;
    }

    bool parseMul(ExprVal &out) {
      if (!parseUnary(out)) return false;
      while (peek().kind == TokKind::Star || peek().kind == TokKind::Slash || peek().kind == TokKind::Percent) {
        Opcode op = peek().kind == TokKind::Star ? Opcode::Mul :
                    peek().kind == TokKind::Slash ? Opcode::Div : Opcode::Mod;
        ++pos;
        ExprVal r;
        if (!parseUnary(r)) return false;
        uint8_t dst = allocReg();
        uint8_t lanes = std::max(out.lanes, r.lanes);
        emit({op, dst, out.reg, r.reg, 0, 0, lanes});
        out = {dst, lanes, true};
      }
      return true;
    }

    bool parseUnary(ExprVal &out) {
      if (match(TokKind::Minus)) {
        if (!parseUnary(out)) return false;
        uint8_t dst = allocReg();
        emit({Opcode::Neg, dst, out.reg, 0, 0, 0, out.lanes});
        out = {dst, out.lanes, true};
        return true;
      }
      if (match(TokKind::Plus)) return parseUnary(out);
      if (match(TokKind::Bang)) {
        if (!parseUnary(out)) return false;
        uint8_t dst = allocReg();
        emit({Opcode::Not, dst, out.reg, 0, 0, 0, 1});
        out = {dst, 1, true};
        return true;
      }
      if (match(TokKind::PlusPlus) || match(TokKind::MinusMinus)) {
        bool inc = toks[pos - 1].kind == TokKind::PlusPlus;
        if (peek().kind != TokKind::Ident) return fail("expected variable after ++/--");
        VarInfo *v = findVar(peek().text);
        if (!v) return fail("unknown variable '" + peek().text + "'");
        ++pos;
        uint8_t one = allocReg();
        emit({Opcode::Const, one, 0, 0, 0, 0, 1, addConst(Vec4(1.f))});
        emit({inc ? Opcode::Add : Opcode::Sub, v->reg, v->reg, one, 0, 0, v->lanes});
        out = {v->reg, v->lanes, false};
        return true;
      }
      return parsePostfix(out);
    }

    bool parsePostfix(ExprVal &out) {
      if (!parsePrimary(out)) return false;
      for (;;) {
        if (match(TokKind::Dot)) {
          if (peek().kind != TokKind::Ident) return fail("expected swizzle after '.'");
          std::string sw = peek().text;
          ++pos;
          if (sw.empty() || sw.size() > 4) return fail("invalid swizzle '." + sw + "'");
          int mask = 0;
          for (size_t i = 0; i < sw.size(); ++i) {
            int lane = -1;
            switch (sw[i]) {
            case 'x': case 'r': lane = 0; break;
            case 'y': case 'g': lane = 1; break;
            case 'z': case 'b': lane = 2; break;
            case 'w': case 'a': lane = 3; break;
            default: return fail("invalid swizzle component '" + sw + "'");
            }
            mask |= (lane << (i * 2));
          }
          uint8_t dst = allocReg();
          emit({Opcode::Swizzle, dst, out.reg, 0, 0, 0, static_cast<uint8_t>(sw.size()), mask});
          out = {dst, static_cast<uint8_t>(sw.size()), true};
        } else if (peek().kind == TokKind::PlusPlus || peek().kind == TokKind::MinusMinus) {
          bool inc = peek().kind == TokKind::PlusPlus;
          ++pos;
          if (out.temp) return fail("cannot apply ++/-- to temporary");
          uint8_t prev = allocReg();
          emit({Opcode::Mov, prev, out.reg, 0, 0, 0, out.lanes});
          uint8_t one = allocReg();
          emit({Opcode::Const, one, 0, 0, 0, 0, 1, addConst(Vec4(1.f))});
          emit({inc ? Opcode::Add : Opcode::Sub, out.reg, out.reg, one, 0, 0, out.lanes});
          out = {prev, out.lanes, true};
        } else {
          break;
        }
      }
      return true;
    }

    bool parsePrimary(ExprVal &out) {
      if (match(TokKind::LParen)) {
        if (!parseExpr(out)) return false;
        return expect(TokKind::RParen, "')'");
      }
      if (peek().kind == TokKind::Number) {
        float val = peek().num;
        ++pos;
        uint8_t dst = allocReg();
        emit({Opcode::Const, dst, 0, 0, 0, 0, 1, addConst(Vec4(val))});
        out = {dst, 1, true};
        return true;
      }
      if (peek().kind == TokKind::Ident) {
        std::string name = peek().text;
        ++pos;
        if (name == "true" || name == "false") {
          uint8_t dst = allocReg();
          emit({Opcode::Const, dst, 0, 0, 0, 0, 1, addConst(Vec4(name == "true" ? 1.f : 0.f))});
          out = {dst, 1, true};
          return true;
        }
        // Array indexing for u_palette[i] / u_waves[i]
        if ((name == "u_palette" || name == "u_waves") && match(TokKind::LBracket)) {
          ExprVal idx;
          if (!parseExpr(idx)) return false;
          if (!expect(TokKind::RBracket, "']'")) return false;
          uint8_t dst = allocReg();
          emit({name == "u_palette" ? Opcode::LoadPal : Opcode::LoadWave, dst, idx.reg, 0, 0, 0, 3});
          out = {dst, 3, true};
          return true;
        }
        // Function call / vector constructor
        if (match(TokKind::LParen)) {
          std::vector<ExprVal> args;
          if (peek().kind != TokKind::RParen) {
            do {
              ExprVal a;
              if (!parseExpr(a)) return false;
              args.push_back(a);
            } while (match(TokKind::Comma));
          }
          if (!expect(TokKind::RParen, "')'")) return false;
          return emitCall(name, args, out);
        }
        // Built-in uniforms
        int uSlot = -1;
        uint8_t uLanes = 1;
        if (name == "u_uv") { uSlot = 0; uLanes = 2; }
        else if (name == "u_size") { uSlot = 1; uLanes = 2; }
        else if (name == "u_aspect") { uSlot = 2; uLanes = 1; }
        else if (name == "u_time") { uSlot = 3; uLanes = 1; }
        else if (name == "u_dark") { uSlot = 4; uLanes = 1; }
        else if (name == "u_sheen") { uSlot = 5; uLanes = 1; }
        else if (name == "u_card") { uSlot = 6; uLanes = 3; }
        else if (name == "u_ink") { uSlot = 7; uLanes = 3; }
        else if (name == "u_soft") { uSlot = 8; uLanes = 3; }
        else if (name == "u_accent") { uSlot = 9; uLanes = 3; }
        else if (name == "u_tint") { uSlot = 10; uLanes = 3; }
        else if (name == "u_line") { uSlot = 11; uLanes = 3; }
        else if (name == "u_mark") { uSlot = 12; uLanes = 3; }
        if (uSlot >= 0) {
          uint8_t dst = allocReg();
          emit({Opcode::LoadU, dst, 0, 0, 0, 0, uLanes, uSlot});
          out = {dst, uLanes, true};
          return true;
        }
        if (name.size() > 6 && name.compare(0, 6, "u_opt_") == 0) {
          int slot = getOptSlot(name.substr(6));
          uint8_t dst = allocReg();
          emit({Opcode::LoadOpt, dst, 0, 0, 0, 0, 1, slot});
          out = {dst, 1, true};
          return true;
        }
        VarInfo *v = findVar(name);
        if (!v) return fail("unknown identifier '" + name + "'");
        out = {v->reg, v->lanes, false};
        return true;
      }
      return fail("unexpected token in expression");
    }

    uint8_t extractLane(const ExprVal &v, int lane) {
      if (v.lanes == 1 && lane == 0) return v.reg;
      uint8_t r = allocReg();
      emit({Opcode::Swizzle, r, v.reg, 0, 0, 0, 1, lane});
      return r;
    }

    bool emitCall(const std::string &name, const std::vector<ExprVal> &args, ExprVal &out) {
      if (name == "float" || name == "int") {
        if (args.size() != 1) return fail(name + "() expects 1 argument");
        uint8_t r = extractLane(args[0], 0);
        out = {r, 1, true};
        return true;
      }
      if (name == "vec2" || name == "vec3" || name == "vec4" || name == "rgb") {
        uint8_t target = (name == "vec2") ? 2 : (name == "vec4") ? 4 : 3;
        if (args.size() == 1 && args[0].lanes == 1) {
          uint8_t dst = allocReg();
          emit({Opcode::Swizzle, dst, args[0].reg, 0, 0, 0, target, 0}); // .xxxx
          out = {dst, target, true};
          return true;
        }
        std::vector<uint8_t> scalars;
        for (const auto &a : args) {
          for (int l = 0; l < a.lanes && scalars.size() < target; ++l)
            scalars.push_back(extractLane(a, l));
        }
        if (scalars.size() != target)
          return fail(name + "() component count mismatch");
        uint8_t dst = allocReg();
        if (target == 2) emit({Opcode::Pack2, dst, scalars[0], scalars[1], 0, 0, 2});
        else if (target == 3) emit({Opcode::Pack3, dst, scalars[0], scalars[1], scalars[2], 0, 3});
        else emit({Opcode::Pack4, dst, scalars[0], scalars[1], scalars[2], scalars[3], 4});
        out = {dst, target, true};
        return true;
      }
      if (name == "u_palette" || name == "u_waves") {
        if (args.size() != 1) return fail(name + "() expects 1 argument");
        uint8_t dst = allocReg();
        emit({name == "u_palette" ? Opcode::LoadPal : Opcode::LoadWave, dst, args[0].reg, 0, 0, 0, 3});
        out = {dst, 3, true};
        return true;
      }
      auto unary = [&](Opcode op) -> bool {
        if (args.size() != 1) return fail(name + "() expects 1 argument");
        uint8_t dst = allocReg();
        emit({op, dst, args[0].reg, 0, 0, 0, args[0].lanes});
        out = {dst, args[0].lanes, true};
        return true;
      };
      auto binary = [&](Opcode op) -> bool {
        if (args.size() != 2) return fail(name + "() expects 2 arguments");
        uint8_t dst = allocReg();
        uint8_t lanes = std::max(args[0].lanes, args[1].lanes);
        emit({op, dst, args[0].reg, args[1].reg, 0, 0, lanes});
        out = {dst, lanes, true};
        return true;
      };
      auto ternary = [&](Opcode op) -> bool {
        if (args.size() != 3) return fail(name + "() expects 3 arguments");
        uint8_t dst = allocReg();
        uint8_t lanes = std::max({args[0].lanes, args[1].lanes, args[2].lanes});
        emit({op, dst, args[0].reg, args[1].reg, args[2].reg, 0, lanes});
        out = {dst, lanes, true};
        return true;
      };

      if (name == "sin") return unary(Opcode::Sin);
      if (name == "cos") return unary(Opcode::Cos);
      if (name == "tan") return unary(Opcode::Tan);
      if (name == "abs") return unary(Opcode::Abs);
      if (name == "floor") return unary(Opcode::Floor);
      if (name == "ceil") return unary(Opcode::Ceil);
      if (name == "fract") return unary(Opcode::Fract);
      if (name == "sqrt") return unary(Opcode::Sqrt);
      if (name == "exp") return unary(Opcode::Exp);
      if (name == "log") return unary(Opcode::Log);
      if (name == "sign") return unary(Opcode::Sign);
      if (name == "gauss") return unary(Opcode::Gauss);
      if (name == "expneg") return unary(Opcode::ExpNeg);
      if (name == "min") return binary(Opcode::Min);
      if (name == "max") return binary(Opcode::Max);
      if (name == "pow") return binary(Opcode::Pow);
      if (name == "mod") return binary(Opcode::Mod);
      if (name == "step") return binary(Opcode::Step);
      if (name == "screen") return binary(Opcode::Screen);
      if (name == "clamp") return ternary(Opcode::Clamp);
      if (name == "mix") return ternary(Opcode::Mix);
      if (name == "smoothstep") return ternary(Opcode::SmoothStep);
      if (name == "length") {
        if (args.size() != 1) return fail("length() expects 1 argument");
        uint8_t dst = allocReg();
        Opcode op = args[0].lanes <= 2 ? Opcode::Len2 : args[0].lanes == 3 ? Opcode::Len3 : Opcode::Len4;
        emit({op, dst, args[0].reg, 0, 0, 0, 1});
        out = {dst, 1, true};
        return true;
      }
      if (name == "distance") {
        if (args.size() != 2) return fail("distance() expects 2 arguments");
        uint8_t diff = allocReg();
        uint8_t lanes = std::max(args[0].lanes, args[1].lanes);
        emit({Opcode::Sub, diff, args[0].reg, args[1].reg, 0, 0, lanes});
        uint8_t dst = allocReg();
        Opcode op = lanes <= 2 ? Opcode::Len2 : lanes == 3 ? Opcode::Len3 : Opcode::Len4;
        emit({op, dst, diff, 0, 0, 0, 1});
        out = {dst, 1, true};
        return true;
      }
      if (name == "dot") {
        if (args.size() != 2) return fail("dot() expects 2 arguments");
        uint8_t dst = allocReg();
        uint8_t lanes = std::max(args[0].lanes, args[1].lanes);
        Opcode op = lanes <= 2 ? Opcode::Dot2 : lanes == 3 ? Opcode::Dot3 : Opcode::Dot4;
        emit({op, dst, args[0].reg, args[1].reg, 0, 0, 1});
        out = {dst, 1, true};
        return true;
      }
      if (name == "normalize") {
        if (args.size() != 1) return fail("normalize() expects 1 argument");
        uint8_t dst = allocReg();
        Opcode op = args[0].lanes <= 2 ? Opcode::Norm2 : args[0].lanes == 3 ? Opcode::Norm3 : Opcode::Norm4;
        emit({op, dst, args[0].reg, 0, 0, 0, args[0].lanes});
        out = {dst, args[0].lanes, true};
        return true;
      }
      if (name == "hash11") {
        if (args.size() != 1) return fail("hash11() expects 1 argument");
        uint8_t dst = allocReg();
        emit({Opcode::Hash11, dst, args[0].reg, 0, 0, 0, 1});
        out = {dst, 1, true};
        return true;
      }
      if (name == "hash21" || name == "noise2" || name == "fbm2") {
        if (args.size() != 1) return fail(name + "() expects 1 vec2 argument");
        uint8_t dst = allocReg();
        Opcode op = name == "hash21" ? Opcode::Hash21 : name == "noise2" ? Opcode::Noise2 : Opcode::Fbm2;
        emit({op, dst, args[0].reg, 0, 0, 0, 1});
        out = {dst, 1, true};
        return true;
      }
      if (name == "hsv2rgb") {
        if (args.size() != 1) return fail("hsv2rgb() expects 1 vec3 argument");
        uint8_t dst = allocReg();
        emit({Opcode::Hsv2Rgb, dst, args[0].reg, 0, 0, 0, 3});
        out = {dst, 3, true};
        return true;
      }
      if (name == "field6") {
        if (args.size() != 1) return fail("field6() expects 1 vec2 argument");
        uint8_t dst = allocReg();
        emit({Opcode::Field6, dst, args[0].reg, 0, 0, 0, 3});
        out = {dst, 3, true};
        return true;
      }
      return fail("unknown function '" + name + "'");
    }
  };
};

} // namespace finputTheme
#pragma pop_macro("emit")
