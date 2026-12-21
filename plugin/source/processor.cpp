#include "processor.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

#include "ids.h"
#include "sb/presets.h"
#include "pluginterfaces/base/ibstream.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/ivstevents.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace SignalBuckle {

namespace {
bool readAll(IBStream* s, std::vector<uint8_t>& out) {
    uint8 buf[1024];
    for (int guard = 0; guard < 64; ++guard) {  // state is tiny; cap at 64 KB
        int32 got = 0;
        if (s->read(buf, sizeof buf, &got) != kResultOk && got <= 0) break;
        if (got <= 0) break;
        out.insert(out.end(), buf, buf + got);
    }
    return !out.empty();
}
}  // namespace

Processor::Processor() {
    setControllerClass(kControllerUID);
    for (auto& v : plain_) v.store(0.0);
    for (const auto& p : sb::kParams) plain_[p.id].store(p.def);
    // a fresh instance sounds like the first factory preset; the neutral defaults stay the
    // fallback for parameters missing from an older saved state (sb/state.h)
    plain_[sb::kMotionMode].store(2);
    plain_[sb::kDuration].store(1340);
}

tresult PLUGIN_API Processor::initialize(FUnknown* context) {
    tresult r = AudioEffect::initialize(context);
    if (r != kResultOk) return r;
    addAudioInput(STR16("Input"), SpeakerArr::kStereo);
    addAudioInput(STR16("Impact Sidechain"), SpeakerArr::kMono, kAux, 0);
    addAudioOutput(STR16("Output"), SpeakerArr::kStereo);
    addEventInput(STR16("Performance MIDI"), 1);
    return kResultOk;
}

tresult PLUGIN_API Processor::terminate() {
    stateTransfer_.clear_ui();
    return AudioEffect::terminate();
}

// mono -> mono or stereo -> stereo; mono is never widened to stereo
tresult PLUGIN_API Processor::setBusArrangements(SpeakerArrangement* inputs, int32 numIns, SpeakerArrangement* outputs,
                                                 int32 numOuts) {
    if ((numIns != 1 && numIns != 2) || numOuts != 1) return kResultFalse;
    // Some hosts negotiate a single width for all input buses (e.g. stereo main + stereo aux).
    // Accept both aux layouts; the detector itself still receives one mono signal.
    if (numIns == 2 && inputs[1] != SpeakerArr::kMono && inputs[1] != SpeakerArr::kStereo)
        return kResultFalse;
    const int32 ci = SpeakerArr::getChannelCount(inputs[0]), co = SpeakerArr::getChannelCount(outputs[0]);
    if (ci == co && (ci == 1 || ci == 2)) {
        getAudioInput(0)->setArrangement(inputs[0]);
        getAudioOutput(0)->setArrangement(outputs[0]);
        if (numIns == 2) getAudioInput(1)->setArrangement(inputs[1]);
        return kResultTrue;
    }
    return kResultFalse;
}

tresult PLUGIN_API Processor::canProcessSampleSize(int32 symbolicSampleSize) {
    return symbolicSampleSize == kSample32 ? kResultTrue : kResultFalse;
}

uint32 PLUGIN_API Processor::getLatencySamples() {
    const double sr = processSetup.sampleRate > 1000 ? processSetup.sampleRate : 48000.0;
    return uint32(std::lround(sb::Engine::kMotionLatencyMs * 0.001 * sr));
}

uint32 PLUGIN_API Processor::getTailSamples() { return getLatencySamples(); }

void Processor::applyAllToEngine() {
    for (const auto& p : sb::kParams)
        if (p.id != sb::kTrigger && p.id != sb::kHold) engine_.setParam(p.id, plain_[p.id].load());
}

void Processor::applyState(const sb::ParamSet& s) {
    for (const auto& p : sb::kParams)
        if (sb::isStoredParam(p.id)) engine_.setParam(p.id, s.v[p.id]);
}

tresult PLUGIN_API Processor::setActive(TBool state) {
    if (state) {
        int32 channels = 2;
        if (auto* bus = FCast<AudioBus>(audioOutputs.at(0))) channels = SpeakerArr::getChannelCount(bus->getArrangement());
        applyAllToEngine();
        stateTransfer_.accessTransferObject_rt([this](const sb::ParamSet& s) { applyState(s); });
        engine_.prepare(processSetup.sampleRate, channels, sb::Engine::kMotionLatencyMs);
        trigLast_ = holdLast_ = 0;
        wasPlaying_ = false;
        ownPos_ = expectedPos_ = 0;
        std::fill(std::begin(meterSent_), std::end(meterSent_), -1.0);  // resend all
    }
    return AudioEffect::setActive(state);
}

