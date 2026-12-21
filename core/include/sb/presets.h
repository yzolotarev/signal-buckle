// Factory presets: the readable source of truth for the .vstpreset files (tools/make_presets).
// All values are TRIAL values (see docs/TZ.md section 3); none is approved by ear yet.
#pragma once

#include "params.h"

namespace sb {

struct PresetValue { ParamId id; double value; };

struct Preset {
    const char* name;
    const char* file;      // .vstpreset file stem
    PresetValue values[20];
    int count;
};

// Every preset lists every sound parameter, so loading one fully replaces the previous sound.
inline constexpr Preset kPresets[] = {
    {"Wavering Tail", "Wavering_Tail",
     {{kShape, kWaveringTail}, {kStrength, 100}, {kDuration, 1200}, {kMix, 100},
      {kWowDepth, 12}, {kWowRate, 0.7}, {kFlutterDepth, 4}, {kFlutterRate, 6}, {kIrregularity, 30},
      {kBend, 0}, {kLowCut, 180}, {kHighCut, 2800}, {kMidPush, 0}, {kWidth, 5}, {kLevelDrop, 10},
       {kRelease, 8}, {kOutputTrim, 0}, {kSeed, 1}, {kMotionMode, 0}},
     19},
    {"Short Buckle", "Short_Buckle",
     {{kShape, kShortBuckle}, {kStrength, 100}, {kDuration, 300}, {kMix, 100},
      {kWowDepth, 0}, {kWowRate, 0.7}, {kFlutterDepth, 0}, {kFlutterRate, 6}, {kIrregularity, 0},
      {kBend, -18}, {kLowCut, 20}, {kHighCut, 2400}, {kMidPush, 2.5}, {kWidth, 12}, {kLevelDrop, 10},
       {kRelease, 150}, {kOutputTrim, 0}, {kSeed, 1}, {kMotionMode, 0}},
     19},
    {"Signal Collapse (exp)", "Signal_Collapse_exp",
     {{kShape, kSignalCollapse}, {kStrength, 100}, {kDuration, 4000}, {kMix, 100},
      {kWowDepth, 0}, {kWowRate, 0.7}, {kFlutterDepth, 0}, {kFlutterRate, 6}, {kIrregularity, 0},
      {kBend, 0}, {kLowCut, 20}, {kHighCut, 1800}, {kMidPush, 0}, {kWidth, 5}, {kLevelDrop, 9},
       {kRelease, 80}, {kOutputTrim, 0}, {kSeed, 1}, {kMotionMode, 0}},
     19},
};
inline constexpr int kNumPresets = int(sizeof(kPresets) / sizeof(kPresets[0]));

}  // namespace sb
