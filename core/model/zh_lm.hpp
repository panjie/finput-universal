#pragma once
#include "mapping.hpp"
#include <algorithm>
#include <array>
#include <cstdlib>
#include <optional>
#include <vector>
#include <set>
#include <unordered_set>
#include <string_view>
#ifdef _WIN32
struct lua_State;
#else
#include <lua.hpp>
#endif
#include <atomic>
#include <bitset>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#if defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))
#define ZHLM_X86_AVX2 1
#define ZHLM_AVX2_FN __attribute__((target("avx2,fma")))
#include <immintrin.h>
#elif defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
#define ZHLM_X86_AVX2 0
#include <emmintrin.h>
#else
#define ZHLM_X86_AVX2 0
#endif

namespace zhLm {

namespace detail {

struct Json {
  enum Kind { Null, Bool, Number, String, Array, Object } kind = Null;
  bool boolean = false;
  double number = 0.0;
  std::string str;
  std::vector<Json> arr;
  std::map<std::string, Json> obj;
};

class JsonParser {
  const char *p;
  const char *end;
  int depth = 0;

  void skipWs() {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n'))
      ++p;
  }

  static void appendUtf8(std::string &out, uint32_t cp) {
    if (cp <= 0x7f) {
      out.push_back(static_cast<char>(cp));
    } else if (cp <= 0x7ff) {
      out.push_back(static_cast<char>(0xc0 | (cp >> 6)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else if (cp <= 0xffff) {
      out.push_back(static_cast<char>(0xe0 | (cp >> 12)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    } else if (cp <= 0x10ffff) {
      out.push_back(static_cast<char>(0xf0 | (cp >> 18)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3f)));
      out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3f)));
      out.push_back(static_cast<char>(0x80 | (cp & 0x3f)));
    }
  }

  bool parseHex4(uint32_t &val) {
    if (end - p < 4)
      return false;
    val = 0;
    for (int i = 0; i < 4; ++i) {
      char c = *p++;
      val <<= 4;
      if (c >= '0' && c <= '9')
        val |= static_cast<uint32_t>(c - '0');
      else if (c >= 'a' && c <= 'f')
        val |= static_cast<uint32_t>(c - 'a' + 10);
      else if (c >= 'A' && c <= 'F')
        val |= static_cast<uint32_t>(c - 'A' + 10);
      else
        return false;
    }
    return true;
  }

  bool parseString(std::string &out) {
    if (p >= end || *p != '"')
      return false;
    ++p;
    out.clear();
    while (p < end) {
      char c = *p++;
      if (c == '"')
        return true;
      if (static_cast<unsigned char>(c) < 0x20)
        return false;
      if (c != '\\') {
        out.push_back(c);
        continue;
      }
      if (p >= end)
        return false;
      char esc = *p++;
      switch (esc) {
      case '"':
      case '\\':
      case '/':
        out.push_back(esc);
        break;
      case 'b':
        out.push_back('\b');
        break;
      case 'f':
        out.push_back('\f');
        break;
      case 'n':
        out.push_back('\n');
        break;
      case 'r':
        out.push_back('\r');
        break;
      case 't':
        out.push_back('\t');
        break;
      case 'u': {
        uint32_t cp = 0;
        if (!parseHex4(cp))
          return false;
        if (cp >= 0xd800 && cp <= 0xdbff) {
          if (end - p < 2 || p[0] != '\\' || p[1] != 'u')
            return false;
          p += 2;
          uint32_t low = 0;
          if (!parseHex4(low) || low < 0xdc00 || low > 0xdfff)
            return false;
          cp = 0x10000 + (((cp - 0xd800) << 10) | (low - 0xdc00));
        }
        appendUtf8(out, cp);
        break;
      }
      default:
        return false;
      }
    }
    return false;
  }

  bool parseNumber(double &out) {
    const char *start = p;
    if (p < end && *p == '-')
      ++p;
    if (p >= end)
      return false;
    if (*p == '0') {
      ++p;
    } else if (*p >= '1' && *p <= '9') {
      while (p < end && *p >= '0' && *p <= '9')
        ++p;
    } else {
      return false;
    }
    if (p < end && *p == '.') {
      ++p;
      if (p >= end || *p < '0' || *p > '9')
        return false;
      while (p < end && *p >= '0' && *p <= '9')
        ++p;
    }
    if (p < end && (*p == 'e' || *p == 'E')) {
      ++p;
      if (p < end && (*p == '+' || *p == '-'))
        ++p;
      if (p >= end || *p < '0' || *p > '9')
        return false;
      while (p < end && *p >= '0' && *p <= '9')
        ++p;
    }
    std::string tmp(start, static_cast<size_t>(p - start));
    char *numEnd = nullptr;
    out = std::strtod(tmp.c_str(), &numEnd);
    return numEnd == tmp.c_str() + tmp.size();
  }

public:
  JsonParser(const char *data, size_t size) : p(data), end(data + size) {}

  bool parse(Json &out) {
    skipWs();
    if (!parseValue(out))
      return false;
    skipWs();
    return p == end;
  }

  bool parseValue(Json &out) {
    if (depth >= 32)
      return false;
    skipWs();
    if (p >= end)
      return false;
    char c = *p;
    if (c == '"') {
      out.kind = Json::String;
      return parseString(out.str);
    }
    if (c == '{') {
      ++p;
      ++depth;
      out.kind = Json::Object;
      out.obj.clear();
      skipWs();
      if (p < end && *p == '}') {
        ++p;
        --depth;
        return true;
      }
      while (p < end) {
        skipWs();
        std::string key;
        if (!parseString(key))
          return false;
        skipWs();
        if (p >= end || *p != ':')
          return false;
        ++p;
        Json val;
        if (!parseValue(val))
          return false;
        out.obj[std::move(key)] = std::move(val);
        skipWs();
        if (p < end && *p == ',') {
          ++p;
          continue;
        }
        if (p < end && *p == '}') {
          ++p;
          --depth;
          return true;
        }
        return false;
      }
      return false;
    }
    if (c == '[') {
      ++p;
      ++depth;
      out.kind = Json::Array;
      out.arr.clear();
      skipWs();
      if (p < end && *p == ']') {
        ++p;
        --depth;
        return true;
      }
      while (p < end) {
        Json val;
        if (!parseValue(val))
          return false;
        out.arr.push_back(std::move(val));
        skipWs();
        if (p < end && *p == ',') {
          ++p;
          continue;
        }
        if (p < end && *p == ']') {
          ++p;
          --depth;
          return true;
        }
        return false;
      }
      return false;
    }
    if (end - p >= 4 && std::memcmp(p, "true", 4) == 0) {
      p += 4;
      out.kind = Json::Bool;
      out.boolean = true;
      return true;
    }
    if (end - p >= 5 && std::memcmp(p, "false", 5) == 0) {
      p += 5;
      out.kind = Json::Bool;
      out.boolean = false;
      return true;
    }
    if (end - p >= 4 && std::memcmp(p, "null", 4) == 0) {
      p += 4;
      out.kind = Json::Null;
      return true;
    }
    out.kind = Json::Number;
    return parseNumber(out.number);
  }
};

inline bool decodeUtf8(const std::string &s, std::vector<uint32_t> &out) {
  out.clear();
  const auto *u = reinterpret_cast<const unsigned char *>(s.data());
  size_t i = 0, n = s.size();
  while (i < n) {
    uint32_t cp = 0;
    unsigned char b0 = u[i];
    if (b0 < 0x80) {
      cp = b0;
      ++i;
    } else if ((b0 & 0xe0) == 0xc0 && i + 1 < n && (u[i + 1] & 0xc0) == 0x80) {
      cp = ((b0 & 0x1f) << 6) | (u[i + 1] & 0x3f);
      if (cp < 0x80)
        return false;
      i += 2;
    } else if ((b0 & 0xf0) == 0xe0 && i + 2 < n && (u[i + 1] & 0xc0) == 0x80 &&
               (u[i + 2] & 0xc0) == 0x80) {
      cp = ((b0 & 0x0f) << 12) | ((u[i + 1] & 0x3f) << 6) | (u[i + 2] & 0x3f);
      if (cp < 0x800 || (cp >= 0xd800 && cp <= 0xdfff))
        return false;
      i += 3;
    } else if ((b0 & 0xf8) == 0xf0 && i + 3 < n && (u[i + 1] & 0xc0) == 0x80 &&
               (u[i + 2] & 0xc0) == 0x80 && (u[i + 3] & 0xc0) == 0x80) {
      cp = ((b0 & 0x07) << 18) | ((u[i + 1] & 0x3f) << 12) |
           ((u[i + 2] & 0x3f) << 6) | (u[i + 3] & 0x3f);
      if (cp < 0x10000 || cp > 0x10ffff)
        return false;
      i += 4;
    } else {
      return false;
    }
    out.push_back(cp);
  }
  return true;
}

inline bool useAvx2() {
#if ZHLM_X86_AVX2
  static const bool available = [] {
    __builtin_cpu_init();
    return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
  }();
  return available;
#else
  return false;
#endif
}

#if ZHLM_X86_AVX2
static ZHLM_AVX2_FN __attribute__((always_inline)) inline float hsum8Avx2(__m256 a) {
  __m128 s = _mm_add_ps(_mm256_castps256_ps128(a), _mm256_extractf128_ps(a, 1));
  s = _mm_add_ps(s, _mm_movehl_ps(s, s));
  s = _mm_add_ss(s, _mm_shuffle_ps(s, s, 1));
  return _mm_cvtss_f32(s);
}

static ZHLM_AVX2_FN __attribute__((always_inline)) inline __m256 fastExp8Avx2(__m256 x) {
  x = _mm256_min_ps(_mm256_max_ps(x, _mm256_set1_ps(-87.3f)), _mm256_set1_ps(88.3f));
  const __m256 fx = _mm256_floor_ps(_mm256_fmadd_ps(x, _mm256_set1_ps(1.44269504088896341f), _mm256_set1_ps(0.5f)));
  x = _mm256_fnmadd_ps(fx, _mm256_set1_ps(0.693359375f), x);
  x = _mm256_fnmadd_ps(fx, _mm256_set1_ps(-2.12194440e-4f), x);
  __m256 y = _mm256_set1_ps(1.9875691500e-4f);
  y = _mm256_fmadd_ps(y, x, _mm256_set1_ps(1.3981999507e-3f));
  y = _mm256_fmadd_ps(y, x, _mm256_set1_ps(8.3334519073e-3f));
  y = _mm256_fmadd_ps(y, x, _mm256_set1_ps(4.1665795894e-2f));
  y = _mm256_fmadd_ps(y, x, _mm256_set1_ps(1.6666665459e-1f));
  y = _mm256_fmadd_ps(y, x, _mm256_set1_ps(5.0000001201e-1f));
  y = _mm256_fmadd_ps(y, _mm256_mul_ps(x, x), _mm256_add_ps(x, _mm256_set1_ps(1.0f)));
  const __m256i e = _mm256_slli_epi32(_mm256_add_epi32(_mm256_cvtps_epi32(fx), _mm256_set1_epi32(127)), 23);
  return _mm256_mul_ps(y, _mm256_castsi256_ps(e));
}

static ZHLM_AVX2_FN float logSumExpAvx2(const float *lg, int n) {
  __m256 maxV = _mm256_set1_ps(-1e30f);
  int v = 0;
  for (; v + 8 <= n; v += 8)
    maxV = _mm256_max_ps(maxV, _mm256_loadu_ps(lg + v));
  alignas(32) float tmp[8];
  _mm256_store_ps(tmp, maxV);
  float maxL = tmp[0];
  for (int k = 1; k < 8; ++k)
    if (tmp[k] > maxL) maxL = tmp[k];
  for (; v < n; ++v)
    if (lg[v] > maxL) maxL = lg[v];
  const __m256 m8 = _mm256_set1_ps(maxL);
  __m256 acc0 = _mm256_setzero_ps();
  __m256 acc1 = _mm256_setzero_ps();
  v = 0;
  for (; v + 16 <= n; v += 16) {
    acc0 = _mm256_add_ps(acc0, fastExp8Avx2(_mm256_sub_ps(_mm256_loadu_ps(lg + v), m8)));
    acc1 = _mm256_add_ps(acc1, fastExp8Avx2(_mm256_sub_ps(_mm256_loadu_ps(lg + v + 8), m8)));
  }
  for (; v + 8 <= n; v += 8)
    acc0 = _mm256_add_ps(acc0, fastExp8Avx2(_mm256_sub_ps(_mm256_loadu_ps(lg + v), m8)));
  double sum = static_cast<double>(hsum8Avx2(_mm256_add_ps(acc0, acc1)));
  for (; v < n; ++v)
    sum += std::exp(static_cast<double>(lg[v] - maxL));
  return maxL + static_cast<float>(std::log(sum));
}

static ZHLM_AVX2_FN float dotF32I8Avx2(const float *x, const int8_t *w, int n) {
  __m256 acc0 = _mm256_setzero_ps();
  __m256 acc1 = _mm256_setzero_ps();
  int i = 0;
  for (; i + 16 <= n; i += 16) {
    __m128i b0 = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(w + i));
    __m128i b1 = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(w + i + 8));
    acc0 = _mm256_fmadd_ps(_mm256_loadu_ps(x + i), _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(b0)), acc0);
    acc1 = _mm256_fmadd_ps(_mm256_loadu_ps(x + i + 8), _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(b1)), acc1);
  }
  for (; i + 8 <= n; i += 8) {
    __m128i b0 = _mm_loadl_epi64(reinterpret_cast<const __m128i *>(w + i));
    acc0 = _mm256_fmadd_ps(_mm256_loadu_ps(x + i), _mm256_cvtepi32_ps(_mm256_cvtepi8_epi32(b0)), acc0);
  }
  float sum = hsum8Avx2(_mm256_add_ps(acc0, acc1));
  for (; i < n; ++i)
    sum += x[i] * static_cast<float>(w[i]);
  return sum;
}

static ZHLM_AVX2_FN float dotF32Avx2(const float *a, const float *b, int n) {
  __m256 acc0 = _mm256_setzero_ps();
  __m256 acc1 = _mm256_setzero_ps();
  int i = 0;
  for (; i + 16 <= n; i += 16) {
    acc0 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i), acc0);
    acc1 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i + 8), _mm256_loadu_ps(b + i + 8), acc1);
  }
  for (; i + 8 <= n; i += 8)
    acc0 = _mm256_fmadd_ps(_mm256_loadu_ps(a + i), _mm256_loadu_ps(b + i), acc0);
  float sum = hsum8Avx2(_mm256_add_ps(acc0, acc1));
  for (; i < n; ++i)
    sum += a[i] * b[i];
  return sum;
}

static ZHLM_AVX2_FN void addScaledAvx2(float *dst, const float *src, float p, int n) {
  const __m256 vp = _mm256_set1_ps(p);
  int i = 0;
  for (; i + 16 <= n; i += 16) {
    _mm256_storeu_ps(dst + i, _mm256_fmadd_ps(vp, _mm256_loadu_ps(src + i), _mm256_loadu_ps(dst + i)));
    _mm256_storeu_ps(dst + i + 8, _mm256_fmadd_ps(vp, _mm256_loadu_ps(src + i + 8), _mm256_loadu_ps(dst + i + 8)));
  }
  for (; i + 8 <= n; i += 8)
    _mm256_storeu_ps(dst + i, _mm256_fmadd_ps(vp, _mm256_loadu_ps(src + i), _mm256_loadu_ps(dst + i)));
  for (; i < n; ++i)
    dst[i] += p * src[i];
}

static ZHLM_AVX2_FN void softmaxAvx2(float *scores, int count, float maxScore) {
  const __m256 m8 = _mm256_set1_ps(maxScore);
  __m256 denom8 = _mm256_setzero_ps();
  int t = 0;
  for (; t + 8 <= count; t += 8) {
    __m256 e = fastExp8Avx2(_mm256_sub_ps(_mm256_loadu_ps(scores + t), m8));
    _mm256_storeu_ps(scores + t, e);
    denom8 = _mm256_add_ps(denom8, e);
  }
  float denom = hsum8Avx2(denom8);
  for (; t < count; ++t) {
    float e = std::exp(scores[t] - maxScore);
    scores[t] = e;
    denom += e;
  }
  const float invDenom = 1.0f / denom;
  const __m256 inv8 = _mm256_set1_ps(invDenom);
  t = 0;
  for (; t + 8 <= count; t += 8)
    _mm256_storeu_ps(scores + t, _mm256_mul_ps(_mm256_loadu_ps(scores + t), inv8));
  for (; t < count; ++t)
    scores[t] *= invDenom;
}

static ZHLM_AVX2_FN void layerNormAvx2(float *out, const float *x, const float *w, const float *b, int d) {
  __m256 sum8 = _mm256_setzero_ps();
  int i = 0;
  for (; i + 8 <= d; i += 8)
    sum8 = _mm256_add_ps(sum8, _mm256_loadu_ps(x + i));
  float mean = hsum8Avx2(sum8);
  for (; i < d; ++i)
    mean += x[i];
  mean /= static_cast<float>(d);

  const __m256 m8 = _mm256_set1_ps(mean);
  __m256 var8 = _mm256_setzero_ps();
  i = 0;
  for (; i + 8 <= d; i += 8) {
    __m256 diff = _mm256_sub_ps(_mm256_loadu_ps(x + i), m8);
    var8 = _mm256_fmadd_ps(diff, diff, var8);
  }
  float var = hsum8Avx2(var8);
  for (; i < d; ++i) {
    float diff = x[i] - mean;
    var += diff * diff;
  }
  const float inv = 1.0f / std::sqrt(var / static_cast<float>(d) + 1e-5f);
  const __m256 inv8 = _mm256_set1_ps(inv);
  i = 0;
  for (; i + 8 <= d; i += 8) {
    __m256 norm = _mm256_mul_ps(_mm256_sub_ps(_mm256_loadu_ps(x + i), m8), inv8);
    _mm256_storeu_ps(out + i, _mm256_fmadd_ps(norm, _mm256_loadu_ps(w + i), _mm256_loadu_ps(b + i)));
  }
  for (; i < d; ++i)
    out[i] = (x[i] - mean) * inv * w[i] + b[i];
}

static ZHLM_AVX2_FN void geluTanhAvx2(float *v, int n) {
  const __m256 cSqrt2OverPi = _mm256_set1_ps(0.7978845608028654f);
  const __m256 cCubic = _mm256_set1_ps(0.044715f);
  const __m256 cHalf = _mm256_set1_ps(0.5f);
  const __m256 cOne = _mm256_set1_ps(1.0f);
  const __m256 cNegTwo = _mm256_set1_ps(-2.0f);
  const __m256 cMinZ = _mm256_set1_ps(-10.0f);
  const __m256 cMaxZ = _mm256_set1_ps(10.0f);
  int i = 0;
  for (; i + 8 <= n; i += 8) {
    const __m256 x = _mm256_loadu_ps(v + i);
    const __m256 x2 = _mm256_mul_ps(x, x);
    const __m256 inner = _mm256_mul_ps(cSqrt2OverPi, _mm256_fmadd_ps(cCubic, _mm256_mul_ps(x2, x), x));
    const __m256 clamped = _mm256_min_ps(_mm256_max_ps(inner, cMinZ), cMaxZ);
    // 0.5 * (1 + tanh(z)) = 1 / (1 + exp(-2z))
    const __m256 sig = _mm256_div_ps(cOne, _mm256_add_ps(cOne, fastExp8Avx2(_mm256_mul_ps(cNegTwo, clamped))));
    _mm256_storeu_ps(v + i, _mm256_mul_ps(x, sig));
  }
  for (; i < n; ++i) {
    float val = v[i];
    float inner = 0.7978845608028654f * (val + 0.044715f * val * val * val);
    v[i] = 0.5f * val * (1.0f + std::tanh(inner));
  }
}

static ZHLM_AVX2_FN void geluErfAvx2(float *v, int n) {
  const __m256 sign = _mm256_set1_ps(-0.0f);
  const __m256 one = _mm256_set1_ps(1.0f);
  const __m256 half = _mm256_set1_ps(0.5f);
  const __m256 invSqrt2 = _mm256_set1_ps(0.70710678118654752f);
  int i = 0;
  for (; i + 8 <= n; i += 8) {
    const __m256 x = _mm256_loadu_ps(v + i);
    const __m256 z = _mm256_mul_ps(x, invSqrt2);
    const __m256 a = _mm256_andnot_ps(sign, z);
    const __m256 t = _mm256_div_ps(one, _mm256_fmadd_ps(a, _mm256_set1_ps(0.3275911f), one));
    __m256 p = _mm256_set1_ps(1.061405429f);
    p = _mm256_fmadd_ps(p, t, _mm256_set1_ps(-1.453152027f));
    p = _mm256_fmadd_ps(p, t, _mm256_set1_ps(1.421413741f));
    p = _mm256_fmadd_ps(p, t, _mm256_set1_ps(-0.284496736f));
    p = _mm256_fmadd_ps(p, t, _mm256_set1_ps(0.254829592f));
    p = _mm256_mul_ps(p, t);
    const __m256 ea = _mm256_fnmadd_ps(p, fastExp8Avx2(_mm256_sub_ps(_mm256_setzero_ps(), _mm256_mul_ps(a, a))), one);
    const __m256 erf = _mm256_or_ps(ea, _mm256_and_ps(z, sign));
    _mm256_storeu_ps(v + i, _mm256_mul_ps(_mm256_mul_ps(half, x), _mm256_add_ps(one, erf)));
  }
  for (; i < n; ++i) {
    float val = v[i];
    v[i] = 0.5f * val * (1.0f + std::erff(val * 0.7071067811865475f));
  }
}

