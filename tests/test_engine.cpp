// Engine tests (docs/TZ.md section 6.2). Plain executable, exit code = number of failed checks.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <random>
#include <string>
#include <vector>

#include "sb/engine.h"
#include "sb/presets.h"
#include "sb/state.h"

using Buf = std::vector<std::vector<float>>;

static int gFails = 0, gChecks = 0;
#define CHECK(cond, ...)                                                       \
    do {                                                                       \
        ++gChecks;                                                             \
        if (!(cond)) {                                                         \
            ++gFails;                                                          \
            std::printf("  FAIL %s:%d: %s | ", __FILE__, __LINE__, #cond);     \
            std::printf(__VA_ARGS__);                                          \
            std::printf("\n");                                                 \
        }                                                                      \
    } while (0)

struct Event {
    size_t at;
    int kind;  // 0 param, 1 trigger, 2 hold on, 3 hold off, 4 cancel
    uint32_t id = 0;
    double v = 0;
};

static void applyPreset(sb::Engine& e, int idx) {
    const auto& p = sb::kPresets[idx];
    for (int k = 0; k < p.count; ++k) e.setParam(p.values[k].id, p.values[k].value);
}

// block <= 0 means random block sizes 1..1024 with seed -block
static Buf render(sb::Engine& eng, const Buf& in, std::vector<Event> evs, int block,
                  const std::function<void(sb::Engine&, size_t)>& perBlock = nullptr) {
    const int C = int(in.size());
    const size_t N = in[0].size();
    Buf out(C, std::vector<float>(N, 0.0f));
    std::stable_sort(evs.begin(), evs.end(), [](const Event& a, const Event& b) { return a.at < b.at; });
    std::mt19937 rng(unsigned(-block));
    size_t pos = 0, ei = 0;
    const float* ip[2];
    float* op[2];
    while (pos < N) {
        const size_t bs = block > 0 ? size_t(block) : size_t(1 + rng() % 1024);
        const size_t end = std::min(N, pos + bs);
        while (pos < end) {
            while (ei < evs.size() && evs[ei].at <= pos) {
                const Event& e = evs[ei++];
                if (e.kind == 0) eng.setParam(e.id, e.v);
                else if (e.kind == 1) eng.trigger(e.at);
                else if (e.kind == 2 || e.kind == 3) eng.setHold(e.kind == 2, e.at);
                else eng.cancelEvents();
            }
            size_t stop = end;
            if (ei < evs.size() && evs[ei].at < stop) stop = evs[ei].at;
            for (int c = 0; c < C; ++c) { ip[c] = in[c].data() + pos; op[c] = out[c].data() + pos; }
            eng.process(ip, op, int(stop - pos));
            pos = stop;
        }
        if (perBlock) perBlock(eng, pos);
    }
    return out;
}

static Buf noise(int C, size_t N, unsigned seed, float amp = 0.5f) {
    std::mt19937 r(seed);
    std::uniform_real_distribution<float> d(-amp, amp);
    Buf b(C, std::vector<float>(N));
    for (auto& c : b) for (auto& x : c) x = d(r);
    return b;
}
static Buf sine(int C, size_t N, double f, double sr, float amp) {
    Buf b(C, std::vector<float>(N));
    for (size_t n = 0; n < N; ++n) {
        const float v = float(amp * std::sin(2 * M_PI * f * double(n) / sr));
        for (auto& c : b) c[n] = v;
    }
    return b;
}
static bool sameBuf(const Buf& a, const Buf& b, size_t* where = nullptr) {
    for (size_t c = 0; c < a.size(); ++c)
        for (size_t n = 0; n < a[c].size(); ++n)
            if (a[c][n] != b[c][n] && !(std::isnan(a[c][n]) && std::isnan(b[c][n]))) {
                if (where) *where = n;
                return false;
            }
    return true;
}
static size_t S(double sec, double sr) { return size_t(sec * sr + 0.5); }

// 4th-order Butterworth-ish high-pass (two biquads) for click detection
static std::vector<double> highpass(const std::vector<float>& x, double fc, double sr) {
    std::vector<double> y(x.begin(), x.end());
    for (double q : {0.5412, 1.3066}) {
        const double w0 = 2 * M_PI * fc / sr, al = std::sin(w0) / (2 * q), cs = std::cos(w0);
        const double b0 = (1 + cs) / 2, b1 = -(1 + cs), b2 = (1 + cs) / 2, a0 = 1 + al, a1 = -2 * cs, a2 = 1 - al;
        double x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (double& v : y) {
            const double o = (b0 * v + b1 * x1 + b2 * x2 - a1 * y1 - a2 * y2) / a0;
            x2 = x1; x1 = v; y2 = y1; y1 = o; v = o;
        }
    }
    return y;
}

// per-cycle frequency of a sine from rising zero crossings -> cents relative to f0
static std::vector<std::pair<double, double>> centsTrack(const std::vector<float>& x, double sr, double f0) {
    std::vector<double> zc;
    for (size_t n = 1; n < x.size(); ++n)
        if (x[n - 1] < 0 && x[n] >= 0) zc.push_back(double(n - 1) + x[n - 1] / (x[n - 1] - x[n]));
    std::vector<std::pair<double, double>> r;
    for (size_t i = 1; i < zc.size(); ++i)
        r.push_back({zc[i] / sr, 1200.0 * std::log2(sr / (zc[i] - zc[i - 1]) / f0)});
    return r;
}

// ---------------------------------------------------------------------------------------------

static void testNullAndLatency() {
    std::puts("null / bypass / latency across sample rates and block sizes");
    for (double sr : {44100.0, 48000.0, 96000.0}) {
        const size_t N = S(1.5, sr);
        const Buf in = noise(2, N, 7);
        for (int block : {32, 64, 128, 512, 1024, -3}) {
            sb::Engine e;
            applyPreset(e, 0);
            e.prepare(sr, 2);
            const int L = e.latencySamples();
            CHECK(L == int(std::lround(0.05 * sr)), "latency %d at %g", L, sr);
            Buf out = render(e, in, {}, block);
            bool ok = true;
            for (int c = 0; c < 2 && ok; ++c)
                for (size_t n = 0; n + L < N; ++n)
                    if (out[c][n + L] != in[c][n]) { ok = false; break; }
            CHECK(ok, "no-event output is not bit-exact dry at sr %g block %d", sr, block);
        }
        // bypass on, events running: still bit-exact dry
        sb::Engine e;
        applyPreset(e, 0);
        e.setParam(sb::kBypass, 1);
        e.prepare(sr, 2);
        const int L = e.latencySamples();
        Buf out = render(e, in, {{S(0.1, sr), 1}, {S(0.5, sr), 2}, {S(1.2, sr), 3}}, 256);
        bool ok = true;
        for (int c = 0; c < 2; ++c)
            for (size_t n = 0; n + L < N; ++n) ok &= out[c][n + L] == in[c][n];
        CHECK(ok, "bypass is not bit-exact dry at sr %g", sr);

        // impulse through the effect path at neutral strength lands at the same latency
        sb::Engine e2;
        e2.setParam(sb::kStrength, 0);
        e2.prepare(sr, 2);
        Buf imp(2, std::vector<float>(N, 0.0f));
        const size_t at = S(0.4, sr);
        imp[0][at] = imp[1][at] = 0.5f;  // below the soft ceiling
        Buf o2 = render(e2, imp, {{S(0.1, sr), 2}}, 128);
        size_t peak = 0;
        for (size_t n = 0; n < N; ++n) if (std::fabs(o2[0][n]) > std::fabs(o2[0][peak])) peak = n;
        CHECK(peak == at + size_t(e2.latencySamples()), "effect-path impulse at %zu, expected %zu", peak, at + e2.latencySamples());
        CHECK(std::fabs(o2[0][peak] - 0.5f) < 1e-6, "effect-path impulse height %g", o2[0][peak]);
    }
}

static void testBlockInvariance() {
    std::puts("same output for any block split (events on block edges, automation, overlap)");
    const double sr = 48000;
    const size_t N = S(4.0, sr);
    const Buf in = noise(2, N, 11);
    std::vector<Event> evs = {
        {512 * 10, 1},                       // trigger exactly on a 512 block edge
        {512 * 30 - 1, 1},                   // overlap, one sample before an edge
        {S(1.5, sr), 2},                     // hold
        {S(1.8, sr), 0, sb::kWowDepth, 30},  // automation inside hold
        {S(2.0, sr), 0, sb::kHighCut, 1200},
        {S(2.2, sr), 0, sb::kWidth, 40},
        {S(2.7, sr), 3},
        {S(3.0, sr), 1},
        {S(3.2, sr), 4},                     // transport jump
    };
    Buf ref;
    for (int block : {1024, 32, 64, 128, 512, 1, -7, -99}) {
        sb::Engine e;
        applyPreset(e, 0);
        e.prepare(sr, 2);
        Buf out = render(e, in, evs, block);
        if (ref.empty()) { ref = out; continue; }
        size_t w = 0;
        CHECK(sameBuf(ref, out, &w), "block %d differs from block 1024 at sample %zu", block, w);
    }
}

static void testMono() {
    std::puts("mono stays mono");
    const double sr = 48000;
    const size_t N = S(2.0, sr);
    Buf in = noise(1, N, 3);
    Buf st = {in[0], in[0]};
    for (int preset = 0; preset < sb::kNumPresets; ++preset) {
        sb::Engine e;
        applyPreset(e, preset);
        e.prepare(sr, 2);
        Buf out = render(e, st, {{S(0.2, sr), 2}, {S(1.6, sr), 3}}, 256);
        bool same = true;
        for (size_t n = 0; n < N; ++n) same &= out[0][n] == out[1][n];
        CHECK(same, "L != R for identical input, preset %d", preset);
        sb::Engine m;
        applyPreset(m, preset);
        m.prepare(sr, 1);
        Buf mo = render(m, in, {{S(0.2, sr), 2}, {S(1.6, sr), 3}}, 256);
        bool eq = true, fin = true;
        for (size_t n = 0; n < N; ++n) { eq &= mo[0][n] == out[0][n]; fin &= std::isfinite(mo[0][n]); }
        CHECK(fin, "mono bus output not finite");
        CHECK(eq, "mono bus differs from dual-mono stereo, preset %d", preset);
    }
}

static void testPitchCalibration() {
    std::puts("pitch calibration on a pure tone (wow, flutter, bend)");
    const double sr = 48000, f0 = 1000;
    struct Case { const char* name; double wow, wowRate, fl, flRate; double expect; };
    for (const Case& k : {Case{"wow 20c @1Hz", 20, 1.0, 0, 6, 20}, Case{"wow 12c @0.7Hz", 12, 0.7, 0, 6, 12},
                          Case{"flutter 10c @8Hz", 0, 0.7, 10, 8, 10}, Case{"wow 40c @0.1Hz", 40, 0.1, 0, 6, 40}}) {
        const double len = k.wowRate < 0.5 ? 25.0 : 6.0;
        const size_t N = S(len, sr);
        Buf in = sine(1, N, f0, sr, 0.5f);
        sb::Engine e;
        e.setParam(sb::kWowDepth, k.wow);
        e.setParam(sb::kWowRate, k.wowRate);
        e.setParam(sb::kFlutterDepth, k.fl);
        e.setParam(sb::kFlutterRate, k.flRate);
        e.setParam(sb::kDuration, 200);
        e.prepare(sr, 1);
        Buf out = render(e, in, {{0, 2}}, 512);
        auto tr = centsTrack(out[0], sr, f0);
        double lo = 1e9, hi = -1e9;
        for (auto& [t, c] : tr) if (t > len * 0.4) { lo = std::min(lo, c); hi = std::max(hi, c); }
        std::printf("    %-16s measured %+6.2f .. %+6.2f cents (target +-%.0f)\n", k.name, lo, hi, k.expect);
        CHECK(std::fabs(hi - k.expect) < 0.12 * k.expect && std::fabs(-lo - k.expect) < 0.12 * k.expect,
              "%s: %+.2f..%+.2f", k.name, lo, hi);
    }
    // bend: Short Buckle shape, -18 cents dip and back, nothing else moving
    {
        const size_t N = S(2.0, sr);
        Buf in = sine(1, N, f0, sr, 0.5f);
        sb::Engine e;
        e.setParam(sb::kShape, sb::kShortBuckle);
        e.setParam(sb::kBend, -18);
        e.setParam(sb::kDuration, 600);
        e.prepare(sr, 1);
        Buf out = render(e, in, {{S(0.5, sr), 1}}, 512);
        auto tr = centsTrack(out[0], sr, f0);
        double lo = 1e9, hi = -1e9, last = 0;
        // event 0.5..1.1 s; the 8 ms return after it is a deliberate splice (phase jump), not measured
        for (auto& [t, c] : tr) if (t > 0.45 && t < 1.095) { lo = std::min(lo, c); hi = std::max(hi, c); }
        for (auto& [t, c] : tr) if (t > 1.5 && t < 1.9) last = std::max(last, std::fabs(c));
        std::printf("    bend -18c        measured min %+6.2f, max %+6.2f, after event |%.3f| cents\n", lo, hi, last);
        CHECK(std::fabs(lo + 18) < 2.5, "bend min %.2f", lo);
        CHECK(last < 0.05, "pitch not back to normal after the event: %.3f", last);
    }
}

static void testSilenceAndLevel() {
    std::puts("silence stays silent; no gain beyond the ceiling; NaN input recovers");
    const double sr = 48000;
    const size_t N = S(3.0, sr);
    for (int preset = 0; preset < sb::kNumPresets; ++preset) {
        sb::Engine e;
        applyPreset(e, preset);
        e.setParam(sb::kIrregularity, 100);
        e.prepare(sr, 2);
        Buf z(2, std::vector<float>(N, 0.0f));
        Buf out = render(e, z, {{S(0.1, sr), 1}, {S(0.5, sr), 1}, {S(1.0, sr), 2}, {S(2.5, sr), 3}}, 333);
        bool silent = true;
        for (auto& c : out) for (float v : c) silent &= v == 0.0f;
        CHECK(silent, "non-zero output from silence, preset %d", preset);
    }
    {
        sb::Engine e;
        applyPreset(e, 1);
        e.setParam(sb::kMidPush, 6);
        e.setParam(sb::kStrength, 100);
        e.prepare(sr, 2);
        Buf in = sine(2, N, 1200, sr, 0.99f);
        Buf out = render(e, in, {{S(0.2, sr), 2}}, 256);
        float mx = 0;
        for (auto& c : out) for (float v : c) mx = std::max(mx, std::fabs(v));
        CHECK(mx <= 1.0f, "output peak %.4f above full scale", mx);
        std::printf("    full-scale 1.2 kHz sine + 6 dB mid push: peak %.4f\n", mx);
    }
    {
        sb::Engine e;
        applyPreset(e, 0);
        e.prepare(sr, 2);
        Buf in = noise(2, N, 5);
        for (size_t n = S(0.5, sr); n < S(0.5, sr) + 64; ++n) {
            in[0][n] = std::nanf("");
            in[1][n] = n % 2 ? INFINITY : -INFINITY;
        }
        Buf out = render(e, in, {{S(0.3, sr), 2}, {S(2.0, sr), 3}}, 128);
        bool fin = true;
        for (auto& c : out) for (float v : c) fin &= std::isfinite(v);
        CHECK(fin, "non-finite output after NaN/Inf input");
    }
}

static void testClicks() {
    std::puts("no unintended clicks: event start/end, overlap, fastest splice, Mix and Bypass jumps, transport");
    const double sr = 48000;
    const size_t N = S(7.0, sr);
    const Buf in = sine(2, N, 220, sr, 0.5f);
    struct Case { const char* name; int preset; std::vector<Event> evs; };
    std::vector<Case> cases = {
        {"wavering trigger", 0, {{S(0.5, sr), 1}}},
        {"buckle trigger", 1, {{S(0.5, sr), 1}}},
        {"collapse trigger", 2, {{S(0.5, sr), 1}}},
        {"retrigger every 100 ms", 0, {}},
        {"hold, release 3 ms", 0, {{S(1.0, sr), 0, sb::kRelease, 3}, {S(1.2, sr), 2}, {S(3.0, sr), 3}}},
        {"mix 0<->100 jumps", 0, {{S(1.0, sr), 2}, {S(2.0, sr), 0, sb::kMix, 0}, {S(2.5, sr), 0, sb::kMix, 100}}},
        {"bypass toggles", 0, {{S(1.0, sr), 2}, {S(2.0, sr), 0, sb::kBypass, 1}, {S(2.5, sr), 0, sb::kBypass, 0}}},
        {"transport jump mid-event", 0, {{S(1.0, sr), 1}, {S(1.3, sr), 4}}},
        {"hold automation sweeps", 0, {{S(0.5, sr), 2}, {S(1.5, sr), 0, sb::kHighCut, 900}, {S(2.0, sr), 0, sb::kWowDepth, 40},
                                       {S(2.5, sr), 0, sb::kWidth, 100}, {S(3.0, sr), 0, sb::kLowCut, 400}, {S(5.0, sr), 3}}},
    };
    for (size_t k = 0; k < 20; ++k) cases[3].evs.push_back({S(0.5 + 0.1 * double(k), sr), 1});
    // reference: the dry sine's own high band (numerical floor)
    std::vector<double> dryHf = highpass(in[0], 4000, sr);
    double floorPk = 0;
    for (size_t n = S(0.2, sr); n < N; ++n) floorPk = std::max(floorPk, std::fabs(dryHf[n]));
    for (auto& k : cases) {
        sb::Engine e;
        applyPreset(e, k.preset);
        e.prepare(sr, 2);
        Buf out = render(e, in, k.evs, 256);
        double pk = 0;
        for (int c = 0; c < 2; ++c) {
            auto hf = highpass(out[c], 4000, sr);
            for (size_t n = S(0.2, sr); n < N; ++n) pk = std::max(pk, std::fabs(hf[n]));
        }
        const double db = 20 * std::log10(pk / 0.5 + 1e-12);
        std::printf("    %-28s energy above 4 kHz peaks at %6.1f dB re signal (dry floor %6.1f)\n", k.name, db,
                    20 * std::log10(floorPk / 0.5 + 1e-12));
        CHECK(db < -50.0, "%s: %.1f dB", k.name, db);
    }
}

static void testEventsAndHold() {
    std::puts("event logic: Duration, Hold priority, held trigger, transport cancel, overlap");
    const double sr = 48000;
    {
        sb::Engine e;
        applyPreset(e, 0);  // 1200 ms + 8 ms release
        e.prepare(sr, 2);
        const Buf in = noise(2, S(2.0, sr), 2);
        std::vector<int> st;
        render(e, in, {{S(0.1, sr), 1}}, 48, [&](sb::Engine& en, size_t) { st.push_back(int(en.state())); });
        // status after block i = (i+1) ms. Control is latency-aligned (+50 ms at the output):
        // active from 0.15 s to 1.358 s -> first idle index 1357
        int firstIdle = -1;
        for (size_t i = 150; i < st.size(); ++i) if (st[i] == 0) { firstIdle = int(i); break; }
        CHECK(firstIdle == 1357, "trigger event ended at index %d, expected 1357 (1.358 s)", firstIdle);
    }
    {
        sb::Engine e;
        applyPreset(e, 0);
        e.prepare(sr, 2);
        const Buf in = noise(2, S(30.0, sr), 2);
        bool alwaysOn = true, progressEnd = true;
        render(e, in, {{S(0.5, sr), 2}, {S(5.0, sr), 1}, {S(28.0, sr), 3}}, 480, [&](sb::Engine& en, size_t pos) {
            if (pos > S(0.6, sr) && pos < S(27.9, sr)) alwaysOn &= en.state() == sb::Engine::State::Run && en.effectAmount() == 1.0;
            if (pos > S(2.0, sr) && pos < S(27.9, sr)) progressEnd &= en.eventProgress() == 1.0;
        });
        CHECK(alwaysOn, "Hold did not keep the effect on for 27 s");
        CHECK(progressEnd, "Hold did not stay at the end state after Duration");
    }
    {   // Hold switched on during a Trigger event keeps it (no restart), switched off returns
        sb::Engine e;
        applyPreset(e, 2);  // 4000 ms, release 80 ms
        e.prepare(sr, 2);
        std::vector<float> z(S(0.1, sr), 0.0f), o0(z.size()), o1(z.size());
        const float* ip[2] = {z.data(), z.data()};
        float* op[2] = {o0.data(), o1.data()};
        auto run = [&](double sec) { for (size_t k = 0; k < S(sec, sr) / z.size(); ++k) e.process(ip, op, int(z.size())); };
        e.trigger(0);
        run(1.0);
        const double before = e.eventProgress();
        e.setHold(true, 1);
        run(0.1);
        CHECK(std::fabs(e.eventProgress() - (before + 0.1 / 4.0)) < 1e-6, "hold restarted a running event (%g -> %g)", before, e.eventProgress());
        run(6.0);
        CHECK(e.state() == sb::Engine::State::Run && e.eventProgress() == 1.0, "held trigger event ended");
        e.trigger(2);
        run(0.1);
        CHECK(e.eventProgress() == 1.0, "trigger during hold restarted the event");
        e.setHold(false, 3);
        CHECK(e.state() == sb::Engine::State::Run, "control is not latency-aligned (applied at once)");
        run(0.1);  // 50 ms latency + 50 ms of the 80 ms return
        CHECK(e.state() == sb::Engine::State::Return, "hold off did not start the return");
    }
    {   // alignment: after delay compensation the effect starts exactly on the Trigger sample
        sb::Engine e;
        applyPreset(e, 2);
        e.prepare(sr, 2);
        const Buf in = noise(2, S(2.0, sr), 6);
        const size_t T = S(0.7, sr) + 13;
        Buf out = render(e, in, {{T, 1}}, 512);
        const int L = e.latencySamples();
        size_t first = 0;
        for (size_t n = 0; n + L < in[0].size(); ++n)
            if (out[0][n + L] != in[0][n] || out[1][n + L] != in[1][n]) { first = n; break; }
        // nothing changes before T; the onset ramps from exactly zero, so the first sample that
        // differs by at least one float step comes a few samples after T
        CHECK(first >= T && first <= T + S(0.001, sr), "effect starts at %zu, Trigger was at %zu (latency-compensated)", first, T);
    }
    {   // transport: cancelled event never comes back
        sb::Engine e;
        applyPreset(e, 2);
        e.prepare(sr, 2);
        const Buf in = noise(2, S(6.0, sr), 4);
        Buf out = render(e, in, {{S(1.0, sr), 1}, {S(1.5, sr), 4}}, 512);
        const int L = e.latencySamples();
        bool dry = true;
        for (size_t n = S(1.52, sr); n + L < in[0].size(); ++n) dry &= out[0][n + L] == in[0][n] && out[1][n + L] == in[1][n];
        CHECK(dry, "audio after a transport cancel is not dry");
    }
}

static void testLongHold() {
    std::puts("10-minute Hold with extreme, changing modulation: delay stays bounded");
    const double sr = 48000;
    const size_t N = S(600.0, sr);
    std::vector<float> x(N);
    for (size_t n = 0; n < N; ++n) x[n] = float(0.3 * std::sin(2 * M_PI * 330.0 * double(n) / sr));
    Buf in = {x};
    sb::Engine e;
    applyPreset(e, 0);
    e.setParam(sb::kWowDepth, 40);
    e.setParam(sb::kWowRate, 0.1);
    e.setParam(sb::kFlutterDepth, 20);
    e.setParam(sb::kFlutterRate, 15);
    e.setParam(sb::kIrregularity, 100);
    e.prepare(sr, 1);
    std::vector<Event> evs = {{S(1.0, sr), 2}};
    std::mt19937 r(5);
    for (double t = 20; t < 590; t += 7.3) {
        evs.push_back({S(t, sr), 0, sb::kWowDepth, double(r() % 41)});
        evs.push_back({S(t + 2, sr), 0, sb::kWowRate, 0.1 + (r() % 290) / 100.0});
    }
    double maxFirst = 0, maxSecond = 0;
    bool fin = true;
    Buf out = render(e, in, evs, 1024, [&](sb::Engine& en, size_t pos) {
        const double d = std::fabs(en.delayOffsetMs());
        (pos < N / 2 ? maxFirst : maxSecond) = std::max(pos < N / 2 ? maxFirst : maxSecond, d);
    });
    for (float v : out[0]) fin &= std::isfinite(v) && std::fabs(v) < 1.0f;
    std::printf("    max delay travel: first 5 min %.2f ms, last 5 min %.2f ms (limit %.0f)\n", maxFirst, maxSecond,
                sb::Engine::kMaxExcursionMs);
    CHECK(fin, "non-finite or clipping output in the long hold");
    CHECK(maxSecond <= sb::Engine::kMaxExcursionMs + 1e-9, "delay excursion %.2f ms", maxSecond);
    CHECK(maxSecond < maxFirst * 1.5 + 1.0, "delay travel grows over time: %.2f -> %.2f", maxFirst, maxSecond);
    CHECK(e.state() == sb::Engine::State::Run, "hold ended by itself");
}

static void testDeterminismAndInstances() {
    std::puts("same seed -> same render; seed changes irregularity; instances are independent");
    const double sr = 44100;
    const Buf in = noise(2, S(3.0, sr), 9);
    auto run = [&](double seed) {
        sb::Engine e;
        applyPreset(e, 0);
        e.setParam(sb::kIrregularity, 100);
        e.setParam(sb::kSeed, seed);
        e.prepare(sr, 2);
        return render(e, in, {{S(0.3, sr), 1}, {S(1.6, sr), 1}}, 300);
    };
    Buf a = run(5), b = run(5), c = run(6);
    CHECK(sameBuf(a, b), "same seed rendered differently");
    CHECK(!sameBuf(a, c), "different seeds rendered identically");
    // two instances processed interleaved, block by block
    sb::Engine e1, e2;
    for (sb::Engine* e : {&e1, &e2}) { applyPreset(*e, 0); e->setParam(sb::kIrregularity, 100); e->setParam(sb::kSeed, 5); e->prepare(sr, 2); }
    e2.setParam(sb::kShape, 1);
    const size_t N = in[0].size();
    Buf o1(2, std::vector<float>(N)), o2(2, std::vector<float>(N));
    for (size_t pos = 0; pos < N; pos += 300) {
        const int n = int(std::min<size_t>(300, N - pos));
        if (pos <= S(0.3, sr) && S(0.3, sr) < pos + 300) {
            // split exactly at the event, like render()
            const int k = int(S(0.3, sr) - pos);
            const float* ip[2] = {in[0].data() + pos, in[1].data() + pos};
            float* op1[2] = {o1[0].data() + pos, o1[1].data() + pos};
            float* op2[2] = {o2[0].data() + pos, o2[1].data() + pos};
            e1.process(ip, op1, k); e2.process(ip, op2, k);
            e1.trigger(S(0.3, sr)); e2.trigger(S(0.3, sr));
            const float* ip2[2] = {ip[0] + k, ip[1] + k};
            float* op1b[2] = {op1[0] + k, op1[1] + k};
            float* op2b[2] = {op2[0] + k, op2[1] + k};
            e1.process(ip2, op1b, n - k); e2.process(ip2, op2b, n - k);
            continue;
        }
        if (pos <= S(1.6, sr) && S(1.6, sr) < pos + 300) {
            const int k = int(S(1.6, sr) - pos);
            const float* ip[2] = {in[0].data() + pos, in[1].data() + pos};
            float* op1[2] = {o1[0].data() + pos, o1[1].data() + pos};
            float* op2[2] = {o2[0].data() + pos, o2[1].data() + pos};
            e1.process(ip, op1, k); e2.process(ip, op2, k);
            e1.trigger(S(1.6, sr)); e2.trigger(S(1.6, sr));
            const float* ip2[2] = {ip[0] + k, ip[1] + k};
            float* op1b[2] = {op1[0] + k, op1[1] + k};
            float* op2b[2] = {op2[0] + k, op2[1] + k};
            e1.process(ip2, op1b, n - k); e2.process(ip2, op2b, n - k);
            continue;
        }
        const float* ip[2] = {in[0].data() + pos, in[1].data() + pos};
        float* op1[2] = {o1[0].data() + pos, o1[1].data() + pos};
        float* op2[2] = {o2[0].data() + pos, o2[1].data() + pos};
        e1.process(ip, op1, n);
        e2.process(ip, op2, n);
    }
    CHECK(sameBuf(o1, a), "interleaved instance differs from a solo render");
}

static void testState() {
    std::puts("state: round trip, older state -> neutral defaults, garbage rejected");
    sb::ParamSet s;
    for (const auto& p : sb::kParams) s.v[p.id] = p.min + 0.37 * (p.max - p.min);
    auto bytes = sb::saveState(s);
    sb::ParamSet r;
    CHECK(sb::loadState(bytes.data(), bytes.size(), r), "load failed");
    bool same = true;
    for (const auto& p : sb::kParams) if (sb::isStoredParam(p.id)) same &= r.v[p.id] == s.v[p.id];
    CHECK(same, "round trip changed values");
    // simulate an old version that only knew Shape and Strength
    std::vector<uint8_t> old;
    sb::detail::put32(old, sb::kStateMagic);
    sb::detail::put32(old, 1);
    sb::detail::put32(old, 3);
    auto rec = [&](uint32_t id, double v) { uint64_t b; std::memcpy(&b, &v, 8); sb::detail::put32(old, id); sb::detail::put64(old, b); };
    rec(sb::kShape, 1);
    rec(sb::kStrength, 40);
    rec(77, 123.0);  // an unknown future id is skipped
    CHECK(sb::loadState(old.data(), old.size(), r), "old state rejected");
    CHECK(r.v[sb::kShape] == 1 && r.v[sb::kStrength] == 40, "old values lost");
    CHECK(r.v[sb::kWidth] == 100 && r.v[sb::kLevelDrop] == 0 && r.v[sb::kWowDepth] == 0, "missing params are not neutral");
    uint8_t junk[20] = {1, 2, 3};
    CHECK(!sb::loadState(junk, sizeof junk, r), "garbage accepted");
}

int main() {
    testNullAndLatency();
    testBlockInvariance();
    testMono();
    testPitchCalibration();
    testSilenceAndLevel();
    testClicks();
    testEventsAndHold();
    testDeterminismAndInstances();
    testState();
    testLongHold();
    std::printf("\n%d checks, %d failed\n", gChecks, gFails);
    return gFails;
}