void Processor::applyChange(ParamID id, double normalized, int64 timelinePos) {
    if (id >= 0x10000) {
        id -= 0x10000;
        const uint64 key = uint64(std::max<int64>(0, timelinePos));
        if (id == sb::kTrigger) engine_.trigger(key, normalized);
        else engine_.impact(id, normalized, key);
        return;
    }
    const sb::ParamInfo* p = sb::findParam(id);
    if (!p) return;
    const double plain = sb::toPlain(*p, normalized);
    plain_[id].store(plain);
    const uint64 key = uint64(timelinePos < 0 ? 0 : timelinePos);
    if (id == sb::kTrigger) {
        if (normalized >= 0.5 && trigLast_ < 0.5) engine_.trigger(key);  // rising edge only
        trigLast_ = normalized;
    } else if (id == sb::kHold) {
        engine_.setHold(normalized >= 0.5, key);  // level
        holdLast_ = normalized;
    } else {
        engine_.setParam(id, plain);
    }
}

tresult PLUGIN_API Processor::process(ProcessData& data) {
    // a state restored by the host on another thread arrives here, lock-free
    stateTransfer_.accessTransferObject_rt([this](const sb::ParamSet& s) { applyState(s); });

    // gather every automation point of this block, ordered by sample offset
    numChanges_ = 0;
    if (IParameterChanges* pc = data.inputParameterChanges) {
        const int32 nq = pc->getParameterCount();
        for (int32 q = 0; q < nq; ++q) {
            IParamValueQueue* queue = pc->getParameterData(q);
            if (!queue || !sb::findParam(queue->getParameterId())) continue;
            const int32 np = queue->getPointCount();
            for (int32 i = 0; i < np && numChanges_ < int(changes_.size()); ++i) {
                int32 off = 0;
                ParamValue v = 0;
                if (queue->getPoint(i, off, v) != kResultOk) continue;
                changes_[numChanges_] = {off, numChanges_, queue->getParameterId(), v};
                ++numChanges_;
            }
        }
    }
    if (data.inputEvents) {
        for(int i=0;i<data.inputEvents->getEventCount() && numChanges_<int(changes_.size());++i) {
            Event event{};
            if(data.inputEvents->getEvent(i,event)!=kResultOk) continue;
            const bool on=event.type==Event::kNoteOnEvent && event.noteOn.velocity>0;
            if(event.type!=Event::kNoteOnEvent && event.type!=Event::kNoteOffEvent) continue;
            const int note=event.type==Event::kNoteOnEvent ? event.noteOn.pitch : event.noteOff.pitch;
            static constexpr uint32 ids[]={sb::kTrigger,sb::kHit,sb::kPush,sb::kBrake,sb::kFreeze,sb::kLetGo,sb::kShake};
            if(note<60 || note>66) continue;
            const uint32 id=ids[note-60];
            if(!on && id!=sb::kBrake && id!=sb::kFreeze) continue;
            changes_[numChanges_]={std::clamp(event.sampleOffset,0,std::max(0,data.numSamples-1)),
                numChanges_,0x10000+id,on ? double(event.noteOn.velocity) : 0.0};
            ++numChanges_;
        }
    }
    std::sort(changes_.begin(), changes_.begin()+numChanges_,[](const Change& a,const Change& b){
        return a.offset!=b.offset ? a.offset<b.offset : a.seq<b.seq;
    });

    // transport: a jump, loop or stop cancels running events so nothing stale replays
    int64 pos = ownPos_;
    bool playing = false;
    if (data.processContext) {
        playing = (data.processContext->state & ProcessContext::kPlaying) != 0;
        pos = data.processContext->projectTimeSamples;
        const bool jumped = playing && wasPlaying_ && pos != expectedPos_;
        if (jumped || playing != wasPlaying_) {
            engine_.cancelEvents();
            if (holdLast_ >= 0.5) engine_.setHold(true, uint64(pos < 0 ? 0 : pos));  // Hold lane still on here
        }
    }

    const int32 n = data.numSamples;
    int ci = 0;
    if (n > 0 && data.numInputs > 0 && data.numOutputs > 0 && data.inputs[0].channelBuffers32 &&
        data.outputs[0].channelBuffers32) {
        const int32 C = std::min({data.inputs[0].numChannels, data.outputs[0].numChannels, int32(engine_.numChannels())});
        float** in = data.inputs[0].channelBuffers32;
        float** out = data.outputs[0].channelBuffers32;
        const AudioBusBuffers* aux = data.numInputs > 1 ? &data.inputs[1] : nullptr;
        const auto auxChannel = [aux](int32 channel) -> const float* {
            return aux && channel < aux->numChannels && aux->channelBuffers32 &&
                !(aux->silenceFlags & (uint64(1) << channel)) ? aux->channelBuffers32[channel] : nullptr;
        };
        const float* auxL = auxChannel(0);
        const float* auxR = auxChannel(1);
        const bool stereoAux = aux && aux->numChannels > 1 && (auxL || auxR);
        int32 cur = 0;
        while (cur < n) {
            while (ci < numChanges_ && changes_[ci].offset <= cur) {
                applyChange(changes_[ci].id, changes_[ci].value, pos + std::max(0, changes_[ci].offset));
                ++ci;
            }
            int32 stop = n;
            if (ci < numChanges_ && changes_[ci].offset < n) stop = changes_[ci].offset;
            if (stereoAux) stop = std::min(stop, cur + int32(sidechainMono_.size()));
            const float* ip[2] = {in[0] + cur, in[C > 1 ? 1 : 0] + cur};
            float* op[2] = {out[0] + cur, out[C > 1 ? 1 : 0] + cur};
            const float* side = auxL ? auxL + cur : nullptr;
            if (stereoAux) {
                // Use the greater magnitude: panned or out-of-phase transients still trigger,
                // and a correlated stereo sidechain does not receive an artificial gain boost.
                for (int32 i = cur; i < stop; ++i) {
                    const float l = auxL ? std::abs(auxL[i]) : 0.f;
                    const float r = auxR ? std::abs(auxR[i]) : 0.f;
                    sidechainMono_[i - cur] = std::max(l, r);
                }
                side = sidechainMono_.data();
            }
            engine_.process(ip, op, stop - cur, side);
            cur = stop;
        }
        // any extra output channels (should not happen with our arrangements) are silenced
        for (int32 c = C; c < data.outputs[0].numChannels; ++c)
            std::fill(out[c], out[c] + n, 0.0f);
        data.outputs[0].silenceFlags = 0;
    }
    for (; ci < numChanges_; ++ci) applyChange(changes_[ci].id, changes_[ci].value, pos + changes_[ci].offset);

    ownPos_ += n;
    expectedPos_ = pos + n;
    wasPlaying_ = playing;
    sendMeters(data.outputParameterChanges, data.processContext ? playing : true);
    return kResultOk;
}

