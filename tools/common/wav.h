// Minimal WAV reader/writer for the offline tools and tests (not used by the plugin).
// Reads PCM 16/24/32-bit and IEEE float 32/64 (incl. WAVE_FORMAT_EXTENSIBLE); writes float32.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace wav {

struct Audio {
    double sampleRate = 48000;
    std::vector<std::vector<float>> ch;  // ch[c][n]
    size_t frames() const { return ch.empty() ? 0 : ch[0].size(); }
};

inline uint32_t rd32(const uint8_t* p) { return p[0] | (p[1] << 8) | (p[2] << 16) | (uint32_t(p[3]) << 24); }
inline uint16_t rd16(const uint8_t* p) { return uint16_t(p[0] | (p[1] << 8)); }

inline bool read(const std::string& path, Audio& a, std::string& err) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) { err = "cannot open " + path; return false; }
    std::vector<uint8_t> d;
    uint8_t tmp[65536];
    size_t n;
    while ((n = std::fread(tmp, 1, sizeof tmp, f)) > 0) d.insert(d.end(), tmp, tmp + n);
    std::fclose(f);
    if (d.size() < 12 || std::memcmp(d.data(), "RIFF", 4) || std::memcmp(d.data() + 8, "WAVE", 4)) { err = "not a WAV file"; return false; }
    uint16_t fmt = 0, chans = 0, bits = 0;
    uint32_t sr = 0;
    const uint8_t* pcm = nullptr;
    size_t pcmLen = 0;
    for (size_t pos = 12; pos + 8 <= d.size();) {
        const uint32_t len = rd32(&d[pos + 4]);
        const uint8_t* body = &d[pos + 8];
        const size_t avail = d.size() - (pos + 8);
        if (!std::memcmp(&d[pos], "fmt ", 4) && len >= 16) {
            fmt = rd16(body); chans = rd16(body + 2); sr = rd32(body + 4); bits = rd16(body + 14);
            if (fmt == 0xFFFE && len >= 26) fmt = rd16(body + 24);
        } else if (!std::memcmp(&d[pos], "data", 4)) {
            pcm = body;
            pcmLen = len < avail ? len : avail;
        }
        pos += 8 + size_t(len) + (len & 1);
    }
    if (!pcm || !chans || !sr) { err = "missing fmt/data chunk"; return false; }
    const int bps = bits / 8;
    if (!((fmt == 1 && (bits == 16 || bits == 24 || bits == 32)) || (fmt == 3 && (bits == 32 || bits == 64)))) {
        err = "unsupported sample format"; return false;
    }
    const size_t frames = pcmLen / (size_t(bps) * chans);
    a.sampleRate = sr;
    a.ch.assign(chans, std::vector<float>(frames));
    for (size_t i = 0; i < frames; ++i)
        for (int c = 0; c < chans; ++c) {
            const uint8_t* s = pcm + (i * chans + c) * bps;
            float v = 0;
            if (fmt == 3 && bits == 32) std::memcpy(&v, s, 4);
            else if (fmt == 3) { double dv; std::memcpy(&dv, s, 8); v = float(dv); }
            else if (bits == 16) v = int16_t(rd16(s)) / 32768.0f;
            else if (bits == 24) v = float(int32_t((uint32_t(s[0]) << 8) | (uint32_t(s[1]) << 16) | (uint32_t(s[2]) << 24)) / 2147483648.0);
            else v = float(int32_t(rd32(s)) / 2147483648.0);
            a.ch[c][i] = v;
        }
    return true;
}

inline bool writeFloat(const std::string& path, const Audio& a, std::string& err) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) { err = "cannot write " + path; return false; }
    const uint32_t C = uint32_t(a.ch.size()), N = uint32_t(a.frames()), sr = uint32_t(a.sampleRate + 0.5);
    const uint32_t dataLen = N * C * 4;
    auto w32 = [&](uint32_t x) { std::fwrite(&x, 4, 1, f); };
    auto w16 = [&](uint16_t x) { std::fwrite(&x, 2, 1, f); };
    std::fwrite("RIFF", 1, 4, f); w32(36 + dataLen); std::fwrite("WAVE", 1, 4, f);
    std::fwrite("fmt ", 1, 4, f); w32(16); w16(3); w16(uint16_t(C)); w32(sr); w32(sr * C * 4); w16(uint16_t(C * 4)); w16(32);
    std::fwrite("data", 1, 4, f); w32(dataLen);
    std::vector<float> inter(size_t(N) * C);
    for (uint32_t i = 0; i < N; ++i)
        for (uint32_t c = 0; c < C; ++c) inter[size_t(i) * C + c] = a.ch[c][i];
    std::fwrite(inter.data(), 4, inter.size(), f);
    std::fclose(f);
    return true;
}

}  // namespace wav
