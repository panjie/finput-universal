// S9 inference adapted from shuntilettuce's MIT-licensed shuntelligence engine,
// commit 0f58258048eb52cc678bf22d259597271e310125. See ../Shuntelligence-LICENSE.
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#if defined(__GNUC__) && (defined(__x86_64__) || defined(__i386__))
#define KKC_X86 1
#define KKC_AVX2_FN __attribute__((target("avx2,fma")))
#include "simd.hpp"
#else
#define KKC_X86 0
#endif

namespace shuntelligence {

constexpr int unknown = 1, separator = 2;

struct Edge {
    int start, end;
    std::u32string surface;
    int left, right, cost;
};

struct Reader {
    const uint8_t* data;
    size_t size, offset = 4;
    bool valid = true;

    template<class T> const T* array(size_t count) {
        offset = (offset + 7) & ~size_t(7);
        if (offset > size || count > (size - offset) / sizeof(T)) {
            valid = false;
            return nullptr;
        }
        const auto* result = reinterpret_cast<const T*>(data + offset);
        offset += count * sizeof(T);
        return result;
    }

    template<class T> T value() {
        if (offset > size || sizeof(T) > size - offset) {
            valid = false;
            return T{};
        }
        T result;
        std::memcpy(&result, data + offset, sizeof(T));
        offset += sizeof(T);
        return result;
    }
};

struct LayerW { const float *ln1w, *ln1b, *inw, *inb, *outw, *outb, *ln2w, *ln2b, *l1w, *l1b, *l2w, *l2b; };

struct Tab {
    const int8_t* q = nullptr;
    const float* s = nullptr;
    int d = 0;

    const float* row(int i, float* buf) const {
        const int8_t* values = q + size_t(i) * d;
        for (int j = 0; j < d; j++) buf[j] = s[i] * float(values[j]);
        return buf;
    }
};

struct Model {
    int d = 0, layers = 0, heads = 0, ff = 0, dk = 0, max_len = 0, draft_max = 0;
    float beta = 0, gamma = 0;
    std::unordered_map<char32_t, int> vocab;
    Tab emb;
    std::vector<std::vector<float>> own;
    std::vector<LayerW> L;
    const float *seg, *pos, *normw, *normb, *end, *q1w, *q1b, *q2w, *q2b;
    const float *kW, *Kkind, *Klen, *k1b, *k2w, *k2b, *gw, *gb;
    const float *Kuser = nullptr, *Kstyle = nullptr;

