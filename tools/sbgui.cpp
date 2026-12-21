// sbgui - opens the plug-in's own editor in an X11 window the way a Linux VST3 host does, runs the
// host side (run loop, audio blocks with a playing transport, automation from the editor, display
// values back to the controller) for a while and logs what the editor sent. Used by
// tests/gui_e2e.sh under a virtual X display together with xdotool and a screenshot tool.
//
// usage: sbgui PLUGIN.vst3 [options]
//   --seconds S             run time (default 10)
//   --runloop frame|context where the host offers its run loop: on the view's frame (most hosts)
//                           or on the factory host context (default frame); none: offer none
//   --wav IN.wav            audio to loop through the plug-in (default: a quiet test chord)
//   --dump                  print every parameter's value at the end
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <X11/keysym.h>
#include <poll.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "common/wav.h"
#include "pluginterfaces/base/keycodes.h"
#include "pluginterfaces/gui/iplugview.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivstcomponent.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "public.sdk/source/vst/hosting/hostclasses.h"
#include "public.sdk/source/vst/hosting/module.h"
#include "public.sdk/source/vst/hosting/parameterchanges.h"
#include "public.sdk/source/vst/hosting/plugprovider.h"
#include "sb/params.h"

using namespace Steinberg;
using namespace Steinberg::Vst;
using Clock = std::chrono::steady_clock;

namespace {

Clock::time_point t0 = Clock::now();
double now() { return std::chrono::duration<double>(Clock::now() - t0).count(); }
[[noreturn]] void die(const std::string& m) { std::fprintf(stderr, "sbgui: %s\n", m.c_str()); std::exit(1); }
bool sameIid(const TUID a, const TUID b) { return FUnknownPrivate::iidEqual(a, b); }

// ---- the host run loop (Linux::IRunLoop): fd handlers and timers, all on this thread ----
class RunLoop : public Linux::IRunLoop {
public:
    struct Ev { Linux::IEventHandler* h; int fd; };
    struct Tm { Linux::ITimerHandler* h; double interval, next; };
    std::vector<Ev> evs;
    std::vector<Tm> tms;

