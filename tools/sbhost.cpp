// sbhost - minimal offline VST3 host for testing the BUILT plug-in binary (not the engine directly).
// Loads SignalBuckle.vst3, sends automation as host parameter queues with sample offsets, provides
// a playing transport, and writes the output with the reported latency removed.
//
// usage: sbhost PLUGIN.vst3 IN.wav OUT.wav [options]
//   --mode realtime|offline   process mode (default offline)
//   --block N|random[:S]      block size (default 512)
//   --preset wavering|buckle|collapse, --set KEY=VALUE      initial values (sent at sample 0)
//   --trigger SEC             Trigger lane: 1 at SEC, back to 0 20 ms later
//   --hold A:B                Hold lane: 1 from A to B
//   --at SEC KEY=VALUE, --ramp A:B KEY=V0:V1                automation
//   --jump A:B                transport jumps at timeline A back/forward to timeline B (like a loop)
//   --reopen                  save the state, load it into a fresh instance, render with that one
//   --vstpreset FILE          load a .vstpreset into the instance before rendering
#include <algorithm>
#include <array>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <string>
#include <vector>

#include "common/wav.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "public.sdk/source/common/memorystream.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "public.sdk/source/vst/vstpresetfile.h"
#include "sb/params.h"
#include "sb/presets.h"
#include "public.sdk/source/vst/hosting/eventlist.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

struct Point { int64 at; ParamID id; double plain; };

[[noreturn]] void die(const std::string& m) { std::fprintf(stderr, "sbhost: %s\n", m.c_str()); std::exit(1); }

const sb::ParamInfo* byKey(const std::string& k) {
    for (const auto& p : sb::kParams) if (k == p.key) return &p;
    return nullptr;
}

struct Instance {
    IPtr<PlugProvider> provider;
    IPtr<IComponent> comp;
    IPtr<IEditController> ctrl;
    FUnknownPtr<IAudioProcessor> proc;
};