// 4-row unrolled AVX2 int16 x int8 -> int32 (vpmaddwd) matrix-vector multiply.
// Weights are already int8 (-128..127); quantizing x to +-4095 (cols <= 2048) or +-2047
// guarantees |sum| < INT32_MAX with ~1.2e-4 relative accuracy (32x finer than int8 weights).
static ZHLM_AVX2_FN void linearI8Avx2(float *out, const float *x, const int8_t *w,
                                      const float *scale, const float *bias, int rows, int cols) {
  if (cols <= 0 || cols > 8192) {
    for (int r = 0; r < rows; ++r) {
      float v = dotF32I8Avx2(x, w + static_cast<size_t>(r) * cols, cols) * scale[r];
      if (bias) v += bias[r];
      out[r] = v;
    }
    return;
  }

  const __m256 absMask = _mm256_castsi256_ps(_mm256_set1_epi32(0x7fffffff));
  __m256 m8 = _mm256_setzero_ps();
  int i = 0;
  for (; i + 8 <= cols; i += 8)
    m8 = _mm256_max_ps(m8, _mm256_and_ps(_mm256_loadu_ps(x + i), absMask));
  float maxBuf[8];
  _mm256_storeu_ps(maxBuf, m8);
  float maxAbs = 0.0f;
  for (int j = 0; j < 8; ++j)
    if (maxBuf[j] > maxAbs) maxAbs = maxBuf[j];
  for (; i < cols; ++i) {
    float a = std::fabs(x[i]);
    if (a > maxAbs) maxAbs = a;
  }
  if (maxAbs == 0.0f) {
    if (bias)
      std::memcpy(out, bias, static_cast<size_t>(rows) * sizeof(float));
    else
      std::memset(out, 0, static_cast<size_t>(rows) * sizeof(float));
    return;
  }

  const float qMax = cols <= 2048 ? 4095.0f : 2047.0f;
  const float xScale = maxAbs / qMax;
  const float invScale = qMax / maxAbs;
  alignas(32) int16_t xq[8192];
  const __m256 vInv = _mm256_set1_ps(invScale);
  i = 0;
  for (; i + 16 <= cols; i += 16) {
    __m256i a = _mm256_cvtps_epi32(_mm256_mul_ps(_mm256_loadu_ps(x + i), vInv));
    __m256i b = _mm256_cvtps_epi32(_mm256_mul_ps(_mm256_loadu_ps(x + i + 8), vInv));
    _mm256_storeu_si256(reinterpret_cast<__m256i *>(xq + i),
                        _mm256_permute4x64_epi64(_mm256_packs_epi32(a, b), 0xD8));
  }
  for (; i < cols; ++i) {
    float v = x[i] * invScale;
    xq[i] = static_cast<int16_t>(v < 0.0f ? v - 0.5f : v + 0.5f);
  }

  const __m128 vxScale4 = _mm_set1_ps(xScale);
  int r = 0;
  for (; r + 4 <= rows; r += 4) {
    const int8_t *w0 = w + static_cast<size_t>(r + 0) * cols;
    const int8_t *w1 = w + static_cast<size_t>(r + 1) * cols;
    const int8_t *w2 = w + static_cast<size_t>(r + 2) * cols;
    const int8_t *w3 = w + static_cast<size_t>(r + 3) * cols;
    __m256i acc0 = _mm256_setzero_si256();
    __m256i acc1 = _mm256_setzero_si256();
    __m256i acc2 = _mm256_setzero_si256();
    __m256i acc3 = _mm256_setzero_si256();
    int k = 0;
    for (; k + 16 <= cols; k += 16) {
      const __m256i vx = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(xq + k));
      acc0 = _mm256_add_epi32(acc0, _mm256_madd_epi16(vx, _mm256_cvtepi8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(w0 + k)))));
      acc1 = _mm256_add_epi32(acc1, _mm256_madd_epi16(vx, _mm256_cvtepi8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(w1 + k)))));
      acc2 = _mm256_add_epi32(acc2, _mm256_madd_epi16(vx, _mm256_cvtepi8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(w2 + k)))));
      acc3 = _mm256_add_epi32(acc3, _mm256_madd_epi16(vx, _mm256_cvtepi8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(w3 + k)))));
    }
    __m256i s01 = _mm256_hadd_epi32(acc0, acc1);
    __m256i s23 = _mm256_hadd_epi32(acc2, acc3);
    __m256i s0123 = _mm256_hadd_epi32(s01, s23);
    __m128i sum4 = _mm_add_epi32(_mm256_castsi256_si128(s0123), _mm256_extracti128_si256(s0123, 1));
    if (k < cols) {
      int32_t t0 = 0, t1 = 0, t2 = 0, t3 = 0;
      for (; k < cols; ++k) {
        int32_t xv = xq[k];
        t0 += xv * w0[k];
        t1 += xv * w1[k];
        t2 += xv * w2[k];
        t3 += xv * w3[k];
      }
      sum4 = _mm_add_epi32(sum4, _mm_set_epi32(t3, t2, t1, t0));
    }
    __m128 f4 = _mm_mul_ps(_mm_cvtepi32_ps(sum4), _mm_mul_ps(vxScale4, _mm_loadu_ps(scale + r)));
    if (bias)
      f4 = _mm_add_ps(f4, _mm_loadu_ps(bias + r));
    _mm_storeu_ps(out + r, f4);
  }
  for (; r < rows; ++r) {
    const int8_t *wr = w + static_cast<size_t>(r) * cols;
    __m256i acc = _mm256_setzero_si256();
    int k = 0;
    for (; k + 16 <= cols; k += 16) {
      const __m256i vx = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(xq + k));
      acc = _mm256_add_epi32(acc, _mm256_madd_epi16(vx, _mm256_cvtepi8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(wr + k)))));
    }
    __m128i s = _mm_add_epi32(_mm256_castsi256_si128(acc), _mm256_extracti128_si256(acc, 1));
    s = _mm_add_epi32(s, _mm_shuffle_epi32(s, _MM_SHUFFLE(1, 0, 3, 2)));
    s = _mm_add_epi32(s, _mm_shuffle_epi32(s, _MM_SHUFFLE(2, 3, 0, 1)));
    int32_t sum = _mm_cvtsi128_si32(s);
    for (; k < cols; ++k)
      sum += static_cast<int32_t>(xq[k]) * wr[k];
    float v = static_cast<float>(sum) * xScale * scale[r];
    if (bias) v += bias[r];
    out[r] = v;
  }
}
#endif

inline float dotF32I8(const float *x, const int8_t *w, int n) {
#if ZHLM_X86_AVX2
  if (useAvx2())
    return dotF32I8Avx2(x, w, n);
#endif
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
  __m128 acc0 = _mm_setzero_ps();
  __m128 acc1 = _mm_setzero_ps();
  __m128 acc2 = _mm_setzero_ps();
  __m128 acc3 = _mm_setzero_ps();
  const __m128i zero = _mm_setzero_si128();
  int i = 0;
  for (; i + 16 <= n; i += 16) {
    __m128i bytes = _mm_loadu_si128(reinterpret_cast<const __m128i *>(w + i));
    __m128i signLo = _mm_cmpgt_epi8(zero, bytes);
    __m128i i16Lo = _mm_unpacklo_epi8(bytes, signLo);
    __m128i i16Hi = _mm_unpackhi_epi8(bytes, signLo);

    __m128i s0 = _mm_cmpgt_epi16(zero, i16Lo);
    __m128i i32_0 = _mm_unpacklo_epi16(i16Lo, s0);
    __m128i i32_1 = _mm_unpackhi_epi16(i16Lo, s0);
    __m128i s1 = _mm_cmpgt_epi16(zero, i16Hi);
    __m128i i32_2 = _mm_unpacklo_epi16(i16Hi, s1);
    __m128i i32_3 = _mm_unpackhi_epi16(i16Hi, s1);

    acc0 = _mm_add_ps(acc0, _mm_mul_ps(_mm_loadu_ps(x + i + 0), _mm_cvtepi32_ps(i32_0)));
    acc1 = _mm_add_ps(acc1, _mm_mul_ps(_mm_loadu_ps(x + i + 4), _mm_cvtepi32_ps(i32_1)));
    acc2 = _mm_add_ps(acc2, _mm_mul_ps(_mm_loadu_ps(x + i + 8), _mm_cvtepi32_ps(i32_2)));
    acc3 = _mm_add_ps(acc3, _mm_mul_ps(_mm_loadu_ps(x + i + 12), _mm_cvtepi32_ps(i32_3)));
  }
  __m128 s = _mm_add_ps(_mm_add_ps(acc0, acc1), _mm_add_ps(acc2, acc3));
  s = _mm_add_ps(s, _mm_shuffle_ps(s, s, _MM_SHUFFLE(2, 3, 0, 1)));
  s = _mm_add_ps(s, _mm_shuffle_ps(s, s, _MM_SHUFFLE(1, 0, 3, 2)));
  float sum = _mm_cvtss_f32(s);
  for (; i < n; ++i)
    sum += x[i] * static_cast<float>(w[i]);
  return sum;
#else
  float a0 = 0, a1 = 0, a2 = 0, a3 = 0, a4 = 0, a5 = 0, a6 = 0, a7 = 0;
  int i = 0;
  for (; i + 8 <= n; i += 8) {
    a0 += x[i + 0] * static_cast<float>(w[i + 0]);
    a1 += x[i + 1] * static_cast<float>(w[i + 1]);
    a2 += x[i + 2] * static_cast<float>(w[i + 2]);
    a3 += x[i + 3] * static_cast<float>(w[i + 3]);
    a4 += x[i + 4] * static_cast<float>(w[i + 4]);
    a5 += x[i + 5] * static_cast<float>(w[i + 5]);
    a6 += x[i + 6] * static_cast<float>(w[i + 6]);
    a7 += x[i + 7] * static_cast<float>(w[i + 7]);
  }
  float sum = ((a0 + a4) + (a1 + a5)) + ((a2 + a6) + (a3 + a7));
  for (; i < n; ++i)
    sum += x[i] * static_cast<float>(w[i]);
  return sum;
#endif
}

inline float dotF32(const float *a, const float *b, int n) {
#if ZHLM_X86_AVX2
  if (useAvx2())
    return dotF32Avx2(a, b, n);
#endif
#if defined(__SSE2__) || defined(_M_X64) || defined(_M_AMD64)
  __m128 acc0 = _mm_setzero_ps();
  __m128 acc1 = _mm_setzero_ps();
  int i = 0;
  for (; i + 8 <= n; i += 8) {
    acc0 = _mm_add_ps(acc0, _mm_mul_ps(_mm_loadu_ps(a + i + 0), _mm_loadu_ps(b + i + 0)));
    acc1 = _mm_add_ps(acc1, _mm_mul_ps(_mm_loadu_ps(a + i + 4), _mm_loadu_ps(b + i + 4)));
  }
  __m128 s = _mm_add_ps(acc0, acc1);
  s = _mm_add_ps(s, _mm_shuffle_ps(s, s, _MM_SHUFFLE(2, 3, 0, 1)));
  s = _mm_add_ps(s, _mm_shuffle_ps(s, s, _MM_SHUFFLE(1, 0, 3, 2)));
  float sum = _mm_cvtss_f32(s);
  for (; i < n; ++i)
    sum += a[i] * b[i];
  return sum;
#else
  float s0 = 0, s1 = 0, s2 = 0, s3 = 0, s4 = 0, s5 = 0, s6 = 0, s7 = 0;
  int i = 0;
  for (; i + 8 <= n; i += 8) {
    s0 += a[i + 0] * b[i + 0];
    s1 += a[i + 1] * b[i + 1];
    s2 += a[i + 2] * b[i + 2];
    s3 += a[i + 3] * b[i + 3];
    s4 += a[i + 4] * b[i + 4];
    s5 += a[i + 5] * b[i + 5];
    s6 += a[i + 6] * b[i + 6];
    s7 += a[i + 7] * b[i + 7];
  }
  float sum = ((s0 + s4) + (s1 + s5)) + ((s2 + s6) + (s3 + s7));
  for (; i < n; ++i)
    sum += a[i] * b[i];
  return sum;
#endif
}

inline void addScaled(float *dst, const float *src, float p, int n) {
#if ZHLM_X86_AVX2
  if (useAvx2()) {
    addScaledAvx2(dst, src, p, n);
    return;
  }
#endif
  for (int i = 0; i < n; ++i)
    dst[i] += p * src[i];
}

inline float logSumExp(const float *lg, int n, bool forceScalar = false) {
#if ZHLM_X86_AVX2
  if (!forceScalar && useAvx2())
    return logSumExpAvx2(lg, n);
#endif
  (void)forceScalar;
  float maxL = -1e30f;
  for (int v = 0; v < n; ++v)
    if (lg[v] > maxL)
      maxL = lg[v];
  double sum = 0.0;
  for (int v = 0; v < n; ++v)
    sum += std::exp(static_cast<double>(lg[v] - maxL));
  return maxL + static_cast<float>(std::log(sum));
}

inline void softmaxInplace(float *scores, int count, float maxScore) {
#if ZHLM_X86_AVX2
  if (useAvx2()) {
    softmaxAvx2(scores, count, maxScore);
    return;
  }
#endif
  float denom = 0.0f;
  for (int t = 0; t < count; ++t) {
    float e = std::exp(scores[t] - maxScore);
    scores[t] = e;
    denom += e;
  }
  const float invDenom = 1.0f / denom;
  for (int t = 0; t < count; ++t)
    scores[t] *= invDenom;
}

inline void geluInplace(float *v, int n, bool geluTanh) {
#if ZHLM_X86_AVX2
  if (useAvx2()) {
    if (geluTanh)
      geluTanhAvx2(v, n);
    else
      geluErfAvx2(v, n);
    return;
  }
#endif
  if (geluTanh) {
    constexpr float kSqrt2OverPi = 0.7978845608028654f;
    for (int i = 0; i < n; ++i) {
      float val = v[i];
      float inner = kSqrt2OverPi * (val + 0.044715f * val * val * val);
      v[i] = 0.5f * val * (1.0f + std::tanh(inner));
    }
  } else {
    constexpr float kInvSqrt2 = 0.7071067811865475f;
    for (int i = 0; i < n; ++i) {
      float val = v[i];
      v[i] = 0.5f * val * (1.0f + std::erff(val * kInvSqrt2));
    }
  }
}

inline void linearI8(float *out, const float *x, const int8_t *w, const float *scale,
                     const float *bias, int rows, int cols) {
#if ZHLM_X86_AVX2
  if (useAvx2()) {
    linearI8Avx2(out, x, w, scale, bias, rows, cols);
    return;
  }
#endif
  for (int r = 0; r < rows; ++r) {
    float v = dotF32I8(x, w + static_cast<size_t>(r) * cols, cols) * scale[r];
    if (bias)
      v += bias[r];
    out[r] = v;
  }
}

inline void cpuPause() {
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
  _mm_pause();
#elif defined(__aarch64__)
  __asm__ __volatile__("yield" ::: "memory");
#else
  std::this_thread::yield();
#endif
}

#if ZHLM_X86_AVX2
static ZHLM_AVX2_FN void quantizeRowAvx2(const float *x, int cols, int16_t *xq, float &xScale) {
  const __m256 absMask = _mm256_castsi256_ps(_mm256_set1_epi32(0x7fffffff));
  __m256 m8 = _mm256_setzero_ps();
  int i = 0;
  for (; i + 8 <= cols; i += 8)
    m8 = _mm256_max_ps(m8, _mm256_and_ps(_mm256_loadu_ps(x + i), absMask));
  float maxBuf[8];
  _mm256_storeu_ps(maxBuf, m8);
  float maxAbs = 0.0f;
  for (int j = 0; j < 8; ++j)
    if (maxBuf[j] > maxAbs)
      maxAbs = maxBuf[j];
  for (; i < cols; ++i) {
    float a = std::fabs(x[i]);
    if (a > maxAbs)
      maxAbs = a;
  }
  if (maxAbs == 0.0f) {
    xScale = 0.0f;
    std::memset(xq, 0, static_cast<size_t>(cols) * sizeof(int16_t));
    return;
  }
  const float qMax = cols <= 2048 ? 4095.0f : 2047.0f;
  xScale = maxAbs / qMax;
  const float invScale = qMax / maxAbs;
  const __m256 vInv = _mm256_set1_ps(invScale);
  i = 0;
  for (; i + 16 <= cols; i += 16) {
    __m256i a = _mm256_cvtps_epi32(_mm256_mul_ps(_mm256_loadu_ps(x + i), vInv));
    __m256i b = _mm256_cvtps_epi32(_mm256_mul_ps(_mm256_loadu_ps(x + i + 8), vInv));
    _mm256_storeu_si256(reinterpret_cast<__m256i *>(xq + i),
                        _mm256_permute4x64_epi64(_mm256_packs_epi32(a, b), 0xD8));
  }
  for (; i < cols; ++i) {
    float v = x[i] * invScale;
    xq[i] = static_cast<int16_t>(v < 0.0f ? v - 0.5f : v + 0.5f);
  }
}

static ZHLM_AVX2_FN __attribute__((always_inline)) inline int32_t hsumI32Avx2(__m256i v) {
  __m128i s = _mm_add_epi32(_mm256_castsi256_si128(v), _mm256_extracti128_si256(v, 1));
  s = _mm_add_epi32(s, _mm_shuffle_epi32(s, _MM_SHUFFLE(1, 0, 3, 2)));
  s = _mm_add_epi32(s, _mm_shuffle_epi32(s, _MM_SHUFFLE(2, 3, 0, 1)));
  return _mm_cvtsi128_si32(s);
}

static ZHLM_AVX2_FN void linearI8BatchSliceAvx2(float *out, int outStride,
                                                const int16_t *xqAll, const float *xScales, int T,
                                                const int8_t *w, const float *scale,
                                                const float *bias, int rStart, int rEnd, int cols) {
  for (int rTile = rStart; rTile < rEnd; rTile += 32) {
    const int rTileEnd = std::min(rEnd, rTile + 32);
    int t = 0;
    for (; t + 4 <= T; t += 4) {
      const int16_t *x0 = xqAll + static_cast<size_t>(t + 0) * cols;
      const int16_t *x1 = xqAll + static_cast<size_t>(t + 1) * cols;
      const int16_t *x2 = xqAll + static_cast<size_t>(t + 2) * cols;
      const int16_t *x3 = xqAll + static_cast<size_t>(t + 3) * cols;
      const float xs0 = xScales[t + 0], xs1 = xScales[t + 1];
      const float xs2 = xScales[t + 2], xs3 = xScales[t + 3];
      float *o0 = out + static_cast<size_t>(t + 0) * outStride;
      float *o1 = out + static_cast<size_t>(t + 1) * outStride;
      float *o2 = out + static_cast<size_t>(t + 2) * outStride;
      float *o3 = out + static_cast<size_t>(t + 3) * outStride;
      int r = rTile;
      for (; r + 2 <= rTileEnd; r += 2) {
        const int8_t *w0 = w + static_cast<size_t>(r + 0) * cols;
        const int8_t *w1 = w + static_cast<size_t>(r + 1) * cols;
        __m256i a00 = _mm256_setzero_si256(), a01 = _mm256_setzero_si256();
        __m256i a02 = _mm256_setzero_si256(), a03 = _mm256_setzero_si256();
        __m256i a10 = _mm256_setzero_si256(), a11 = _mm256_setzero_si256();
        __m256i a12 = _mm256_setzero_si256(), a13 = _mm256_setzero_si256();
        int k = 0;
        for (; k + 16 <= cols; k += 16) {
          __m256i vw0 = _mm256_cvtepi8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(w0 + k)));
          __m256i vw1 = _mm256_cvtepi8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(w1 + k)));
          __m256i vx0 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(x0 + k));
          __m256i vx1 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(x1 + k));
          __m256i vx2 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(x2 + k));
          __m256i vx3 = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(x3 + k));
          a00 = _mm256_add_epi32(a00, _mm256_madd_epi16(vx0, vw0));
          a01 = _mm256_add_epi32(a01, _mm256_madd_epi16(vx1, vw0));
          a02 = _mm256_add_epi32(a02, _mm256_madd_epi16(vx2, vw0));
          a03 = _mm256_add_epi32(a03, _mm256_madd_epi16(vx3, vw0));
          a10 = _mm256_add_epi32(a10, _mm256_madd_epi16(vx0, vw1));
          a11 = _mm256_add_epi32(a11, _mm256_madd_epi16(vx1, vw1));
          a12 = _mm256_add_epi32(a12, _mm256_madd_epi16(vx2, vw1));
          a13 = _mm256_add_epi32(a13, _mm256_madd_epi16(vx3, vw1));
        }
        int32_t s00 = hsumI32Avx2(a00), s01 = hsumI32Avx2(a01);
        int32_t s02 = hsumI32Avx2(a02), s03 = hsumI32Avx2(a03);
        int32_t s10 = hsumI32Avx2(a10), s11 = hsumI32Avx2(a11);
        int32_t s12 = hsumI32Avx2(a12), s13 = hsumI32Avx2(a13);
        for (; k < cols; ++k) {
          int32_t vw0 = w0[k], vw1 = w1[k];
          s00 += x0[k] * vw0;
          s01 += x1[k] * vw0;
          s02 += x2[k] * vw0;
          s03 += x3[k] * vw0;
          s10 += x0[k] * vw1;
          s11 += x1[k] * vw1;
          s12 += x2[k] * vw1;
          s13 += x3[k] * vw1;
        }
        const float sc0 = scale[r + 0], sc1 = scale[r + 1];
        const float b0 = bias ? bias[r + 0] : 0.0f;
        const float b1 = bias ? bias[r + 1] : 0.0f;
        o0[r + 0] = static_cast<float>(s00) * xs0 * sc0 + b0;
        o1[r + 0] = static_cast<float>(s01) * xs1 * sc0 + b0;
        o2[r + 0] = static_cast<float>(s02) * xs2 * sc0 + b0;
        o3[r + 0] = static_cast<float>(s03) * xs3 * sc0 + b0;
        o0[r + 1] = static_cast<float>(s10) * xs0 * sc1 + b1;
        o1[r + 1] = static_cast<float>(s11) * xs1 * sc1 + b1;
        o2[r + 1] = static_cast<float>(s12) * xs2 * sc1 + b1;
        o3[r + 1] = static_cast<float>(s13) * xs3 * sc1 + b1;
      }
      for (; r < rTileEnd; ++r) {
        const int8_t *w0 = w + static_cast<size_t>(r) * cols;
        __m256i a0 = _mm256_setzero_si256(), a1 = _mm256_setzero_si256();
        __m256i a2 = _mm256_setzero_si256(), a3 = _mm256_setzero_si256();
        int k = 0;
        for (; k + 16 <= cols; k += 16) {
          __m256i vw = _mm256_cvtepi8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(w0 + k)));
          a0 = _mm256_add_epi32(a0, _mm256_madd_epi16(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(x0 + k)), vw));
          a1 = _mm256_add_epi32(a1, _mm256_madd_epi16(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(x1 + k)), vw));
          a2 = _mm256_add_epi32(a2, _mm256_madd_epi16(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(x2 + k)), vw));
          a3 = _mm256_add_epi32(a3, _mm256_madd_epi16(_mm256_loadu_si256(reinterpret_cast<const __m256i *>(x3 + k)), vw));
        }
        int32_t s0 = hsumI32Avx2(a0), s1 = hsumI32Avx2(a1), s2 = hsumI32Avx2(a2), s3 = hsumI32Avx2(a3);
        for (; k < cols; ++k) {
          int32_t vw = w0[k];
          s0 += x0[k] * vw;
          s1 += x1[k] * vw;
          s2 += x2[k] * vw;
          s3 += x3[k] * vw;
        }
        const float sc = scale[r], b = bias ? bias[r] : 0.0f;
        o0[r] = static_cast<float>(s0) * xs0 * sc + b;
        o1[r] = static_cast<float>(s1) * xs1 * sc + b;
        o2[r] = static_cast<float>(s2) * xs2 * sc + b;
        o3[r] = static_cast<float>(s3) * xs3 * sc + b;
      }
    }
    for (; t < T; ++t) {
      const int16_t *xt = xqAll + static_cast<size_t>(t) * cols;
      const float xs = xScales[t];
      float *ot = out + static_cast<size_t>(t) * outStride;
      const __m128 vxScale4 = _mm_set1_ps(xs);
      int r = rTile;
      for (; r + 4 <= rTileEnd; r += 4) {
        const int8_t *w0 = w + static_cast<size_t>(r + 0) * cols;
        const int8_t *w1 = w + static_cast<size_t>(r + 1) * cols;
        const int8_t *w2 = w + static_cast<size_t>(r + 2) * cols;
        const int8_t *w3 = w + static_cast<size_t>(r + 3) * cols;
        __m256i acc0 = _mm256_setzero_si256(), acc1 = _mm256_setzero_si256();
        __m256i acc2 = _mm256_setzero_si256(), acc3 = _mm256_setzero_si256();
        int k = 0;
        for (; k + 16 <= cols; k += 16) {
          __m256i vx = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(xt + k));
          acc0 = _mm256_add_epi32(acc0, _mm256_madd_epi16(vx, _mm256_cvtepi8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(w0 + k)))));
          acc1 = _mm256_add_epi32(acc1, _mm256_madd_epi16(vx, _mm256_cvtepi8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(w1 + k)))));
          acc2 = _mm256_add_epi32(acc2, _mm256_madd_epi16(vx, _mm256_cvtepi8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(w2 + k)))));
          acc3 = _mm256_add_epi32(acc3, _mm256_madd_epi16(vx, _mm256_cvtepi8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(w3 + k)))));
        }
        __m256i s01 = _mm256_hadd_epi32(acc0, acc1);
        __m256i s23 = _mm256_hadd_epi32(acc2, acc3);
        __m256i s0123 = _mm256_hadd_epi32(s01, s23);
        __m128i sum4 = _mm_add_epi32(_mm256_castsi256_si128(s0123), _mm256_extracti128_si256(s0123, 1));
        if (k < cols) {
          int32_t t0 = 0, t1 = 0, t2 = 0, t3 = 0;
          for (; k < cols; ++k) {
            int32_t xv = xt[k];
            t0 += xv * w0[k];
            t1 += xv * w1[k];
            t2 += xv * w2[k];
            t3 += xv * w3[k];
          }
          sum4 = _mm_add_epi32(sum4, _mm_set_epi32(t3, t2, t1, t0));
        }
        __m128 f4 = _mm_mul_ps(_mm_cvtepi32_ps(sum4), _mm_mul_ps(vxScale4, _mm_loadu_ps(scale + r)));
        if (bias)
          f4 = _mm_add_ps(f4, _mm_loadu_ps(bias + r));
        _mm_storeu_ps(ot + r, f4);
      }
      for (; r < rTileEnd; ++r) {
        const int8_t *wr = w + static_cast<size_t>(r) * cols;
        __m256i acc = _mm256_setzero_si256();
        int k = 0;
        for (; k + 16 <= cols; k += 16) {
          __m256i vx = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(xt + k));
          acc = _mm256_add_epi32(acc, _mm256_madd_epi16(vx, _mm256_cvtepi8_epi16(_mm_loadu_si128(reinterpret_cast<const __m128i *>(wr + k)))));
        }
        int32_t sum = hsumI32Avx2(acc);
        for (; k < cols; ++k)
          sum += static_cast<int32_t>(xt[k]) * wr[k];
        float v = static_cast<float>(sum) * xs * scale[r];
        if (bias)
          v += bias[r];
        ot[r] = v;
      }
    }
  }
}
#endif

