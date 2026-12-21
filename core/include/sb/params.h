// Signal Buckle - parameter table shared by the engine, the VST3 wrapper and the tools.
// Parameter IDs are frozen: never renumber or reuse an ID. New parameters get new IDs and a
// neutral default, so an old project restores to the same sound (see state.h).
#pragma once

#include <cmath>
#include <algorithm>
#include <cstdint>
#include <array>
#include <string>

namespace sb {

enum ParamId : uint32_t {
    kShape = 0,         // choreography: Wavering Tail / Short Buckle / Signal Collapse
    kStrength = 1,      // %   scales every deviation from neutral
    kDuration = 2,      // ms  one Trigger event; in Hold: time to reach the held state
    kMix = 3,           // %   dry/effect
    kTrigger = 4,       // 0/1 rising edge fires one event
    kHold = 5,          // 0/1 level: effect holds while on (any length)
    kBypass = 6,        // 0/1
    kWowDepth = 10,     // cents
    kWowRate = 11,      // Hz
    kFlutterDepth = 12, // cents
    kFlutterRate = 13,  // Hz
    kIrregularity = 14, // %
    kBend = 15,         // cents, transient dip/rise at the start of an event
    kLowCut = 16,       // Hz
    kHighCut = 17,      // Hz
    kMidPush = 18,      // dB, broad bell around 1.2 kHz
    kWidth = 19,        // %   side gain target
    kLevelDrop = 20,    // dB
    kRelease = 21,      // ms  return to dry (short = splice, long = smooth)
    kOutputTrim = 22,   // dB
    kSeed = 23,         // integer, reproducible irregularity
    kMotionMode = 24,   // Legacy / Manual / Curve / Physics
    kGesture = 25,
    kSpeed = 26,
    kDepth = 27,
    kInertia = 28,
    kTension = 29,
    kDamping = 30,
    kChaos = 31,
    kAsymmetry = 32,
    kHit = 33,
    kPush = 34,
    kBrake = 35,
    kFreeze = 36,
    kLetGo = 37,
    kShake = 38,
    kSync = 39,
    kSidechain = 40,
    kThreshold = 41,
    kRetrigger = 42,
    kVelocity = 43,
    kReboundLo = 44,
    kReboundHi = 45,
    kCurveEntry = 46,
    kCurveCount = 60,
    kCurveTime0 = 160,  // 24 triples; IDs 100..105 are reserved for existing meters
};
inline constexpr int kCurvePoints = 24, kParamCapacity = 240;
inline bool isAction(uint32_t id) { return id >= kHit && id <= kShake; }
inline const char* gestureName(int n) {
    static const char* names[] = {"Launch", "Fall", "Speech", "Zip", "Shock", "Coast", "Strike", "Waver", "Custom"};
    return names[std::clamp(n, 0, 8)];
}
inline const char* motionModeName(int n) {
    static const char* names[] = {"Legacy", "Manual", "Curve", "Physics"};
    return names[std::clamp(n, 0, 3)];
}

enum class Scale : uint8_t { Linear, Log, List };

struct ParamInfo {
    ParamId id;
    const char* key;   // stable short name for presets / CLI
    const char* name;  // display name
    const char* unit;
    double min, max, def;
    Scale scale;
    int steps;         // 0 = continuous, otherwise number of steps (list size - 1)
    bool advanced;
};

enum Shape : int { kWaveringTail = 0, kShortBuckle = 1, kSignalCollapse = 2, kNumShapes = 3 };
inline const char* shapeName(int s) {
    static const char* n[] = {"Wavering Tail", "Short Buckle", "Signal Collapse"};
    return (s >= 0 && s < kNumShapes) ? n[s] : "?";
}

// Defaults are the NEUTRAL values for everything that shapes sound, so that a parameter missing
// from an old saved state restores as "no change". Factory presets (presets.h) set the sound.
inline constexpr ParamInfo kBaseParams[] = {
    {kShape, "shape", "Shape", "", 0, 2, 0, Scale::List, 2, false},
    {kStrength, "strength", "Strength", "%", 0, 100, 100, Scale::Linear, 0, false},
    {kDuration, "duration", "Duration", "ms", 50, 6000, 1200, Scale::Log, 0, false},
    {kMix, "mix", "Mix", "%", 0, 100, 100, Scale::Linear, 0, false},
    {kTrigger, "trigger", "Trigger", "", 0, 1, 0, Scale::Linear, 1, false},
    {kHold, "hold", "Hold", "", 0, 1, 0, Scale::Linear, 1, false},
    {kBypass, "bypass", "Bypass", "", 0, 1, 0, Scale::Linear, 1, false},
    {kWowDepth, "wow_depth", "Wow Depth", "cents", 0, 40, 0, Scale::Linear, 0, true},
    {kWowRate, "wow_rate", "Wow Rate", "Hz", 0.1, 3, 0.7, Scale::Log, 0, true},
    {kFlutterDepth, "flutter_depth", "Flutter Depth", "cents", 0, 20, 0, Scale::Linear, 0, true},
    {kFlutterRate, "flutter_rate", "Flutter Rate", "Hz", 3, 15, 6, Scale::Log, 0, true},
    {kIrregularity, "irregularity", "Irregularity", "%", 0, 100, 0, Scale::Linear, 0, true},
    {kBend, "bend", "Bend", "cents", -50, 50, 0, Scale::Linear, 0, true},
    {kLowCut, "low_cut", "Low Cut", "Hz", 20, 400, 20, Scale::Log, 0, true},
    {kHighCut, "high_cut", "High Cut", "Hz", 800, 20000, 20000, Scale::Log, 0, true},
    {kMidPush, "mid_push", "Mid Push", "dB", 0, 6, 0, Scale::Linear, 0, true},
    {kWidth, "width", "Width", "%", 0, 100, 100, Scale::Linear, 0, true},
    {kLevelDrop, "level_drop", "Level Drop", "dB", 0, 24, 0, Scale::Linear, 0, true},
    {kRelease, "release", "Release", "ms", 3, 500, 8, Scale::Log, 0, true},
    {kOutputTrim, "trim", "Output Trim", "dB", -24, 12, 0, Scale::Linear, 0, true},
    {kSeed, "seed", "Seed", "", 0, 999, 1, Scale::Linear, 999, true},
    {kMotionMode, "mode", "Playback Mode", "", 0, 3, 0, Scale::List, 3, false},
    {kGesture, "gesture", "Gesture", "", 0, 8, 0, Scale::List, 8, false},
    {kSpeed, "speed", "Speed", "x", 0, 4, 1, Scale::Linear, 0, false},
    {kDepth, "depth", "Depth", "%", 0, 100, 100, Scale::Linear, 0, false},
    {kInertia, "inertia", "Inertia", "ms", 10, 1000, 100, Scale::Log, 0, false},
    {kTension, "tension", "Tension", "Hz", .1, 10, 2, Scale::Log, 0, false},
    {kDamping, "damping", "Damping", "", .05, 2, .35, Scale::Log, 0, false},
    {kChaos, "chaos", "Chaos", "%", 0, 100, 0, Scale::Linear, 0, false},
    {kAsymmetry, "asymmetry", "Asymmetry", "%", -100, 100, 0, Scale::Linear, 0, false},
    {kHit, "hit", "Hit", "", 0, 1, 0, Scale::Linear, 1, false},
    {kPush, "push", "Push", "", 0, 1, 0, Scale::Linear, 1, false},
    {kBrake, "brake", "Brake", "", 0, 1, 0, Scale::Linear, 1, false},
    {kFreeze, "freeze", "Hold Speed", "", 0, 1, 0, Scale::Linear, 1, false},
    {kLetGo, "let_go", "Release Speed", "", 0, 1, 0, Scale::Linear, 1, false},
    {kShake, "shake", "Shake", "", 0, 1, 0, Scale::Linear, 1, false},
    {kSync, "sync", "Return", "", 0, 1, 0, Scale::List, 1, false},
    {kSidechain, "sidechain", "Sidechain Enabled", "", 0, 1, 0, Scale::Linear, 1, false},
    {kThreshold, "threshold", "Sidechain Threshold", "dB", -60, 0, -18, Scale::Linear, 0, false},
    {kRetrigger, "retrigger", "Sidechain Retrigger", "ms", 10, 1000, 60, Scale::Log, 0, false},
    {kVelocity, "velocity", "Impact Strength", "%", 0, 100, 100, Scale::Linear, 0, false},
    {kReboundLo, "rebound_start", "Rebound Start", "", 0, 1, 0, Scale::Linear, 0, true},
    {kReboundHi, "rebound_end", "Rebound End", "", 0, 1, 0, Scale::Linear, 0, true},
    {kCurveEntry, "curve_splice", "Curve Splice", "", 0, 2, 0, Scale::List, 2, true},
    {kCurveCount, "points", "Curve Points", "", 2, kCurvePoints, 2, Scale::Linear, kCurvePoints-2, true},
};
inline constexpr int kBaseParamCount = int(sizeof(kBaseParams) / sizeof(kBaseParams[0]));
inline constexpr int kNumParams = kBaseParamCount + 3 * kCurvePoints;
inline const auto kParams = [] {
    static std::array<std::string, 3 * kCurvePoints> keys, names;
    std::array<ParamInfo, kNumParams> out{};
    std::copy(std::begin(kBaseParams), std::end(kBaseParams), out.begin());
    for (int i = 0; i < kCurvePoints; ++i) {
        for (int j = 0; j < 3; ++j) {
            const int n = i * 3 + j;
            keys[n] = "point_" + std::to_string(i+1) + (j == 0 ? "_time" : j == 1 ? "_speed" : "_smooth");
            names[n] = "Point " + std::to_string(i+1) + (j == 0 ? " Time" : j == 1 ? " Speed" : " Smooth");
            out[kBaseParamCount+n] = {ParamId(kCurveTime0+n), keys[n].c_str(), names[n].c_str(),
                j == 1 ? "x" : "", 0, j == 1 ? 4.0 : 1.0, j == 0 ? (i ? 1.0 : 0.0) : 1.0,
                Scale::Linear, 0, true};
        }
    }
    return out;
}();

inline const ParamInfo* findParam(uint32_t id) {
    for (const auto& p : kParams)
        if (p.id == id) return &p;
    return nullptr;
}

inline double toNormalized(const ParamInfo& p, double plain) {
    if (plain <= p.min) return 0.0;
    if (plain >= p.max) return 1.0;
    if (p.scale == Scale::Log) return std::log(plain / p.min) / std::log(p.max / p.min);
    return (plain - p.min) / (p.max - p.min);
}

inline double toPlain(const ParamInfo& p, double norm) {
    norm = norm < 0 ? 0 : (norm > 1 ? 1 : norm);
    double v;
    if (p.scale == Scale::Log) v = p.min * std::exp(norm * std::log(p.max / p.min));
    else v = p.min + norm * (p.max - p.min);
    if (p.steps > 0) {  // snap discrete parameters to their steps
        double step = (p.max - p.min) / p.steps;
        v = p.min + std::round((v - p.min) / step) * step;
    }
    return v;
}

}  // namespace sb
