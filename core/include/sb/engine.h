// Signal Buckle DSP engine. No dependency on VST3: the plugin, the offline renderer and the tests
// all drive this same class, so what the tests check is what the plugin plays.
//
// Signal graph (docs/TZ.md section 4):
//   input -> fractional delay read (pitch movement) -> HP 24 dB/oct / LP 12 dB/oct / soft mid bell -> M/S width + gain
//         -> linear mix with latency-aligned dry -> output trim -> bypass crossfade
//
// Events: Trigger (rising edge, one event of Duration then Release) and Hold (level: the preset
// shape runs for Duration, then holds its end state for any length until Hold goes off).
//
// Realtime rules: prepare() allocates; process(), setParam(), trigger(), setHold() and
// cancelEvents() never allocate, lock or do I/O. Everything is computed per sample, so the output
// does not depend on how the host splits blocks.
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <vector>

#include "params.h"
#include "motion.h"

namespace sb {

class Engine {
public:
    static constexpr int kMaxChannels = 2;
    static constexpr double kLatencyMs = 50.0;       // constant, reported to the host
    static constexpr double kMotionLatencyMs = 1500.0;
    static constexpr double kMaxExcursionMs = 45.0;  // pitch-movement delay travel around the latency point

    enum class State { Idle, Run, Return };
    enum Lane { kLaneWidth, kLaneHP, kLaneLP, kLaneMid, kLaneLevel, kLaneWow, kLaneFlutter, kLaneBend, kNumLanes };

    Engine();
    void prepare(double sampleRate, int numChannels, double latencyMs = kLatencyMs);
    void reset();                                      // clears audio state and events, keeps parameters
    int latencySamples() const { return d0_; }
    double sampleRate() const { return sr_; }
    int numChannels() const { return ch_; }

    // Control calls are LATENCY-ALIGNED: a call made before input sample n acts on the audio that
    // entered at n (it is applied when that audio reaches the output, latencySamples() later).
    // So a Trigger placed on a downbeat in the host hits that downbeat after delay compensation.
    void setParam(uint32_t id, double plain);  // plain (unnormalized) value
    double param(uint32_t id) const;           // value currently applied at the output

    // eventKey seeds the irregularity of that event; pass the timeline sample position so an event
    // sounds the same in realtime, offline render and after a reopen.
    void trigger(uint64_t eventKey, double velocity = 1);
    void impact(uint32_t action, double velocity, uint64_t eventKey);
    void setHold(bool on, uint64_t eventKey);
    // Transport jump / stop: the running event fades out over the last 10 ms of pre-jump audio
    // still in the latency buffer, so post-jump audio starts dry and nothing stale replays.
    void cancelEvents();

    void process(const float* const* in, float* const* out, int numFrames, const float* sidechain = nullptr);
    const Motion& motion() const { return motion_; }

    // Status (read on the audio thread after process; the plugin forwards it to the UI).
    State state() const { return state_; }
    bool holdGate() const { return holdGate_; }
    bool eventHeld() const { return held_; }
    double eventProgress() const;     // 0..1 through Duration; 1 while held at the end state
    double returnProgress() const { return state_ == State::Return ? std::min(1.0, rt_ / R_) : 0.0; }
    double effectAmount() const { return E_; }
    double pitchCents() const { return lastPitchCents_; }
    double delayOffsetMs() const { return m_ * 1000.0 / sr_; }
    const std::array<double, kNumLanes>& lanes() const { return amt_; }

    // Exposed for tests: the fresh-event shape curves (0..1 per lane) at time t of an event of length T.
    static void shapeAmounts(int shape, double tMs, double durMs, double out[kNumLanes]);

private:
    struct OnePole {
        double y = 0, c = 1;
        void setTime(double ms, double sr);
        double tick(double x) { y += c * (x - y); return y; }
    };
    struct Svf {  // Simper/Zavalishin TPT state-variable filter, stable under fast modulation
        double ic1 = 0, ic2 = 0;
        void clear() { ic1 = ic2 = 0; }
    };
    struct ValueNoise {  // smooth, reproducible pseudo-random signal in about [-1, 1]
        uint64_t s = 1;
        double p[4] = {0, 0, 0, 0};
        double pos = 0;
        void seed(uint64_t k);
        double next01();
        double tick(double rateHz, double sr);
    };

    enum CtlKind : uint8_t { kCtlParam, kCtlTrigger, kCtlHoldOn, kCtlHoldOff, kCtlCancel, kCtlNone, kCtlImpact };
    struct Ctl { uint64_t t; uint64_t key; double v; uint32_t id; CtlKind kind; };
    void push(const Ctl& c);
    void applyCtl(const Ctl& c);
    void doTrigger(uint64_t key, double velocity = 1);
    void doSetHold(bool on, uint64_t key);
    void doCancel();
    void startEvent(uint64_t key, bool held);
    void beginReturn(double releaseMs);
    void advanceEvent();
    void snapSmoothers(bool includeOutputStage);

    double sr_ = 48000;
    int ch_ = 2;
    int d0_ = 0;
    double mMax_ = 0;
    std::vector<float> buf_[kMaxChannels];
    uint32_t mask_ = 0, w_ = 0;

    double values_[kParamCapacity] = {};
    Motion motion_;
    double motionMix_ = 0;
    double sideEnvelope_ = 0, sideCooldown_ = 0;
    double sideEnabled_ = 0, sideThreshold_ = -18, sideRetrigger_ = 60;
    bool sideArmed_ = true;

    // latency-aligned control queue (fixed capacity, allocated in the constructor)
    std::vector<Ctl> q_;
    size_t qHead_ = 0, qCount_ = 0;
    uint64_t now_ = 0;  // index of the next input sample

    OnePole sStrength_, sMix_, sTrim_, sWowDepth_, sWowRate_, sFlDepth_, sFlRate_, sIrr_, sBend_,
        sLowCutLog_, sHighCutLog_, sMid_, sWidth_, sLevel_;
    double byp_ = 0, bypStep_ = 0;

    // event state
    State state_ = State::Idle;
    bool holdGate_ = false, held_ = false;
    int evShape_ = 0;
    double evDurSamples_ = 1, evDurMs_ = 1;
    double t_ = 0;              // samples since event start
    double blendLen_ = 1;
    std::array<double, kNumLanes> blendFrom_{}, retFrom_{}, amt_{};
    bool blending_ = false;
    double R_ = 1, rt_ = 0, xf_ = 1, Eret_ = 0;
    double E_ = 0, eStep_ = 0;

    // pitch movement
    double phW_ = 0, phF_ = 0, m_ = 0, leak_ = 0, pullCap_ = 0;
    ValueNoise nWowDepth_, nWowRate_, nFlDepth_, nFlRate_;
    double lastPitchCents_ = 0;

    // filters (per channel)
    Svf hp1_[kMaxChannels], hp2_[kMaxChannels], lp_[kMaxChannels], bell_[kMaxChannels];  // HP is 24 dB/oct
    double fNyqLimit_ = 20000;
};

}  // namespace sb