    int vid(char32_t c) const {
        auto it = vocab.find(c);
        return it == vocab.end() ? unknown : it->second;
    }
};

struct QW {
    int in = 0, inp = 0, out = 0;
    std::vector<short> w;
    std::vector<float> s;
};

#if KKC_X86
#ifndef KKC_QW
#define KKC_QW 511
#endif
inline QW quantize(const float* WT, int in, int out) {
    QW q;
    q.in = in; q.inp = (in + 1) & ~1; q.out = out;
    q.s.assign(size_t(out), 1.0f);
    for (int o = 0; o < out; o++) {
        float m = 0;
        for (int i = 0; i < in; i++) m = std::max(m, std::fabs(WT[size_t(i) * out + o]));
        if (m > 0) q.s[o] = m / KKC_QW;
    }
    q.w.assign(size_t(out / 16) * q.inp * 16, 0);
    for (int o = 0; o < out; o++) {
        short* tile = q.w.data() + size_t(o / 16) * q.inp * 16;
        const int lane = (o % 16) / 8, j = o % 8;
        for (int i = 0; i < in; i++) {
            const float v = WT[size_t(i) * out + o] / q.s[o];
            tile[size_t(i / 2) * 32 + lane * 16 + j * 2 + (i & 1)] = short(std::lround(v));
        }
    }
    return q;
}

inline QW quantize_i8(const float* scales, const int8_t* weights, int in, int out) {
    QW q;
    q.in = in; q.inp = (in + 1) & ~1; q.out = out;
    q.s.assign(size_t(out), 1.0f);
    for (int o = 0; o < out; o++) {
        const float scale = scales[o];
        float m = 0;
        for (int i = 0; i < in; i++)
            m = std::max(m, std::fabs(scale * float(weights[size_t(i) * out + o])));
        if (m > 0) q.s[o] = m / KKC_QW;
    }
    q.w.assign(size_t(out / 16) * q.inp * 16, 0);
    for (int o = 0; o < out; o++) {
        const float scale = scales[o];
        short* tile = q.w.data() + size_t(o / 16) * q.inp * 16;
        const int lane = (o % 16) / 8, j = o % 8;
        for (int i = 0; i < in; i++) {
            const float v = (scale * float(weights[size_t(i) * out + o])) / q.s[o];
            tile[size_t(i / 2) * 32 + lane * 16 + j * 2 + (i & 1)] = short(std::lround(v));
        }
    }
    return q;
}
#endif

inline bool loadModel(Model& m, const uint8_t* data, size_t size, std::vector<QW>* qwOut = nullptr) {
    if (size < 64 || std::memcmp(data, "KKM1", 4) != 0) return false;
    m.vocab.clear();
    m.own.clear();
    m.L.clear();
    if (qwOut) qwOut->clear();
    Reader r{data, size};
    const int version = r.value<int32_t>(), vocab = r.value<int32_t>();
    m.d = r.value<int32_t>(); m.layers = r.value<int32_t>(); m.heads = r.value<int32_t>();
    m.ff = r.value<int32_t>(); m.dk = r.value<int32_t>(); m.max_len = r.value<int32_t>();
    const int segments = r.value<int32_t>(), context = r.value<int32_t>();
    m.draft_max = r.value<int32_t>();
    const int draft = r.value<int32_t>(), kinds = draft >> 8;
    m.beta = r.value<float>(); m.gamma = r.value<float>();
    const int characters = r.value<int32_t>();
    // The packaged S9 uses format 6 with int8 per-output weights.
    if (version != 6 || vocab != 10348 || m.d != 256 || m.layers != 4 || m.heads != 4 ||
        m.ff != 1024 || m.dk != 128 || m.max_len != 320 || segments != 4 || context != 80 ||
        m.draft_max != 100 || draft != 0x701 || characters != vocab - 4 ||
        !std::isfinite(m.beta) || !std::isfinite(m.gamma)) return false;

    for (int i = 0; i < characters; ++i) m.vocab[char32_t(r.value<uint32_t>())] = 4 + i;
    const int d = m.d, ff = m.ff, dk = m.dk;
    m.emb.d = d;
    m.emb.s = r.array<float>(vocab);
    m.emb.q = r.array<int8_t>(size_t(vocab) * d);
    m.seg = r.array<float>(size_t(segments) * d);
    m.pos = r.array<float>(size_t(m.max_len) * d);
    auto matrix = [&](int in, int out) -> const float* {
        const auto* scales = r.array<float>(out);
        const auto* weights = r.array<int8_t>(size_t(in) * out);
        if (!r.valid) return nullptr;
#if KKC_X86
        if (qwOut) {
            qwOut->push_back(quantize_i8(scales, weights, in, out));
            return nullptr;
        }
#endif
        auto& floats = m.own.emplace_back(size_t(in) * out);
        for (int i = 0; i < in; ++i)
            for (int j = 0; j < out; ++j) {
                auto index = size_t(i) * out + j;
                floats[index] = scales[j] * float(weights[index]);
            }
        return floats.data();
    };
    for (int layer = 0; layer < m.layers; ++layer) {
        LayerW w;
        w.ln1w = r.array<float>(d); w.ln1b = r.array<float>(d);
        w.inw = matrix(d, 3*d); w.inb = r.array<float>(3*d);
        w.outw = matrix(d, d); w.outb = r.array<float>(d);
        w.ln2w = r.array<float>(d); w.ln2b = r.array<float>(d);
        w.l1w = matrix(d, ff); w.l1b = r.array<float>(ff);
        w.l2w = matrix(ff, d); w.l2b = r.array<float>(d);
        m.L.push_back(w);
    }
    m.normw = r.array<float>(d); m.normb = r.array<float>(d); m.end = r.array<float>(d);
    m.q1w = r.array<float>(size_t(3)*d*d); m.q1b = r.array<float>(d);
    m.q2w = r.array<float>(size_t(dk)*d); m.q2b = r.array<float>(dk);
    m.kW = r.array<float>(size_t(3)*d*d);
    m.Kkind = r.array<float>(size_t(kinds)*d); m.Klen = r.array<float>(size_t(17)*d);
    m.k1b = r.array<float>(d); m.k2w = r.array<float>(size_t(dk)*d); m.k2b = r.array<float>(dk);
    m.gw = r.array<float>(size_t(dk)*dk); m.gb = r.array<float>(dk);
    const auto users = r.value<int32_t>(), styles = r.value<int32_t>();
    if (users < 0 || styles < 0) return false;
    if (users) m.Kuser = r.array<float>(size_t(users)*d);
    if (styles) m.Kstyle = r.array<float>(size_t(styles)*d);
    return r.valid && r.offset == r.size;
}

inline float gelu(float x) { return 0.5f * x * (1.0f + std::erf(x * 0.70710678118654752f)); }

inline void lin_part(const float* X, int T, int in, const float* WT, int ldw, const float* B, float* Y, int ldy, int o0, int o1) {
    int o = o0;
    for (; o + 16 <= o1; o += 16) {
        for (int t = 0; t < T; t += 4) {
            const int tn = std::min(4, T - t);
            const float* x0 = X + size_t(t) * in;
            const float* x1 = tn > 1 ? x0 + in : x0;
            const float* x2 = tn > 2 ? x0 + 2 * size_t(in) : x0;
            const float* x3 = tn > 3 ? x0 + 3 * size_t(in) : x0;
            float a0[16], a1[16], a2[16], a3[16];
            for (int j = 0; j < 16; j++) a0[j] = a1[j] = a2[j] = a3[j] = B ? B[o + j] : 0.0f;
            for (int i = 0; i < in; i++) {
                const float* w = WT + size_t(i) * ldw + o;
                const float v0 = x0[i], v1 = x1[i], v2 = x2[i], v3 = x3[i];
                for (int j = 0; j < 16; j++) {
                    const float wj = w[j];
                    a0[j] += v0 * wj; a1[j] += v1 * wj; a2[j] += v2 * wj; a3[j] += v3 * wj;
                }
            }
            float* y = Y + size_t(t) * ldy + o;
            for (int j = 0; j < 16; j++) y[j] = a0[j];
            if (tn > 1) for (int j = 0; j < 16; j++) y[ldy + j] = a1[j];
            if (tn > 2) for (int j = 0; j < 16; j++) y[2 * ldy + j] = a2[j];
            if (tn > 3) for (int j = 0; j < 16; j++) y[3 * ldy + j] = a3[j];
        }
    }
    for (; o < o1; o++)
        for (int t = 0; t < T; t++) {
            float s = B ? B[o] : 0.0f;
            for (int i = 0; i < in; i++) s += X[size_t(t) * in + i] * WT[size_t(i) * ldw + o];
            Y[size_t(t) * ldy + o] = s;
        }
}

inline bool use_avx2() {
#if KKC_X86
    static const bool available = [] {
        __builtin_cpu_init();
        return __builtin_cpu_supports("avx2") && __builtin_cpu_supports("fma");
    }();
    return available;
#else
    return false;
#endif
}

inline void lin_any(const float* X, int T, int in, const float* WT, int ldw, const float* B, float* Y, int ldy, int o0, int o1) {
#if KKC_X86
    if (use_avx2()) {
        const int o16 = o0 + (o1 - o0) / 16 * 16;
        kkc_simd_lin(X, T, in, WT, ldw, B, Y, ldy, o0, o16);
        if (o16 < o1) lin_part(X, T, in, WT, ldw, B, Y, ldy, o16, o1);
        return;
    }
#endif
    lin_part(X, T, in, WT, ldw, B, Y, ldy, o0, o1);
}

inline void gelu_all(float* v, size_t n) {
#if KKC_X86
    if (use_avx2()) { kkc_simd_gelu(v, n); return; }
#endif
    for (size_t i = 0; i < n; i++) v[i] = gelu(v[i]);
}

inline void linear(const float* input, int rows, int in, const float* weights, int stride,
                   const float* bias, int out, float* result) {
    lin_any(input, rows, in, weights, stride, bias, result, out, 0, out);
}

inline void linear_q(const float* input, int rows, const QW& q, const float* bias,
                     float* result, std::vector<short>& xq, std::vector<float>& xs) {
#if KKC_X86
    xq.resize(size_t(rows) * q.inp);
    xs.resize(size_t(rows));
    kkc_simd_quant_rows(input, rows, q.in, q.inp, xq.data(), xs.data());
    kkc_simd_lin_q(xq.data(), xs.data(), rows, q.inp, q.w.data(), q.s.data(), bias, result,
                   q.out, 0, q.out);
#endif
}

inline void layernorm(const float* x, int T, int d, const float* w, const float* b, float* y) {
#if KKC_X86
    if (use_avx2()) { kkc_simd_layernorm(x, T, d, w, b, y); return; }
#endif
    for (int t = 0; t < T; t++) {
        const float* v = x + size_t(t) * d;
        float m = 0, s = 0;
        for (int i = 0; i < d; i++) m += v[i];
        m /= d;
        for (int i = 0; i < d; i++) { float z = v[i] - m; s += z * z; }
        const float r = 1.0f / std::sqrt(s / d + 1e-5f);
        float* o = y + size_t(t) * d;
        for (int i = 0; i < d; i++) o[i] = (v[i] - m) * r * w[i] + b[i];
    }
}

// Low-latency persistent worker pool for parallelizing S9 encoder layers across CPU cores.
// Uses lock-free atomic wakeups during an active forward pass (zero mutex/cv syscalls
// between layers), yields if preempted, and parks on condition_variable when idle (0% CPU).
class WorkerPool {
    int count = 1;
    std::vector<std::thread> workers;
    std::mutex mu;
    std::condition_variable cv;
    std::atomic<uint64_t> epoch{0};
    std::atomic<int> remaining{0};
    std::atomic<int> sleeping{0};
    std::atomic<bool> stop{false};
    std::function<void(int, int)> task;

public:
    WorkerPool() {
        unsigned hw = std::thread::hardware_concurrency();
        count = hw >= 4 ? 4 : (hw >= 2 ? static_cast<int>(hw) : 1);
        workers.reserve(static_cast<size_t>(count - 1));
        for (int tid = 1; tid < count; ++tid) {
            workers.emplace_back([this, tid]() {
                uint64_t seen = 0;
                for (;;) {
                    uint64_t cur = epoch.load(std::memory_order_acquire);
                    if (cur == seen) {
                        for (int spin = 0; spin < 2000; ++spin) {
#if KKC_X86
                            _mm_pause();
#endif
                            cur = epoch.load(std::memory_order_acquire);
                            if (cur != seen || stop.load(std::memory_order_acquire))
                                break;
                        }
                    }
                    if (cur == seen && !stop.load(std::memory_order_acquire)) {
                        std::unique_lock<std::mutex> lock(mu);
                        sleeping.fetch_add(1, std::memory_order_seq_cst);
                        cv.wait(lock, [&]() {
                            return epoch.load(std::memory_order_seq_cst) != seen ||
                                   stop.load(std::memory_order_acquire);
                        });
                        sleeping.fetch_sub(1, std::memory_order_relaxed);
                        cur = epoch.load(std::memory_order_acquire);
                    }
                    if (stop.load(std::memory_order_acquire))
                        return;
                    seen = cur;
                    task(tid, count);
                    remaining.fetch_sub(1, std::memory_order_release);
                }
            });
        }
    }