// Persistent worker pool for the second-stage reranker: spins briefly during a
// burst for microsecond barriers and sleeps on CV when idle (0% CPU between keys).
class RerankPool {
  int nThreads = 1;
  std::vector<std::thread> workers;
  std::mutex mtx;
  std::condition_variable cvStart;
  std::atomic<uint64_t> epoch{0};
  std::atomic<int> doneCount{0};
  std::atomic<bool> stopFlag{false};
  std::atomic<bool> hotMode{false};
  std::function<void(int, int)> curFn;

  void workerLoop(int tid) {
    uint64_t seen = 0;
    while (true) {
      int spins = 0;
      while (hotMode.load(std::memory_order_acquire) &&
             epoch.load(std::memory_order_acquire) == seen &&
             !stopFlag.load(std::memory_order_relaxed)) {
        if (++spins < 256)
          cpuPause();
        else
          std::this_thread::yield();
      }
      if (epoch.load(std::memory_order_acquire) == seen) {
        std::unique_lock<std::mutex> lk(mtx);
        cvStart.wait(lk, [&] {
          return epoch.load(std::memory_order_acquire) != seen ||
                 hotMode.load(std::memory_order_acquire) ||
                 stopFlag.load(std::memory_order_relaxed);
        });
        if (stopFlag.load(std::memory_order_relaxed))
          return;
        if (epoch.load(std::memory_order_acquire) == seen)
          continue;
      }
      if (stopFlag.load(std::memory_order_relaxed))
        return;
      seen = epoch.load(std::memory_order_acquire);
      curFn(tid, nThreads);
      doneCount.fetch_add(1, std::memory_order_release);
    }
  }

public:
  static int defaultThreadCount() {
    unsigned hw = std::thread::hardware_concurrency();
    if (hw == 0)
      return 2;
    return static_cast<int>(std::min(4u, std::max(1u, hw / 2u)));
  }

  explicit RerankPool(int threads = defaultThreadCount()) : nThreads(std::max(1, threads)) {
    for (int t = 1; t < nThreads; ++t)
      workers.emplace_back([this, t] { workerLoop(t); });
  }

  ~RerankPool() {
    {
      std::lock_guard<std::mutex> lk(mtx);
      hotMode.store(false, std::memory_order_release);
      stopFlag.store(true, std::memory_order_release);
      epoch.fetch_add(1, std::memory_order_release);
    }
    cvStart.notify_all();
    for (auto &w : workers)
      w.join();
  }

  int size() const { return nThreads; }

  void beginBurst() {
    if (nThreads == 1)
      return;
    {
      std::lock_guard<std::mutex> lk(mtx);
      hotMode.store(true, std::memory_order_release);
    }
    cvStart.notify_all();
  }

  void endBurst() {
    if (nThreads == 1)
      return;
    hotMode.store(false, std::memory_order_release);
  }

  template <typename Fn> void run(Fn &&fn) {
    if (nThreads == 1) {
      fn(0, 1);
      return;
    }
    curFn = std::forward<Fn>(fn);
    doneCount.store(0, std::memory_order_release);
    if (!hotMode.load(std::memory_order_relaxed)) {
      std::lock_guard<std::mutex> lk(mtx);
      epoch.fetch_add(1, std::memory_order_release);
      cvStart.notify_all();
    } else {
      epoch.fetch_add(1, std::memory_order_release);
    }
    curFn(0, nThreads);
    const int expected = nThreads - 1;
    int spins = 0;
    while (doneCount.load(std::memory_order_acquire) < expected) {
      if (++spins < 256)
        cpuPause();
      else
        std::this_thread::yield();
    }
  }
};

inline void layerNorm(float *out, const float *x, const float *w, const float *b, int d) {
#if ZHLM_X86_AVX2
  if (useAvx2()) {
    layerNormAvx2(out, x, w, b, d);
    return;
  }
#endif
  float mean = 0.0f;
  for (int i = 0; i < d; ++i)
    mean += x[i];
  mean /= static_cast<float>(d);
  float var = 0.0f;
  for (int i = 0; i < d; ++i) {
    float diff = x[i] - mean;
    var += diff * diff;
  }
  float inv = 1.0f / std::sqrt(var / static_cast<float>(d) + 1e-5f);
  for (int i = 0; i < d; ++i)
    out[i] = (x[i] - mean) * inv * w[i] + b[i];
}

struct ReadOnlyFileView {
  const uint8_t *data = nullptr;
  size_t size = 0;

  ReadOnlyFileView() = default;
  ReadOnlyFileView(const ReadOnlyFileView &) = delete;
  ReadOnlyFileView &operator=(const ReadOnlyFileView &) = delete;
  ReadOnlyFileView(ReadOnlyFileView &&other) noexcept : data(other.data), size(other.size) {
    other.data = nullptr;
    other.size = 0;
  }
  ReadOnlyFileView &operator=(ReadOnlyFileView &&other) noexcept {
    if (this != &other) {
      reset();
      data = other.data;
      size = other.size;
      other.data = nullptr;
      other.size = 0;
    }
    return *this;
  }
  ~ReadOnlyFileView() { reset(); }

  void reset() {
    if (data) {
      unmapResource(data, size);
      data = nullptr;
    }
    size = 0;
  }

  bool map(const fs::path &path) {
    reset();
    return mapResource(path, 10, 128ULL * 1024 * 1024, data, size);
  }
};

// Virtual-memory float arena: reserves the full capacity with 0 private bytes
// and commits pages on demand in fixed-size chunks with stable pointers.
class LazyFloatArena {
  float *base = nullptr;
  size_t reservedBytes = 0;
  size_t committedBytes = 0;
  size_t chunkBytes = 0;

  static size_t alignUp(size_t n, size_t align) {
    return (n + align - 1) & ~(align - 1);
  }

public:
  LazyFloatArena() = default;
  LazyFloatArena(const LazyFloatArena &) = delete;
  LazyFloatArena &operator=(const LazyFloatArena &) = delete;
  LazyFloatArena(LazyFloatArena &&other) noexcept
      : base(other.base), reservedBytes(other.reservedBytes),
        committedBytes(other.committedBytes), chunkBytes(other.chunkBytes) {
    other.base = nullptr;
    other.reservedBytes = other.committedBytes = other.chunkBytes = 0;
  }
  LazyFloatArena &operator=(LazyFloatArena &&other) noexcept {
    if (this != &other) {
      reset();
      base = other.base;
      reservedBytes = other.reservedBytes;
      committedBytes = other.committedBytes;
      chunkBytes = other.chunkBytes;
      other.base = nullptr;
      other.reservedBytes = other.committedBytes = other.chunkBytes = 0;
    }
    return *this;
  }
  ~LazyFloatArena() { reset(); }

  void reset() {
    if (base) {
#ifdef _WIN32
      VirtualFree(base, 0, MEM_RELEASE);
#else
      munmap(base, reservedBytes);
#endif
      base = nullptr;
    }
    reservedBytes = committedBytes = chunkBytes = 0;
  }

  bool reserve(size_t totalFloats, size_t chunkFloats) {
    reset();
    if (totalFloats == 0)
      return true;
#ifdef _WIN32
    constexpr size_t kPage = 4096;
#else
    const size_t kPage = sysconf(_SC_PAGESIZE);
#endif
    reservedBytes = alignUp(totalFloats * sizeof(float), kPage);
    chunkBytes = alignUp(std::max<size_t>(chunkFloats, 1) * sizeof(float), kPage);
#ifdef _WIN32
    base = static_cast<float *>(VirtualAlloc(nullptr, reservedBytes, MEM_RESERVE, PAGE_READWRITE));
#else
    void *p = mmap(nullptr, reservedBytes, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    base = p == MAP_FAILED ? nullptr : static_cast<float *>(p);
#endif
    return base != nullptr;
  }

  bool ensureFloats(size_t countFloats) {
    const size_t needed = countFloats * sizeof(float);
    if (needed <= committedBytes)
      return true;
    if (!base || needed > reservedBytes)
      return false;
    size_t target = alignUp(needed, chunkBytes);
    if (target > reservedBytes)
      target = reservedBytes;
    const size_t delta = target - committedBytes;
#ifdef _WIN32
    if (!VirtualAlloc(reinterpret_cast<uint8_t *>(base) + committedBytes, delta, MEM_COMMIT, PAGE_READWRITE))
#else
    if (mprotect(reinterpret_cast<uint8_t *>(base) + committedBytes, delta, PROT_READ | PROT_WRITE) != 0)
#endif
      return false;
    committedBytes = target;
    return true;
  }

  float *data() { return base; }
  const float *data() const { return base; }
};

struct LayerWeights {
  const float *ln1W = nullptr, *ln1B = nullptr;
  const int8_t *qkvW = nullptr;
  const float *qkvS = nullptr, *qkvB = nullptr;
  const int8_t *projW = nullptr;
  const float *projS = nullptr, *projB = nullptr;
  const float *ln2W = nullptr, *ln2B = nullptr;
  const int8_t *fcW = nullptr;
  const float *fcS = nullptr, *fcB = nullptr;
  const int8_t *outW = nullptr;
  const float *outS = nullptr, *outB = nullptr;
};

} // namespace detail

struct ModelConfig {
  int vocab = 0;
  int nLayer = 0;
  int nHead = 0;
  int nEmbd = 0;
  int context = 0;
  int contextChars = 0;
  bool geluTanh = false;
  bool selfNormalized = false;
};

struct LatticeEdge {
  int start = 0;      // 0-based inclusive syllable index
  int end = 0;        // 0-based exclusive syllable index
  std::string text;   // display text (simplified or traditional)
  std::string norm;   // simplified text for LM tokenization
  double logq = 0.0;  // dictionary log-quality prior
  bool onFirstPath = false;
};

struct DecodeOptions {
  int beamWidth = 6;
  int topK = 12;
  double dictWeight = 0.08;
  double wordPenalty = 0.35;
  double endProbeWeight = 2.0;
  int maxStepBudget = 64;
  bool protectSameBoundary = false;
};

struct DecodedPath {
  std::string text;
  std::string norm;
  double lmAvg = -1e9;
  double endScore = -1e9;
  double combined = -1e9;
  double dictLogq = -1e9;
  int wordCount = 0;
  int tailWordLen = 0;
  bool sameBoundary = false;
};

class Model {
  ModelConfig cfg;
  std::unordered_map<uint32_t, int32_t> charToId;
  int32_t tidPeriod = -1;
  int32_t tidComma = -1;
  // Backing read-only mmap (and rare unaligned F32 fallback copies) outlive weight pointers.
  detail::ReadOnlyFileView weightView;
  std::vector<std::vector<float>> unalignedF32;
  const int8_t *tokW = nullptr;
  const float *tokS = nullptr;
  const float *posW = nullptr;
  const float *lnFW = nullptr, *lnFB = nullptr;
  std::vector<detail::LayerWeights> layers;
  // Serialize keyboard decoding/scoring on this model without holding mgr.mutex
  // so voice scoring on voiceWorkspace can proceed concurrently.
  mutable std::mutex runMutex;
  // Voice borrows immutable weights from this model. The child is destroyed
  // before the mapping and never participates in keyboard beam search.
  std::mutex voiceMutex;
  std::unique_ptr<Model> voiceWorkspace;
  // Mixed readings must not warm or evict branches of the full-pinyin search.
  std::unique_ptr<Model> mixedWorkspace;

  struct Workspace {
    std::vector<float> x, y, qkv, attnOut, projOut, mlp, outVec, scores;
    std::vector<float> kvK, kvV;
    int kvCap = 0;
    void resize(const ModelConfig &c) {
      int d = c.nEmbd;
      x.resize(d);
      y.resize(d);
      qkv.resize(3 * d);
      attnOut.resize(d);
      projOut.resize(d);
      mlp.resize(4 * d);
      outVec.resize(d);
      scores.resize(c.context);
      kvK.clear();
      kvV.clear();
      kvCap = 0;
    }
    int ensureKv(const ModelConfig &c, int minSlots) {
      int cap = std::min(c.context, std::max(kvCap, minSlots));
      if (cap > kvCap) {
        size_t kvSize = static_cast<size_t>(c.nLayer) * static_cast<size_t>(cap) * c.nEmbd;
        kvK.resize(kvSize);
        kvV.resize(kvSize);
        kvCap = cap;
      }
      return kvCap;
    }
  };

  // Cached prefix state across consecutive keystrokes with unchanged committed text.
  // Sized to cfg.contextChars (the buildPrefix upper bound) and allocated lazily on first use.
  std::vector<int32_t> cachedPrefixTokens;
  std::vector<float> cachedPrefixK, cachedPrefixV, cachedPrefixHiddens;
  Workspace work;
  std::vector<float> candHiddens;
  std::vector<int32_t> prevCandTokens;
  int prevCandComputed = 0;

  // Persistent KV-cache prefix tree shared across beams, scoreBatch, and consecutive keystrokes.
  // Flat virtual-memory arenas commit in 128-node chunks on demand (0 private bytes at startup).
  struct TreeNode {
    int32_t parent = -1;
    int32_t tid = 0;
    int16_t pos = 0;
    std::vector<std::pair<int32_t, int32_t>> children;
  };
  static constexpr size_t kMaxTreeNodes = 1024;
  static constexpr size_t kTreeCommitChunk = 128;
  std::vector<int32_t> treePrefixTokens;
  std::vector<TreeNode> treeNodes;
  std::vector<std::pair<int32_t, int32_t>> treeRootChildren;
  detail::LazyFloatArena treeK, treeV, treeHiddenBuf;
  int lastDecodeNewSteps = 0;
  int lastDecodeCacheHits = 0;

  void clearBeamTree() {
    treeNodes.clear();
    treeRootChildren.clear();
  }

  bool ensureTreeCapacity(size_t neededNodes) {
    return treeK.ensureFloats(neededNodes * cfg.nLayer * cfg.nEmbd) &&
           treeV.ensureFloats(neededNodes * cfg.nLayer * cfg.nEmbd) &&
           treeHiddenBuf.ensureFloats(neededNodes * cfg.nEmbd);
  }

  void ensurePrefixBuffers() {
    if (!cachedPrefixK.empty())
      return;
    const size_t prefixCap = static_cast<size_t>(cfg.contextChars);
    const size_t kvSize = static_cast<size_t>(cfg.nLayer) * prefixCap * cfg.nEmbd;
    cachedPrefixK.resize(kvSize);
    cachedPrefixV.resize(kvSize);
    cachedPrefixHiddens.resize(prefixCap * cfg.nEmbd);
  }

  float *treeNodeK(int32_t idx) {
    return treeK.data() + static_cast<size_t>(idx) * cfg.nLayer * cfg.nEmbd;
  }
  const float *treeNodeK(int32_t idx) const {
    return treeK.data() + static_cast<size_t>(idx) * cfg.nLayer * cfg.nEmbd;
  }
  float *treeNodeV(int32_t idx) {
    return treeV.data() + static_cast<size_t>(idx) * cfg.nLayer * cfg.nEmbd;
  }
  const float *treeNodeV(int32_t idx) const {
    return treeV.data() + static_cast<size_t>(idx) * cfg.nLayer * cfg.nEmbd;
  }
  float *treeNodeHidden(int32_t idx) {
    return treeHiddenBuf.data() + static_cast<size_t>(idx) * cfg.nEmbd;
  }
  const float *treeNodeHidden(int32_t idx) const {
    return treeHiddenBuf.data() + static_cast<size_t>(idx) * cfg.nEmbd;
  }

  const float *prefixHidden(int prefixLen) const {
    return cachedPrefixHiddens.data() + static_cast<size_t>(prefixLen - 1) * cfg.nEmbd;
  }

  void ensurePrefix(const std::vector<int32_t> &prefix) {
    ensurePrefixBuffers();
    const int d = cfg.nEmbd;
    size_t common = 0;
    const size_t minLen = std::min(prefix.size(), cachedPrefixTokens.size());
    while (common < minLen && prefix[common] == cachedPrefixTokens[common])
      ++common;
    if (common == prefix.size()) {
      // Exact match or shorter prefix of already-computed cachedPrefixTokens: zero work!
      return;
    }
    if (common < treePrefixTokens.size()) {
      treePrefixTokens.clear();
      clearBeamTree();
    }
    for (size_t pos = common; pos < prefix.size(); ++pos)
      stepAt(prefix[pos], static_cast<int>(pos), cachedPrefixK, cachedPrefixV,
             cfg.contextChars, cachedPrefixHiddens.data() + pos * d, work);
    cachedPrefixTokens = prefix;
  }

  void stepAtTree(int32_t tid, int pos, int prefixLen, const int32_t *ancestors, int numAncestors,
                  float *outK, float *outV, float *hiddenOut, Workspace &w) const {
    const int d = cfg.nEmbd;
    const int hCount = cfg.nHead;
    const int hd = d / hCount;
    const float invSqrtHd = 1.0f / std::sqrt(static_cast<float>(hd));
    const int8_t *tw = tokW + static_cast<size_t>(tid) * d;
    const float ts = tokS[tid];
    const float *pw = posW + static_cast<size_t>(pos) * d;
    for (int i = 0; i < d; ++i)
      w.x[i] = static_cast<float>(tw[i]) * ts + pw[i];

    for (int l = 0; l < cfg.nLayer; ++l) {
      const auto &lw = layers[l];
      detail::layerNorm(w.y.data(), w.x.data(), lw.ln1W, lw.ln1B, d);
      detail::linearI8(w.qkv.data(), w.y.data(), lw.qkvW, lw.qkvS,
                       lw.qkvB, 3 * d, d);
      const float *q = w.qkv.data();
      const float *k = w.qkv.data() + d;
      const float *v = w.qkv.data() + 2 * d;

      const size_t nodeLayerOff = static_cast<size_t>(l) * d;
      std::memcpy(outK + nodeLayerOff, k, sizeof(float) * d);
      std::memcpy(outV + nodeLayerOff, v, sizeof(float) * d);

      const size_t prefixLayerBase = static_cast<size_t>(l) * cfg.contextChars * d;
      std::memset(w.attnOut.data(), 0, sizeof(float) * d);
      for (int h = 0; h < hCount; ++h) {
        const float *qh = q + h * hd;
        float maxScore = -1e30f;
        for (int t = 0; t < prefixLen; ++t) {
          const float *kt = cachedPrefixK.data() + prefixLayerBase + static_cast<size_t>(t) * d + h * hd;
          float s = detail::dotF32(qh, kt, hd) * invSqrtHd;
          w.scores[t] = s;
          if (s > maxScore)
            maxScore = s;
        }
        for (int a = 0; a < numAncestors; ++a) {
          const int t = prefixLen + a;
          const float *kt = treeNodeK(ancestors[a]) + nodeLayerOff + h * hd;
          float s = detail::dotF32(qh, kt, hd) * invSqrtHd;
          w.scores[t] = s;
          if (s > maxScore)
            maxScore = s;
        }
        {
          float s = detail::dotF32(qh, k + h * hd, hd) * invSqrtHd;
          w.scores[pos] = s;
          if (s > maxScore)
            maxScore = s;
        }

        detail::softmaxInplace(w.scores.data(), pos + 1, maxScore);
        float *ah = w.attnOut.data() + h * hd;
        for (int t = 0; t < prefixLen; ++t) {
          const float *vt = cachedPrefixV.data() + prefixLayerBase + static_cast<size_t>(t) * d + h * hd;
          detail::addScaled(ah, vt, w.scores[t], hd);
        }
        for (int a = 0; a < numAncestors; ++a) {
          const int t = prefixLen + a;
          const float *vt = treeNodeV(ancestors[a]) + nodeLayerOff + h * hd;
          detail::addScaled(ah, vt, w.scores[t], hd);
        }
        detail::addScaled(ah, v + h * hd, w.scores[pos], hd);
      }

      detail::linearI8(w.projOut.data(), w.attnOut.data(), lw.projW,
                       lw.projS, lw.projB, d, d);
      for (int i = 0; i < d; ++i)
        w.x[i] += w.projOut[i];

      detail::layerNorm(w.y.data(), w.x.data(), lw.ln2W, lw.ln2B, d);
      detail::linearI8(w.mlp.data(), w.y.data(), lw.fcW, lw.fcS,
                       lw.fcB, 4 * d, d);
      detail::geluInplace(w.mlp.data(), 4 * d, cfg.geluTanh);
      detail::linearI8(w.outVec.data(), w.mlp.data(), lw.outW, lw.outS,
                       lw.outB, d, 4 * d);
      for (int i = 0; i < d; ++i)
        w.x[i] += w.outVec[i];
    }

    detail::layerNorm(hiddenOut, w.x.data(), lnFW, lnFB, d);
  }

