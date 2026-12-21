// Signal Buckle - record-style editor (VSTGUI, drawn in code; images: plugin/resources).
// The editor only edits host parameters and draws what the processor reports; it never touches
// the sound directly. The simple test UI is the host's generic editor (SB_SIMPLE_UI=1).
#pragma once

#include <chrono>
#include <vector>

#include "public.sdk/source/vst/vstguieditor.h"
#include "vstgui/lib/controls/icontrollistener.h"

namespace VSTGUI {
class CControl;
class COptionMenu;
}

namespace SignalBuckle {

namespace ui {
class RecordView;
class StateStrip;
class PresetMenu;
class MotionCanvas;
class XYPad;
}  // namespace ui

class Editor : public Steinberg::Vst::VSTGUIEditor, public VSTGUI::IControlListener {
public:
    static constexpr int kWidth = 1100, kHeight = 820;

    explicit Editor(Steinberg::Vst::EditController* controller);

    bool PLUGIN_API open(void* parent, const VSTGUI::PlatformType& platformType) SMTG_OVERRIDE;
    void PLUGIN_API close() SMTG_OVERRIDE;
    // refuse (instead of showing an empty window) when the editor could not open, e.g. a Linux
    // host without a run loop: the host then falls back to its generic editor
    Steinberg::tresult PLUGIN_API attached(void* parent, Steinberg::FIDString type) SMTG_OVERRIDE;

    // VSTGUI controls report edits here; only real parameter tags reach the host
    void valueChanged(VSTGUI::CControl* control) SMTG_OVERRIDE;
    void beginEdit(VSTGUI_INT32 index) SMTG_OVERRIDE;
    void endEdit(VSTGUI_INT32 index) SMTG_OVERRIDE;
    VSTGUI::CMessageResult notify(VSTGUI::CBaseObject* sender, const char* message) SMTG_OVERRIDE;

    // text for a parameter value, with units, as the host shows it
    std::string valueText(Steinberg::Vst::ParamID id, double normalized) const;
    double plain(uint32_t id) const;
    void setPlain(uint32_t id, double value);
    void selectGesture(int index);

private:
    void poll();  // timer: follow host changes and the processor's display values
    void applyPreset(int index);
    int matchingPreset() const;

    std::vector<VSTGUI::CControl*> paramControls_;
    ui::RecordView* record_ = nullptr;
    ui::StateStrip* states_ = nullptr;
    ui::PresetMenu* presetMenu_ = nullptr;
    ui::MotionCanvas* motionCanvas_ = nullptr;
    ui::XYPad* xy_ = nullptr;
    VSTGUI::COptionMenu* gestureMenu_ = nullptr;
    std::chrono::steady_clock::time_point lastPoll_{};
};

}  // namespace SignalBuckle
