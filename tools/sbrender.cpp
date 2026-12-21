// sbrender - offline renderer: WAV in -> Signal Buckle engine -> WAV out (latency removed).
// The same engine class the plugin uses, driven by events on the input's timeline.
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "common/wav.h"
#include "sb/engine.h"
#include "sb/presets.h"

namespace {

struct Ev {
    size_t at;
    int kind;  // 0 = param, 1 = trigger, 2 = hold on, 3 = hold off
    uint32_t id;
    double value;
};

void usage() {
    std::puts(
        "usage: sbrender IN.wav OUT.wav [options]\n"
        "  --preset NAME         wavering | buckle | collapse   (factory values)\n"
        "  --set KEY=VALUE       set a parameter (repeatable)\n"
        "  --trigger SEC         fire Trigger at SEC (repeatable)\n"
        "  --hold A:B            Hold on from A to B seconds (repeatable; B may be 'end')\n"
        "  --at SEC KEY=VALUE    automation point (repeatable)\n"
        "  --ramp A:B KEY=V0:V1  linear automation, a point every 10 ms (repeatable)\n"
        "  --block N|random[:S]  host block size (default 512)\n"
        "  --report FILE         write the exact parameters and events\n"
        "  --mono                downmix the input to one channel first\n"
        "keys:");
    for (const auto& p : sb::kParams) std::printf("  %-14s %s %g..%g %s\n", p.key, p.name, p.min, p.max, p.unit);
}

const sb::ParamInfo* byKey(const std::string& k) {
    for (const auto& p : sb::kParams)
        if (k == p.key) return &p;
    return nullptr;
}

bool parseKV(const std::string& s, const sb::ParamInfo*& p, std::string& val) {
    const auto eq = s.find('=');
    if (eq == std::string::npos) return false;
    p = byKey(s.substr(0, eq));
    val = s.substr(eq + 1);
    return p != nullptr;
}

}  // namespace