    tresult PLUGIN_API registerEventHandler(Linux::IEventHandler* h, Linux::FileDescriptor fd) override {
        if (!h) return kInvalidArgument;
        h->addRef();
        evs.push_back({h, fd});
        return kResultTrue;
    }
    tresult PLUGIN_API unregisterEventHandler(Linux::IEventHandler* h) override {
        for (auto it = evs.begin(); it != evs.end();)
            if (it->h == h) { it->h->release(); it = evs.erase(it); } else ++it;
        return kResultTrue;
    }
    tresult PLUGIN_API registerTimer(Linux::ITimerHandler* h, Linux::TimerInterval ms) override {
        if (!h) return kInvalidArgument;
        h->addRef();
        tms.push_back({h, ms / 1000.0, now() + ms / 1000.0});
        return kResultTrue;
    }
    tresult PLUGIN_API unregisterTimer(Linux::ITimerHandler* h) override {
        for (auto it = tms.begin(); it != tms.end();)
            if (it->h == h) { it->h->release(); it = tms.erase(it); } else ++it;
        return kResultTrue;
    }
    tresult PLUGIN_API queryInterface(const TUID id, void** obj) override {
        if (sameIid(id, Linux::IRunLoop::iid) || sameIid(id, FUnknown::iid)) { *obj = this; return kResultOk; }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1000; }  // lives for the whole process
    uint32 PLUGIN_API release() override { return 1000; }
};
RunLoop gLoop;
bool gOfferLoopOnFrame = true, gOfferLoopOnContext = false;

// host context; offers the run loop too in --runloop context
class Host : public HostApplication {
public:
    tresult PLUGIN_API queryInterface(const TUID id, void** obj) override {
        if (gOfferLoopOnContext && sameIid(id, Linux::IRunLoop::iid)) { *obj = &gLoop; return kResultOk; }
        return HostApplication::queryInterface(id, obj);
    }
};

// ---- the view's frame: resizes our window; offers the run loop in --runloop frame ----
class PlugFrame : public IPlugFrame {
public:
    Display* dpy = nullptr;
    Window win = 0;
    tresult PLUGIN_API resizeView(IPlugView* view, ViewRect* r) override {
        if (!view || !r) return kInvalidArgument;
        XResizeWindow(dpy, win, unsigned(r->getWidth()), unsigned(r->getHeight()));
        view->onSize(r);
        std::printf("t=%.3f resizeView %dx%d\n", now(), r->getWidth(), r->getHeight());
        return kResultTrue;
    }
    tresult PLUGIN_API queryInterface(const TUID id, void** obj) override {
        if (sameIid(id, IPlugFrame::iid) || sameIid(id, FUnknown::iid)) { *obj = static_cast<IPlugFrame*>(this); return kResultOk; }
        if (gOfferLoopOnFrame && sameIid(id, Linux::IRunLoop::iid)) { *obj = &gLoop; return kResultOk; }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1000; }
    uint32 PLUGIN_API release() override { return 1000; }
};

// ---- edits coming from the editor, queued for the next audio block like a host does ----
class Handler : public IComponentHandler, public IComponentHandler2 {
public:
    std::vector<std::pair<ParamID, double>> pending;
    tresult PLUGIN_API beginEdit(ParamID id) override { std::printf("t=%.3f begin id=%u\n", now(), id); return kResultOk; }
    tresult PLUGIN_API performEdit(ParamID id, ParamValue v) override {
        pending.push_back({id, v});
        std::printf("t=%.3f edit id=%u value=%.4f\n", now(), id, v);
        return kResultOk;
    }
    tresult PLUGIN_API endEdit(ParamID id) override { std::printf("t=%.3f end id=%u\n", now(), id); return kResultOk; }
    tresult PLUGIN_API restartComponent(int32 flags) override { std::printf("t=%.3f restart %d\n", now(), flags); return kResultOk; }
    tresult PLUGIN_API setDirty(TBool) override { return kResultOk; }
    tresult PLUGIN_API requestOpenEditor(FIDString) override { return kResultFalse; }
    tresult PLUGIN_API startGroupEdit() override { std::printf("t=%.3f group begin\n", now()); return kResultOk; }
    tresult PLUGIN_API finishGroupEdit() override { std::printf("t=%.3f group end\n", now()); return kResultOk; }
    tresult PLUGIN_API queryInterface(const TUID id, void** obj) override {
        if (sameIid(id, IComponentHandler::iid) || sameIid(id, FUnknown::iid)) { *obj = static_cast<IComponentHandler*>(this); return kResultOk; }
        if (sameIid(id, IComponentHandler2::iid)) { *obj = static_cast<IComponentHandler2*>(this); return kResultOk; }
        *obj = nullptr;
        return kNoInterface;
    }
    uint32 PLUGIN_API addRef() override { return 1000; }
    uint32 PLUGIN_API release() override { return 1000; }
};

// X key -> VST3 virtual key code (0: plain character)
int16 virtualKey(KeySym ks) {
    switch (ks) {
        case XK_Tab: case XK_ISO_Left_Tab: return KEY_TAB;
        case XK_Left: return KEY_LEFT;
        case XK_Right: return KEY_RIGHT;
        case XK_Up: return KEY_UP;
        case XK_Down: return KEY_DOWN;
        case XK_Page_Up: return KEY_PAGEUP;
        case XK_Page_Down: return KEY_PAGEDOWN;
        case XK_Home: return KEY_HOME;
        case XK_End: return KEY_END;
        case XK_space: return KEY_SPACE;
        case XK_Return: return KEY_RETURN;
        case XK_KP_Enter: return KEY_ENTER;
        case XK_Delete: return KEY_DELETE;
        case XK_BackSpace: return KEY_BACK;
        case XK_Escape: return KEY_ESCAPE;
        default: return 0;
    }
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) { std::puts("usage: sbgui PLUGIN.vst3 [--seconds S] [--runloop frame|context] [--wav IN.wav] [--dump]"); return 2; }
    const std::string pluginPath = argv[1];
    double seconds = 10;
    std::string wavPath;
    bool dump = false;
    for (int i = 2; i < argc; ++i) {
        const std::string a = argv[i];
        auto next = [&]() -> std::string { if (i + 1 >= argc) die("missing value after " + a); return argv[++i]; };
        if (a == "--seconds") seconds = std::atof(next().c_str());
        else if (a == "--runloop") { const std::string m = next(); gOfferLoopOnFrame = m == "frame"; gOfferLoopOnContext = m == "context"; }
        else if (a == "--wav") wavPath = next();
        else if (a == "--dump") dump = true;
        else die("unknown option " + a);
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);

