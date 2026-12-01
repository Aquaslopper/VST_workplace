#pragma once
#include <cmath>
#include <cstdint>
#include <cstdio>
#include "pluginterfaces/base/fstrdefs.h"
#include "pluginterfaces/vst/vsttypes.h"

// Parameter definitions shared by the processor and the edit controller.
// Order of the table = order of the knobs on the panel = order in the host's generic editor.
namespace Params {

constexpr int32_t kStateVersion = 1;   // bump when the getState/setState layout changes

enum Id : uint32_t { kPreDelay = 1, kSize, kSuperSize, kDecay, kWide, kSub, kHP, kLP, kMix, kPower, kCount = kPower };

enum class Map : uint8_t { Linear, Log, Switch };   // Switch: 0 = Off, 1 = On

struct Info {
    Id id;
    const Steinberg::Vst::TChar* title;
    const Steinberg::Vst::TChar* units;
    Map map;
    double min, max, def;   // plain values
    int precision;

    static double clamp01 (double v) { return v < 0.0 ? 0.0 : v > 1.0 ? 1.0 : v; }

    double fromNormalized (double n) const {
        n = clamp01 (n);
        switch (map) {
            case Map::Linear:
            case Map::Switch: return min + n * (max - min);
            case Map::Log:    return min * std::pow (max / min, n);
        }
        return min;
    }

    double toNormalized (double plain) const {
        switch (map) {
            case Map::Linear:
            case Map::Switch: return clamp01 ((plain - min) / (max - min));
            case Map::Log:    return clamp01 (std::log (plain / min) / std::log (max / min));
        }
        return 0.0;
    }

    // Full display string, ASCII, e.g. "250 ms", "100 %", "2.0 s", "8.0 kHz", "On".
    void format (double plain, char* buf, int size) const {
        switch (id) {
            case kPower:
                std::snprintf (buf, size, "%s", plain >= 0.5 ? "On" : "Off");
                return;
            case kDecay:
                if (plain >= 10.0) std::snprintf (buf, size, "%.0f s", plain);
                else if (plain >= 1.0) std::snprintf (buf, size, "%.1f s", plain);
                else std::snprintf (buf, size, "%.2f s", plain);
                return;
            case kHP:
            case kLP:
                if (plain >= 1000.0) std::snprintf (buf, size, "%.1f kHz", plain * 0.001);
                else std::snprintf (buf, size, "%.0f Hz", plain);
                return;
            case kPreDelay:
                std::snprintf (buf, size, "%.0f ms", plain);
                return;
            default:
                std::snprintf (buf, size, "%.0f %%", plain);
                return;
        }
    }
};

inline const Info kTable[kCount] = {
    { kPreDelay,  STR16 ("Pre-Delay"),  STR16 ("ms"), Map::Linear, 0.0,   500.0,   0.0,    0 },
    { kSize,      STR16 ("Size"),       STR16 ("%"),  Map::Linear, 0.0,   100.0,   100.0,  0 },
    { kSuperSize, STR16 ("Super Size"), STR16 ("%"),  Map::Linear, 0.0,   100.0,   0.0,    0 },
    { kDecay,     STR16 ("Decay"),      STR16 ("s"),  Map::Log,    0.1,   100.0,   2.0,    2 },
    { kWide,      STR16 ("Wide"),       STR16 ("%"),  Map::Linear, 0.0,   150.0,   100.0,  0 },
    { kSub,       STR16 ("Sub"),        STR16 ("%"),  Map::Linear, 0.0,   100.0,   0.0,    0 },
    { kHP,        STR16 ("HP"),         STR16 ("Hz"), Map::Log,    20.0,  1000.0,  20.0,   0 },
    { kLP,        STR16 ("LP"),         STR16 ("Hz"), Map::Log,    500.0, 20000.0, 20000.0, 0 },
    { kMix,       STR16 ("Mix"),        STR16 ("%"),  Map::Linear, 0.0,   100.0,   100.0,  0 },
    { kPower,     STR16 ("Power"),      nullptr,      Map::Switch, 0.0,   1.0,     1.0,    0 },
};

} // namespace Params
