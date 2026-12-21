#pragma once

#include "public.sdk/source/vst/vsteditcontroller.h"

namespace SignalBuckle {

class Controller : public Steinberg::Vst::EditControllerEx1 {
public:
    static Steinberg::FUnknown* createInstance(void*) {
        return static_cast<Steinberg::Vst::IEditController*>(new Controller);
    }
    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) SMTG_OVERRIDE;
    Steinberg::tresult PLUGIN_API setComponentState(Steinberg::IBStream* state) SMTG_OVERRIDE;
    // The record-style editor; nullptr (host generic editor) when built without it or with
    // the environment variable SB_SIMPLE_UI=1 (the simple test UI).
    Steinberg::IPlugView* PLUGIN_API createView(Steinberg::FIDString name) SMTG_OVERRIDE;
};

}  // namespace SignalBuckle