    // ---- audio ----
    const double sr = 48000;
    const int32 B = 480;  // one block every 10 ms
    wav::Audio in;
    std::string err;
    if (!wavPath.empty() && !wav::read(wavPath, in, err)) die(err);
    if (in.ch.empty()) {
        in.sampleRate = sr;
        in.ch.assign(2, std::vector<float>(size_t(sr * 4)));
        for (size_t n = 0; n < in.ch[0].size(); ++n) {
            const double t = n / sr;
            const float v = float(0.08 * (std::sin(2 * M_PI * 220 * t) + std::sin(2 * M_PI * 277.2 * t) + std::sin(2 * M_PI * 329.6 * t)));
            in.ch[0][n] = v;
            in.ch[1][n] = float(0.08 * (std::sin(2 * M_PI * 221 * t) + std::sin(2 * M_PI * 330.5 * t)));
        }
    }
    while (in.ch.size() < 2) in.ch.push_back(in.ch[0]);
    const size_t N = in.ch[0].size();

    // ---- plug-in ----
    auto* host = new Host;  // never released: lives for the process
    PluginContextFactory::instance().setPluginContext(host);
    auto module = VST3::Hosting::Module::create(pluginPath, err);
    if (!module) die("cannot load " + pluginPath + ": " + err);
    const auto& factory = module->getFactory();
    factory.setHostContext(host);
    VST3::Hosting::ClassInfo audioClass;
    bool found = false;
    for (auto& ci : factory.classInfos())
        if (ci.category() == kVstAudioEffectClass) { audioClass = ci; found = true; break; }
    if (!found) die("no audio effect class");
    IPtr<PlugProvider> provider = owned(new PlugProvider(factory, audioClass, true));
    if (!provider->initialize()) die("plug-in failed to initialise");
    IPtr<IComponent> comp = provider->getComponentPtr();
    IPtr<IEditController> ctrl = provider->getControllerPtr();
    FUnknownPtr<IAudioProcessor> proc(comp);
    if (!comp || !ctrl || !proc) die("missing component/controller/processor");
    Handler handler;
    ctrl->setComponentHandler(&handler);

    SpeakerArrangement arr = SpeakerArr::kStereo;
    if (proc->setBusArrangements(&arr, 1, &arr, 1) != kResultTrue) die("bus arrangement refused");
    ProcessSetup ps{kRealtime, kSample32, B, sr};
    if (proc->setupProcessing(ps) != kResultOk) die("setupProcessing failed");
    comp->activateBus(kAudio, kInput, 0, true);
    comp->activateBus(kAudio, kOutput, 0, true);
    if (comp->setActive(true) != kResultOk) die("setActive failed");
    proc->setProcessing(true);

    // ---- window ----
    Display* dpy = XOpenDisplay(nullptr);
    if (!dpy) die("no X display (set DISPLAY)");
    const int scr = DefaultScreen(dpy);
    Window win = XCreateSimpleWindow(dpy, RootWindow(dpy, scr), 0, 0, 400, 300, 0, BlackPixel(dpy, scr), BlackPixel(dpy, scr));
    XSelectInput(dpy, win, KeyPressMask | KeyReleaseMask | StructureNotifyMask);
    XStoreName(dpy, win, "Signal Buckle (sbgui)");
    Atom wmDelete = XInternAtom(dpy, "WM_DELETE_WINDOW", False);
    XSetWMProtocols(dpy, win, &wmDelete, 1);
    XMapWindow(dpy, win);
    XSync(dpy, False);

