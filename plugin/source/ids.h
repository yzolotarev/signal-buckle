#pragma once

#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/vst/vsttypes.h"

namespace SignalBuckle {

// Class IDs are frozen forever: changing them breaks every saved project and preset.
static const Steinberg::FUID kProcessorUID(0x5144A507, 0x668D4966, 0x8F8B70D9, 0x677ECA59);
static const Steinberg::FUID kControllerUID(0x704E9AE7, 0x6DF94847, 0x99E2597C, 0xE59257EA);

constexpr Steinberg::Vst::UnitID kAdvancedUnit = 1;

// Read-only, hidden display values the processor sends to the editor (output parameter changes).
// They describe the audio leaving the plug-in (after the latency), never control the sound and
// are not stored. IDs 100+ stay clear of the sound parameters in sb/params.h.
enum MeterId : Steinberg::Vst::ParamID {
    kMeterProgress = 100,  // arm position: 0 rest/start .. 1 end state (moves back during Return)
    kMeterState = 101,     // 0 Dry, 1 Effect, 2 Hold, 3 Return  (normalized = index / 3)
    kMeterPitch = 102,     // current pitch offset, -100..+100 cents -> 0..1
    kMeterPlaying = 103,   // 1 while the host transport runs (or no transport info)
    kMeterSpeed = 104,
    kMeterOffset = 105,
};
constexpr int kNumMeters = 6;

}  // namespace SignalBuckle

#define SB_VENDOR "Signal Buckle Project"
#define SB_URL ""
#define SB_EMAIL ""
#define SB_PLUGIN_NAME "Signal Buckle"
#define SB_VERSION_STR "0.2.0"
