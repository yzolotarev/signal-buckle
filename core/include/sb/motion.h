#pragma once
#include <array>
#include "params.h"

namespace sb {

// Shape-preserving cubic interpolation. Fixed capacity; no allocation in audio callbacks.
struct SpeedCurve {
    struct Point { double t = 0, speed = 1, smooth = 1; };
    std::array<Point, kCurvePoints> points{};
    std::array<double, kCurvePoints> slopes{};
    int count = 2, gesture = 8, entry = 0; // entry: 1 front splice, 2 tail splice
    double duration = 1, reboundLo = 0, reboundHi = 0, correction = 0;
    void factory(int which);
    void custom(const double* params);
    void compile();
    double raw(double seconds) const;
    double integral() const; // integral of raw speed minus one, seconds
    double rate(double seconds) const;
};

class Motion {
public:
    void prepare(double sampleRate, double latencySamples);
    void reset();
    void trigger(const double* p, uint64_t key, double velocity = 1);
    void action(uint32_t id, double amount, const double* p, uint64_t key);
    void cancel();
    void tick(const double* p);
    void read(const float* const* buffers, uint32_t mask, uint32_t write, int channels,
              const double* dry, double* wet) const;
    double speed() const { return rate_; }
    double offsetMs() const { return offset_ * 1000 / sr_; }
    double progress() const { return active_ ? std::min(1.0, time_ / duration_) : 0; }
    bool active() const { return active_ || std::abs(u_) > 1e-5 || std::abs(offset_) > .01 || splice_ > 0; }
    bool frozen() const { return frozen_; }
    unsigned splices() const { return spliceCount_; }
private:
    void splice();
    static double sample(const float* b, uint32_t mask, double pos, double speed);
    SpeedCurve curve_;
    double sr_ = 48000, latency_ = 72000;
    double offset_ = 0, previousRate_ = 1, rate_ = 1;
    double oldOffset_ = 0, oldRate_ = 1, splice_ = 0;
    double u_ = 0, du_ = 0, manual_ = 1, heldSpeed_ = 1;
    double time_ = 0, duration_ = 1, depth_ = 1, curveMix_ = 1;
    double shakeTime_ = 0, shakePhase_ = 0, noise_ = 0, noiseTarget_ = 0, noiseTime_ = 0;
    uint64_t random_ = 1;
    bool active_ = false, frozen_ = false, brake_ = false, cancelling_ = false;
    bool firstFrame_ = false;
    int mode_ = 0;
    unsigned spliceCount_ = 0;
};
} // namespace sb