void Processor::sendMeters(IParameterChanges* out, bool playing) {
    if (!out) return;
    using S = sb::Engine::State;
    const S st = engine_.state();
    double progress = 0, state = 0;
    if (st == S::Run) {
        progress = engine_.eventProgress();
        state = engine_.eventHeld() ? 2 : 1;
    } else if (st == S::Return) {
        progress = 1.0 - engine_.returnProgress();
        state = 3;
    }
    if(engine_.param(sb::kMotionMode)>.5) {
        progress=engine_.motion().progress();
        state=engine_.motion().frozen() ? 2 : engine_.motion().active() ? 1 : 0;
    }
    const double v[kNumMeters] = {progress, state / 3.0,
                                  std::clamp((engine_.pitchCents() + 100.0) / 200.0, 0.0, 1.0),
                                   playing ? 1.0 : 0.0,
                                   std::clamp(engine_.motion().speed()/4,0.0,1.0),
                                   std::clamp((engine_.motion().offsetMs()+4000)/5500,0.0,1.0)};
    for (int i = 0; i < kNumMeters; ++i) {
        if (std::abs(v[i] - meterSent_[i]) < 1e-4) continue;  // send changes only
        int32 qi = 0;
        if (IParamValueQueue* q = out->addParameterData(kMeterProgress + i, qi)) {
            int32 pi = 0;
            q->addPoint(0, v[i], pi);
            meterSent_[i] = v[i];
        }
    }
}

tresult PLUGIN_API Processor::setState(IBStream* state) {
    if (!state) return kInvalidArgument;
    std::vector<uint8_t> bytes;
    readAll(state, bytes);
    auto s = std::make_unique<sb::ParamSet>();
    if (!sb::loadState(bytes.data(), bytes.size(), *s)) return kResultFalse;
    for (const auto& p : sb::kParams)
        if (sb::isStoredParam(p.id)) plain_[p.id].store(s->v[p.id]);
    stateTransfer_.transferObject_ui(std::move(s));
    return kResultOk;
}

tresult PLUGIN_API Processor::getState(IBStream* state) {
    if (!state) return kInvalidArgument;
    sb::ParamSet s;
    for (const auto& p : sb::kParams) s.v[p.id] = plain_[p.id].load();
    const auto bytes = sb::saveState(s);
    int32 written = 0;
    return state->write(const_cast<uint8_t*>(bytes.data()), int32(bytes.size()), &written) == kResultOk &&
                   written == int32(bytes.size())
               ? kResultOk
               : kResultFalse;
}

}  // namespace SignalBuckle