Instance makeInstance(const VST3::Hosting::PluginFactory& f, const VST3::Hosting::ClassInfo& ci) {
    Instance in;
    in.provider = owned(new PlugProvider(f, ci, true));
    if (!in.provider->initialize()) die("plug-in failed to initialise");
    in.comp = in.provider->getComponentPtr();
    in.ctrl = in.provider->getControllerPtr();
    in.proc = FUnknownPtr<IAudioProcessor>(in.comp);
    if (!in.comp || !in.ctrl || !in.proc) die("missing component/controller/processor");
    return in;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 4) { std::puts("usage: sbhost PLUGIN.vst3 IN.wav OUT.wav [options]  (see source header)"); return 2; }
    const std::string pluginPath = argv[1], inPath = argv[2], outPath = argv[3];
    wav::Audio in;
    std::string err;
    if (!wav::read(inPath, in, err)) die(err);
    if (in.ch.size() > 2) in.ch.resize(2);
    const int C = int(in.ch.size());
    const double sr = in.sampleRate;
    auto toS = [&](double sec) { return int64(sec * sr + 0.5); };

    std::map<ParamID, double> initial;
    std::vector<Point> pts;
    std::vector<std::pair<int64, int64>> jumps;
    std::string blockSpec = "512";
    int32 mode = kOffline;
    bool reopen = false;
    std::string presetFile;
    std::string sideFile;
    struct Midi { int64 at; int note; float velocity; };
    std::vector<Midi> midi;
    std::vector<std::pair<int64, int64>> holds;

    for (int i = 4; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) die(a + " needs a value"); return argv[++i]; };
        auto kv = [&](const std::string& s, const sb::ParamInfo*& p, std::string& v) {
            auto e = s.find('='); if (e == std::string::npos) die("bad KEY=VALUE " + s);
            p = byKey(s.substr(0, e)); if (!p) die("unknown key " + s); v = s.substr(e + 1);
        };
        const sb::ParamInfo* p; std::string v;
        if (a == "--mode") { std::string m = next(); mode = m == "realtime" ? kRealtime : kOffline; }
        else if (a == "--block") blockSpec = next();
        else if (a == "--preset") {
            std::string n = next();
            int idx = n == "wavering" ? 0 : n == "buckle" ? 1 : n == "collapse" ? 2 : -1;
            if (idx < 0) die("unknown preset " + n);
            for (int k = 0; k < sb::kPresets[idx].count; ++k) initial[sb::kPresets[idx].values[k].id] = sb::kPresets[idx].values[k].value;
        } else if (a == "--set") { kv(next(), p, v); initial[p->id] = std::atof(v.c_str()); }
        else if (a == "--trigger") { int64 t = toS(std::atof(next().c_str())); pts.push_back({t, sb::kTrigger, 1}); pts.push_back({t + toS(0.02), sb::kTrigger, 0}); }
        else if (a == "--hold") {
            std::string s = next(); auto c = s.find(':'); if (c == std::string::npos) die("--hold A:B");
            int64 t0 = toS(std::atof(s.substr(0, c).c_str())), t1 = toS(std::atof(s.substr(c + 1).c_str()));
            pts.push_back({t0, sb::kHold, 1}); pts.push_back({t1, sb::kHold, 0}); holds.push_back({t0, t1});
        } else if (a == "--at") { double t = std::atof(next().c_str()); kv(next(), p, v); pts.push_back({toS(t), p->id, std::atof(v.c_str())}); }
        else if (a == "--ramp") {
            std::string span = next(); kv(next(), p, v);
            auto c1 = span.find(':'), c2 = v.find(':'); if (c1 == std::string::npos || c2 == std::string::npos) die("--ramp A:B KEY=V0:V1");
            double t0 = std::atof(span.substr(0, c1).c_str()), t1 = std::atof(span.substr(c1 + 1).c_str());
            double v0 = std::atof(v.substr(0, c2).c_str()), v1 = std::atof(v.substr(c2 + 1).c_str());
            for (double t = t0; t <= t1 + 1e-9; t += 0.01) pts.push_back({toS(t), p->id, v0 + (t1 > t0 ? (t - t0) / (t1 - t0) : 1) * (v1 - v0)});
        } else if (a == "--jump") {
            std::string s = next(); auto c = s.find(':'); if (c == std::string::npos) die("--jump A:B");
            jumps.push_back({toS(std::atof(s.substr(0, c).c_str())), toS(std::atof(s.substr(c + 1).c_str()))});
        } else if (a == "--reopen") reopen = true;
        else if (a == "--vstpreset") presetFile = next();
        else if (a == "--sidechain") sideFile = next();
        else if (a == "--midi") {
            const std::string text=next(); double sec=0; int note=0; float vel=0;
            if(std::sscanf(text.c_str(),"%lf:%d:%f",&sec,&note,&vel)!=3 || sec<0 || note<0 || note>127 || vel<0 || vel>1)
                die("--midi SEC:NOTE:VELOCITY (zero velocity = note off)");
            midi.push_back({toS(sec),note,vel});
        }
        else die("unknown option " + a);
    }
    std::stable_sort(pts.begin(), pts.end(), [](const Point& x, const Point& y) { return x.at < y.at; });
    wav::Audio side;
    if(!sideFile.empty()) {
        if(!wav::read(sideFile,side,err)) die(err);
        if(side.sampleRate!=sr || (side.ch.size()!=1 && side.ch.size()!=2)) die("sidechain must be mono or stereo with the input sample rate");
    }

    // ---- load the module ----
    auto* host = new HostApplication;  // ref count starts at 1 and is never released: lives for the process
    PluginContextFactory::instance().setPluginContext(host);
    auto module = VST3::Hosting::Module::create(pluginPath, err);
    if (!module) die("cannot load " + pluginPath + ": " + err);
    const auto& factory = module->getFactory();
    VST3::Hosting::ClassInfo audioClass;
    bool found = false;
    for (auto& ci : factory.classInfos())
        if (ci.category() == kVstAudioEffectClass) { audioClass = ci; found = true; break; }
    if (!found) die("no audio effect class");

    auto setup = [&](Instance& x) {
        SpeakerArrangement arr = C == 2 ? SpeakerArr::kStereo : SpeakerArr::kMono;
        SpeakerArrangement inputs[]={arr,side.ch.size()==2 ? SpeakerArr::kStereo : SpeakerArr::kMono};
        if (x.proc->setBusArrangements(inputs, sideFile.empty()?1:2, &arr, 1) != kResultTrue) die("bus arrangement refused");
        ProcessSetup ps{mode, kSample32, 1024, sr};
        if (x.proc->setupProcessing(ps) != kResultOk) die("setupProcessing failed");
        x.comp->activateBus(kAudio, kInput, 0, true);
        if(!sideFile.empty()) x.comp->activateBus(kAudio,kInput,1,true);
        if(!midi.empty()) x.comp->activateBus(kEvent,kInput,0,true);
        x.comp->activateBus(kAudio, kOutput, 0, true);
        if (x.comp->setActive(true) != kResultOk) die("setActive failed");
        x.proc->setProcessing(true);
    };
    auto norm = [&](Instance& x, ParamID id, double plain) { return x.ctrl->plainParamToNormalized(id, plain); };
    auto flush = [&](Instance& x, const std::map<ParamID, double>& vals) {  // numSamples = 0: parameters only
        ParameterChanges changes(int32(vals.size()) + 1);
        for (auto& [id, v] : vals) {
            int32 qi = 0, pi = 0;
            if (auto* q = changes.addParameterData(id, qi)) q->addPoint(0, norm(x, id, v), pi);
        }
        ProcessData d{};
        d.processMode = mode; d.symbolicSampleSize = kSample32; d.numSamples = 0;
        d.inputParameterChanges = &changes;
        x.proc->process(d);
    };

    Instance inst = makeInstance(factory, audioClass);
    if (!presetFile.empty()) {  // like a host: load the preset into an inactive instance
        FILE* f = std::fopen(presetFile.c_str(), "rb");
        if (!f) die("cannot open " + presetFile);
        IPtr<MemoryStream> ms = owned(new MemoryStream);
        char b[4096];
        size_t n;
        int32 w;
        while ((n = std::fread(b, 1, sizeof b, f)) > 0) ms->write(b, int32(n), &w);
        std::fclose(f);
        int64 p0;
        ms->seek(0, IBStream::kIBSeekSet, &p0);
        if (!PresetFile::loadPreset(ms, FUID::fromTUID(audioClass.ID().data()), inst.comp, inst.ctrl))
            die("loadPreset failed for " + presetFile);
    }
    setup(inst);
    if (reopen) {
        flush(inst, initial);
        MemoryStream state;
        if (inst.comp->getState(&state) != kResultOk) die("getState failed");
        Instance fresh = makeInstance(factory, audioClass);
        int64 dummy;
        state.seek(0, IBStream::kIBSeekSet, &dummy);
        if (fresh.comp->setState(&state) != kResultOk) die("setState failed");
        state.seek(0, IBStream::kIBSeekSet, &dummy);
        if (fresh.ctrl->setComponentState(&state) != kResultOk) die("setComponentState failed");
        inst.proc->setProcessing(false);
        inst.comp->setActive(false);
        setup(fresh);
        inst = fresh;  // the old instance is released here
        initial.clear();
    }
    const int L = int(inst.proc->getLatencySamples());

    // ---- build the played timeline (segments between jumps) ----
    const int64 N = int64(in.frames());
    std::vector<std::pair<int64, int64>> segs;  // [from, to) on the timeline
    int64 cur = 0;
    for (auto& [at, to] : jumps) { segs.push_back({cur, at}); cur = to; }
    segs.push_back({cur, N + L});  // play L extra samples to flush the latency

    std::vector<std::vector<float>> out(C);
    std::vector<float> zero(1024, 0.0f), inBuf[2], outBuf[2];
    std::vector<float> sideBuf(1024);
    for (int c = 0; c < 2; ++c) { inBuf[c].resize(1024); outBuf[c].resize(1024); }
    std::mt19937 rng(1);
    const bool rnd = blockSpec.rfind("random", 0) == 0;
    if (rnd && blockSpec.size() > 7) rng.seed(unsigned(std::atoi(blockSpec.c_str() + 7)));
    const int fixed = rnd ? 0 : std::max(1, std::min(1024, std::atoi(blockSpec.c_str())));

    bool first = true;
    for (size_t s = 0; s < segs.size(); ++s) {
        int64 pos = segs[s].first;
        const int64 end = segs[s].second;
        bool segStart = true;
        while (pos < end) {
            const int32 bs = int32(std::min<int64>(rnd ? 1 + rng() % 1024 : fixed, end - pos));
            ParameterChanges changes(sb::kNumParams);
            EventList events;
            for(const auto& m:midi) if(m.at>=pos && m.at<pos+bs) {
                Event e{}; e.busIndex=0; e.sampleOffset=int32(m.at-pos);
                e.type=m.velocity>0 ? Event::kNoteOnEvent : Event::kNoteOffEvent;
                if(m.velocity>0) {
                    e.noteOn.channel=0; e.noteOn.pitch=int16(m.note); e.noteOn.velocity=m.velocity; e.noteOn.noteId=-1;
                } else {
                    e.noteOff.channel=0; e.noteOff.pitch=int16(m.note); e.noteOff.noteId=-1;
                }
                events.addEvent(e);
            }
            auto add = [&](ParamID id, int32 off, double plain) {
                int32 qi = 0, pi = 0;
                if (auto* q = changes.addParameterData(id, qi)) q->addPoint(off, norm(inst, id, plain), pi);
            };
            if (first) { for (auto& [id, v] : initial) add(id, 0, v); first = false; }
            if (segStart && s > 0) {  // after a jump a host re-sends the lane values at the new position
                bool holdOn = false;
                for (auto& [a, b] : holds) holdOn |= pos >= a && pos < b;
                add(sb::kHold, 0, holdOn ? 1 : 0);
            }
            segStart = false;
            for (auto& p : pts)
                if (p.at >= pos && p.at < pos + bs) add(p.id, int32(p.at - pos), p.plain);

            for (int c = 0; c < C; ++c)
                for (int32 k = 0; k < bs; ++k) inBuf[c][k] = pos + k < N ? in.ch[c][size_t(pos + k)] : 0.0f;
            Sample32* ip[2] = {inBuf[0].data(), inBuf[1].data()};
            Sample32* op[2] = {outBuf[0].data(), outBuf[1].data()};
            std::array<Sample32, 1024> sideR{};
            for(int32 k=0;k<bs;++k) {
                const bool valid=!sideFile.empty() && pos+k<int64(side.frames());
                sideBuf[k]=valid ? side.ch[0][size_t(pos+k)] : 0;
                if(valid && side.ch.size()==2) sideR[k]=side.ch[1][size_t(pos+k)];
            }
            Sample32* sp[]={sideBuf.data(), sideR.data()};
            AudioBusBuffers ib[2]{}, ob{};
            ib[0].numChannels = C; ib[0].channelBuffers32 = ip;
            ib[1].numChannels = int32(side.ch.size()); ib[1].channelBuffers32 = sp;
            ob.numChannels = C; ob.channelBuffers32 = op;
            ProcessContext ctx{};
            ctx.state = ProcessContext::kPlaying;
            ctx.sampleRate = sr;
            ctx.projectTimeSamples = pos;
            ProcessData d{};
            d.processMode = mode; d.symbolicSampleSize = kSample32; d.numSamples = bs;
            d.numInputs = sideFile.empty()?1:2; d.numOutputs = 1; d.inputs = ib; d.outputs = &ob;
            d.inputEvents=&events;
            d.inputParameterChanges = &changes; d.processContext = &ctx;
            if (inst.proc->process(d) != kResultOk) die("process failed");
            for (int c = 0; c < C; ++c) out[c].insert(out[c].end(), outBuf[c].begin(), outBuf[c].begin() + bs);
            pos += bs;
        }
    }
    inst.proc->setProcessing(false);
    inst.comp->setActive(false);

    wav::Audio o;
    o.sampleRate = sr;
    o.ch.resize(C);
    for (int c = 0; c < C; ++c) o.ch[c].assign(out[c].begin() + std::min<size_t>(out[c].size(), size_t(L)), out[c].end());
    if (!wav::writeFloat(outPath, o, err)) die(err);
    std::printf("latency %d samples, %zu frames written, mode %s\n", L, o.frames(), mode == kRealtime ? "realtime" : "offline");
    return 0;
}