  const float *treeHidden(int32_t nodeIdx) const {
    return nodeIdx < 0 ? prefixHidden(static_cast<int>(treePrefixTokens.size())) : treeNodeHidden(nodeIdx);
  }

  int32_t findTreeChild(int32_t parentIdx, int32_t tid) const {
    const auto &children = parentIdx < 0 ? treeRootChildren : treeNodes[parentIdx].children;
    for (const auto &kv : children) {
      if (kv.first == tid)
        return kv.second;
    }
    return -1;
  }

  int32_t advanceTree(int32_t parentIdx, int32_t tid, int &newSteps, int &cacheHits) {
    int32_t existing = findTreeChild(parentIdx, tid);
    if (existing >= 0) {
      ++cacheHits;
      return existing;
    }
    const int prefixLen = static_cast<int>(treePrefixTokens.size());
    const int pos = parentIdx < 0 ? prefixLen : static_cast<int>(treeNodes[parentIdx].pos) + 1;
    if (pos >= cfg.context || treeNodes.size() >= kMaxTreeNodes)
      return -1;

    int32_t ancestors[256];
    int numAncestors = 0;
    for (int32_t cur = parentIdx; cur >= 0; cur = treeNodes[cur].parent)
      ancestors[numAncestors++] = cur;
    std::reverse(ancestors, ancestors + numAncestors);

    const int32_t idx = static_cast<int32_t>(treeNodes.size());
    if (!ensureTreeCapacity(static_cast<size_t>(idx) + 1))
      return -1;
    TreeNode node;
    node.parent = parentIdx;
    node.tid = tid;
    node.pos = static_cast<int16_t>(pos);
    stepAtTree(tid, pos, prefixLen, ancestors, numAncestors,
               treeNodeK(idx), treeNodeV(idx), treeNodeHidden(idx), work);
    ++newSteps;

    treeNodes.push_back(std::move(node));
    if (parentIdx < 0)
      treeRootChildren.emplace_back(tid, idx);
    else
      treeNodes[parentIdx].children.emplace_back(tid, idx);
    return idx;
  }

  double scoreClauseEnd(const float *hidden) const {
    double best = -1e9;
    if (tidPeriod >= 0)
      best = std::max(best, static_cast<double>(scoreToken(hidden, tidPeriod)));
    if (tidComma >= 0)
      best = std::max(best, static_cast<double>(scoreToken(hidden, tidComma)));
    return best > -1e8 ? best : 0.0;
  }

  void stepAt(int32_t tid, int pos, std::vector<float> &kvK, std::vector<float> &kvV,
              int kvCap, float *hiddenOut, Workspace &w, int sharedPrefixLen = 0) const {
    const int d = cfg.nEmbd;
    const int hCount = cfg.nHead;
    const int hd = d / hCount;
    const float invSqrtHd = 1.0f / std::sqrt(static_cast<float>(hd));
    const int8_t *tw = tokW + static_cast<size_t>(tid) * d;
    const float ts = tokS[tid];
    const float *pw = posW + static_cast<size_t>(pos) * d;
    for (int i = 0; i < d; ++i)
      w.x[i] = static_cast<float>(tw[i]) * ts + pw[i];

    for (int l = 0; l < cfg.nLayer; ++l) {
      const auto &lw = layers[l];
      detail::layerNorm(w.y.data(), w.x.data(), lw.ln1W, lw.ln1B, d);
      detail::linearI8(w.qkv.data(), w.y.data(), lw.qkvW, lw.qkvS,
                       lw.qkvB, 3 * d, d);
      const float *q = w.qkv.data();
      const float *k = w.qkv.data() + d;
      const float *v = w.qkv.data() + 2 * d;

      const size_t prefixLayerBase = static_cast<size_t>(l) * cfg.contextChars * d;
      const size_t kvLayerBase = static_cast<size_t>(l) * kvCap * d;
      const size_t writeSlot = static_cast<size_t>(pos - sharedPrefixLen);
      std::memcpy(kvK.data() + kvLayerBase + writeSlot * d, k, sizeof(float) * d);
      std::memcpy(kvV.data() + kvLayerBase + writeSlot * d, v, sizeof(float) * d);

      std::memset(w.attnOut.data(), 0, sizeof(float) * d);
      for (int h = 0; h < hCount; ++h) {
        const float *qh = q + h * hd;
        float maxScore = -1e30f;
        for (int t = 0; t < sharedPrefixLen; ++t) {
          const float *kt = cachedPrefixK.data() + prefixLayerBase + static_cast<size_t>(t) * d + h * hd;
          float s = detail::dotF32(qh, kt, hd) * invSqrtHd;
          w.scores[t] = s;
          if (s > maxScore)
            maxScore = s;
        }
        for (int t = sharedPrefixLen; t <= pos; ++t) {
          const float *kt = kvK.data() + kvLayerBase + static_cast<size_t>(t - sharedPrefixLen) * d + h * hd;
          float s = detail::dotF32(qh, kt, hd) * invSqrtHd;
          w.scores[t] = s;
          if (s > maxScore)
            maxScore = s;
        }
        detail::softmaxInplace(w.scores.data(), pos + 1, maxScore);
        float *ah = w.attnOut.data() + h * hd;
        for (int t = 0; t < sharedPrefixLen; ++t) {
          const float *vt = cachedPrefixV.data() + prefixLayerBase + static_cast<size_t>(t) * d + h * hd;
          detail::addScaled(ah, vt, w.scores[t], hd);
        }
        for (int t = sharedPrefixLen; t <= pos; ++t) {
          const float *vt = kvV.data() + kvLayerBase + static_cast<size_t>(t - sharedPrefixLen) * d + h * hd;
          detail::addScaled(ah, vt, w.scores[t], hd);
        }
      }

      detail::linearI8(w.projOut.data(), w.attnOut.data(), lw.projW,
                       lw.projS, lw.projB, d, d);
      for (int i = 0; i < d; ++i)
        w.x[i] += w.projOut[i];

      detail::layerNorm(w.y.data(), w.x.data(), lw.ln2W, lw.ln2B, d);
      detail::linearI8(w.mlp.data(), w.y.data(), lw.fcW, lw.fcS,
                       lw.fcB, 4 * d, d);
      detail::geluInplace(w.mlp.data(), 4 * d, cfg.geluTanh);
      detail::linearI8(w.outVec.data(), w.mlp.data(), lw.outW, lw.outS,
                       lw.outB, d, 4 * d);
      for (int i = 0; i < d; ++i)
        w.x[i] += w.outVec[i];
    }

    detail::layerNorm(hiddenOut, w.x.data(), lnFW, lnFB, d);
  }

  // The model is self-normalized (load() rejects anything else): the target
  // token's logit against the tied embedding ranks same-length candidates.
  // Never allow <unk> (tid == 1) to outscore in-vocabulary Hanzi.
  float scoreToken(const float *hidden, int32_t targetTid) const {
    if (targetTid == 1)
      return -12.0f;
    const int d = cfg.nEmbd;
    return detail::dotF32I8(hidden, tokW + static_cast<size_t>(targetTid) * d, d) *
           tokS[targetTid];
  }

  std::vector<int32_t> tokenize(const std::string &utf8) const {
    std::vector<uint32_t> cps;
    if (!detail::decodeUtf8(utf8, cps))
      return {};
    std::vector<int32_t> ids;
    ids.reserve(cps.size());
    for (uint32_t cp : cps) {
      auto it = charToId.find(cp);
      ids.push_back(it == charToId.end() ? 1 : it->second);
    }
    return ids;
  }

  std::vector<int32_t> buildPrefix(const std::vector<int32_t> &ctxTokens, int maxCandLen) const {
    int limit = cfg.contextChars - 1;
    if (cfg.context - 1 - maxCandLen < limit)
      limit = cfg.context - 1 - maxCandLen;
    if (limit < 0)
      limit = 0;
    size_t keep = std::min(ctxTokens.size(), static_cast<size_t>(limit));
    std::vector<int32_t> prefix;
    prefix.reserve(1 + keep);
    prefix.push_back(2); // <bos>
    prefix.insert(prefix.end(), ctxTokens.end() - keep, ctxTokens.end());
    return prefix;
  }

public:
  Model() = default;
  Model(const Model &) = delete;
  Model &operator=(const Model &) = delete;
  const ModelConfig &config() const { return cfg; }

  std::mutex &keyboardMutex() const { return runMutex; }
  bool load(const fs::path &path) {
    detail::ReadOnlyFileView view;
    if (!view.map(path))
      return false;

    uint64_t headerLen = 0;
    std::memcpy(&headerLen, view.data, 8);
    if (headerLen < 2 || headerLen > 4ULL * 1024 * 1024 || 8 + headerLen > view.size)
      return false;

    detail::Json root;
    detail::JsonParser parser(reinterpret_cast<const char *>(view.data + 8),
                              static_cast<size_t>(headerLen));
    if (!parser.parse(root) || root.kind != detail::Json::Object)
      return false;

    auto metaIt = root.obj.find("__metadata__");
    if (metaIt == root.obj.end() || metaIt->second.kind != detail::Json::Object)
      return false;
    const auto &meta = metaIt->second.obj;
    auto getMetaStr = [&](const char *key, std::string &out) -> bool {
      auto it = meta.find(key);
      if (it == meta.end() || it->second.kind != detail::Json::String)
        return false;
      out = it->second.str;
      return true;
    };
    std::string fmt, ver, prec, tied, cfgStr, vocabStr;
    if (!getMetaStr("format", fmt) || fmt != "chinese-ime-lm" ||
        !getMetaStr("version", ver) || ver != "1" ||
        !getMetaStr("precision", prec) || prec != "int8" ||
        !getMetaStr("tied_embeddings", tied) || tied != "true" ||
        !getMetaStr("config", cfgStr) || !getMetaStr("vocab", vocabStr))
      return false;

    detail::Json cfgJson;
    if (!detail::JsonParser(cfgStr.data(), cfgStr.size()).parse(cfgJson) ||
        cfgJson.kind != detail::Json::Object)
      return false;
    auto getCfgInt = [&](const char *key, int &out) -> bool {
      auto it = cfgJson.obj.find(key);
      if (it == cfgJson.obj.end() || it->second.kind != detail::Json::Number)
        return false;
      double d = it->second.number;
      if (d < 1 || d > 1e9 || std::floor(d) != d)
        return false;
      out = static_cast<int>(d);
      return true;
    };
    ModelConfig mc;
    if (!getCfgInt("vocab", mc.vocab) || !getCfgInt("n_layer", mc.nLayer) ||
        !getCfgInt("n_head", mc.nHead) || !getCfgInt("n_embd", mc.nEmbd) ||
        !getCfgInt("context", mc.context))
      return false;
    if (mc.vocab < 4 || mc.vocab > 65536 || mc.nLayer > 32 || mc.nEmbd > 2048 ||
        mc.context > 1024 || mc.nHead > mc.nEmbd || (mc.nEmbd % mc.nHead) != 0)
      return false;
    mc.contextChars = mc.context;
    if (auto it = cfgJson.obj.find("context_chars"); it != cfgJson.obj.end()) {
      if (it->second.kind != detail::Json::Number || it->second.number < 1 ||
          it->second.number > mc.context)
        return false;
      mc.contextChars = static_cast<int>(it->second.number);
    }
    if (auto it = cfgJson.obj.find("gelu_tanh"); it != cfgJson.obj.end()) {
      if (it->second.kind != detail::Json::Bool)
        return false;
      mc.geluTanh = it->second.boolean;
    }
    if (auto it = cfgJson.obj.find("self_normalized"); it != cfgJson.obj.end()) {
      if (it->second.kind != detail::Json::Bool)
        return false;
      mc.selfNormalized = it->second.boolean;
    }
    // Only a self-normalized (tied embedding) model is supported: a full
    // softmax would cost O(vocab x d) per scored token while holding the
    // manager mutex, stalling every session for the duration of a batch.
    if (!mc.selfNormalized)
      return false;

    detail::Json vocabJson;
    if (!detail::JsonParser(vocabStr.data(), vocabStr.size()).parse(vocabJson) ||
        vocabJson.kind != detail::Json::Array ||
        static_cast<int>(vocabJson.arr.size()) != mc.vocab)
      return false;
    std::unordered_map<uint32_t, int32_t> charMap;
    charMap.reserve(mc.vocab);
    std::vector<uint32_t> cps;
    for (int i = 0; i < mc.vocab; ++i) {
      if (vocabJson.arr[i].kind != detail::Json::String)
        return false;
      if (i >= 3 && detail::decodeUtf8(vocabJson.arr[i].str, cps) && cps.size() == 1)
        charMap[cps[0]] = i;
    }

    const size_t dataBase = 8 + static_cast<size_t>(headerLen);
    std::vector<std::vector<float>> unaligned;
    auto locateTensor = [&](const std::string &name, const char *dtype,
                            std::initializer_list<int> shape, const uint8_t *&ptrOut,
                            size_t &countOut, bool required = true) -> bool {
      ptrOut = nullptr;
      countOut = 0;
      auto it = root.obj.find(name);
      if (it == root.obj.end())
        return !required;
      if (it->second.kind != detail::Json::Object)
        return false;
      const auto &t = it->second.obj;
      auto dtIt = t.find("dtype");
      auto shIt = t.find("shape");
      auto offIt = t.find("data_offsets");
      if (dtIt == t.end() || dtIt->second.kind != detail::Json::String ||
          dtIt->second.str != dtype || shIt == t.end() ||
          shIt->second.kind != detail::Json::Array ||
          shIt->second.arr.size() != shape.size() || offIt == t.end() ||
          offIt->second.kind != detail::Json::Array || offIt->second.arr.size() != 2)
        return false;
      size_t count = 1;
      size_t idx = 0;
      for (int dim : shape) {
        const auto &v = shIt->second.arr[idx++];
        if (v.kind != detail::Json::Number || v.number != dim)
          return false;
        count *= static_cast<size_t>(dim);
      }
      double b0 = offIt->second.arr[0].kind == detail::Json::Number ? offIt->second.arr[0].number : -1;
      double b1 = offIt->second.arr[1].kind == detail::Json::Number ? offIt->second.arr[1].number : -1;
      if (b0 < 0 || b1 < b0 || std::floor(b0) != b0 || std::floor(b1) != b1)
        return false;
      size_t elemSize = std::strcmp(dtype, "I8") == 0 ? 1 : 4;
      uint64_t u0 = static_cast<uint64_t>(b0), u1 = static_cast<uint64_t>(b1);
      if (u1 - u0 != count * elemSize || dataBase + u1 > view.size)
        return false;
      ptrOut = view.data + dataBase + u0;
      countOut = count;
      return true;
    };

    auto mapF32 = [&](const std::string &name, const float *&dst,
                      std::initializer_list<int> shape, bool required = true) -> bool {
      const uint8_t *rawPtr = nullptr;
      size_t count = 0;
      if (!locateTensor(name, "F32", shape, rawPtr, count, required))
        return false;
      if (!rawPtr) {
        dst = nullptr;
        return true;
      }
      if ((reinterpret_cast<uintptr_t>(rawPtr) % alignof(float)) == 0) {
        dst = reinterpret_cast<const float *>(rawPtr);
      } else {
        auto &copy = unaligned.emplace_back(count);
        std::memcpy(copy.data(), rawPtr, count * sizeof(float));
        dst = copy.data();
      }
      return true;
    };
    auto mapI8 = [&](const std::string &name, const int8_t *&dst,
                     std::initializer_list<int> shape) -> bool {
      const uint8_t *rawPtr = nullptr;
      size_t count = 0;
      if (!locateTensor(name, "I8", shape, rawPtr, count, true) || !rawPtr)
        return false;
      dst = reinterpret_cast<const int8_t *>(rawPtr);
      return true;
    };

    const int8_t *tw = nullptr;
    const float *ts = nullptr, *pw = nullptr, *lfw = nullptr, *lfb = nullptr;
    if (!mapI8("tok.weight", tw, {mc.vocab, mc.nEmbd}) ||
        !mapF32("tok.weight.scale", ts, {mc.vocab}) ||
        !mapF32("pos.weight", pw, {mc.context, mc.nEmbd}) ||
        !mapF32("ln_f.weight", lfw, {mc.nEmbd}) ||
        !mapF32("ln_f.bias", lfb, {mc.nEmbd}))
      return false;

    std::vector<detail::LayerWeights> ls(mc.nLayer);
    const int d = mc.nEmbd;
    for (int i = 0; i < mc.nLayer; ++i) {
      std::string p = "blocks." + std::to_string(i) + ".";
      auto &lw = ls[i];
      if (!mapF32(p + "ln1.weight", lw.ln1W, {d}) ||
          !mapF32(p + "ln1.bias", lw.ln1B, {d}) ||
          !mapI8(p + "qkv.weight", lw.qkvW, {3 * d, d}) ||
          !mapF32(p + "qkv.weight.scale", lw.qkvS, {3 * d}) ||
          !mapF32(p + "qkv.bias", lw.qkvB, {3 * d}) ||
          !mapI8(p + "proj.weight", lw.projW, {d, d}) ||
          !mapF32(p + "proj.weight.scale", lw.projS, {d}) ||
          !mapF32(p + "proj.bias", lw.projB, {d}) ||
          !mapF32(p + "ln2.weight", lw.ln2W, {d}) ||
          !mapF32(p + "ln2.bias", lw.ln2B, {d}) ||
          !mapI8(p + "fc.weight", lw.fcW, {4 * d, d}) ||
          !mapF32(p + "fc.weight.scale", lw.fcS, {4 * d}) ||
          !mapF32(p + "fc.bias", lw.fcB, {4 * d}, false) ||
          !mapI8(p + "out.weight", lw.outW, {d, 4 * d}) ||
          !mapF32(p + "out.weight.scale", lw.outS, {d}) ||
          !mapF32(p + "out.bias", lw.outB, {d}, false))
        return false;
    }

    detail::LazyFloatArena nextTreeK, nextTreeV, nextTreeHidden;
    if (!nextTreeK.reserve(kMaxTreeNodes * mc.nLayer * mc.nEmbd, kTreeCommitChunk * mc.nLayer * mc.nEmbd) ||
        !nextTreeV.reserve(kMaxTreeNodes * mc.nLayer * mc.nEmbd, kTreeCommitChunk * mc.nLayer * mc.nEmbd) ||
        !nextTreeHidden.reserve(kMaxTreeNodes * mc.nEmbd, kTreeCommitChunk * mc.nEmbd))
      return false;

    voiceWorkspace.reset();
    mixedWorkspace.reset();
    cfg = mc;
    charToId = std::move(charMap);
    auto findChar = [&](uint32_t cp) -> int32_t {
      auto it = charToId.find(cp);
      return it == charToId.end() ? -1 : it->second;
    };
    tidPeriod = findChar(0x3002); // 。
    tidComma = findChar(0xff0c);  // ，
    weightView = std::move(view);
    unalignedF32 = std::move(unaligned);
    tokW = tw;
    tokS = ts;
    posW = pw;
    lnFW = lfw;
    lnFB = lfb;
    layers = std::move(ls);
    work.resize(cfg);
    cachedPrefixTokens.clear();
    cachedPrefixK.clear();
    cachedPrefixV.clear();
    cachedPrefixHiddens.clear();
    candHiddens.clear();
    treePrefixTokens.clear();
    clearBeamTree();
    treeNodes.reserve(kTreeCommitChunk);
    treeK = std::move(nextTreeK);
    treeV = std::move(nextTreeV);
    treeHiddenBuf = std::move(nextTreeHidden);
    prevCandTokens.clear();
    prevCandComputed = 0;
    return true;
  }

private:
  std::unique_ptr<Model> makeWorkspace() const {
    auto v = std::make_unique<Model>();
    v->cfg = cfg;
    v->charToId = charToId;
    v->tidPeriod = tidPeriod;
    v->tidComma = tidComma;
    v->tokW = tokW;
    v->tokS = tokS;
    v->posW = posW;
    v->lnFW = lnFW;
    v->lnFB = lnFB;
    v->layers = layers;
    v->work.resize(cfg);
    return v;
  }

public:
  std::vector<DecodedPath> decodeMixed(const std::string &context, int syllables,
                                       const std::vector<LatticeEdge> &edges, const DecodeOptions &opts) {
    if (!mixedWorkspace) {
      auto v = makeWorkspace();
      const size_t stride = static_cast<size_t>(cfg.nLayer) * cfg.nEmbd;
      if (!v->treeK.reserve(kMaxTreeNodes * stride, kTreeCommitChunk * stride) ||
          !v->treeV.reserve(kMaxTreeNodes * stride, kTreeCommitChunk * stride) ||
          !v->treeHiddenBuf.reserve(kMaxTreeNodes * cfg.nEmbd, kTreeCommitChunk * cfg.nEmbd))
        return {};
      mixedWorkspace = std::move(v);
    }
    return mixedWorkspace->decodeLattice(context, syllables, edges, opts);
  }