    PlugFrame frame;
    frame.dpy = dpy;
    frame.win = win;
    IPtr<IPlugView> view = owned(ctrl->createView(ViewType::kEditor));
    if (!view) {
        std::printf("no editor: the host shows its generic editor\n");
        return 0;
    }
    if (view->isPlatformTypeSupported(kPlatformTypeX11EmbedWindowID) != kResultTrue) die("editor does not support X11 embedding");
    view->setFrame(&frame);
    ViewRect vr;
    view->getSize(&vr);
    XResizeWindow(dpy, win, unsigned(vr.getWidth()), unsigned(vr.getHeight()));
    XSync(dpy, False);
    if (view->attached(reinterpret_cast<void*>(win), kPlatformTypeX11EmbedWindowID) != kResultOk) {
        std::printf("attached() refused: the host would show its generic editor\n");
        view->setFrame(nullptr);
        return 3;
    }
    view->getSize(&vr);
    // Hosts map the embedded plug-in window; VSTGUI's X11 child does not map itself reliably.
    {
        ::Window rootRet = 0, parentRet = 0, *children = nullptr;
        unsigned int nChildren = 0;
        if (XQueryTree(dpy, win, &rootRet, &parentRet, &children, &nChildren) && children) {
            for (unsigned int i = 0; i < nChildren; ++i) XMapWindow(dpy, children[i]);
            XFree(children);
        }
        XSync(dpy, False);
    }
    std::printf("t=%.3f editor attached %dx%d (run loop via %s), window 0x%lx\n", now(), vr.getWidth(), vr.getHeight(),
                gOfferLoopOnFrame ? "frame" : gOfferLoopOnContext ? "context" : "none", (unsigned long)win);
    XSetInputFocus(dpy, win, RevertToParent, CurrentTime);