    ~WorkerPool() {
        stop.store(true, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lock(mu);
        }
        cv.notify_all();
        for (auto& w : workers)
            if (w.joinable()) w.join();
    }

    int threads() const { return count; }

    template<class Fn>
    void parallelFor(Fn&& fn) {
        if (count <= 1) {
            fn(0, 1);
            return;
        }
        task = std::forward<Fn>(fn);
        remaining.store(count - 1, std::memory_order_relaxed);
        epoch.fetch_add(1, std::memory_order_seq_cst);
        if (sleeping.load(std::memory_order_seq_cst) > 0) {
            std::lock_guard<std::mutex> lock(mu);
            cv.notify_all();
        }
        task(0, count);
        int spins = 0;
        while (remaining.load(std::memory_order_acquire) > 0) {
            if (++spins < 2000) {
#if KKC_X86
                _mm_pause();
#endif
            } else {
                std::this_thread::yield();
            }
        }
    }
};

struct Runtime {
    Model m;
    std::unordered_map<int, int> charIndices[3];
    std::vector<float> charVectors[3];
    std::unordered_map<std::u32string, int> wordIndices;
    std::vector<float> wordVectors;
    std::vector<QW> qw;
    std::vector<float> x, xn, qkv, att, tmp, ffb, h, xs, ebuf, sc;
    std::vector<short> xq;
    // Reusable scratch buffers for scores() to avoid per-call heap allocations.
    std::vector<float> Bd, QA, QB, QC, Q, GQ, spanHids, hid, tbuf;
    std::vector<double> CQ;
    std::vector<int> edgeSpanId;
    WorkerPool pool;