  std::vector<double> scoreVoice(const std::string &context,
                                 const std::vector<std::string> &candidates) {
    std::lock_guard<std::mutex> lock(voiceMutex);
    if (!voiceWorkspace)
      voiceWorkspace = makeWorkspace();
    return voiceWorkspace->scoreBatch(context, candidates);
  }

  std::vector<double> scoreBatch(const std::string &context,
                                 const std::vector<std::string> &candidates,
                                 bool cachePrefixes = false) {
    std::vector<double> scores(candidates.size(), -1e9);
    if (candidates.empty() || cfg.vocab == 0)
      return scores;

    std::vector<int32_t> ctxTokens = tokenize(context);
    std::vector<std::vector<int32_t>> candTokens(candidates.size());
    int maxCandLen = 1;
    for (size_t i = 0; i < candidates.size(); ++i) {
      candTokens[i] = tokenize(candidates[i]);
      if (static_cast<int>(candTokens[i].size()) > maxCandLen)
        maxCandLen = static_cast<int>(candTokens[i].size());
    }
    if (maxCandLen >= cfg.context)
      maxCandLen = cfg.context - 1;

    // Keep the prefix slice aligned with decodeLattice's >=22-token headroom so
    // interleaved decodeLattice and scoreBatch calls do not thrash the KV-tree.
    const int reserveLen = std::min(std::max(maxCandLen, 22), std::max(1, cfg.context - 2));
    std::vector<int32_t> prefix = buildPrefix(ctxTokens, reserveLen);
    const int prefixLen = static_cast<int>(prefix.size());
    const int d = cfg.nEmbd;

    ensurePrefix(prefix);
    const float *baseHidden = prefixHidden(prefixLen);

    // Mixed decoding uses a separate workspace. Correction queries can thus
    // arrive before any full-spelling decode, or with the main tree full.
    // Seed it on demand and recycle it when it can no longer admit new paths.
    // Do not replace a live decode prefix for a neutral comparison.
    constexpr size_t headroom = 64;
    // An appended active context still shares all old prefix K/V, but its
    // candidate nodes must now be rooted at the new end. Short neutral
    // probes may read the prefix without displacing the active tree.
    if (cachePrefixes && (prefix.size() > treePrefixTokens.size() ||
                         (prefix == treePrefixTokens && treeNodes.size() + headroom >= kMaxTreeNodes))) {
      clearBeamTree();
      treePrefixTokens = prefix;
    }
    const bool useTree = (prefix == treePrefixTokens);
    int dummyNew = 0, dummyHits = 0;

    std::vector<size_t> order(candidates.size());
    for (size_t i = 0; i < order.size(); ++i)
      order[i] = i;
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
      return candTokens[a] < candTokens[b];
    });

    prevCandTokens.clear();
    prevCandComputed = 0;

    for (size_t idx : order) {
      const auto &toks = candTokens[idx];
      int n = static_cast<int>(toks.size());
      if (n <= 0)
        continue;
      if (prefixLen + n > cfg.context)
        n = cfg.context - prefixLen;
      if (n <= 0)
        continue;

      double total = static_cast<double>(scoreToken(baseHidden, toks[0]));
      if (n == 1) {
        scores[idx] = total;
        continue;
      }

      // First try walking/extending the shared KV tree when it matches the prefix
      // and has room (preserving beam tree headroom so correction doesn't wipe it).
      if (useTree) {
        int32_t curNode = -1;
        int j = 1;
        bool treeOk = true;
        for (; j < n; ++j) {
          int32_t nextNode = findTreeChild(curNode, toks[j - 1]);
          if (nextNode < 0) {
            if (treeNodes.size() + headroom < kMaxTreeNodes)
              nextNode = advanceTree(curNode, toks[j - 1], dummyNew, dummyHits);
          }
          if (nextNode < 0) {
            treeOk = false;
            break;
          }
          curNode = nextNode;
          total += static_cast<double>(scoreToken(treeNodeHidden(curNode), toks[j]));
        }
        if (treeOk) {
          scores[idx] = total / static_cast<double>(n);
          continue;
        }
        // Fallback: copy the already-walked tree prefix (if any) into work.kvK/V
        // and finish the remaining suffix without recomputing from j=1.
        if (j > 1) {
          const int candCap = work.ensureKv(cfg, std::max(32, maxCandLen));
          if (candHiddens.size() < static_cast<size_t>(candCap) * d)
            candHiddens.resize(static_cast<size_t>(candCap) * d);
          int32_t anc[256];
          int na = 0;
          for (int32_t c = curNode; c >= 0; c = treeNodes[c].parent)
            anc[na++] = c;
          std::reverse(anc, anc + na);
          for (int l = 0; l < cfg.nLayer; ++l) {
            const size_t layerBase = static_cast<size_t>(l) * candCap * d;
            const size_t nodeOff = static_cast<size_t>(l) * d;
            for (int a = 0; a < na; ++a) {
              const size_t dstOff = layerBase + static_cast<size_t>(a) * d;
              std::memcpy(work.kvK.data() + dstOff, treeNodeK(anc[a]) + nodeOff, sizeof(float) * d);
              std::memcpy(work.kvV.data() + dstOff, treeNodeV(anc[a]) + nodeOff, sizeof(float) * d);
            }
          }
          for (int a = 0; a < na; ++a)
            std::memcpy(candHiddens.data() + static_cast<size_t>(a) * d, treeNodeHidden(anc[a]), sizeof(float) * d);
          for (; j < n; ++j) {
            float *h = candHiddens.data() + static_cast<size_t>(j - 1) * d;
            stepAt(toks[j - 1], prefixLen + j - 1, work.kvK, work.kvV, candCap, h, work, prefixLen);
            total += static_cast<double>(scoreToken(h, toks[j]));
          }
          scores[idx] = total / static_cast<double>(n);
          prevCandTokens.assign(toks.begin(), toks.begin() + n);
          prevCandComputed = n - 1;
          continue;
        }
      }

      const int candCap = work.ensureKv(cfg, std::max(32, maxCandLen));
      if (candHiddens.size() < static_cast<size_t>(candCap) * d)
        candHiddens.resize(static_cast<size_t>(candCap) * d);

      int lcp = 0;
      int maxReuse = std::min(n - 1, prevCandComputed);
      while (lcp < maxReuse && toks[lcp] == prevCandTokens[lcp])
        ++lcp;

      for (int j = 1; j < n; ++j) {
        float *h = candHiddens.data() + static_cast<size_t>(j - 1) * d;
        if (j > lcp)
          stepAt(toks[j - 1], prefixLen + j - 1, work.kvK, work.kvV, candCap, h, work, prefixLen);
        total += static_cast<double>(scoreToken(h, toks[j]));
      }

      scores[idx] = total / static_cast<double>(n);
      prevCandTokens.assign(toks.begin(), toks.begin() + n);
      prevCandComputed = n - 1;
    }

    return scores;
  }

  int lastNewSteps() const { return lastDecodeNewSteps; }
  int lastCacheHits() const { return lastDecodeCacheHits; }

  // Incremental KV-cache Beam Search over a Chinese pinyin syllable lattice.
  std::vector<DecodedPath> decodeLattice(const std::string &context, int numSyllables,
                                         const std::vector<LatticeEdge> &rawEdges,
                                         const DecodeOptions &opts = {}) {
    lastDecodeNewSteps = 0;
    lastDecodeCacheHits = 0;
    if (cfg.vocab == 0 || numSyllables <= 0 || numSyllables > 24 || rawEdges.empty())
      return {};

    const int beamWidth = std::max(1, std::min(opts.beamWidth, 16));
    const int topK = std::max(1, std::min(opts.topK, 24));
    const int stepBudget = std::max(8, std::min(opts.maxStepBudget, 320));

    // Keep a stable prefix window across typing syllables 2..20 so the
    // persistent KV-cache tree stays warm across consecutive keystrokes.
    const int reserveLen = std::min(std::max(numSyllables + 1, 22), std::max(1, cfg.context - 2));
    std::vector<int32_t> ctxTokens = tokenize(context);
    std::vector<int32_t> prefix = buildPrefix(ctxTokens, reserveLen);
    const int prefixLen = static_cast<int>(prefix.size());
    if (prefixLen + numSyllables >= cfg.context)
      return {};

    ensurePrefix(prefix);
    // The search budget also counts cached states. Keep the previous cap for
    // cache headroom and retry only if the current search fills the arena.
    const size_t cacheHeadroom = static_cast<size_t>(std::min(stepBudget, 128)) + 32;
    if (prefix != treePrefixTokens || treeNodes.size() + cacheHeadroom >= kMaxTreeNodes) {
      treePrefixTokens = prefix;
      clearBeamTree();
    }

    struct PreparedEdge {
      int start = 0;
      int end = 0;
      std::string text;
      std::string norm;
      std::vector<int32_t> toks;
      double logq = 0.0;
      bool onFirstPath = false;
    };
    std::vector<std::vector<PreparedEdge>> byStart(numSyllables);
    for (const auto &e : rawEdges) {
      if (e.start < 0 || e.end <= e.start || e.end > numSyllables || e.text.empty())
        continue;
      const std::string &normRef = e.norm.empty() ? e.text : e.norm;
      std::vector<int32_t> toks = tokenize(normRef);
      if (static_cast<int>(toks.size()) != e.end - e.start)
        continue;
      if (!e.onFirstPath && std::find(toks.begin(), toks.end(), 1) != toks.end())
        continue;
      auto &bucket = byStart[e.start];
      bool merged = false;
      for (auto &prev : bucket) {
        if (prev.end == e.end && prev.text == e.text) {
          if (e.logq > prev.logq)
            prev.logq = e.logq;
          prev.onFirstPath = prev.onFirstPath || e.onFirstPath;
          merged = true;
          break;
        }
      }
      if (!merged) {
        bucket.push_back(PreparedEdge{e.start, e.end, e.text, normRef, std::move(toks), e.logq, e.onFirstPath});
      }
    }

    struct BeamState {
      int32_t parentNode = -1;     // KV-cache node BEFORE pendingTid (or finalized node if !hasPending)
      int32_t pendingTid = -1;     // lazy last token; stepped only if this beam survives pruning
      bool hasPending = false;
      double lmSum = 0.0;
      double dictSum = 0.0;
      double rankScore = 0.0;
      int wordCount = 0;
      int tailWordLen = 0;
      bool sameBoundary = true;
      std::string text;
      std::string norm;
    };

    std::vector<std::vector<BeamState>> beams(numSyllables + 1);
    beams[0].push_back(BeamState{});

    int newSteps = 0;
    int cacheHits = 0;
    // Charge each prefix once per search, regardless of when its KV state
    // was computed. A path already visited in this search is free to reuse.
    std::bitset<kMaxTreeNodes> visited;
    int visitedCount = 0;
    const bool hadCachedNodes = !treeNodes.empty();
    bool capacityHit = false;
    auto visitedThisSearch = [&](int32_t parent, int32_t tid) {
      const auto node = findTreeChild(parent, tid);
      return node >= 0 && visited[node];
    };
    auto advance = [&](int32_t parent, int32_t tid) {
      const auto node = advanceTree(parent, tid, newSteps, cacheHits);
      if (node >= 0 && !visited[node]) {
        visited.set(node);
        ++visitedCount;
      } else if (node < 0 && treeNodes.size() == kMaxTreeNodes) {
        capacityHit = true;
      }
      return node;
    };
    auto retryWithoutCache = [&] {
      // Protected paths and sentence-ending probes can exceed the soft
      // search budget. Old branches must not crowd them out of the arena.
      clearBeamTree();
      auto result = decodeLattice(context, numSyllables, rawEdges, opts);
      lastDecodeNewSteps += newSteps;
      lastDecodeCacheHits += cacheHits;
      return result;
    };

    auto materialize = [&](BeamState &b) -> int32_t {
      if (!b.hasPending)
        return b.parentNode;
      int32_t next = advance(b.parentNode, b.pendingTid);
      b.parentNode = next;
      b.pendingTid = -1;
      b.hasPending = false;
      return next;
    };

    for (int start = 0; start < numSyllables; ++start) {
      auto &curBeams = beams[start];
      if (curBeams.empty() || byStart[start].empty())
        continue;

      // Deduplicate & prune beams arriving at `start` (for start > 0).
      if (start > 0) {
        std::sort(curBeams.begin(), curBeams.end(), [](const BeamState &a, const BeamState &b) {
          if (a.rankScore != b.rankScore)
            return a.rankScore > b.rankScore;
          return a.text < b.text;
        });
        std::vector<BeamState> pruned;
        pruned.reserve(beamWidth);
        std::unordered_map<std::string, size_t> seen;
        const int minSameBoundary = (opts.protectSameBoundary && beamWidth > 1) ? std::min(2, beamWidth - 1) : 0;
        int keptSame = 0;
        for (auto &b : curBeams) {
          auto it = seen.find(b.text);
          if (it != seen.end()) {
            if (!pruned[it->second].sameBoundary && b.sameBoundary) {
              pruned[it->second].sameBoundary = true;
              ++keptSame;
            }
            continue;
          }
          if (static_cast<int>(pruned.size()) < beamWidth) {
            seen[b.text] = pruned.size();
            if (b.sameBoundary)
              ++keptSame;
            pruned.push_back(std::move(b));
          } else if (b.sameBoundary && keptSame < minSameBoundary) {
            for (int r = static_cast<int>(pruned.size()) - 1; r >= 0; --r) {
              if (!pruned[r].sameBoundary) {
                seen.erase(pruned[r].text);
                seen[b.text] = static_cast<size_t>(r);
                pruned[r] = std::move(b);
                ++keptSame;
                break;
              }
            }
          }
        }
        curBeams = std::move(pruned);
      }

      // Materialize KV state for surviving beams at `start` before expanding.
      for (size_t bi = 0; bi < curBeams.size(); ++bi) {
        if (curBeams[bi].hasPending) {
          // Over budget, allow the leading beam and prefixes visited this search.
          if (visitedCount >= stepBudget && bi > 0 &&
              !visitedThisSearch(curBeams[bi].parentNode, curBeams[bi].pendingTid))
            continue;
          materialize(curBeams[bi]);
        }
      }

      // Expand 1-char edges directly (ZERO stepAt calls — 50ns per edge!)
      // and pre-score multi-char edges by first-char LM score + dict prior.
      struct MultiCand {
        size_t beamIdx;
        size_t edgeIdx;
        double firstLm;
        double estScore;
      };
      std::vector<MultiCand> multiCands;
      multiCands.reserve(curBeams.size() * byStart[start].size());

      struct SingleCand {
        size_t edgeIdx;
        double s0;
        double est;
        bool onFirst;
      };
      std::vector<SingleCand> singleCands;
      singleCands.reserve(byStart[start].size());

      for (size_t bi = 0; bi < curBeams.size(); ++bi) {
        const auto &b = curBeams[bi];
        if (b.hasPending || (start > 0 && b.parentNode < 0))
          continue;
        const float *h0 = treeHidden(b.parentNode);
        singleCands.clear();
        for (size_t ei = 0; ei < byStart[start].size(); ++ei) {
          const auto &e = byStart[start][ei];
          const double s0 = static_cast<double>(scoreToken(h0, e.toks[0]));
          if (e.toks.size() == 1) {
            const double est = s0 + opts.dictWeight * e.logq;
            singleCands.push_back(SingleCand{ei, s0, est, e.onFirstPath});
          } else {
            double est = (b.lmSum + s0) + opts.dictWeight * (b.dictSum + e.logq) -
                         opts.wordPenalty * (b.wordCount + 1) + (e.onFirstPath ? 0.5 : 0.0);
            multiCands.push_back(MultiCand{bi, ei, s0, est});
          }
        }
        // Keep top-4 single-char edges by contextual LM + dict prior (plus Stage-1 edges)
        // so large homophone tables (20+ chars) cost ~50ns/char with minimal allocations.
        constexpr size_t kMaxSinglePerBeam = 4;
        if (singleCands.size() > kMaxSinglePerBeam) {
          std::sort(singleCands.begin(), singleCands.end(), [](const SingleCand &a, const SingleCand &b) {
            if (a.est != b.est)
              return a.est > b.est;
            return a.edgeIdx < b.edgeIdx;
          });
        }
        size_t keptSingles = 0;
        for (const auto &sc : singleCands) {
          if (keptSingles >= kMaxSinglePerBeam && !(b.sameBoundary && sc.onFirst))
            continue;
          ++keptSingles;
          const auto &e = byStart[start][sc.edgeIdx];
          BeamState nxt;
          nxt.parentNode = b.parentNode;
          nxt.pendingTid = e.toks[0];
          nxt.hasPending = true;
          nxt.lmSum = b.lmSum + sc.s0;
          nxt.dictSum = b.dictSum + e.logq;
          nxt.wordCount = b.wordCount + 1;
          nxt.tailWordLen = 1;
          nxt.sameBoundary = b.sameBoundary && e.onFirstPath;
          nxt.text = b.text + e.text;
          nxt.norm = b.norm + e.norm;
          nxt.rankScore = nxt.lmSum + opts.dictWeight * nxt.dictSum - opts.wordPenalty * nxt.wordCount;
          beams[e.end].push_back(std::move(nxt));
        }
      }

      // Sort multi-char expansions by estimate and expand the best ones within budget.
      std::sort(multiCands.begin(), multiCands.end(), [](const MultiCand &a, const MultiCand &b) {
        return a.estScore > b.estScore;
      });
      const size_t maxMultiExpand = static_cast<size_t>(beamWidth) * 6;
      size_t expanded = 0;
      for (const auto &mc : multiCands) {
        const auto &b = curBeams[mc.beamIdx];
        const auto &e = byStart[start][mc.edgeIdx];
        const bool keepFirst = b.sameBoundary && e.onFirstPath;
        if (!keepFirst && expanded >= maxMultiExpand)
          continue;
        if (!keepFirst && visitedCount >= stepBudget && !visitedThisSearch(b.parentNode, e.toks[0]))
          continue;

        int32_t curNode = b.parentNode;
        double deltaLm = mc.firstLm;
        bool ok = true;
        for (size_t k = 1; k < e.toks.size(); ++k) {
          curNode = advance(curNode, e.toks[k - 1]);
          if (curNode < 0) {
            ok = false;
            break;
          }
          deltaLm += static_cast<double>(scoreToken(treeHidden(curNode), e.toks[k]));
        }
        if (!ok)
          continue;
        ++expanded;

        BeamState nxt;
        nxt.parentNode = curNode;
        nxt.pendingTid = e.toks.back();
        nxt.hasPending = true;
        nxt.lmSum = b.lmSum + deltaLm;
        nxt.dictSum = b.dictSum + e.logq;
        nxt.wordCount = b.wordCount + 1;
        nxt.tailWordLen = static_cast<int>(e.toks.size());
        nxt.sameBoundary = b.sameBoundary && e.onFirstPath;
        nxt.text = b.text + e.text;
        nxt.norm = b.norm + e.norm;
        nxt.rankScore = nxt.lmSum + opts.dictWeight * nxt.dictSum - opts.wordPenalty * nxt.wordCount;
        beams[e.end].push_back(std::move(nxt));
      }
    }

    if (capacityHit && hadCachedNodes)
      return retryWithoutCache();

    auto &finals = beams[numSyllables];
    if (finals.empty()) {
      lastDecodeNewSteps = newSteps;
      lastDecodeCacheHits = cacheHits;
      return {};
    }

    // Deduplicate final paths by display text, keeping highest rankScore and preserving sameBoundary.
    std::sort(finals.begin(), finals.end(), [](const BeamState &a, const BeamState &b) {
      if (a.rankScore != b.rankScore)
        return a.rankScore > b.rankScore;
      return a.text < b.text;
    });
    std::vector<BeamState> uniqueFinals;
    uniqueFinals.reserve(topK + 4);
    std::unordered_map<std::string, size_t> seenFinal;
    for (auto &f : finals) {
      auto it = seenFinal.find(f.text);
      if (it != seenFinal.end()) {
        if (f.sameBoundary && !uniqueFinals[it->second].sameBoundary) {
          uniqueFinals[it->second].sameBoundary = true;
        }
        continue;
      }
      if (static_cast<int>(uniqueFinals.size()) < topK + 4 || f.sameBoundary) {
        seenFinal[f.text] = uniqueFinals.size();
        uniqueFinals.push_back(std::move(f));
      }
    }

    // Materialize final token for top candidates and apply a capped clause-end
    // incompleteness penalty so dangling prefix fragments (e.g. 已经被分 / 财务和查)
    // are penalized without biasing sentence-final particles over nouns.
    std::vector<DecodedPath> results;
    results.reserve(topK);
    const auto better = [](const DecodedPath &a, const DecodedPath &b) {
      if (a.combined != b.combined)
        return a.combined > b.combined;
      return a.text < b.text;
    };
    const double invM = 1.0 / static_cast<double>(numSyllables);
    constexpr double kClauseEndFloor = -4.5;
    for (size_t i = 0; i < uniqueFinals.size(); ++i) {
      auto &f = uniqueFinals[i];
      // The clause-end adjustment can only reduce the score. Once the heap
      // is full, avoid a transformer step for paths that cannot enter top K.
      // Keep ties for the text tie-breaker, including protected paths.
      const double lm = f.lmSum * invM;
      const double prior = opts.dictWeight * (f.dictSum * invM);
      const double penalty = opts.wordPenalty * (static_cast<double>(f.wordCount) * invM);
      if (static_cast<int>(results.size()) == topK && lm + prior - penalty < results.front().combined)
        continue;
      double endScore = 0.0;
      if (opts.endProbeWeight > 0.0) {
        int32_t finalNode = materialize(f);
        if (finalNode >= 0)
          endScore = scoreClauseEnd(treeHidden(finalNode));
      }
      DecodedPath dp;
      dp.text = std::move(f.text);
      dp.norm = std::move(f.norm);
      dp.lmAvg = lm;
      dp.endScore = endScore;
      dp.dictLogq = f.dictSum;
      dp.wordCount = f.wordCount;
      dp.tailWordLen = f.tailWordLen;
      dp.sameBoundary = f.sameBoundary;
      double incompletePenalty = opts.endProbeWeight > 0.0
                                     ? opts.endProbeWeight * std::min(0.0, endScore - kClauseEndFloor) * invM
                                     : 0.0;
      dp.combined = lm + incompletePenalty + prior - penalty;
      if (static_cast<int>(results.size()) == topK) {
        if (!better(dp, results.front()))
          continue;
        std::pop_heap(results.begin(), results.end(), better);
        results.pop_back();
      }
      results.push_back(std::move(dp));
      std::push_heap(results.begin(), results.end(), better);
    }

    if (capacityHit && hadCachedNodes)
      return retryWithoutCache();

    std::sort_heap(results.begin(), results.end(), better);

    lastDecodeNewSteps = newSteps;
    lastDecodeCacheHits = cacheHits;
    return results;
  }

  // Uncached reference scoring for tests.
  double scoreRaw(const std::string &context, const std::string &candidate) const {
    if (cfg.vocab == 0)
      return -1e9;
    std::vector<int32_t> ctxTokens = tokenize(context);
    std::vector<int32_t> toks = tokenize(candidate);
    if (toks.empty())
      return -1e9;
    int n = std::min(static_cast<int>(toks.size()), cfg.context - 1);
    std::vector<int32_t> prefix = buildPrefix(ctxTokens, n);
    int prefixLen = static_cast<int>(prefix.size());
    Workspace w;
    w.resize(cfg);
    const int rawCap = w.ensureKv(cfg, prefixLen + n);
    std::vector<float> h(cfg.nEmbd);
    for (int pos = 0; pos < prefixLen; ++pos)
      stepAt(prefix[pos], pos, w.kvK, w.kvV, rawCap, h.data(), w);
    double total = static_cast<double>(scoreToken(h.data(), toks[0]));
    for (int j = 1; j < n; ++j) {
      stepAt(toks[j - 1], prefixLen + j - 1, w.kvK, w.kvV, rawCap, h.data(), w);
      total += static_cast<double>(scoreToken(h.data(), toks[j]));
    }
    return total / static_cast<double>(n);
  }
};

