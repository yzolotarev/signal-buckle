// Versioned parameter state, shared by the plugin (processor + controller) and the tests.
// Layout (little endian): "SBST" | u32 version | u32 count | count x (u32 id, f64 plain value).
// Loading starts from the neutral defaults and applies only known IDs, so a project saved before
// a parameter existed restores that parameter as neutral, and unknown future IDs are skipped.
#pragma once

#include <cstdint>
#include <cstring>
#include <vector>

#include "params.h"

namespace sb {

inline constexpr uint32_t kStateMagic = 0x54534253u;  // "SBST"
inline constexpr uint32_t kStateVersion = 2;

struct ParamSet {
    double v[kParamCapacity];
    ParamSet() {
        for (double& x : v) x = 0;
        for (const auto& p : kParams) v[p.id] = p.def;
    }
};

namespace detail {
inline void put32(std::vector<uint8_t>& o, uint32_t x) { for (int i = 0; i < 4; ++i) o.push_back(uint8_t(x >> (8 * i))); }
inline void put64(std::vector<uint8_t>& o, uint64_t x) { for (int i = 0; i < 8; ++i) o.push_back(uint8_t(x >> (8 * i))); }
inline uint64_t get(const uint8_t* p, int n) { uint64_t x = 0; for (int i = 0; i < n; ++i) x |= uint64_t(p[i]) << (8 * i); return x; }
}  // namespace detail

// Momentary/transport parameters are not part of the sound and are not stored.
inline bool isStoredParam(uint32_t id) { return id != kTrigger && id != kHold && !isAction(id); }

inline std::vector<uint8_t> saveState(const ParamSet& s) {
    std::vector<uint8_t> o;
    detail::put32(o, kStateMagic);
    detail::put32(o, kStateVersion);
    uint32_t n = 0;
    for (const auto& p : kParams) n += isStoredParam(p.id);
    detail::put32(o, n);
    for (const auto& p : kParams) {
        if (!isStoredParam(p.id)) continue;
        detail::put32(o, p.id);
        uint64_t bits;
        std::memcpy(&bits, &s.v[p.id], 8);
        detail::put64(o, bits);
    }
    return o;
}

// Returns false (and leaves `out` at defaults) on anything malformed.
inline bool loadState(const uint8_t* data, size_t size, ParamSet& out) {
    out = ParamSet();
    if (size < 12 || detail::get(data, 4) != kStateMagic) return false;
    const uint32_t version = uint32_t(detail::get(data + 4, 4));
    if (version < 1) return false;
    const uint32_t n = uint32_t(detail::get(data + 8, 4));
    if (size < 12 + size_t(n) * 12) return false;
    for (uint32_t i = 0; i < n; ++i) {
        const uint8_t* rec = data + 12 + size_t(i) * 12;
        const uint32_t id = uint32_t(detail::get(rec, 4));
        const uint64_t bits = detail::get(rec + 4, 8);
        double v;
        std::memcpy(&v, &bits, 8);
        const ParamInfo* p = findParam(id);
        if (!p || !isStoredParam(id) || !(v == v)) continue;
        out.v[id] = v < p->min ? p->min : (v > p->max ? p->max : v);
    }
    return true;
}

}  // namespace sb
