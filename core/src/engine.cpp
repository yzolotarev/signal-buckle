#include "sb/engine.h"

#include <algorithm>
#include <cmath>

#if defined(__x86_64__) || defined(_M_X64) || defined(__SSE__)
#include <xmmintrin.h>
#define SB_HAVE_SSE 1
#endif

namespace sb {
namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kTwoPi = 2.0 * kPi;
const double kLog10Hz = std::log(10.0);  // neutral low-cut corner (below the 20 Hz parameter floor)

inline double clamp01(double x) { return x < 0.0 ? 0.0 : (x > 1.0 ? 1.0 : x); }
inline double ss(double x) { x = clamp01(x); return x * x * (3.0 - 2.0 * x); }  // smoothstep
inline double ramp(double t, double t0, double t1) {
    if (t1 <= t0) return t >= t0 ? 1.0 : 0.0;
    return ss((t - t0) / (t1 - t0));
}
inline double bump(double t, double t0, double tp, double t1) {  // 0 -> 1 at tp -> 0
    if (t <= t0 || t >= t1) return 0.0;
    return t < tp ? ramp(t, t0, tp) : 1.0 - ramp(t, tp, t1);
}
inline double dbToGain(double db) { return std::pow(10.0, db / 20.0); }

inline uint64_t splitmix(uint64_t& s) {
    uint64_t z = (s += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

struct DenormalGuard {  // flush-to-zero + denormals-are-zero for the duration of process()
#if SB_HAVE_SSE
    unsigned old;
    DenormalGuard() : old(_mm_getcsr()) { _mm_setcsr(old | 0x8040); }
    ~DenormalGuard() { _mm_setcsr(old); }
#endif
};

inline float hermite(float xm1, float x0, float x1, float x2, float t) {
    const float c1 = 0.5f * (x1 - xm1);
    const float c2 = xm1 - 2.5f * x0 + 2.0f * x1 - 0.5f * x2;
    const float c3 = 0.5f * (x2 - xm1) + 1.5f * (x0 - x1);
    return ((c3 * t + c2) * t + c1) * t + x0;
}

struct SvfCoef { double k, a1, a2, a3; };
inline SvfCoef svfCoef(double fc, double q, double sr) {
    const double g = std::tan(kPi * fc / sr);
    const double k = 1.0 / q;
    const double a1 = 1.0 / (1.0 + g * (g + k));
    return {k, a1, g * a1, g * g * a1};
}
inline void svfTick(double& ic1, double& ic2, const SvfCoef& c, double v0, double& lp, double& bp, double& hp) {
    const double v3 = v0 - ic2;
    const double v1 = c.a1 * ic1 + c.a2 * v3;
    const double v2 = ic2 + c.a2 * ic1 + c.a3 * v3;
    ic1 = 2.0 * v1 - ic1;
    ic2 = 2.0 * v2 - ic2;
    lp = v2;
    bp = v1;
    hp = v0 - c.k * v1 - v2;
}

// Soft ceiling for the effect path only: identity below 0.98, never above 1.0.
inline double ceilingSoft(double y) {
    constexpr double k = 0.98;
    const double a = std::fabs(y);
    if (a <= k) return y;
    const double s = k + (1.0 - k) * std::tanh((a - k) / (1.0 - k));
    return y < 0 ? -s : s;
}

}  // namespace

// ---------------------------------------------------------------------------------------------

void Engine::OnePole::setTime(double ms, double sr) { c = 1.0 - std::exp(-1.0 / (ms * 0.001 * sr)); }

void Engine::ValueNoise::seed(uint64_t k) {
    s = k;
    for (double& v : p) v = next01();
    pos = 0;
}
double Engine::ValueNoise::next01() { return double(splitmix(s) >> 11) * (2.0 / 9007199254740992.0) - 1.0; }
double Engine::ValueNoise::tick(double rateHz, double sr) {
    pos += rateHz / sr;
    while (pos >= 1.0) {
        pos -= 1.0;
        p[0] = p[1]; p[1] = p[2]; p[2] = p[3]; p[3] = next01();
    }
    const double t = pos;  // Catmull-Rom between p[1] and p[2]
    return p[1] + 0.5 * t * (p[2] - p[0] + t * (2.0 * p[0] - 5.0 * p[1] + 4.0 * p[2] - p[3] +
                                                 t * (3.0 * (p[1] - p[2]) + p[3] - p[0])));
}

// ---------------------------------------------------------------------------------------------

Engine::Engine() {
    for (const auto& p : kParams) values_[p.id] = p.def;
    q_.resize(8192);
    prepare(48000.0, 2);
}

void Engine::prepare(double sampleRate, int numChannels, double latencyMs) {
    sr_ = sampleRate > 1000.0 ? sampleRate : 48000.0;
    ch_ = std::clamp(numChannels, 1, kMaxChannels);
    d0_ = int(std::lround(std::max(kLatencyMs, latencyMs) * 0.001 * sr_));
    mMax_ = kMaxExcursionMs * 0.001 * sr_;
    const uint32_t need = uint32_t(d0_ + 4.0 * sr_ + 128);
    uint32_t size = 1;
    while (size < need) size <<= 1;
    mask_ = size - 1;
    for (auto& b : buf_) b.assign(size, 0.0f);

    for (OnePole* s : {&sStrength_, &sMix_, &sTrim_, &sWowDepth_, &sFlDepth_, &sBend_, &sLowCutLog_,
                       &sHighCutLog_, &sMid_, &sWidth_, &sLevel_})
        s->setTime(20.0, sr_);
    for (OnePole* s : {&sWowRate_, &sFlRate_, &sIrr_}) s->setTime(50.0, sr_);
    bypStep_ = 1.0 / (0.010 * sr_);
    eStep_ = 1.0 / (0.003 * sr_);
    leak_ = 1.0 / (8.0 * sr_);                          // delay offset relaxes over ~8 s
    pullCap_ = 1.0 - std::exp2(-10.0 / 1200.0);         // return pull never bends pitch past 10 cents
    fNyqLimit_ = std::min(22000.0, 0.45 * sr_);
    motion_.prepare(sr_, d0_);
    reset();
}

// Snap smoothed values to their targets. While no event runs the output is the dry signal, so
// snapping is inaudible and makes every event start from exact values, whatever happened before
// (realtime, offline, after a reopen). Trim and bypass shape the dry output and keep smoothing.
void Engine::snapSmoothers(bool includeOutputStage) {
    sStrength_.y = values_[kStrength] / 100.0;
    sMix_.y = values_[kMix] / 100.0;
    sWowDepth_.y = values_[kWowDepth];
    sWowRate_.y = values_[kWowRate];
    sFlDepth_.y = values_[kFlutterDepth];
    sFlRate_.y = values_[kFlutterRate];
    sIrr_.y = values_[kIrregularity] / 100.0;
    sBend_.y = values_[kBend];
    sLowCutLog_.y = std::log(values_[kLowCut]);
    sHighCutLog_.y = std::log(std::min(values_[kHighCut], fNyqLimit_));
    sMid_.y = values_[kMidPush];
    sWidth_.y = values_[kWidth] / 100.0;
    sLevel_.y = values_[kLevelDrop];
    if (includeOutputStage) {
        sTrim_.y = dbToGain(values_[kOutputTrim]);
        byp_ = values_[kBypass] >= 0.5 ? 1.0 : 0.0;
    }
}

void Engine::reset() {
    // parameter values still queued are applied at once (nothing is playing yet); events are dropped
    for (size_t i = 0; i < qCount_; ++i) {
        const Ctl& c = q_[(qHead_ + i) % q_.size()];
        if (c.kind == kCtlParam) values_[c.id] = c.v;
    }
    qHead_ = qCount_ = 0;
    now_ = 0;
    for (auto& b : buf_) std::fill(b.begin(), b.end(), 0.0f);
    w_ = 0;
    state_ = State::Idle;
    holdGate_ = held_ = blending_ = false;
    amt_.fill(0.0);
    E_ = 0;
    m_ = phW_ = phF_ = 0;
    lastPitchCents_ = 0;
    motion_.reset();
    motionMix_ = values_[kMotionMode] > .5 ? 1 : 0;
    sideEnvelope_ = sideCooldown_ = 0; sideArmed_ = true;
    sideEnabled_=values_[kSidechain]; sideThreshold_=values_[kThreshold]; sideRetrigger_=values_[kRetrigger];
    for (int c = 0; c < kMaxChannels; ++c) { hp1_[c].clear(); hp2_[c].clear(); lp_[c].clear(); bell_[c].clear(); }
    for (ValueNoise* n : {&nWowDepth_, &nWowRate_, &nFlDepth_, &nFlRate_}) n->seed(1);
    snapSmoothers(true);
}

// ---------------------------------------------------------------------------------------------
// Control queue: every call is stamped with the time its audio reaches the output.

void Engine::push(const Ctl& c) {
    if (qCount_ == q_.size()) {  // overflow (pathological automation density): apply the oldest now
        applyCtl(q_[qHead_]);
        qHead_ = (qHead_ + 1) % q_.size();
        --qCount_;
    }
    q_[(qHead_ + qCount_) % q_.size()] = c;
    ++qCount_;
}

void Engine::applyCtl(const Ctl& c) {
    switch (c.kind) {
        case kCtlParam: {
            const double old = values_[c.id];
            values_[c.id] = c.v;
            if (isAction(c.id) && values_[kMotionMode] > .5) {
                if (c.id == kFreeze || c.id == kBrake || (c.v >= .5 && old < .5)) {
                    if (c.id == kLetGo) values_[kSpeed] = 1;
                    motion_.action(c.id, c.v, values_, c.key);
                }
            }
            break;
        }
        case kCtlTrigger: doTrigger(c.key, c.v); break;
        case kCtlHoldOn: doSetHold(true, c.key); break;
        case kCtlHoldOff: doSetHold(false, c.key); break;
        case kCtlCancel: doCancel(); break;
        case kCtlNone: break;
        case kCtlImpact:
            if(values_[kMotionMode]>.5) {
                if(c.id==kLetGo && c.v>0) values_[kSpeed]=1;
                motion_.action(c.id, c.v, values_, c.key);
            }
            break;
    }
}

void Engine::setParam(uint32_t id, double plain) {
    const ParamInfo* p = findParam(id);
    if (!p || !std::isfinite(plain)) return;
    if(id==kSidechain) sideEnabled_=plain;
    if(id==kThreshold) sideThreshold_=std::clamp(plain,p->min,p->max);
    if(id==kRetrigger) sideRetrigger_=std::clamp(plain,p->min,p->max);
    push({now_ + uint64_t(d0_), now_, std::clamp(plain, p->min, p->max), id, kCtlParam});
}
void Engine::impact(uint32_t action, double velocity, uint64_t key) {
    if (isAction(action) && std::isfinite(velocity))
        push({now_ + uint64_t(d0_), key, std::clamp(velocity, 0.0, 1.0), action, kCtlImpact});
}

void Engine::trigger(uint64_t eventKey, double velocity) {
    if (std::isfinite(velocity))
        push({now_ + uint64_t(d0_), eventKey, std::clamp(velocity, 0.0, 1.0), 0, kCtlTrigger});
}

void Engine::setHold(bool on, uint64_t eventKey) {
    push({now_ + uint64_t(d0_), eventKey, 0, 0, on ? kCtlHoldOn : kCtlHoldOff});
}

void Engine::cancelEvents() {
    // fade during the last 10 ms of pre-jump audio that is still in the latency buffer
    const uint64_t fade = uint64_t(std::lround(0.012 * sr_));
    const uint64_t tc = now_ + uint64_t(d0_) - std::min<uint64_t>(fade, uint64_t(d0_));
    for (size_t i = 0; i < qCount_; ++i) {
        Ctl& c = q_[(qHead_ + i) % q_.size()];
        if (c.t <= tc) continue;
        if (c.kind == kCtlParam) c.t = tc;   // keep value changes, apply them with the cancel
        else c.kind = kCtlNone;             // events of the abandoned timeline never play
    }
    push({tc, 0, 0, 0, kCtlCancel});
}

double Engine::param(uint32_t id) const { return findParam(id) ? values_[id] : 0.0; }

// ---------------------------------------------------------------------------------------------
// Shape choreography. Every lane is an amount 0..1 (0 = neutral, 1 = the preset target).
// t >= dur means the end state, which Hold keeps for as long as it is on.

void Engine::shapeAmounts(int shape, double t, double T, double a[kNumLanes]) {
    t = std::min(t, T);
    switch (shape) {
        default:
        case kWaveringTail: {  // fast narrowing -> uneven, fading tail -> sudden opening (Release)
            const double A = std::min(15.0, 0.25 * T);
            const double atk = ramp(t, 0.0, A);
            a[kLaneWidth] = a[kLaneHP] = a[kLaneLP] = a[kLaneMid] = a[kLaneFlutter] = atk;
            a[kLaneWow] = ramp(t, 0.0, std::min(60.0, 0.5 * T));
            a[kLaneLevel] = T > A ? clamp01((t - A) / (T - A)) : 1.0;  // linear in dB over the tail
            a[kLaneBend] = bump(t, 0.0, std::min(60.0, 0.3 * T), std::min(220.0, 0.8 * T));
            break;
        }
        case kShortBuckle: {  // "puffed up -> buckled -> cut off", narrow tail remains
            const double rise = 0.43 * T;
            a[kLaneWidth] = a[kLaneMid] = a[kLaneWow] = ramp(t, 0.0, rise);
            a[kLaneBend] = bump(t, 0.25 * T, 0.55 * T, 0.85 * T);
            a[kLaneLP] = a[kLaneHP] = ramp(t, 0.30 * T, 0.70 * T);
            a[kLaneLevel] = ramp(t, 0.65 * T, 0.85 * T);
            a[kLaneFlutter] = ramp(t, 0.15 * T, 0.50 * T);
            break;
        }
        case kSignalCollapse: {  // highs go first, then level, stereo last
            const double a1 = std::min(10.0, 0.05 * T), a2 = std::min(140.0, 0.15 * T);
            // geometric midpoint of 20 kHz and 1.8 kHz is 6 kHz: "LPF 6 -> 1.8 kHz"
            const double lpA = t < a1 ? 0.5 * ss(t / a1) : 0.5 + 0.5 * ramp(t, a1, a2);
            a[kLaneLP] = a[kLaneHP] = a[kLaneMid] = lpA;
            a[kLaneLevel] = ramp(t, 0.25 * T, 0.55 * T);
            a[kLaneWidth] = ramp(t, 0.55 * T, 0.90 * T);
            a[kLaneWow] = a[kLaneFlutter] = ramp(t, 0.0, 0.1 * T);
            a[kLaneBend] = bump(t, 0.0, 0.1 * T, 0.25 * T);
            break;
        }
    }
}

void Engine::startEvent(uint64_t key, bool held) {
    const bool fromIdle = state_ == State::Idle;
    if (fromIdle) {
        blending_ = false;
        E_ = 0;
        m_ = phW_ = phF_ = 0;
        uint64_t s = (uint64_t(std::llround(values_[kSeed])) << 40) ^ key;
        const uint64_t base = splitmix(s);
        nWowDepth_.seed(base ^ 0x1111);
        nWowRate_.seed(base ^ 0x2222);
        nFlDepth_.seed(base ^ 0x3333);
        nFlRate_.seed(base ^ 0x4444);
    } else {  // overlap: start the new curve from the current values, no jump
        blendFrom_ = amt_;
        blending_ = true;
    }
    evShape_ = std::clamp(int(std::lround(values_[kShape])), 0, kNumShapes - 1);
    evDurMs_ = std::clamp(values_[kDuration], 50.0, 6000.0);
    evDurSamples_ = std::max(1.0, std::round(evDurMs_ * 0.001 * sr_));
    blendLen_ = std::max(1.0, 0.040 * sr_);
    t_ = 0;
    held_ = held;
    state_ = State::Run;
}

void Engine::beginReturn(double releaseMs) {
    state_ = State::Return;
    retFrom_ = amt_;
    R_ = std::max(1.0, std::round(releaseMs * 0.001 * sr_));
    const double xfMs = std::min(releaseMs, std::max(3.0, std::min(12.0, 0.5 * releaseMs)));
    xf_ = std::max(1.0, std::round(xfMs * 0.001 * sr_));
    rt_ = 0;
    Eret_ = E_;
    held_ = false;
    blending_ = false;
}

void Engine::doTrigger(uint64_t eventKey, double velocity) {
    if (values_[kMotionMode] > .5) { motion_.trigger(values_, eventKey, velocity); return; }
    if (holdGate_) return;  // Hold has priority
    startEvent(eventKey, false);
}

void Engine::doSetHold(bool on, uint64_t eventKey) {
    if (values_[kMotionMode] > .5) { motion_.action(kFreeze, on ? 1 : 0, values_, eventKey); return; }
    if (on == holdGate_) return;
    holdGate_ = on;
    if (on) {
        if (state_ == State::Run) held_ = true;  // a running Trigger event is kept, not restarted
        else startEvent(eventKey, true);
    } else if (state_ == State::Run) {
        beginReturn(values_[kRelease]);
    }
}

void Engine::doCancel() {
    motion_.cancel();
    holdGate_ = false;
    if (state_ != State::Idle) beginReturn(10.0);
}

double Engine::eventProgress() const {
    if (state_ == State::Run) return std::min(1.0, t_ / evDurSamples_);
    if (state_ == State::Return) return 1.0;
    return 0.0;
}

void Engine::advanceEvent() {
    switch (state_) {
        case State::Idle:
            E_ = 0;
            break;
        case State::Run: {
            double fresh[kNumLanes];
            shapeAmounts(evShape_, std::min(t_, evDurSamples_) * 1000.0 / sr_, evDurMs_, fresh);
            if (blending_) {
                const double k = 1.0 - ss(t_ / blendLen_);
                for (int i = 0; i < kNumLanes; ++i) amt_[i] = std::max(fresh[i], blendFrom_[i] * k);
                if (t_ >= blendLen_) blending_ = false;
            } else {
                for (int i = 0; i < kNumLanes; ++i) amt_[i] = fresh[i];
            }
            E_ = std::min(1.0, E_ + eStep_);
            t_ += 1.0;
            if (!held_ && t_ >= evDurSamples_) beginReturn(values_[kRelease]);
            break;
        }
        case State::Return: {
            const double s = ss(rt_ / R_);
            for (int i = 0; i < kNumLanes; ++i) amt_[i] = retFrom_[i] * (1.0 - s);
            const double fadeStart = R_ - xf_;
            E_ = rt_ < fadeStart ? Eret_ : Eret_ * (1.0 - ss((rt_ - fadeStart) / xf_));
            rt_ += 1.0;
            if (rt_ >= R_) {
                state_ = State::Idle;
                amt_.fill(0.0);
                E_ = 0;
            }
            break;
        }
    }
}

// ---------------------------------------------------------------------------------------------

void Engine::process(const float* const* in, float* const* out, int numFrames, const float* sidechain) {
    DenormalGuard guard;
    const int C = ch_;
    const double logNyq = std::log(fNyqLimit_);

    for (int n = 0; n < numFrames; ++n, ++now_) {
        for (int c = 0; c < C; ++c) {
            float x = in[c][n];
            if (!std::isfinite(x)) x = 0.0f;
            buf_[c][w_] = x;
        }

        // control due at this output sample (stamped latency samples after it was received)
        const bool wasIdle = state_ == State::Idle;
        while (qCount_ && q_[qHead_].t <= now_) {
            const Ctl c = q_[qHead_];
            qHead_ = (qHead_ + 1) % q_.size();
            --qCount_;
            applyCtl(c);
        }
        if (wasIdle) snapSmoothers(false);
        // Input-domain detector settings; resulting impacts receive the same latency as MIDI.
        if (sidechain && sideEnabled_ >= .5) {
            const double a = std::isfinite(sidechain[n]) ? std::abs(sidechain[n]) : 0;
            sideEnvelope_ = std::max(a, sideEnvelope_ * std::exp(-1.0/(.005*sr_)));
            const double threshold = dbToGain(sideThreshold_);
            if (sideEnvelope_ < threshold*.5) sideArmed_ = true;
            if (sideCooldown_ > 0) --sideCooldown_;
            if (sideArmed_ && sideCooldown_ <= 0 && sideEnvelope_ >= threshold) {
                impact(kHit, std::clamp(sideEnvelope_/threshold*.5, 0.0, 1.0), now_);
                sideArmed_ = false;
                sideCooldown_ = sideRetrigger_*.001*sr_;
            }
        }
        const bool bypassOn = values_[kBypass] >= 0.5;

        // smoothed parameters
        const double S = sStrength_.tick(values_[kStrength] / 100.0);
        const double mix = sMix_.tick(values_[kMix] / 100.0);
        const double trim = sTrim_.tick(dbToGain(values_[kOutputTrim]));
        const double wowDepth = sWowDepth_.tick(values_[kWowDepth]);
        const double wowRate = sWowRate_.tick(values_[kWowRate]);
        const double flDepth = sFlDepth_.tick(values_[kFlutterDepth]);
        const double flRate = sFlRate_.tick(values_[kFlutterRate]);
        const double irr = sIrr_.tick(values_[kIrregularity] / 100.0);
        const double bend = sBend_.tick(values_[kBend]);
        const double lowCutLog = sLowCutLog_.tick(std::log(values_[kLowCut]));
        const double highCutLog = sHighCutLog_.tick(std::log(std::min(values_[kHighCut], fNyqLimit_)));
        const double midDbTarget = sMid_.tick(values_[kMidPush]);
        const double width = sWidth_.tick(values_[kWidth] / 100.0);
        const double levelDrop = sLevel_.tick(values_[kLevelDrop]);
        if (bypassOn) byp_ = std::min(1.0, byp_ + bypStep_);
        else byp_ = std::max(0.0, byp_ - bypStep_);

        advanceEvent();

        // ---- pitch movement: cents -> rate of delay change, integrated (bounded) ----
        const double nwd = nWowDepth_.tick(0.9, sr_), nwr = nWowRate_.tick(0.6, sr_);
        const double nfd = nFlDepth_.tick(2.7, sr_), nfr = nFlRate_.tick(1.9, sr_);
        double p = 0.0;
        if (state_ != State::Idle) {
            const double wowC = amt_[kLaneWow] * S * wowDepth * (1.0 + 0.4 * irr * nwd);
            const double flC = amt_[kLaneFlutter] * S * flDepth * (1.0 + 0.4 * irr * nfd);
            const double bendC = amt_[kLaneBend] * S * bend;
            p = bendC + wowC * std::sin(kTwoPi * phW_) + flC * std::sin(kTwoPi * phF_);
            phW_ += wowRate * (1.0 + 0.3 * irr * nwr) / sr_;
            phF_ += flRate * (1.0 + 0.3 * irr * nfr) / sr_;
            phW_ -= std::floor(phW_);
            phF_ -= std::floor(phF_);
            m_ += 1.0 - std::exp2(p / 1200.0);  // read speed = 2^(cents/1200)
            m_ -= m_ * leak_;
            if (state_ == State::Return) m_ -= std::clamp(m_ / (0.3 * R_), -pullCap_, pullCap_);
            m_ = std::clamp(m_, -mMax_, mMax_);
        } else {
            m_ = phW_ = phF_ = 0.0;
        }
        lastPitchCents_ = p;

        const double rp = double(w_) - (double(d0_) + m_);
        const double rpf = std::floor(rp);
        const int32_t i0 = int32_t(rpf);
        const float frac = float(rp - rpf);
        const uint32_t dryIdx = (w_ - uint32_t(d0_)) & mask_;

        double dry[kMaxChannels], wet[kMaxChannels];
        for (int c = 0; c < C; ++c) {
            const float* b = buf_[c].data();
            dry[c] = b[dryIdx];
            wet[c] = hermite(b[uint32_t(i0 - 1) & mask_], b[uint32_t(i0) & mask_], b[uint32_t(i0 + 1) & mask_],
                             b[uint32_t(i0 + 2) & mask_], frac);
        }
        double motionWet[kMaxChannels];
        const float* rings[2] = {buf_[0].data(), buf_[1].data()};
        const bool motionOn = values_[kMotionMode] > .5;
        if (motionOn || motionMix_ > 0) {
            motion_.tick(values_);
            motion_.read(rings, mask_, w_, C, dry, motionWet);
        } else {
            for(int c=0;c<C;++c) motionWet[c]=dry[c];
        }
        motionMix_ += std::clamp((motionOn ? 1.0 : 0.0)-motionMix_, -1.0/(.012*sr_), 1.0/(.012*sr_));
        if(motionOn) lastPitchCents_ = 1200*std::log2(std::max(.0001,motion_.speed()));

        // ---- tone: HP (24 dB/oct) -> LP (12 dB/oct) -> soft mid bell (filters run always, so their state is warm) ----
        const double aHP = amt_[kLaneHP] * S, aLP = amt_[kLaneLP] * S;
        const double fHP = std::exp(kLog10Hz + aHP * (lowCutLog - kLog10Hz));
        const double fLP = std::exp(logNyq + aLP * (highCutLog - logNyq));
        // Low cut is 4th-order Butterworth (two sections): the Lennon tail loses ~40 dB below 200 Hz,
        // a 12 dB/oct slope only reached ~5 dB on test music (docs/REFERENCE_MEASUREMENTS.md)
        const SvfCoef cHP1 = svfCoef(std::min(fHP, fNyqLimit_), 0.54119610, sr_);
        const SvfCoef cHP2 = svfCoef(std::min(fHP, fNyqLimit_), 1.30656296, sr_);
        const SvfCoef cLP = svfCoef(fLP, 0.70710678, sr_);
        const double wHP = 1.0 - ss(aHP / 0.2), wLP = 1.0 - ss(aLP / 0.2);  // exact identity at neutral
        const double midDb = amt_[kLaneMid] * S * midDbTarget;
        const double A = std::pow(10.0, midDb / 40.0);
        const SvfCoef cBell = svfCoef(1200.0, 0.5 * A, sr_);
        const double bellGain = cBell.k * (A * A - 1.0);

        for (int c = 0; c < C; ++c) {
            double lpo, bp, hpo;
            double x = wet[c];
            svfTick(hp1_[c].ic1, hp1_[c].ic2, cHP1, x, lpo, bp, hpo);
            double h = hpo;
            svfTick(hp2_[c].ic1, hp2_[c].ic2, cHP2, h, lpo, bp, hpo);
            x = hpo + wHP * (x - hpo);
            const double xin = x;
            svfTick(lp_[c].ic1, lp_[c].ic2, cLP, xin, lpo, bp, hpo);
            x = lpo + wLP * (xin - lpo);
            svfTick(bell_[c].ic1, bell_[c].ic2, cBell, x, lpo, bp, hpo);
            wet[c] = x + bellGain * bp;
        }

        // ---- width (M/S) and level ----
        const double gain = dbToGain(-amt_[kLaneLevel] * S * levelDrop);
        if (C == 2) {
            const double side = 1.0 + amt_[kLaneWidth] * S * (width - 1.0);
            const double M = 0.5 * (wet[0] + wet[1]), Sd = 0.5 * (wet[0] - wet[1]) * side;
            wet[0] = M + Sd;
            wet[1] = M - Sd;
        }

        // ---- mix, trim, bypass ----
        const double me = E_ * mix;
        for (int c = 0; c < C; ++c) {
            double y = dry[c];
            if (me > 0.0) y += me * (ceilingSoft(wet[c] * gain) - dry[c]);
            const double playback = dry[c] + mix*(ceilingSoft(motionWet[c])-dry[c]);
            y += motionMix_*(playback-y);
            y *= trim;
            if (byp_ > 0.0) y += byp_ * (dry[c] - y);
            out[c][n] = float(y);
        }
        w_ = (w_ + 1) & mask_;
    }

    // NaN / runaway guard for filter states (cheap, once per block)
    for (int c = 0; c < C; ++c)
        for (Svf* f : {&hp1_[c], &hp2_[c], &lp_[c], &bell_[c]})
            if (!std::isfinite(f->ic1) || !std::isfinite(f->ic2) || std::fabs(f->ic1) > 1e6 || std::fabs(f->ic2) > 1e6)
                f->clear();
    if (!std::isfinite(m_)) m_ = 0;
}

}  // namespace sb