    // ---- run ----
    std::vector<float> ib[2] = {std::vector<float>(B), std::vector<float>(B)}, ob[2] = {std::vector<float>(B), std::vector<float>(B)};
    int64 pos = 0;
    double nextAudio = now();
    int lastState = -1;
    double lastProgressLog = -1;
    double meter[4] = {0, 0, 0.5, 0};
    bool quit = false;
    const double end = now() + seconds;
    while (!quit && now() < end) {
        // wait for X, plug-in fds, the next timer or the next audio block
        double deadline = std::min(end, nextAudio);
        for (auto& t : gLoop.tms) deadline = std::min(deadline, t.next);
        std::vector<pollfd> fds{{ConnectionNumber(dpy), POLLIN, 0}};
        for (auto& e : gLoop.evs) fds.push_back({e.fd, POLLIN, 0});
        const int timeout = std::max(0, int((deadline - now()) * 1000));
        if (!XPending(dpy)) poll(fds.data(), fds.size(), timeout);

        while (XPending(dpy)) {
            XEvent e;
            XNextEvent(dpy, &e);
            if (e.type == ClientMessage && Atom(e.xclient.data.l[0]) == wmDelete) quit = true;
            if (e.type == KeyPress || e.type == KeyRelease) {
                char buf[8] = {};
                KeySym ks = 0;
                XLookupString(&e.xkey, buf, sizeof buf, &ks, nullptr);
                const int16 vk = virtualKey(ks);
                char16 ch = vk ? 0 : char16(static_cast<unsigned char>(buf[0]));
                int16 mods = 0;
                if (e.xkey.state & ShiftMask) mods |= kShiftKey;
                if (e.xkey.state & ControlMask) mods |= kCommandKey;
                if (e.xkey.state & Mod1Mask) mods |= kAlternateKey;
                const tresult r = e.type == KeyPress ? view->onKeyDown(ch, vk, mods) : view->onKeyUp(ch, vk, mods);
                std::printf("t=%.3f key %s %s -> %s\n", now(), e.type == KeyPress ? "down" : "up", XKeysymToString(ks),
                            r == kResultTrue ? "used" : "not used");
            }
        }
        for (size_t i = 1; i < fds.size(); ++i)
            if (fds[i].revents & POLLIN) {
                const int fd = fds[i].fd;
                for (auto e : std::vector<RunLoop::Ev>(gLoop.evs))
                    if (e.fd == fd) e.h->onFDIsSet(fd);
            }
        const double tn = now();
        for (auto t : std::vector<RunLoop::Tm>(gLoop.tms))
            if (t.next <= tn) {
                for (auto& x : gLoop.tms) if (x.h == t.h) x.next = tn + t.interval;
                t.h->onTimer();
            }

        // audio blocks, catching up if the UI was busy
        while (now() >= nextAudio) {
            ParameterChanges inChanges(64), outChanges(16);
            int32 off = 0;
            for (auto& [id, v] : handler.pending) {  // in order, one sample apart, like a host
                int32 qi = 0, pi = 0;
                if (auto* q = inChanges.addParameterData(id, qi)) q->addPoint(std::min(off++, B - 1), v, pi);
            }
            handler.pending.clear();
            for (int c = 0; c < 2; ++c)
                for (int32 k = 0; k < B; ++k) ib[c][size_t(k)] = in.ch[size_t(c)][size_t((pos + k) % int64(N))];
            float* ip[2] = {ib[0].data(), ib[1].data()};
            float* op[2] = {ob[0].data(), ob[1].data()};
            AudioBusBuffers ibb{}, obb{};
            ibb.numChannels = 2; ibb.channelBuffers32 = ip;
            obb.numChannels = 2; obb.channelBuffers32 = op;
            ProcessContext ctx{};
            ctx.state = ProcessContext::kPlaying;
            ctx.sampleRate = sr;
            ctx.projectTimeSamples = pos;
            ProcessData d{};
            d.processMode = kRealtime; d.symbolicSampleSize = kSample32; d.numSamples = B;
            d.numInputs = 1; d.numOutputs = 1; d.inputs = &ibb; d.outputs = &obb;
            d.inputParameterChanges = &inChanges; d.outputParameterChanges = &outChanges; d.processContext = &ctx;
            if (proc->process(d) != kResultOk) die("process failed");
            // display values back to the controller (a host does this on the UI thread)
            for (int32 q = 0; q < outChanges.getParameterCount(); ++q) {
                IParamValueQueue* pq = outChanges.getParameterData(q);
                int32 o = 0;
                ParamValue v = 0;
                if (!pq || pq->getPointCount() <= 0 || pq->getPoint(pq->getPointCount() - 1, o, v) != kResultOk) continue;
                ctrl->setParamNormalized(pq->getParameterId(), v);
                if (pq->getParameterId() >= 100 && pq->getParameterId() < 104) meter[pq->getParameterId() - 100] = v;
            }
            const int st = int(std::lround(meter[1] * 3));
            static const char* names[] = {"Dry", "Effect", "Hold", "Return"};
            if (st != lastState || (st != 0 && now() - lastProgressLog > 0.25)) {
                std::printf("t=%.3f state=%s progress=%.3f pitch=%+.1f\n", now(), names[std::clamp(st, 0, 3)], meter[0],
                            meter[2] * 200 - 100);
                lastState = st;
                lastProgressLog = now();
            }
            pos += B;
            nextAudio += double(B) / sr;
        }
    }

    view->removed();
    view->setFrame(nullptr);
    view = nullptr;
    std::printf("t=%.3f editor closed, run loop handlers left: %zu fds, %zu timers\n", now(), gLoop.evs.size(), gLoop.tms.size());
    if (dump) {
        for (const auto& p : sb::kParams) {
            String128 s{};
            ctrl->getParamStringByValue(p.id, ctrl->getParamNormalized(p.id), s);
            char a[128] = {};
            for (int i = 0; i < 127 && s[i]; ++i) a[i] = char(s[i] < 128 ? s[i] : '?');
            std::printf("param %-14s %s\n", p.key, a);
        }
    }
    proc->setProcessing(false);
    comp->setActive(false);
    XDestroyWindow(dpy, win);
    XCloseDisplay(dpy);
    return 0;
}