    bool load(const uint8_t* data, size_t size) {
#if KKC_X86
        if (use_avx2())
            return loadModel(m, data, size, &qw);
#endif
        qw.clear();
        return loadModel(m, data, size, nullptr);
    }
};

inline void linear_q_parallel(WorkerPool& pool, const float* input, int rows, const QW& q,
                              const float* bias, float* result, std::vector<short>& xq,
                              std::vector<float>& xs) {
#if KKC_X86
    xq.resize(size_t(rows) * q.inp);
    xs.resize(size_t(rows));
    kkc_simd_quant_rows(input, rows, q.in, q.inp, xq.data(), xs.data());
    if (rows >= 20 && pool.threads() > 1 && q.out >= 128) {
        const int tiles = q.out / 16;
        pool.parallelFor([&](int tid, int nt) {
            const int t0 = (tiles * tid) / nt;
            const int t1 = (tiles * (tid + 1)) / nt;
            if (t0 < t1)
                kkc_simd_lin_q(xq.data(), xs.data(), rows, q.inp, q.w.data(), q.s.data(),
                               bias, result, q.out, t0 * 16, t1 * 16);
        });
    } else {
        kkc_simd_lin_q(xq.data(), xs.data(), rows, q.inp, q.w.data(), q.s.data(),
                       bias, result, q.out, 0, q.out);
    }
#endif
}

inline void encode(Runtime* E, const std::vector<int>& tok, const std::vector<int>& seg) {
    const Model& M = E->m;
    const int T = int(tok.size()), d = M.d, H = M.heads, dh = d / H, ff = M.ff;
    auto& x = E->x; auto& xn = E->xn; auto& qkv = E->qkv; auto& att = E->att; auto& tmp = E->tmp; auto& fb = E->ffb;
    x.resize(size_t(T) * d); xn.resize(size_t(T) * d); qkv.resize(size_t(T) * 3 * d); att.resize(size_t(T) * d);
    tmp.resize(size_t(T) * d); fb.resize(size_t(T) * ff);
    E->ebuf.resize(size_t(d));
    for (int t = 0; t < T; t++) {
        const float *a = M.emb.row(tok[t], E->ebuf.data()), *b = M.seg + size_t(seg[t]) * d, *c = M.pos + size_t(t) * d;
        float* dst = x.data() + size_t(t) * d;
        for (int i = 0; i < d; i++) dst[i] = a[i] + b[i] + c[i];
    }
    const size_t scStride = size_t((T + 15) & ~7);
    E->sc.resize(size_t(H) * scStride);
    const float scale = 1.0f / std::sqrt(float(dh));
    const bool useParallel = T >= 20 && E->pool.threads() > 1;
    for (int li = 0; li < M.layers; li++) {
        const LayerW& w = M.L[size_t(li)];
        layernorm(x.data(), T, d, w.ln1w, w.ln1b, xn.data());
        const QW* q = E->qw.empty() ? nullptr : &E->qw[size_t(li) * 4];
        if (q) linear_q_parallel(E->pool, xn.data(), T, q[0], w.inb, qkv.data(), E->xq, E->xs);
        else linear(xn.data(), T, d, w.inw, 3 * d, w.inb, 3 * d, qkv.data());
#if KKC_X86
        if (use_avx2() && dh % 8 == 0) {
            if (useParallel) {
                E->pool.parallelFor([&](int tid, int nt) {
                    for (int hh = tid; hh < H; hh += nt)
                        kkc_simd_attend(qkv.data(), T, d, dh, hh, scale, E->sc.data() + size_t(hh) * scStride, att.data());
                });
            } else {
                for (int hh = 0; hh < H; hh++)
                    kkc_simd_attend(qkv.data(), T, d, dh, hh, scale, E->sc.data(), att.data());
            }
        } else
#endif
        for (int hh = 0; hh < H; hh++) {
            float* sc = E->sc.data();
            for (int t = 0; t < T; t++) {
                const float* qv = qkv.data() + size_t(t) * 3 * d + hh * dh;
                float mx = -1e30f;
                for (int u = 0; u < T; u++) {
                    const float* k = qkv.data() + size_t(u) * 3 * d + d + hh * dh;
                    float s = 0;
                    for (int i = 0; i < dh; i++) s += qv[i] * k[i];
                    sc[u] = s * scale;
                    mx = std::max(mx, sc[u]);
                }
                float z = 0;
                for (int u = 0; u < T; u++) { sc[u] = std::exp(sc[u] - mx); z += sc[u]; }
                float* o = att.data() + size_t(t) * d + hh * dh;
                for (int i = 0; i < dh; i++) o[i] = 0;
                for (int u = 0; u < T; u++) {
                    const float p = sc[u] / z;
                    const float* v = qkv.data() + size_t(u) * 3 * d + 2 * d + hh * dh;
                    for (int i = 0; i < dh; i++) o[i] += p * v[i];
                }
            }
        }
        if (q) linear_q_parallel(E->pool, att.data(), T, q[1], w.outb, tmp.data(), E->xq, E->xs);
        else linear(att.data(), T, d, w.outw, d, w.outb, d, tmp.data());
        for (size_t i = 0; i < x.size(); i++) x[i] += tmp[i];
        layernorm(x.data(), T, d, w.ln2w, w.ln2b, xn.data());
        if (q) linear_q_parallel(E->pool, xn.data(), T, q[2], w.l1b, fb.data(), E->xq, E->xs);
        else linear(xn.data(), T, d, w.l1w, ff, w.l1b, ff, fb.data());
        gelu_all(fb.data(), fb.size());
        if (q) linear_q_parallel(E->pool, fb.data(), T, q[3], w.l2b, tmp.data(), E->xq, E->xs);
        else linear(fb.data(), T, ff, w.l2w, d, w.l2b, d, tmp.data());
        for (size_t i = 0; i < x.size(); i++) x[i] += tmp[i];
    }
    E->h.resize(size_t(T) * d);
    layernorm(x.data(), T, d, M.normw, M.normb, E->h.data());
}

inline void scores(Runtime* E, int rstart, int n, const std::vector<Edge>& ed, std::vector<float>& u) {
    const Model& M = E->m;
    const int d = M.d, dk = M.dk;
    const float* h = E->h.data();
    auto& Bd = E->Bd; auto& QA = E->QA; auto& QB = E->QB; auto& QC = E->QC; auto& CQ = E->CQ;
    Bd.resize(size_t(n + 1) * d);
    QA.resize(size_t(n + 1) * d);
    QB.resize(size_t(n + 1) * d);
    QC.resize(size_t(std::max(n, 1)) * d);
    for (int p = 0; p <= n; p++) {
        const float* left = h + size_t(rstart + p - 1) * d;
        const float* right = p < n ? h + size_t(rstart + p) * d : M.end;
        float* dst = Bd.data() + size_t(p) * d;
        for (int i = 0; i < d; i++) dst[i] = (left[i] + right[i]) * 0.5f;
    }
    linear(Bd.data(), n + 1, d, M.q1w, d, nullptr, d, QA.data());
    linear(Bd.data(), n + 1, d, M.q1w + size_t(d) * d, d, nullptr, d, QB.data());
    linear(h + size_t(rstart) * d, n, d, M.q1w + 2 * size_t(d) * d, d, nullptr, d, QC.data());
    CQ.assign(size_t(n + 1) * d, 0.0);
    for (int i = 0; i < n; i++) {
        const double* prev = CQ.data() + size_t(i) * d;
        double* cur = CQ.data() + size_t(i + 1) * d;
        const float* qc = QC.data() + size_t(i) * d;
        for (int j = 0; j < d; j++) cur[j] = prev[j] + qc[j];
    }

    // Batch all unique (start, end) spans so q2w and gw run with multi-row AVX2 GEMM.
    std::unordered_map<int, int> span_id;
    span_id.reserve(ed.size());
    auto& edgeSpanId = E->edgeSpanId;
    edgeSpanId.resize(ed.size());
    auto& spanHids = E->spanHids;
    spanHids.clear();
    int numSpans = 0;
    for (size_t i = 0; i < ed.size(); ++i) {
        const int s = ed[i].start, e = ed[i].end;
        const int key = s * 4096 + e;
        auto [it, inserted] = span_id.emplace(key, numSpans);
        if (inserted) {
            const float inv = 1.0f / float(std::max(e - s, 1));
            const size_t base = size_t(numSpans) * d;
            spanHids.resize(base + d);
            float* dst = spanHids.data() + base;
            const float* qa = QA.data() + size_t(s) * d;
            const float* qb = QB.data() + size_t(e) * d;
            const double* cqe = CQ.data() + size_t(e) * d;
            const double* cqs = CQ.data() + size_t(s) * d;
            for (int j = 0; j < d; j++)
                dst[j] = qa[j] + qb[j] + float(cqe[j] - cqs[j]) * inv + M.q1b[j];
            ++numSpans;
        }
        edgeSpanId[i] = it->second;
    }

    auto& Q = E->Q;
    auto& GQ = E->GQ;
    if (numSpans > 0) {
        gelu_all(spanHids.data(), size_t(numSpans) * d);
        Q.resize(size_t(numSpans) * dk);
        linear(spanHids.data(), numSpans, d, M.q2w, dk, M.q2b, dk, Q.data());
        if (M.gw) {
            GQ.resize(size_t(numSpans) * dk);
            linear(Q.data(), numSpans, dk, M.gw, dk, M.gb, dk, GQ.data());
        }
    }

    // Dictionary edges use kind zero and have no personalized mark.
    auto& word_id = E->wordIndices;
    auto& K = E->wordVectors;
    if (word_id.size() > 8192) { word_id.clear(); K.clear(); }
    auto& hid = E->hid;
    auto& tbuf = E->tbuf;
    hid.resize(size_t(d));
    tbuf.resize(size_t(2) * d);
    const bool avx = use_avx2();
    auto word_k = [&](const Edge& e) {
        const auto& word = e.surface;
        auto existing = word_id.find(word);
        if (existing != word_id.end()) return existing->second;
        const float inv = 1.0f / float(word.size());
        const float* kl = M.Klen + std::min<size_t>(word.size(), 16) * d;
        auto character = [&](int part, int id) -> const float* {
            auto& index = E->charIndices[part];
            auto& vecs = E->charVectors[part];
            auto it = index.find(id);
            if (it != index.end()) return vecs.data() + size_t(it->second) * d;
            if (index.size() >= 2048) {
                index.clear();
                vecs.clear();
            }
            const int slot = int(vecs.size() / d);
            vecs.resize(size_t(slot + 1) * d, 0.0f);
            float* out = vecs.data() + size_t(slot) * d;
            const float* emb = M.emb.row(id, tbuf.data());
            const float* weights = M.kW + size_t(part) * d * d;
            for (int i = 0; i < d; ++i) {
                if (emb[i] == 0.0f) continue;
                const float* row = weights + size_t(i) * d;
#if KKC_X86
                if (avx) { kkc_simd_add_scaled(out, row, emb[i], d); continue; }
#endif
                for (int j = 0; j < d; ++j) out[j] += emb[i] * row[j];
            }
            index.emplace(id, slot);
            return out;
        };
        std::fill(hid.begin(), hid.end(), 0.0f);
        for (char32_t c : word) {
            const float* p = character(0, M.vid(c));
            for (int j = 0; j < d; ++j) hid[j] += p[j];
        }
        const float* pb = character(1, M.vid(word.front()));
        const float* pc = character(2, M.vid(word.back()));
        for (int j = 0; j < d; ++j) hid[j] = hid[j] * inv + pb[j] + M.Kkind[j] + pc[j] + kl[j] + M.k1b[j];
        if (M.Kuser) {
            for (int j = 0; j < d; ++j) hid[j] += M.Kuser[j];
            if (M.Kstyle)
                for (int j = 0; j < d; ++j) hid[j] += M.Kstyle[j];
        }
        gelu_all(hid.data(), size_t(d));
        int id = int(K.size() / dk);
        K.resize(K.size() + dk);
        linear(hid.data(), 1, d, M.k2w, dk, M.k2b, dk, K.data() + size_t(id) * dk);
        word_id.emplace(word, id);
        return id;
    };
    u.resize(ed.size());
    const float sc = 1.0f / std::sqrt(float(dk));
    for (size_t i = 0; i < ed.size(); i++) {
        const int a = edgeSpanId[i], b = word_k(ed[i]);
        const float *q = Q.data() + size_t(a) * dk, *k = K.data() + size_t(b) * dk;
        float s = 0;
#if KKC_X86
        if (avx) s = kkc_simd_dot(q, k, dk);
        else
#endif
        for (int j = 0; j < dk; j++) s += q[j] * k[j];
        float ui = s * sc;
        if (M.gw) {
            const float* gq = GQ.data() + size_t(a) * dk;
            float t = 0;
#if KKC_X86
            if (avx) t = kkc_simd_dot(gq, k, dk);
            else
#endif
            for (int j = 0; j < dk; j++) t += gq[j] * k[j];
            const float g = 2.0f / (1.0f + std::exp(-t * sc));
            ui -= M.beta * (g - 1.0f) * float(ed[i].cost) / 1000.0f;
        }
        u[i] = ui;
    }
}

} // namespace shuntelligence

#undef KKC_X86
#ifdef KKC_AVX2_FN
#undef KKC_AVX2_FN
#endif