// Second-stage semantic reranker (e.g. 8x448 non-self-normalized CharLM).
// Shares committed context KV-cache across keystrokes, fuses all candidates into
// one trie batch so layer weights are read once, and computes exact vocab logSumExp
// only for hidden states needed after divergence.
class Reranker {
  ModelConfig cfg;
  std::unordered_map<uint32_t, int32_t> charToId;
  detail::ReadOnlyFileView weightView;
  std::vector<std::vector<float>> unalignedF32;
  const int8_t *tokW = nullptr;
  const float *tokS = nullptr;
  const float *posW = nullptr;
  const float *lnFW = nullptr, *lnFB = nullptr;
  std::vector<detail::LayerWeights> layers;
  std::unique_ptr<detail::RerankPool> pool;
  mutable std::mutex runMutex;

  // Persistent prefix KV-cache reused while committed context is unchanged.
  std::vector<int32_t> cachedPrefixToks;
  std::vector<float> prefixK, prefixV, prefixHiddens;

  // Lazily grown batched working buffers so idle/typical memory stays small.
  static constexpr int kMaxBatch = 512;
  int batchCap = 0;
  int logitsCap = 0;
  std::vector<float> bx, by, bqkv, battn, bproj, bmlp, bout, bh;
  std::vector<float> candK, candV;
  std::vector<int16_t> xqBuf;
  std::vector<float> xScaleBuf;
  std::vector<float> logitsBatch;
  std::vector<std::vector<float>> scoresPerThread;

  void ensurePrefixBuffers() {
    if (!prefixK.empty())
      return;
    const size_t d = static_cast<size_t>(cfg.nEmbd);
    const size_t pCap = static_cast<size_t>(cfg.contextChars);
    prefixK.resize(static_cast<size_t>(cfg.nLayer) * pCap * d);
    prefixV.resize(static_cast<size_t>(cfg.nLayer) * pCap * d);
    prefixHiddens.resize(pCap * d);
  }

  void ensureBatchCap(int needed) {
    if (needed <= batchCap)
      return;
    int cap = std::max(needed, std::max(32, batchCap * 2));
    if (cap > kMaxBatch + 1)
      cap = kMaxBatch + 1;
    const size_t d = static_cast<size_t>(cfg.nEmbd);
    const size_t c = static_cast<size_t>(cap);
    bx.resize(c * d);
    by.resize(c * d);
    bqkv.resize(c * 3 * d);
    battn.resize(c * d);
    bproj.resize(c * d);
    bmlp.resize(c * 4 * d);
    bout.resize(c * d);
    bh.resize(c * d);
    candK.resize(static_cast<size_t>(cfg.nLayer) * c * d);
    candV.resize(static_cast<size_t>(cfg.nLayer) * c * d);
    xqBuf.resize(c * 4 * d);
    xScaleBuf.resize(c);
    batchCap = cap;
  }

  void ensureLogitsCap(int needed) {
    if (needed <= logitsCap)
      return;
    int cap = std::max(needed, std::max(16, logitsCap * 2));
    if (cap > kMaxBatch + 1)
      cap = kMaxBatch + 1;
    logitsBatch.resize(static_cast<size_t>(cap) * static_cast<size_t>(cfg.vocab));
    logitsCap = cap;
  }

  void linearParallel(float *out, int outStride, const float *in, int inStride, int T,
                      const int8_t *w, const float *scale, const float *bias, int rows, int cols,
                      bool forceScalar = false) {
#if ZHLM_X86_AVX2
    const bool avx2 = !forceScalar && detail::useAvx2() && cols > 0 && cols <= 8192;
    if (avx2) {
      for (int t = 0; t < T; ++t) {
        detail::quantizeRowAvx2(in + static_cast<size_t>(t) * inStride, cols,
                                xqBuf.data() + static_cast<size_t>(t) * cols, xScaleBuf[t]);
      }
    }
#else
    (void)forceScalar;
    constexpr bool avx2 = false;
#endif
    // Dynamic 64-row work-stealing avoids tail stalls on hybrid P/E-core CPUs.
    const int chunk = rows >= 2048 ? 256 : 64;
    std::atomic<int> nextRow{0};
    pool->run([&](int, int) {
      while (true) {
        const int r0 = nextRow.fetch_add(chunk, std::memory_order_relaxed);
        if (r0 >= rows)
          break;
        const int r1 = std::min(rows, r0 + chunk);
#if ZHLM_X86_AVX2
        if (avx2) {
          detail::linearI8BatchSliceAvx2(out, outStride, xqBuf.data(), xScaleBuf.data(), T, w,
                                         scale, bias, r0, r1, cols);
          continue;
        }
#endif
        for (int t = 0; t < T; ++t) {
          const float *xt = in + static_cast<size_t>(t) * inStride;
          float *ot = out + static_cast<size_t>(t) * outStride;
          for (int r = r0; r < r1; ++r) {
            float v = detail::dotF32I8(xt, w + static_cast<size_t>(r) * cols, cols) * scale[r];
            if (bias)
              v += bias[r];
            ot[r] = v;
          }
        }
      }
    });
  }

  std::vector<int32_t> tokenize(const std::string &utf8) const {
    std::vector<uint32_t> cps;
    if (!detail::decodeUtf8(utf8, cps))
      return {};
    std::vector<int32_t> ids;
    ids.reserve(cps.size());
    for (uint32_t cp : cps) {
      auto it = charToId.find(cp);
      ids.push_back(it == charToId.end() ? 1 : it->second);
    }
    return ids;
  }

  void ensurePrefix(const std::vector<int32_t> &prefix, bool forceScalar = false) {
    ensurePrefixBuffers();
    if (forceScalar)
      cachedPrefixToks.clear();
    size_t common = 0;
    const size_t minLen = std::min(prefix.size(), cachedPrefixToks.size());
    while (common < minLen && prefix[common] == cachedPrefixToks[common])
      ++common;
    if (common == prefix.size())
      return;

    const int d = cfg.nEmbd;
    const int hCount = cfg.nHead;
    const int hd = d / hCount;
    const float invSqrtHd = 1.0f / std::sqrt(static_cast<float>(hd));
    const int startPos = static_cast<int>(common);
    const int T = static_cast<int>(prefix.size()) - startPos;
    ensureBatchCap(T);

    for (int t = 0; t < T; ++t) {
      const int pos = startPos + t;
      const int32_t tid = prefix[pos];
      const int8_t *tw = tokW + static_cast<size_t>(tid) * d;
      const float ts = tokS[tid];
      const float *pw = posW + static_cast<size_t>(pos) * d;
      float *dst = bx.data() + static_cast<size_t>(t) * d;
      for (int i = 0; i < d; ++i)
        dst[i] = static_cast<float>(tw[i]) * ts + pw[i];
    }

    for (int l = 0; l < cfg.nLayer; ++l) {
      const auto &lw = layers[l];
      for (int t = 0; t < T; ++t)
        detail::layerNorm(by.data() + static_cast<size_t>(t) * d,
                          bx.data() + static_cast<size_t>(t) * d, lw.ln1W, lw.ln1B, d);
      linearParallel(bqkv.data(), 3 * d, by.data(), d, T, lw.qkvW, lw.qkvS, lw.qkvB, 3 * d, d,
                     forceScalar);

      const size_t pBase = static_cast<size_t>(l) * cfg.contextChars * d;
      for (int t = 0; t < T; ++t) {
        const int pos = startPos + t;
        const float *k = bqkv.data() + static_cast<size_t>(t) * 3 * d + d;
        std::memcpy(prefixK.data() + pBase + static_cast<size_t>(pos) * d, k, sizeof(float) * d);
        std::memcpy(prefixV.data() + pBase + static_cast<size_t>(pos) * d, k + d,
                    sizeof(float) * d);
      }

      pool->run([&](int tid, int nt) {
        auto &sc = scoresPerThread[tid];
        for (int t = tid; t < T; t += nt) {
          const int pos = startPos + t;
          const float *q = bqkv.data() + static_cast<size_t>(t) * 3 * d;
          float *ao = battn.data() + static_cast<size_t>(t) * d;
          std::memset(ao, 0, sizeof(float) * d);
          for (int h = 0; h < hCount; ++h) {
            const float *qh = q + h * hd;
            float maxS = -1e30f;
            for (int u = 0; u <= pos; ++u) {
              float s = detail::dotF32(qh, prefixK.data() + pBase + static_cast<size_t>(u) * d + h * hd, hd) *
                        invSqrtHd;
              sc[u] = s;
              if (s > maxS)
                maxS = s;
            }
            detail::softmaxInplace(sc.data(), pos + 1, maxS);
            float *ah = ao + h * hd;
            for (int u = 0; u <= pos; ++u)
              detail::addScaled(ah, prefixV.data() + pBase + static_cast<size_t>(u) * d + h * hd,
                                sc[u], hd);
          }
        }
      });

      linearParallel(bproj.data(), d, battn.data(), d, T, lw.projW, lw.projS, lw.projB, d, d,
                     forceScalar);
      for (int i = 0; i < T * d; ++i)
        bx[i] += bproj[i];
      for (int t = 0; t < T; ++t)
        detail::layerNorm(by.data() + static_cast<size_t>(t) * d,
                          bx.data() + static_cast<size_t>(t) * d, lw.ln2W, lw.ln2B, d);
      linearParallel(bmlp.data(), 4 * d, by.data(), d, T, lw.fcW, lw.fcS, lw.fcB, 4 * d, d,
                     forceScalar);
      for (int t = 0; t < T; ++t)
        detail::geluInplace(bmlp.data() + static_cast<size_t>(t) * 4 * d, 4 * d, cfg.geluTanh);
      linearParallel(bout.data(), d, bmlp.data(), 4 * d, T, lw.outW, lw.outS, lw.outB, d, 4 * d,
                     forceScalar);
      for (int i = 0; i < T * d; ++i)
        bx[i] += bout[i];
    }

    for (int t = 0; t < T; ++t)
      detail::layerNorm(prefixHiddens.data() + static_cast<size_t>(startPos + t) * d,
                        bx.data() + static_cast<size_t>(t) * d, lnFW, lnFB, d);
    cachedPrefixToks = forceScalar ? std::vector<int32_t>{} : prefix;
  }

public:
  Reranker() = default;
  Reranker(const Reranker &) = delete;
  Reranker &operator=(const Reranker &) = delete;
  const ModelConfig &config() const { return cfg; }
  int threadCount() const { return pool ? pool->size() : 0; }

  bool load(const fs::path &path, int threads = detail::RerankPool::defaultThreadCount()) {
    detail::ReadOnlyFileView view;
    if (!view.map(path))
      return false;

    uint64_t headerLen = 0;
    std::memcpy(&headerLen, view.data, 8);
    if (headerLen < 2 || headerLen > 4ULL * 1024 * 1024 || 8 + headerLen > view.size)
      return false;

    detail::Json root;
    detail::JsonParser parser(reinterpret_cast<const char *>(view.data + 8),
                              static_cast<size_t>(headerLen));
    if (!parser.parse(root) || root.kind != detail::Json::Object)
      return false;

    auto metaIt = root.obj.find("__metadata__");
    if (metaIt == root.obj.end() || metaIt->second.kind != detail::Json::Object)
      return false;
    const auto &meta = metaIt->second.obj;
    auto getMetaStr = [&](const char *key, std::string &out) -> bool {
      auto it = meta.find(key);
      if (it == meta.end() || it->second.kind != detail::Json::String)
        return false;
      out = it->second.str;
      return true;
    };
    std::string fmt, ver, prec, tied, cfgStr, vocabStr;
    if (!getMetaStr("format", fmt) || fmt != "chinese-ime-lm" ||
        !getMetaStr("version", ver) || ver != "1" ||
        !getMetaStr("precision", prec) || prec != "int8" ||
        !getMetaStr("tied_embeddings", tied) || tied != "true" ||
        !getMetaStr("config", cfgStr) || !getMetaStr("vocab", vocabStr))
      return false;

    detail::Json cfgJson;
    if (!detail::JsonParser(cfgStr.data(), cfgStr.size()).parse(cfgJson) ||
        cfgJson.kind != detail::Json::Object)
      return false;
    auto getInt = [&](const char *key, int &out) -> bool {
      auto it = cfgJson.obj.find(key);
      if (it == cfgJson.obj.end() || it->second.kind != detail::Json::Number)
        return false;
      out = static_cast<int>(it->second.number);
      return true;
    };
    ModelConfig mc;
    if (!getInt("vocab", mc.vocab) || !getInt("n_layer", mc.nLayer) ||
        !getInt("n_head", mc.nHead) || !getInt("n_embd", mc.nEmbd) ||
        !getInt("context", mc.context))
      return false;
    mc.contextChars = mc.context;
    if (auto it = cfgJson.obj.find("context_chars"); it != cfgJson.obj.end()) {
      if (it->second.kind != detail::Json::Number)
        return false;
      mc.contextChars = static_cast<int>(it->second.number);
    }
    if (auto it = cfgJson.obj.find("gelu_tanh"); it != cfgJson.obj.end()) {
      if (it->second.kind != detail::Json::Bool)
        return false;
      mc.geluTanh = it->second.boolean;
    }
    if (auto it = cfgJson.obj.find("self_normalized"); it != cfgJson.obj.end()) {
      if (it->second.kind != detail::Json::Bool)
        return false;
      mc.selfNormalized = it->second.boolean;
    }
    if (mc.vocab <= 3 || mc.vocab > 65536 || mc.nLayer <= 0 || mc.nLayer > 24 ||
        mc.nHead <= 0 || mc.nEmbd <= 0 || mc.nEmbd > 2048 || (mc.nEmbd % mc.nHead) != 0 ||
        mc.context <= 8 || mc.context > 512 || mc.contextChars <= 0 ||
        mc.contextChars > mc.context)
      return false;

    detail::Json vocabJson;
    if (!detail::JsonParser(vocabStr.data(), vocabStr.size()).parse(vocabJson) ||
        vocabJson.kind != detail::Json::Array ||
        static_cast<int>(vocabJson.arr.size()) != mc.vocab)
      return false;
    std::unordered_map<uint32_t, int32_t> cmap;
    cmap.reserve(mc.vocab);
    for (int32_t i = 0; i < mc.vocab; ++i) {
      if (vocabJson.arr[i].kind != detail::Json::String)
        return false;
      std::vector<uint32_t> cps;
      if (detail::decodeUtf8(vocabJson.arr[i].str, cps) && cps.size() == 1)
        cmap[cps[0]] = i;
    }

    const uint8_t *base = view.data + 8 + headerLen;
    const size_t dataBytes = view.size - 8 - headerLen;
    std::vector<std::vector<float>> copiedF32;
    auto getTensor = [&](const std::string &name, const char *dtype,
                         size_t expectedElems) -> const void * {
      auto it = root.obj.find(name);
      if (it == root.obj.end() || it->second.kind != detail::Json::Object)
        return nullptr;
      const auto &obj = it->second.obj;
      auto dt = obj.find("dtype");
      auto off = obj.find("data_offsets");
      if (dt == obj.end() || dt->second.kind != detail::Json::String || dt->second.str != dtype ||
          off == obj.end() || off->second.kind != detail::Json::Array ||
          off->second.arr.size() != 2 || off->second.arr[0].kind != detail::Json::Number ||
          off->second.arr[1].kind != detail::Json::Number)
        return nullptr;
      const size_t s0 = static_cast<size_t>(off->second.arr[0].number);
      const size_t s1 = static_cast<size_t>(off->second.arr[1].number);
      const size_t elemBytes = (std::strcmp(dtype, "F32") == 0) ? 4 : 1;
      if (s1 < s0 || s1 > dataBytes || s1 - s0 != expectedElems * elemBytes)
        return nullptr;
      const uint8_t *ptr = base + s0;
      if (elemBytes == 4 && (reinterpret_cast<uintptr_t>(ptr) & 3) != 0) {
        std::vector<float> tmp(expectedElems);
        std::memcpy(tmp.data(), ptr, expectedElems * 4);
        copiedF32.push_back(std::move(tmp));
        return copiedF32.back().data();
      }
      return ptr;
    };
    auto getF32 = [&](const std::string &name, size_t n) {
      return static_cast<const float *>(getTensor(name, "F32", n));
    };
    auto getI8 = [&](const std::string &name, size_t n) {
      return static_cast<const int8_t *>(getTensor(name, "I8", n));
    };

    const int d = mc.nEmbd;
    const int8_t *tw = getI8("tok.weight", static_cast<size_t>(mc.vocab) * d);
    const float *ts = getF32("tok.weight.scale", mc.vocab);
    const float *pw = getF32("pos.weight", static_cast<size_t>(mc.context) * d);
    const float *lfw = getF32("ln_f.weight", d);
    const float *lfb = getF32("ln_f.bias", d);
    if (!tw || !ts || !pw || !lfw || !lfb)
      return false;

    std::vector<detail::LayerWeights> lws(mc.nLayer);
    for (int l = 0; l < mc.nLayer; ++l) {
      const std::string p = "blocks." + std::to_string(l) + ".";
      auto &lw = lws[l];
      lw.ln1W = getF32(p + "ln1.weight", d);
      lw.ln1B = getF32(p + "ln1.bias", d);
      lw.qkvW = getI8(p + "qkv.weight", static_cast<size_t>(3 * d) * d);
      lw.qkvS = getF32(p + "qkv.weight.scale", 3 * d);
      lw.qkvB = getF32(p + "qkv.bias", 3 * d);
      lw.projW = getI8(p + "proj.weight", static_cast<size_t>(d) * d);
      lw.projS = getF32(p + "proj.weight.scale", d);
      lw.projB = getF32(p + "proj.bias", d);
      lw.ln2W = getF32(p + "ln2.weight", d);
      lw.ln2B = getF32(p + "ln2.bias", d);
      lw.fcW = getI8(p + "fc.weight", static_cast<size_t>(4 * d) * d);
      lw.fcS = getF32(p + "fc.weight.scale", 4 * d);
      lw.fcB = getF32(p + "fc.bias", 4 * d);
      lw.outW = getI8(p + "out.weight", static_cast<size_t>(d) * (4 * d));
      lw.outS = getF32(p + "out.weight.scale", d);
      lw.outB = getF32(p + "out.bias", d);
      if (!lw.ln1W || !lw.ln1B || !lw.qkvW || !lw.qkvS || !lw.qkvB ||
          !lw.projW || !lw.projS || !lw.projB || !lw.ln2W || !lw.ln2B ||
          !lw.fcW || !lw.fcS || !lw.fcB || !lw.outW || !lw.outS || !lw.outB)
        return false;
    }

    cfg = mc;
    charToId = std::move(cmap);
    weightView = std::move(view);
    unalignedF32 = std::move(copiedF32);
    tokW = tw;
    tokS = ts;
    posW = pw;
    lnFW = lfw;
    lnFB = lfb;
    layers = std::move(lws);
    cachedPrefixToks.clear();
    prefixK.clear();
    prefixV.clear();
    prefixHiddens.clear();
    batchCap = 0;
    logitsCap = 0;
    pool = std::make_unique<detail::RerankPool>(threads);
    scoresPerThread.assign(static_cast<size_t>(pool->size()), std::vector<float>(cfg.context));
    return true;
  }

