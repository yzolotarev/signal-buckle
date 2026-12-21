#pragma once

#include <array>
#include <atomic>

#include "ids.h"
#include "public.sdk/source/vst/utility/rttransfer.h"
#include "public.sdk/source/vst/vstaudioeffect.h"
#include "sb/engine.h"
#include "sb/state.h"

namespace SignalBuckle {

class Processor : public Steinberg::Vst::AudioEffect {
public:
    Processor();
    static Steinberg::FUnknown* createInstance(void*) {
        return static_cast<Steinberg::Vst::IAudioProcessor*>(new Processor);
    }

    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API terminate() SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setBusArrangements(Steinberg::Vst::SpeakerArrangement* inputs, Steinberg::int32 numIns,
                                                     Steinberg::Vst::SpeakerArrangement* outputs,
                                                     Steinberg::int32 numOuts) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API canProcessSampleSize(Steinberg::int32 symbolicSampleSize) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setActive(Steinberg::TBool state) SMTG_OVERRIDE;
    Steinberg::uint32 PLUGIN_API getLatencySamples() SMTG_OVERRIDE;
    Steinberg::uint32 PLUGIN_API getTailSamples() SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API process(Steinberg::Vst::ProcessData& data) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setState(Steinberg::IBStream* state) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API getState(Steinberg::IBStream* state) SMTG_OVERRIDE;

private:
    struct Change {
        Steinberg::int32 offset;
        Steinberg::int32 seq;
        Steinberg::Vst::ParamID id;
        double value;
    };
    void applyChange(Steinberg::Vst::ParamID id, double normalized, Steinberg::int64 timelinePos);
    void applyAllToEngine();
    void applyState(const sb::ParamSet& s);

    sb::Engine engine_;
    std::array<std::atomic<double>, sb::kParamCapacity> plain_;
    double trigLast_ = 0, holdLast_ = 0;
    std::array<Change, 4096> changes_{};
    int numChanges_ = 0;
    std::array<float, 512> sidechainMono_{};
    Steinberg::Vst::RTTransferT<sb::ParamSet> stateTransfer_;
    bool wasPlaying_ = false;
    double meterSent_[kNumMeters] = {-1, -1, -1, -1};  // last values sent to the editor
    void sendMeters(Steinberg::Vst::IParameterChanges* out, bool playing);
    Steinberg::int64 expectedPos_ = 0, ownPos_ = 0;
};

}  // namespace SignalBuckle
