#include "controller.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "ids.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/base/ustring.h"
#include "sb/params.h"
#include "sb/presets.h"
#include "sb/state.h"
#if SB_WITH_GUI
#include "editor.h"
#endif

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace SignalBuckle {

namespace {

// One class for every parameter: plain <-> normalized and readable text come from sb::kParams,
// so the host, the generic editor and the engine always agree on ranges and units.
class SbParameter : public Parameter {
public:
    SbParameter(const sb::ParamInfo& p, UnitID unit) : p_(p) {
        info.id = p.id;
        UString(info.title, 128).fromAscii(p.name);
        UString(info.shortTitle, 128).fromAscii(p.name);
        UString(info.units, 128).fromAscii(p.unit);
        info.stepCount = p.steps;
        info.defaultNormalizedValue = sb::toNormalized(p, p.def);
        info.unitId = unit;
        info.flags = ParameterInfo::kCanAutomate;
        if (p.scale == sb::Scale::List) info.flags |= ParameterInfo::kIsList;
        if (p.id == sb::kBypass) info.flags |= ParameterInfo::kIsBypass;
        valueNormalized = info.defaultNormalizedValue;
    }

    ParamValue toPlain(ParamValue n) const SMTG_OVERRIDE { return sb::toPlain(p_, n); }
    ParamValue toNormalized(ParamValue v) const SMTG_OVERRIDE { return sb::toNormalized(p_, v); }

    void toString(ParamValue n, String128 out) const SMTG_OVERRIDE {
        const double v = sb::toPlain(p_, n);
        char buf[64];
        const std::string u = p_.unit;
        if (p_.id == sb::kShape) std::snprintf(buf, sizeof buf, "%s", sb::shapeName(int(std::lround(v))));
        else if(p_.id==sb::kMotionMode) std::snprintf(buf,sizeof buf,"%s",sb::motionModeName(int(v)));
        else if(p_.id==sb::kGesture) std::snprintf(buf,sizeof buf,"%s",sb::gestureName(int(v)));
        else if(p_.id==sb::kSync) std::snprintf(buf,sizeof buf,"%s",v<.5 ? "Catch Up" : "Splice");
        else if (p_.id == sb::kTrigger || p_.id == sb::kHold || p_.id == sb::kBypass) std::snprintf(buf, sizeof buf, "%s", v >= 0.5 ? "On" : "Off");
        else if (u == "Hz" && v >= 1000) std::snprintf(buf, sizeof buf, "%.2f kHz", v / 1000.0);
        else if (u == "Hz" && v < 20) std::snprintf(buf, sizeof buf, "%.2f Hz", v);
        else if (u == "Hz") std::snprintf(buf, sizeof buf, "%.0f Hz", v);
        else if (u == "ms") std::snprintf(buf, sizeof buf, "%.0f ms", v);
        else if (u == "%") std::snprintf(buf, sizeof buf, "%.0f %%", v);
        else if (u == "dB") std::snprintf(buf, sizeof buf, "%.1f dB", v);
        else if (u == "cents") std::snprintf(buf, sizeof buf, "%.1f cents", v);
        else if (u == "x") std::snprintf(buf, sizeof buf, "%.3f x", v);
        else if (p_.steps==0) std::snprintf(buf, sizeof buf, "%.3f", v);
        else std::snprintf(buf, sizeof buf, "%.0f", v);
        UString(out, 128).fromAscii(buf);
    }

    bool fromString(const TChar* s, ParamValue& n) const SMTG_OVERRIDE {
        char a[128] = {};
        UString(const_cast<TChar*>(s), 128).toAscii(a, 128);
        std::string t = a;
        for (auto& ch : t) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        if(p_.id==sb::kMotionMode || p_.id==sb::kGesture || p_.id==sb::kSync) {
            const int count=p_.id==sb::kMotionMode ? 4 : p_.id==sb::kGesture ? 9 : 2;
            for(int i=0;i<count;++i) {
                std::string name=p_.id==sb::kMotionMode ? sb::motionModeName(i) :
                    p_.id==sb::kGesture ? sb::gestureName(i) : i==0 ? "Catch Up" : "Splice";
                for(auto& ch:name) ch=char(std::tolower(static_cast<unsigned char>(ch)));
                if(t==name) { n=sb::toNormalized(p_,i); return true; }
            }
        }
        if (p_.id == sb::kShape) {
            for (int i = 0; i < sb::kNumShapes; ++i) {
                std::string name = sb::shapeName(i);
                for (auto& ch : name) ch = char(std::tolower(static_cast<unsigned char>(ch)));
                if (t.find(name.substr(0, 4)) != std::string::npos) { n = sb::toNormalized(p_, i); return true; }
            }
        }
        if (t == "on") { n = 1; return true; }
        if (t == "off") { n = 0; return true; }
        char* end = nullptr;
        double v = std::strtod(t.c_str(), &end);
        if (end == t.c_str()) return false;
        if (t.find("khz") != std::string::npos) v *= 1000.0;
        n = sb::toNormalized(p_, v);
        return true;
    }

private:
    const sb::ParamInfo& p_;
};

}  // namespace

tresult PLUGIN_API Controller::initialize(FUnknown* context) {
    tresult r = EditControllerEx1::initialize(context);
    if (r != kResultOk) return r;
    String128 unitName;
    UString(unitName, 128).fromAscii("Advanced");
    addUnit(new Unit(unitName, kAdvancedUnit, kRootUnitId));
    for (const auto& p : sb::kParams) parameters.addParameter(new SbParameter(p, p.advanced ? kAdvancedUnit : kRootUnitId));
    // same start as the processor: the first factory preset (parameter defaults stay neutral)
    setParamNormalized(sb::kMotionMode,sb::toNormalized(*sb::findParam(sb::kMotionMode),2));
    setParamNormalized(sb::kDuration,sb::toNormalized(*sb::findParam(sb::kDuration),1340));

    // display values from the processor: read-only, hidden, not automatable, not stored
    const struct { MeterId id; const char* name; int32 steps; } meters[] = {
        {kMeterProgress, "Event Progress", 0}, {kMeterState, "Event State", 3},
        {kMeterPitch, "Pitch Offset", 0}, {kMeterPlaying, "Playing", 1},
        {kMeterSpeed, "Playback Speed", 0}, {kMeterOffset, "Timeline Displacement", 0}};
    for (const auto& m : meters) {
        String128 t;
        UString(t, 128).fromAscii(m.name);
        parameters.addParameter(t, nullptr, m.steps, 0.0, ParameterInfo::kIsReadOnly | ParameterInfo::kIsHidden,
                                m.id, kRootUnitId);
    }
    return kResultOk;
}

IPlugView* PLUGIN_API Controller::createView(FIDString name) {
#if SB_WITH_GUI
    const char* simple = std::getenv("SB_SIMPLE_UI");
    if (name && std::strcmp(name, ViewType::kEditor) == 0 && !(simple && simple[0] == '1'))
        return new Editor(this);
#else
    (void)name;
#endif
    return nullptr;
}

tresult PLUGIN_API Controller::setComponentState(IBStream* state) {
    if (!state) return kInvalidArgument;
    std::vector<uint8_t> bytes;
    uint8 buf[1024];
    for (int guard = 0; guard < 64; ++guard) {
        int32 got = 0;
        state->read(buf, sizeof buf, &got);
        if (got <= 0) break;
        bytes.insert(bytes.end(), buf, buf + got);
    }
    sb::ParamSet s;
    if (!sb::loadState(bytes.data(), bytes.size(), s)) return kResultFalse;
    for (const auto& p : sb::kParams)
        if (sb::isStoredParam(p.id)) setParamNormalized(p.id, sb::toNormalized(p, s.v[p.id]));
    return kResultOk;
}

}  // namespace SignalBuckle