  // Internal lock-held scoring implementation. Assumes `runMutex` is held.
  std::vector<double> scoreBatchLocked(const std::string &context,
                                       const std::vector<std::string> &candidates,
                                       bool relative, bool forceScalar) {
    if (candidates.empty() || !tokW || !pool)
      return {};

    std::vector<std::vector<int32_t>> candToks(candidates.size());
    int maxCandLen = 0;
    bool allEqualLen = true;
    for (size_t i = 0; i < candidates.size(); ++i) {
      candToks[i] = tokenize(candidates[i]);
      if (static_cast<int>(candToks[i].size()) > maxCandLen)
        maxCandLen = static_cast<int>(candToks[i].size());
      if (i > 0 && candToks[i].size() != candToks[0].size())
        allEqualLen = false;
    }
    if (maxCandLen == 0)
      return std::vector<double>(candidates.size(), 0.0);

    const auto ctxToks = tokenize(context);
    // Keep a stable >=22-token headroom so incremental typing does not shift the
    // prefix slice on every keystroke and evict the cached prefix KV state.
    const int reserveLen = std::max(maxCandLen, 22);
    int limit = std::min(cfg.contextChars - 1, cfg.context - 2 - reserveLen);
    if (limit < 0)
      limit = 0;
    const size_t keep = std::min(ctxToks.size(), static_cast<size_t>(limit));
    std::vector<int32_t> prefix;
    prefix.reserve(1 + keep);
    prefix.push_back(2); // <bos>
    prefix.insert(prefix.end(), ctxToks.end() - keep, ctxToks.end());

    const int prefixLen = static_cast<int>(prefix.size());
    const int d = cfg.nEmbd;
    const int hCount = cfg.nHead;
    const int hd = d / hCount;
    const float invSqrtHd = 1.0f / std::sqrt(static_cast<float>(hd));

    // Skipping the common prefix and first-divergence partition term is only a
    // valid cancellation identity when every candidate has the same token length
    // (otherwise a prefix candidate has no token at `commonCand` to cancel).
    const bool useRelative = relative && candidates.size() > 1 && allEqualLen;
    size_t commonCand = 0;
    if (useRelative) {
      commonCand = candToks[0].size();
      for (size_t i = 1; i < candToks.size(); ++i) {
        size_t j = 0;
        const size_t lim = std::min(commonCand, candToks[i].size());
        while (j < lim && candToks[i][j] == candToks[0][j])
          ++j;
        commonCand = j;
      }
    }

    struct Node {
      int32_t tid;
      int pos;
      int parent;
    };
    std::vector<Node> nodes;
    std::vector<std::map<int32_t, int>> children;
    std::map<int32_t, int> rootChildren;
    const size_t reserveHint = std::min<size_t>(
        static_cast<size_t>(kMaxBatch),
        candidates.size() * static_cast<size_t>(std::max(1, maxCandLen)));
    nodes.reserve(reserveHint);
    children.reserve(reserveHint);

    auto getOrAdd = [&](int parent, int32_t tid, int pos) -> int {
      auto &lookupMap = (parent < 0) ? rootChildren : children[parent];
      auto it = lookupMap.find(tid);
      if (it != lookupMap.end())
        return it->second;
      const int idx = static_cast<int>(nodes.size());
      nodes.push_back({tid, pos, parent});
      children.emplace_back();
      // Re-index after emplace_back() because vector growth invalidates references.
      auto &insertMap = (parent < 0) ? rootChildren : children[parent];
      insertMap[tid] = idx;
      return idx;
    };

    struct ScoreItem {
      size_t candIdx;
      int hiddenNode;
      int32_t targetTid;
      bool needLse;
    };
    bool commonHasUnk = false;
    if (useRelative && !cfg.selfNormalized) {
      for (const auto &toks : candToks) {
        if (commonCand < toks.size() && toks[commonCand] == 1) {
          commonHasUnk = true;
          break;
        }
      }
    }
    std::vector<ScoreItem> scoreItems;
    for (size_t i = 0; i < candToks.size(); ++i) {
      const auto &toks = candToks[i];
      int curNode = -1;
      for (size_t j = 0; j < toks.size(); ++j) {
        if (prefixLen + static_cast<int>(j) >= cfg.context)
          break;
        if (j >= commonCand) {
          // <unk> (tid == 1) uses a fixed log-prob penalty (-12.0), never a raw logit;
          // normalize the first-divergence token whenever any candidate has <unk> there.
          const bool isUnk = (toks[j] == 1);
          const bool skipSharedLse = useRelative && j == commonCand && !commonHasUnk;
          const bool needLse = !isUnk && !cfg.selfNormalized && !skipSharedLse;
          scoreItems.push_back({i, curNode, toks[j], needLse});
        }
        if (j + 1 < toks.size() && prefixLen + static_cast<int>(j) < cfg.context)
          curNode = getOrAdd(curNode, toks[j], prefixLen + static_cast<int>(j));
      }
    }

    const int T = static_cast<int>(nodes.size());
    if (T > kMaxBatch) {
      // Oversized batch fallback: score individually while holding runMutex.
      std::vector<double> out(candidates.size(), 0.0);
      for (size_t i = 0; i < candidates.size(); ++i) {
        auto s = scoreBatchLocked(context, {candidates[i]}, false, forceScalar);
        out[i] = s.empty() ? -1e9 : s[0];
      }
      return out;
    }

    pool->beginBurst();
    ensurePrefix(prefix, forceScalar);

    if (T > 0) {
      ensureBatchCap(T);
      std::vector<std::vector<int>> chains(T);
      for (int idx = 0; idx < T; ++idx) {
        for (int cur = idx; cur >= 0; cur = nodes[cur].parent)
          chains[idx].push_back(cur);
        std::reverse(chains[idx].begin(), chains[idx].end());
        const int32_t tid = nodes[idx].tid;
        const int pos = nodes[idx].pos;
        const int8_t *tw = tokW + static_cast<size_t>(tid) * d;
        const float ts = tokS[tid];
        const float *pw = posW + static_cast<size_t>(pos) * d;
        float *dst = bx.data() + static_cast<size_t>(idx) * d;
        for (int i = 0; i < d; ++i)
          dst[i] = static_cast<float>(tw[i]) * ts + pw[i];
      }

      for (int l = 0; l < cfg.nLayer; ++l) {
        const auto &lw = layers[l];
        for (int t = 0; t < T; ++t)
          detail::layerNorm(by.data() + static_cast<size_t>(t) * d,
                            bx.data() + static_cast<size_t>(t) * d, lw.ln1W, lw.ln1B, d);
        linearParallel(bqkv.data(), 3 * d, by.data(), d, T, lw.qkvW, lw.qkvS, lw.qkvB, 3 * d, d,
                       forceScalar);

        const size_t cBase = static_cast<size_t>(l) * static_cast<size_t>(batchCap) * d;
        const size_t pBase = static_cast<size_t>(l) * cfg.contextChars * d;
        for (int t = 0; t < T; ++t) {
          const float *k = bqkv.data() + static_cast<size_t>(t) * 3 * d + d;
          std::memcpy(candK.data() + cBase + static_cast<size_t>(t) * d, k, sizeof(float) * d);
          std::memcpy(candV.data() + cBase + static_cast<size_t>(t) * d, k + d, sizeof(float) * d);
        }

        pool->run([&](int tid, int nt) {
          auto &sc = scoresPerThread[tid];
          for (int t = tid; t < T; t += nt) {
            const float *q = bqkv.data() + static_cast<size_t>(t) * 3 * d;
            float *ao = battn.data() + static_cast<size_t>(t) * d;
            std::memset(ao, 0, sizeof(float) * d);
            const auto &ch = chains[t];
            const int nChain = static_cast<int>(ch.size());
            for (int h = 0; h < hCount; ++h) {
              const float *qh = q + h * hd;
              float maxS = -1e30f;
              for (int u = 0; u < prefixLen; ++u) {
                float s = detail::dotF32(qh, prefixK.data() + pBase + static_cast<size_t>(u) * d + h * hd, hd) *
                          invSqrtHd;
                sc[u] = s;
                if (s > maxS)
                  maxS = s;
              }
              for (int a = 0; a < nChain; ++a) {
                float s = detail::dotF32(qh, candK.data() + cBase + static_cast<size_t>(ch[a]) * d + h * hd, hd) *
                          invSqrtHd;
                sc[prefixLen + a] = s;
                if (s > maxS)
                  maxS = s;
              }
              detail::softmaxInplace(sc.data(), prefixLen + nChain, maxS);
              float *ah = ao + h * hd;
              for (int u = 0; u < prefixLen; ++u)
                detail::addScaled(ah, prefixV.data() + pBase + static_cast<size_t>(u) * d + h * hd,
                                  sc[u], hd);
              for (int a = 0; a < nChain; ++a)
                detail::addScaled(ah, candV.data() + cBase + static_cast<size_t>(ch[a]) * d + h * hd,
                                  sc[prefixLen + a], hd);
            }
          }
        });

        linearParallel(bproj.data(), d, battn.data(), d, T, lw.projW, lw.projS, lw.projB, d, d,
                       forceScalar);
        for (int i = 0; i < T * d; ++i)
          bx[i] += bproj[i];
        for (int t = 0; t < T; ++t)
          detail::layerNorm(by.data() + static_cast<size_t>(t) * d,
                            bx.data() + static_cast<size_t>(t) * d, lw.ln2W, lw.ln2B, d);
        linearParallel(bmlp.data(), 4 * d, by.data(), d, T, lw.fcW, lw.fcS, lw.fcB, 4 * d, d,
                       forceScalar);
        for (int t = 0; t < T; ++t)
          detail::geluInplace(bmlp.data() + static_cast<size_t>(t) * 4 * d, 4 * d, cfg.geluTanh);
        linearParallel(bout.data(), d, bmlp.data(), 4 * d, T, lw.outW, lw.outS, lw.outB, d, 4 * d,
                       forceScalar);
        for (int i = 0; i < T * d; ++i)
          bx[i] += bout[i];
      }

      for (int t = 0; t < T; ++t)
        detail::layerNorm(bh.data() + static_cast<size_t>(t) * d,
                          bx.data() + static_cast<size_t>(t) * d, lnFW, lnFB, d);
    }

    std::vector<int> lseNodes;
    std::unordered_map<int, int> nodeToLseIdx;
    for (const auto &it : scoreItems) {
      if (it.needLse && !nodeToLseIdx.count(it.hiddenNode)) {
        nodeToLseIdx[it.hiddenNode] = static_cast<int>(lseNodes.size());
        lseNodes.push_back(it.hiddenNode);
      }
    }

    std::vector<float> lseVals(lseNodes.size(), 0.0f);
    if (!lseNodes.empty()) {
      const int L = static_cast<int>(lseNodes.size());
      ensureBatchCap(L);
      ensureLogitsCap(L);
      for (int i = 0; i < L; ++i) {
        const float *hPtr = (lseNodes[i] < 0)
                                ? (prefixHiddens.data() + static_cast<size_t>(prefixLen - 1) * d)
                                : (bh.data() + static_cast<size_t>(lseNodes[i]) * d);
        std::memcpy(by.data() + static_cast<size_t>(i) * d, hPtr, sizeof(float) * d);
      }
      linearParallel(logitsBatch.data(), cfg.vocab, by.data(), d, L, tokW, tokS, nullptr,
                     cfg.vocab, d, forceScalar);
      pool->run([&](int tid, int nt) {
        for (int i = tid; i < L; i += nt) {
          const float *lg = logitsBatch.data() + static_cast<size_t>(i) * cfg.vocab;
          lseVals[i] = detail::logSumExp(lg, cfg.vocab, forceScalar);
        }
      });
    }

    pool->endBurst();

    std::vector<double> out(candidates.size(), 0.0);
    for (const auto &it : scoreItems) {
      const float *hPtr = (it.hiddenNode < 0)
                              ? (prefixHiddens.data() + static_cast<size_t>(prefixLen - 1) * d)
                              : (bh.data() + static_cast<size_t>(it.hiddenNode) * d);
      float lp = (it.targetTid == 1)
                     ? -12.0f
                     : (detail::dotF32I8(hPtr, tokW + static_cast<size_t>(it.targetTid) * d, d) *
                        tokS[it.targetTid]);
      if (it.needLse)
        lp -= lseVals[nodeToLseIdx[it.hiddenNode]];
      out[it.candIdx] += static_cast<double>(lp);
    }
    return out;
  }

  // Scores a batch of candidates sharing `context`. Returns total sentence log-prob.
  // When `relative` is true and all candidates have equal length, skips the common
  // prefix and shared first-divergence partition term (exact mathematical identity
  // for score[i] - score[j]). Unequal-length batches automatically compute full
  // exact log-probs so prefix pairs remain comparable.
  std::vector<double> scoreBatch(const std::string &context,
                                 const std::vector<std::string> &candidates,
                                 bool relative = true, bool forceScalar = false) {
    std::lock_guard<std::mutex> lock(runMutex);
    return scoreBatchLocked(context, candidates, relative, forceScalar);
  }
};

namespace detail {

struct FileStamp {
  fs::path path;
  uintmax_t size = 0;
  fs::file_time_type mtime{};
  bool valid = false;
  bool operator==(const FileStamp &other) const {
    return valid && other.valid && path == other.path && size == other.size && mtime == other.mtime;
  }
};

inline FileStamp stampFile(const fs::path &path) {
  std::error_code ec;
  auto size = fs::file_size(path, ec);
  if (ec)
    return {};
  auto mtime = fs::last_write_time(path, ec);
  if (ec)
    return {};
  return {path, size, mtime, true};
}

// Read-only memory-mapped index for data/finput_zh_prediction.tsv so Lua never
// allocates ~30,000 permanent header/bucket tables in its GC heap.
class PinyinIndex {
public:
  struct Entry { std::string_view syllables, text; };

private:
  const char *data = nullptr;
  size_t size = 0;
  size_t bodyOffset = 0;
  bool attempted = false;
  struct Slice { size_t offset = 0, len = 0; };
  std::unordered_map<std::string, Slice> buckets;
  std::unordered_map<std::string, std::unordered_map<std::string_view, std::vector<Entry>>> parsed;
  std::vector<std::string> parsedOrder;

  void unmap() {
    parsed.clear();
    parsedOrder.clear();
    buckets.clear();
    if (data) {
      unmapResource(data, size);
      data = nullptr;
    }
    size = 0;
    bodyOffset = 0;
    attempted = false;
  }

  bool ensureLoaded() {
    if (attempted)
      return data != nullptr;
    attempted = true;
#ifdef _WIN32
    if (!mapResource(fs::path(L"data") / "finput_zh_prediction.tsv", 1, INT32_MAX, data, size))
#else
    const char *dir = std::getenv("FINPUT_DATA");
    if (!dir || !mapResource(fs::path(dir) / "finput_zh_prediction.tsv", 1, INT32_MAX, data, size))
#endif
      return false;

    size_t pos = 0, offset = 0;
    while (pos < size) {
      const char *nl = static_cast<const char *>(std::memchr(data + pos, '\n', size - pos));
      size_t lineEnd = nl ? static_cast<size_t>(nl - data) : size;
      size_t nextPos = nl ? lineEnd + 1 : size;
      size_t lineLen = lineEnd - pos;
      if (lineLen > 0 && data[pos + lineLen - 1] == '\r')
        --lineLen;
      const char *tab = static_cast<const char *>(std::memchr(data + pos, '\t', lineLen));
      if (!tab) {
        bodyOffset = nextPos;
        break;
      }
      size_t keyLen = static_cast<size_t>(tab - (data + pos));
      bool validKey = keyLen > 0;
      for (size_t i = 0; i < keyLen && validKey; ++i)
        validKey = data[pos + i] >= 'a' && data[pos + i] <= 'z';
      size_t valLen = lineLen - keyLen - 1;
      bool validVal = valLen > 0;
      size_t bSize = 0;
      for (size_t i = 0; i < valLen && validVal; ++i) {
        char ch = tab[1 + i];
        if (ch < '0' || ch > '9') { validVal = false; break; }
        bSize = bSize * 10 + static_cast<size_t>(ch - '0');
      }
      if (!validKey || !validVal) {
        bodyOffset = nextPos;
        break;
      }
      buckets.emplace(std::string(data + pos, keyLen), Slice{offset, bSize});
      offset += bSize;
      pos = nextPos;
    }
    if (bodyOffset == 0 || bodyOffset > size) {
      unmap();
      attempted = true;
      return false;
    }
    return true;
  }

  const std::unordered_map<std::string_view, std::vector<Entry>> *ensureBucket(std::string_view p4) {
    if (!ensureLoaded())
      return nullptr;
    std::string key(p4);
    auto pit = parsed.find(key);
    if (pit != parsed.end())
      return &pit->second;
    auto bit = buckets.find(key);
    if (bit == buckets.end())
      return nullptr;
    const size_t start = bodyOffset + bit->second.offset;
    const size_t end = std::min(size, start + bit->second.len);
    if (parsedOrder.size() >= 128) {
      parsed.erase(parsedOrder.front());
      parsedOrder.erase(parsedOrder.begin());
    }
    auto &map = parsed[key];
    parsedOrder.push_back(key);
    size_t pos = start;
    while (pos < end) {
      const char *nl = static_cast<const char *>(std::memchr(data + pos, '\n', end - pos));
      size_t lineEnd = nl ? static_cast<size_t>(nl - data) : end;
      size_t nextPos = nl ? lineEnd + 1 : end;
      const char *t1 = static_cast<const char *>(std::memchr(data + pos, '\t', lineEnd - pos));
      if (t1) {
        size_t after1 = static_cast<size_t>(t1 - data) + 1;
        const char *t2 = static_cast<const char *>(std::memchr(data + after1, '\t', lineEnd - after1));
        if (t2) {
          size_t after2 = static_cast<size_t>(t2 - data) + 1;
          std::string_view flat(data + pos, static_cast<size_t>(t1 - (data + pos)));
          std::string_view syl(data + after1, static_cast<size_t>(t2 - (data + after1)));
          std::string_view txt(data + after2, lineEnd - after2);
          map[flat].push_back(Entry{syl, txt});
        }
      }
      pos = nextPos;
    }
    return &map;
  }

public:
  ~PinyinIndex() { unmap(); }
  void reset() { unmap(); }

  bool hasPrefix(std::string_view p4) {
    if (!ensureLoaded())
      return false;
    return buckets.find(std::string(p4)) != buckets.end();
  }

  void findExact(std::string_view flat, std::string_view syllables, bool matchSyllables,
                 int limit, std::vector<Entry> &out) {
    out.clear();
    if (flat.size() < 4 || limit <= 0)
      return;
    const auto *map = ensureBucket(flat.substr(0, 4));
    if (!map)
      return;
    auto it = map->find(flat);
    if (it == map->end())
      return;
    for (const auto &e : it->second) {
      if (!matchSyllables || e.syllables == syllables) {
        out.push_back(e);
        if (static_cast<int>(out.size()) >= limit)
          break;
      }
    }
  }

  struct CompletionEntry {
    std::string_view text;
    double weight = 0.0;
    int extraLetters = 0;
    bool hasCategory = false;
  };

  void findCompletions(std::string_view input, std::string_view text, int headChars,
                       std::vector<CompletionEntry> &out) {
    out.clear();
    if (headChars < 2 || input.empty() || text.empty() || !ensureLoaded())
      return;
    std::string flat;
    flat.reserve(input.size());
    for (char ch : input)
      if (ch != '\'') flat.push_back(ch);
    if (flat.empty())
      return;
    std::string key = "next";
    key.append(flat.data(), std::min<size_t>(4, flat.size()));
    auto bit = buckets.find(key);
    if (bit == buckets.end())
      return;
    const size_t start = bodyOffset + bit->second.offset;
    const size_t end = std::min(size, start + bit->second.len);
    size_t pos = start;
    while (pos < end) {
      const char *nl = static_cast<const char *>(std::memchr(data + pos, '\n', end - pos));
      const size_t lineEnd = nl ? static_cast<size_t>(nl - data) : end;
      const size_t nextPos = nl ? lineEnd + 1 : end;
      const size_t lineLen = lineEnd - pos;
      const char *t1 = static_cast<const char *>(std::memchr(data + pos, '\t', lineLen));
      if (t1) {
        const std::string_view full(data + pos, static_cast<size_t>(t1 - (data + pos)));
        if (full.size() >= flat.size() && full.compare(0, flat.size(), flat) == 0) {
          const size_t a1 = static_cast<size_t>(t1 - data) + 1;
          const char *t2 = static_cast<const char *>(std::memchr(data + a1, '\t', lineEnd - a1));
          const char *t3 = t2 ? static_cast<const char *>(std::memchr(t2 + 1, '\t', lineEnd - static_cast<size_t>(t2 + 1 - data))) : nullptr;
          const char *t4 = t3 ? static_cast<const char *>(std::memchr(t3 + 1, '\t', lineEnd - static_cast<size_t>(t3 + 1 - data))) : nullptr;
          if (t2 && t3 && t4) {
            const std::string_view cand(t4 + 1, lineEnd - static_cast<size_t>(t4 + 1 - data));
            if (cand.size() > text.size() && cand.compare(0, text.size(), text) == 0) {
              const std::string_view code(data + a1, static_cast<size_t>(t2 - (data + a1)));
              int sylSeen = 0;
              size_t inPos = 0;
              bool match = true;
              for (size_t cPos = 0; cPos < code.size(); ++cPos) {
                if (code[cPos] == ' ') {
                  ++sylSeen;
                  if (sylSeen == headChars)
                    break;
                  if (inPos < input.size() && input[inPos] == '\'')
                    ++inPos;
                } else {
                  if (inPos >= input.size() || input[inPos] != code[cPos]) {
                    match = false;
                    break;
                  }
                  ++inPos;
                }
              }
              if (match && sylSeen == headChars && inPos == input.size()) {
                const std::string_view weightStr(t2 + 1, static_cast<size_t>(t3 - (t2 + 1)));
                char wbuf[64]{};
                const size_t wlen = std::min(weightStr.size(), sizeof(wbuf) - 1);
                std::memcpy(wbuf, weightStr.data(), wlen);
                char *wend = nullptr;
                const double w = std::strtod(wbuf, &wend);
                const bool hasCat = (t4 - (t3 + 1)) == 1 && t3[1] == '1';
                out.push_back(CompletionEntry{cand, w, static_cast<int>(full.size() - flat.size()), hasCat});
              }
            }
          }
        }
      }
      pos = nextPos;
    }
  }

};

struct Manager {
  std::mutex mutex;
  std::thread loader;
  std::shared_ptr<Model> model;
  std::shared_ptr<Reranker> reranker;
  PinyinIndex pinyinIndex;
  FileStamp loadedStamp;
  FileStamp rerankerStamp;
  std::atomic<bool> ready{false};
  std::atomic<bool> rerankerReady{false};
  ~Manager() {
    if (loader.joinable())
      loader.join();
  }
};

inline Manager &manager() {
  static Manager m;
  return m;
}

#ifdef _WIN32
// Bind to the Lua runtime that owns Rime's state, not the embedded theme VM.
struct LuaApi {
  using CFunc = int (*)(lua_State *);
  int (*gettop)(lua_State *) = nullptr;
  void (*settop)(lua_State *, int) = nullptr;
  int (*type)(lua_State *, int) = nullptr;
  int (*toboolean)(lua_State *, int) = nullptr;
  long long (*tointegerx)(lua_State *, int, int *) = nullptr;
  double (*tonumberx)(lua_State *, int, int *) = nullptr;
  const char *(*tolstring)(lua_State *, int, size_t *) = nullptr;
  size_t (*rawlen)(lua_State *, int) = nullptr;
  int (*rawgeti)(lua_State *, int, long long) = nullptr;
  int (*getfield)(lua_State *, int, const char *) = nullptr;
  void (*createtable)(lua_State *, int, int) = nullptr;
  void (*pushnil)(lua_State *) = nullptr;
  void (*pushboolean)(lua_State *, int) = nullptr;
  void (*pushinteger)(lua_State *, long long) = nullptr;
  void (*pushnumber)(lua_State *, double) = nullptr;
  const char *(*pushlstring)(lua_State *, const char *, size_t) = nullptr;
  void (*pushcclosure)(lua_State *, CFunc, int) = nullptr;
  void (*rawset)(lua_State *, int) = nullptr;
  void (*rawseti)(lua_State *, int, long long) = nullptr;
  void (*setfield)(lua_State *, int, const char *) = nullptr;
  bool loaded = false;