int main(int argc, char** argv) {
    if (argc < 3) { usage(); return 2; }
    const std::string inPath = argv[1], outPath = argv[2];
    wav::Audio in;
    std::string err;
    if (!wav::read(inPath, in, err)) { std::fprintf(stderr, "sbrender: %s\n", err.c_str()); return 1; }

    sb::Engine eng;
    std::vector<Ev> evs;
    std::string reportPath, blockSpec = "512";
    bool mono = false;
    const double sr = in.sampleRate;
    auto toS = [&](double sec) { return size_t(std::max(0.0, sec) * sr + 0.5); };

    for (int i = 3; i < argc; ++i) {
        std::string a = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 >= argc) { std::fprintf(stderr, "sbrender: %s needs a value\n", a.c_str()); std::exit(2); }
            return argv[++i];
        };
        const sb::ParamInfo* p;
        std::string val;
        if (a == "--preset") {
            std::string n = next();
            int idx = n == "wavering" ? 0 : n == "buckle" ? 1 : n == "collapse" ? 2 : -1;
            if (idx < 0) { std::fprintf(stderr, "sbrender: unknown preset %s\n", n.c_str()); return 2; }
            const auto& pr = sb::kPresets[idx];
            for (int k = 0; k < pr.count; ++k) eng.setParam(pr.values[k].id, pr.values[k].value);
        } else if (a == "--set") {
            if (!parseKV(next(), p, val)) { std::fprintf(stderr, "sbrender: bad --set\n"); return 2; }
            eng.setParam(p->id, std::atof(val.c_str()));
        } else if (a == "--trigger") {
            evs.push_back({toS(std::atof(next().c_str())), 1, 0, 0});
        } else if (a == "--hold") {
            std::string s = next();
            const auto c = s.find(':');
            if (c == std::string::npos) { std::fprintf(stderr, "sbrender: --hold A:B\n"); return 2; }
            evs.push_back({toS(std::atof(s.substr(0, c).c_str())), 2, 0, 0});
            if (s.substr(c + 1) != "end") evs.push_back({toS(std::atof(s.substr(c + 1).c_str())), 3, 0, 0});
        } else if (a == "--at") {
            const double t = std::atof(next().c_str());
            if (!parseKV(next(), p, val)) { std::fprintf(stderr, "sbrender: bad --at\n"); return 2; }
            evs.push_back({toS(t), 0, p->id, std::atof(val.c_str())});
        } else if (a == "--ramp") {
            std::string span = next();
            if (!parseKV(next(), p, val)) { std::fprintf(stderr, "sbrender: bad --ramp\n"); return 2; }
            const auto c1 = span.find(':'), c2 = val.find(':');
            if (c1 == std::string::npos || c2 == std::string::npos) { std::fprintf(stderr, "sbrender: --ramp A:B KEY=V0:V1\n"); return 2; }
            const double t0 = std::atof(span.substr(0, c1).c_str()), t1 = std::atof(span.substr(c1 + 1).c_str());
            const double v0 = std::atof(val.substr(0, c2).c_str()), v1 = std::atof(val.substr(c2 + 1).c_str());
            for (double t = t0; t <= t1 + 1e-9; t += 0.01) {
                const double x = t1 > t0 ? (t - t0) / (t1 - t0) : 1.0;
                evs.push_back({toS(t), 0, p->id, v0 + x * (v1 - v0)});
            }
        } else if (a == "--block") {
            blockSpec = next();
        } else if (a == "--report") {
            reportPath = next();
        } else if (a == "--mono") {
            mono = true;
        } else {
            std::fprintf(stderr, "sbrender: unknown option %s\n", a.c_str());
            usage();
            return 2;
        }
    }

    if (mono && in.ch.size() > 1) {
        std::vector<float> m(in.frames());
        for (size_t n = 0; n < m.size(); ++n) {
            double s = 0;
            for (auto& c : in.ch) s += c[n];
            m[n] = float(s / in.ch.size());
        }
        in.ch.assign(1, m);
    }
    if (in.ch.size() > 2) in.ch.resize(2);
    const int C = int(in.ch.size());
    // prepare() first applies queued initial parameter values.
    eng.prepare(sr, C);
    if (eng.param(sb::kMotionMode) > .5) eng.prepare(sr, C, sb::Engine::kMotionLatencyMs);
    std::vector<double> initial;
    for (const auto& p : sb::kParams) initial.push_back(eng.param(p.id));
    const int L = eng.latencySamples();
    std::stable_sort(evs.begin(), evs.end(), [](const Ev& x, const Ev& y) { return x.at < y.at; });

    const size_t N = in.frames(), total = N + size_t(L);
    std::vector<std::vector<float>> src(C, std::vector<float>(total, 0.0f)), dst(C, std::vector<float>(total, 0.0f));
    for (int c = 0; c < C; ++c) std::copy(in.ch[c].begin(), in.ch[c].end(), src[c].begin());

    std::mt19937 rng(1234);
    bool randomBlocks = blockSpec.rfind("random", 0) == 0;
    if (randomBlocks && blockSpec.size() > 7) rng.seed(unsigned(std::atoi(blockSpec.c_str() + 7)));
    const int fixedBlock = randomBlocks ? 0 : std::max(1, std::atoi(blockSpec.c_str()));

    size_t pos = 0, ei = 0;
    const float* ip[2];
    float* op[2];
    while (pos < total) {
        size_t block = randomBlocks ? size_t(1 + rng() % 1024) : size_t(fixedBlock);
        size_t end = std::min(total, pos + block);
        // sub-blocks split at event sample positions (what a VST3 host's sample offsets give)
        while (pos < end) {
            while (ei < evs.size() && evs[ei].at <= pos) {
                const Ev& e = evs[ei++];
                if (e.kind == 0) eng.setParam(e.id, e.value);
                else if (e.kind == 1) eng.trigger(e.at);
                else eng.setHold(e.kind == 2, e.at);
            }
            size_t stop = end;
            if (ei < evs.size() && evs[ei].at < stop) stop = evs[ei].at;
            for (int c = 0; c < C; ++c) { ip[c] = src[c].data() + pos; op[c] = dst[c].data() + pos; }
            eng.process(ip, op, int(stop - pos));
            pos = stop;
        }
    }

    wav::Audio out;
    out.sampleRate = sr;
    out.ch.resize(C);
    for (int c = 0; c < C; ++c) out.ch[c].assign(dst[c].begin() + L, dst[c].end());
    if (!wav::writeFloat(outPath, out, err)) { std::fprintf(stderr, "sbrender: %s\n", err.c_str()); return 1; }

    if (!reportPath.empty()) {
        FILE* f = std::fopen(reportPath.c_str(), "w");
        if (f) {
            std::fprintf(f, "input %s\noutput %s\nsample_rate %.0f\nchannels %d\nlatency_samples %d (removed)\nblock %s\n",
                         inPath.c_str(), outPath.c_str(), sr, C, L, blockSpec.c_str());
            for (int i = 3; i < argc; ++i) std::fprintf(f, "%s%s", i > 3 ? " " : "# args: ", argv[i]);
            std::fprintf(f, "\n\n# parameters at the start\n");
            for (int k = 0; k < sb::kNumParams; ++k)
                std::fprintf(f, "%-14s %g %s\n", sb::kParams[k].key, initial[k], sb::kParams[k].unit);
            std::fprintf(f, "\n\n# events (seconds)\n");
            for (const auto& e : evs) {
                const double t = double(e.at) / sr;
                if (e.kind == 1) std::fprintf(f, "%.4f trigger\n", t);
                else if (e.kind == 2) std::fprintf(f, "%.4f hold on\n", t);
                else if (e.kind == 3) std::fprintf(f, "%.4f hold off\n", t);
            }
            std::fprintf(f, "\n# automation points: see args; parameter values at the end of the render\n");
            for (const auto& p : sb::kParams) std::fprintf(f, "%-14s %g %s\n", p.key, eng.param(p.id), p.unit);
            std::fclose(f);
        }
    }
    return 0;
}