  bool ensure() {
    if (loaded)
      return true;
    HMODULE rime = GetModuleHandleW(L"rime.dll");
    if (!rime)
      return false;
    auto bind = [&](auto &fn, const char *name) -> bool {
      fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(GetProcAddress(rime, name));
      return fn != nullptr;
    };
    loaded = bind(gettop, "lua_gettop") && bind(settop, "lua_settop") &&
             bind(type, "lua_type") && bind(toboolean, "lua_toboolean") &&
             bind(tointegerx, "lua_tointegerx") && bind(tonumberx, "lua_tonumberx") &&
             bind(tolstring, "lua_tolstring") &&
             bind(rawlen, "lua_rawlen") && bind(rawgeti, "lua_rawgeti") &&
             bind(getfield, "lua_getfield") &&
             bind(createtable, "lua_createtable") && bind(pushnil, "lua_pushnil") &&
             bind(pushboolean, "lua_pushboolean") && bind(pushinteger, "lua_pushinteger") &&
             bind(pushnumber, "lua_pushnumber") && bind(pushlstring, "lua_pushlstring") &&
             bind(pushcclosure, "lua_pushcclosure") &&
             bind(rawset, "lua_rawset") && bind(rawseti, "lua_rawseti") &&
             bind(setfield, "lua_setfield");
    return loaded;
  }
};

#else
struct LuaApi {
  bool ensure() const { return true; }
  static constexpr auto gettop = &lua_gettop;
  static constexpr auto settop = &lua_settop;
  static constexpr auto type = &lua_type;
  static constexpr auto toboolean = &lua_toboolean;
  static constexpr auto tointegerx = &lua_tointegerx;
  static constexpr auto tonumberx = &lua_tonumberx;
  static constexpr auto tolstring = &lua_tolstring;
  static constexpr auto rawlen = &lua_rawlen;
  static constexpr auto rawgeti = &lua_rawgeti;
  static constexpr auto getfield = &lua_getfield;
  static constexpr auto createtable = &lua_createtable;
  static constexpr auto pushnil = &lua_pushnil;
  static constexpr auto pushboolean = &lua_pushboolean;
  static constexpr auto pushinteger = &lua_pushinteger;
  static constexpr auto pushnumber = &lua_pushnumber;
  static constexpr auto pushlstring = &lua_pushlstring;
  static constexpr auto pushcclosure = &lua_pushcclosure;
  static constexpr auto rawset = &lua_rawset;
  static constexpr auto rawseti = &lua_rawseti;
  static constexpr auto setfield = &lua_setfield;
};

#endif
inline LuaApi &luaApi() {
  static LuaApi api;
  return api;
}

constexpr int kLuaTBoolean = 1;
constexpr int kLuaTNumber = 3;
constexpr int kLuaTString = 4;
constexpr int kLuaTTable = 5;

template<bool Mixed> inline int luaDecode(lua_State *L) {
  auto &lua = luaApi();
  auto &mgr = manager();
  if (!mgr.ready.load(std::memory_order_acquire) || lua.gettop(L) < 3 ||
      lua.type(L, 1) != kLuaTString || lua.type(L, 2) != kLuaTNumber ||
      lua.type(L, 3) != kLuaTTable)
    return 0;

  size_t ctxLen = 0;
  const char *ctxPtr = lua.tolstring(L, 1, &ctxLen);
  std::string context(ctxPtr ? ctxPtr : "", ctxLen);

  int isnum = 0;
  int numSyllables = static_cast<int>(lua.tointegerx(L, 2, &isnum));
  if (!isnum || numSyllables <= 0 || numSyllables > 24)
    return 0;

  DecodeOptions opts;
  if (lua.gettop(L) >= 4 && lua.type(L, 4) == kLuaTTable) {
    auto readInt = [&](const char *k, int &dst) {
      lua.getfield(L, 4, k);
      int ok = 0;
      long long v = lua.tointegerx(L, -1, &ok);
      if (ok)
        dst = static_cast<int>(v);
      lua.settop(L, -2);
    };
    auto readDouble = [&](const char *k, double &dst) {
      lua.getfield(L, 4, k);
      int ok = 0;
      double v = lua.tonumberx(L, -1, &ok);
      if (ok)
        dst = v;
      lua.settop(L, -2);
    };
    readInt("beam_width", opts.beamWidth);
    readInt("top_k", opts.topK);
    readInt("max_steps", opts.maxStepBudget);
    readDouble("dict_weight", opts.dictWeight);
    readDouble("word_penalty", opts.wordPenalty);
    readDouble("end_weight", opts.endProbeWeight);
    lua.getfield(L, 4, "protect_same_boundary");
    if (lua.type(L, -1) == kLuaTBoolean)
      opts.protectSameBoundary = lua.toboolean(L, -1) != 0;
    lua.settop(L, -2);
  }

  size_t n = lua.rawlen(L, 3);
  if (n > 4096)
    n = 4096;
  std::vector<LatticeEdge> edges;
  edges.reserve(n);
  for (size_t i = 1; i <= n; ++i) {
    lua.rawgeti(L, 3, static_cast<long long>(i));
    if (lua.type(L, -1) == kLuaTTable) {
      LatticeEdge e;
      int ok1 = 0, ok2 = 0, ok3 = 0;
      lua.rawgeti(L, -1, 1);
      e.start = static_cast<int>(lua.tointegerx(L, -1, &ok1)) - 1;
      lua.settop(L, -2);

      lua.rawgeti(L, -1, 2);
      e.end = static_cast<int>(lua.tointegerx(L, -1, &ok2));
      lua.settop(L, -2);

      lua.rawgeti(L, -1, 3);
      if (lua.type(L, -1) == kLuaTString) {
        size_t len = 0;
        const char *p = lua.tolstring(L, -1, &len);
        e.text.assign(p ? p : "", len);
      }
      lua.settop(L, -2);

      lua.rawgeti(L, -1, 4);
      if (lua.type(L, -1) == kLuaTString) {
        size_t len = 0;
        const char *p = lua.tolstring(L, -1, &len);
        e.norm.assign(p ? p : "", len);
      }
      lua.settop(L, -2);

      lua.rawgeti(L, -1, 5);
      e.logq = lua.tonumberx(L, -1, &ok3);
      lua.settop(L, -2);

      lua.rawgeti(L, -1, 6);
      e.onFirstPath = lua.type(L, -1) == kLuaTBoolean && lua.toboolean(L, -1) != 0;
      lua.settop(L, -2);

      if (ok1 && ok2 && ok3 && !e.text.empty())
        edges.push_back(std::move(e));
    }
    lua.settop(L, -2);
  }

  std::shared_ptr<Model> snapshot;
  {
    std::lock_guard<std::mutex> lock(mgr.mutex);
    snapshot = mgr.model;
  }
  if (!snapshot)
    return 0;
  std::vector<DecodedPath> decoded;
  {
    std::lock_guard<std::mutex> runLock(snapshot->keyboardMutex());
    decoded = Mixed ? snapshot->decodeMixed(context, numSyllables, edges, opts)
                    : snapshot->decodeLattice(context, numSyllables, edges, opts);
  }

  lua.createtable(L, static_cast<int>(decoded.size()), 0);
  for (size_t i = 0; i < decoded.size(); ++i) {
    const auto &dp = decoded[i];
    lua.createtable(L, 0, 8);
    lua.pushlstring(L, dp.text.data(), dp.text.size());
    lua.setfield(L, -2, "text");
    lua.pushnumber(L, dp.lmAvg);
    lua.setfield(L, -2, "lm");
    lua.pushnumber(L, dp.endScore);
    lua.setfield(L, -2, "end_score");
    lua.pushnumber(L, dp.combined);
    lua.setfield(L, -2, "combined");
    lua.pushnumber(L, dp.dictLogq);
    lua.setfield(L, -2, "dict_logq");
    lua.pushinteger(L, dp.wordCount);
    lua.setfield(L, -2, "words");
    lua.pushinteger(L, dp.tailWordLen);
    lua.setfield(L, -2, "tail_len");
    lua.pushboolean(L, dp.sameBoundary ? 1 : 0);
    lua.setfield(L, -2, "same_boundary");
    lua.rawseti(L, -2, static_cast<long long>(i + 1));
  }
  return 1;
}

inline int luaReady(lua_State *L) {
  auto &lua = luaApi();
  lua.pushboolean(L, manager().ready.load(std::memory_order_acquire) ? 1 : 0);
  return 1;
}

inline int luaRerankReady(lua_State *L) {
  auto &lua = luaApi();
  lua.pushboolean(L, manager().rerankerReady.load(std::memory_order_acquire) ? 1 : 0);
  return 1;
}

inline int luaRerank(lua_State *L) {
  auto &lua = luaApi();
  auto &mgr = manager();
  if (!mgr.rerankerReady.load(std::memory_order_acquire) || lua.gettop(L) < 2 ||
      lua.type(L, 1) != kLuaTString || lua.type(L, 2) != kLuaTTable)
    return 0;

  size_t ctxLen = 0;
  const char *ctxPtr = lua.tolstring(L, 1, &ctxLen);
  std::string context(ctxPtr ? ctxPtr : "", ctxLen);

  size_t n = lua.rawlen(L, 2);
  if (n > 32)
    n = 32;
  std::vector<std::string> candidates;
  candidates.reserve(n);
  for (size_t i = 1; i <= n; ++i) {
    lua.rawgeti(L, 2, static_cast<long long>(i));
    if (lua.type(L, -1) == kLuaTString) {
      size_t len = 0;
      const char *p = lua.tolstring(L, -1, &len);
      candidates.emplace_back(p ? p : "", len);
    } else {
      candidates.emplace_back();
    }
    lua.settop(L, -2);
  }

  std::shared_ptr<Reranker> snapshot;
  {
    std::lock_guard<std::mutex> lock(mgr.mutex);
    snapshot = mgr.reranker;
  }
  if (!snapshot)
    return 0;
  const auto scores = snapshot->scoreBatch(context, candidates, true);
  if (scores.size() != candidates.size())
    return 0;

  lua.createtable(L, static_cast<int>(scores.size()), 0);
  for (size_t i = 0; i < scores.size(); ++i) {
    lua.pushnumber(L, scores[i]);
    lua.rawseti(L, -2, static_cast<long long>(i + 1));
  }
  return 1;
}

inline int luaScore(lua_State *L) {
  auto &lua = luaApi();
  auto &mgr = manager();
  if (!mgr.ready.load(std::memory_order_acquire) || lua.gettop(L) < 2 ||
      lua.type(L, 1) != kLuaTString || lua.type(L, 2) != kLuaTTable)
    return 0;

  size_t ctxLen = 0;
  const char *ctxPtr = lua.tolstring(L, 1, &ctxLen);
  std::string context(ctxPtr ? ctxPtr : "", ctxLen);

  size_t n = lua.rawlen(L, 2);
  if (n > 64)
    n = 64;
  std::vector<std::string> candidates;
  candidates.reserve(n);
  for (size_t i = 1; i <= n; ++i) {
    lua.rawgeti(L, 2, static_cast<long long>(i));
    if (lua.type(L, -1) == kLuaTString) {
      size_t len = 0;
      const char *p = lua.tolstring(L, -1, &len);
      candidates.emplace_back(p ? p : "", len);
    } else {
      candidates.emplace_back();
    }
    lua.settop(L, -2);
  }

  std::shared_ptr<Model> snapshot;
  {
    std::lock_guard<std::mutex> lock(mgr.mutex);
    snapshot = mgr.model;
  }
  if (!snapshot)
    return 0;
  std::vector<double> scores;
  {
    std::lock_guard<std::mutex> runLock(snapshot->keyboardMutex());
    scores = snapshot->scoreBatch(context, candidates, true);
  }

  lua.createtable(L, static_cast<int>(scores.size()), 0);
  for (size_t i = 0; i < scores.size(); ++i) {
    lua.pushnumber(L, scores[i]);
    lua.rawseti(L, -2, static_cast<long long>(i + 1));
  }
  return 1;
}

inline int luaIndexHas(lua_State *L) {
  auto &lua = luaApi();
  if (lua.gettop(L) < 1 || lua.type(L, 1) != kLuaTString) {
    lua.pushboolean(L, 0);
    return 1;
  }
  size_t len = 0;
  const char *p = lua.tolstring(L, 1, &len);
  auto &mgr = manager();
  std::lock_guard<std::mutex> lock(mgr.mutex);
  lua.pushboolean(L, (p && len >= 4 && mgr.pinyinIndex.hasPrefix(std::string_view(p, 4))) ? 1 : 0);
  return 1;
}

inline int luaIndexExact(lua_State *L) {
  auto &lua = luaApi();
  if (lua.gettop(L) < 1 || lua.type(L, 1) != kLuaTString)
    return 0;
  size_t flatLen = 0;
  const char *flatPtr = lua.tolstring(L, 1, &flatLen);
  bool matchSyl = lua.gettop(L) >= 2 && lua.type(L, 2) == kLuaTString;
  size_t sylLen = 0;
  const char *sylPtr = matchSyl ? lua.tolstring(L, 2, &sylLen) : nullptr;
  int limit = 3;
  if (lua.gettop(L) >= 3 && lua.type(L, 3) == kLuaTNumber) {
    int ok = 0;
    long long v = lua.tointegerx(L, 3, &ok);
    if (ok && v > 0 && v <= 32)
      limit = static_cast<int>(v);
  }
  std::vector<PinyinIndex::Entry> out;
  {
    auto &mgr = manager();
    std::lock_guard<std::mutex> lock(mgr.mutex);
    mgr.pinyinIndex.findExact(std::string_view(flatPtr ? flatPtr : "", flatLen),
                            std::string_view(sylPtr ? sylPtr : "", sylLen),
                            matchSyl, limit, out);
  }
  if (out.empty())
    return 0;
  lua.createtable(L, static_cast<int>(out.size() * 2), 0);
  for (size_t i = 0; i < out.size(); ++i) {
    lua.pushlstring(L, out[i].syllables.data(), out[i].syllables.size());
    lua.rawseti(L, -2, static_cast<long long>(i * 2 + 1));
    lua.pushlstring(L, out[i].text.data(), out[i].text.size());
    lua.rawseti(L, -2, static_cast<long long>(i * 2 + 2));
  }
  return 1;
}

inline int luaIndexCompletions(lua_State *L) {
  auto &lua = luaApi();
  if (lua.gettop(L) < 3 || lua.type(L, 1) != kLuaTString ||
      lua.type(L, 2) != kLuaTString || lua.type(L, 3) != kLuaTNumber)
    return 0;
  size_t inLen = 0, txtLen = 0;
  const char *inPtr = lua.tolstring(L, 1, &inLen);
  const char *txtPtr = lua.tolstring(L, 2, &txtLen);
  int ok = 0;
  const long long headChars = lua.tointegerx(L, 3, &ok);
  if (!ok || headChars < 2)
    return 0;
  std::vector<PinyinIndex::CompletionEntry> out;
  {
    auto &mgr = manager();
    std::lock_guard<std::mutex> lock(mgr.mutex);
    mgr.pinyinIndex.findCompletions(std::string_view(inPtr ? inPtr : "", inLen),
                                    std::string_view(txtPtr ? txtPtr : "", txtLen),
                                    static_cast<int>(headChars), out);
  }
  if (out.empty())
    return 0;
  lua.createtable(L, static_cast<int>(out.size() * 4), 0);
  for (size_t i = 0; i < out.size(); ++i) {
    const long long base = static_cast<long long>(i * 4);
    lua.pushlstring(L, out[i].text.data(), out[i].text.size());
    lua.rawseti(L, -2, base + 1);
    lua.pushnumber(L, out[i].weight);
    lua.rawseti(L, -2, base + 2);
    lua.pushinteger(L, out[i].extraLetters);
    lua.rawseti(L, -2, base + 3);
    lua.pushboolean(L, out[i].hasCategory ? 1 : 0);
    lua.rawseti(L, -2, base + 4);
  }
  return 1;
}

} // namespace detail

inline void waitLoad() {
  auto &mgr = detail::manager();
  std::thread t;
  {
    std::lock_guard<std::mutex> lock(mgr.mutex);
    if (mgr.loader.joinable())
      t = std::move(mgr.loader);
  }
  if (t.joinable())
    t.join();
}

inline void reset() {
  waitLoad();
  auto &mgr = detail::manager();
  std::lock_guard<std::mutex> lock(mgr.mutex);
  mgr.ready.store(false, std::memory_order_release);
  mgr.rerankerReady.store(false, std::memory_order_release);
  mgr.model.reset();
  mgr.reranker.reset();
  mgr.pinyinIndex.reset();
  mgr.loadedStamp = {};
  mgr.rerankerStamp = {};
}

inline void startLoad(const fs::path &path) {
  waitLoad();
  const auto stamp = detail::stampFile(path);
  const auto rerankPath = path.parent_path() / L"finput-zh-rerank-v1.safetensors";
  const auto rerankStamp = detail::stampFile(rerankPath);
  {
    auto &mgr = detail::manager();
    std::lock_guard<std::mutex> lock(mgr.mutex);
    const bool sameRerank =
        (!rerankStamp.valid && !mgr.rerankerStamp.valid) || (mgr.rerankerStamp == rerankStamp);
    if (mgr.model && mgr.ready.load(std::memory_order_acquire) && stamp.valid &&
        mgr.loadedStamp == stamp && sameRerank)
      return;
  }
  reset();
  if (!stamp.valid)
    return;
  auto load = [path, stamp, rerankPath, rerankStamp]() {
    auto loaded = std::make_shared<Model>();
    if (!loaded->load(path))
      return;
    {
      auto &mgr = detail::manager();
      std::lock_guard<std::mutex> lock(mgr.mutex);
      mgr.model = std::move(loaded);
      mgr.loadedStamp = stamp;
      mgr.ready.store(true, std::memory_order_release);
    }
    if (rerankStamp.valid) {
      auto rr = std::make_shared<Reranker>();
      if (rr->load(rerankPath)) {
        auto &mgr = detail::manager();
        std::lock_guard<std::mutex> lock(mgr.mutex);
        mgr.reranker = std::move(rr);
        mgr.rerankerStamp = rerankStamp;
        mgr.rerankerReady.store(true, std::memory_order_release);
      }
    }
  };
#ifdef _WIN32
  wchar_t syncEnv[4]{};
  if (GetEnvironmentVariableW(L"FINPUT_ZH_LM_SYNC", syncEnv, 4) > 0 && syncEnv[0] == L'1') {
#else
  if (auto sync = std::getenv("FINPUT_ZH_LM_SYNC"); sync && *sync == '1') {
#endif
    load();
    return;
  }
  auto &mgr = detail::manager();
  std::lock_guard<std::mutex> lock(mgr.mutex);
  mgr.loader = std::thread(std::move(load));
}

inline bool isReady() {
  return detail::manager().ready.load(std::memory_order_acquire);
}

inline bool isRerankerReady() {
  return detail::manager().rerankerReady.load(std::memory_order_acquire);
}

inline std::vector<double> rerankBatch(const std::string &context,
                                       const std::vector<std::string> &candidates,
                                       bool relative = true, bool forceScalar = false) {
  auto &mgr = detail::manager();
  std::shared_ptr<Reranker> snapshot;
  {
    std::lock_guard<std::mutex> lock(mgr.mutex);
    snapshot = mgr.reranker;
  }
  return snapshot ? snapshot->scoreBatch(context, candidates, relative, forceScalar)
                  : std::vector<double>{};
}

inline const Reranker *loadedReranker() {
  return detail::manager().reranker.get();
}

inline std::vector<double> scoreBatch(const std::string &context,
                                      const std::vector<std::string> &candidates) {
  auto &mgr = detail::manager();
  std::shared_ptr<Model> snapshot;
  {
    std::lock_guard<std::mutex> lock(mgr.mutex);
    snapshot = mgr.model;
  }
  if (!snapshot)
    return {};
  std::lock_guard<std::mutex> runLock(snapshot->keyboardMutex());
  return snapshot->scoreBatch(context, candidates);
}

inline std::vector<double> scoreVoice(const std::string &context,
                                      const std::vector<std::string> &candidates) {
  auto &mgr = detail::manager();
  std::shared_ptr<Model> snapshot;
  {
    std::lock_guard<std::mutex> lock(mgr.mutex);
    snapshot = mgr.model;
  }
  return snapshot ? snapshot->scoreVoice(context, candidates) : std::vector<double>{};
}

inline std::vector<DecodedPath> decodeLattice(const std::string &context, int numSyllables,
                                              const std::vector<LatticeEdge> &edges,
                                              const DecodeOptions &opts = {}) {
  auto &mgr = detail::manager();
  std::shared_ptr<Model> snapshot;
  {
    std::lock_guard<std::mutex> lock(mgr.mutex);
    snapshot = mgr.model;
  }
  if (!snapshot)
    return {};
  std::lock_guard<std::mutex> runLock(snapshot->keyboardMutex());
  return snapshot->decodeLattice(context, numSyllables, edges, opts);
}

inline const Model *loadedModel() {
  return detail::manager().model.get();
}

} // namespace zhLm

extern "C"
#ifdef _WIN32
__declspec(dllexport) inline
#endif
int luaopen_finput_zh_lm(lua_State *L) {
  auto &lua = zhLm::detail::luaApi();
  if (!lua.ensure())
    return 0;
  lua.createtable(L, 0, 9);
  lua.pushcclosure(L, zhLm::detail::luaReady, 0);
  lua.setfield(L, -2, "ready");
  lua.pushcclosure(L, zhLm::detail::luaScore, 0);
  lua.setfield(L, -2, "score");
  lua.pushcclosure(L, zhLm::detail::luaRerankReady, 0);
  lua.setfield(L, -2, "rerank_ready");
  lua.pushcclosure(L, zhLm::detail::luaRerank, 0);
  lua.setfield(L, -2, "rerank");
  lua.pushcclosure(L, zhLm::detail::luaDecode<false>, 0);
  lua.setfield(L, -2, "decode");
  lua.pushcclosure(L, zhLm::detail::luaDecode<true>, 0);
  lua.setfield(L, -2, "decode_mixed");
  lua.pushcclosure(L, zhLm::detail::luaIndexHas, 0);
  lua.setfield(L, -2, "index_has");
  lua.pushcclosure(L, zhLm::detail::luaIndexExact, 0);
  lua.setfield(L, -2, "index_exact");
  lua.pushcclosure(L, zhLm::detail::luaIndexCompletions, 0);
  lua.setfield(L, -2, "index_completions");
  return 1;
}
