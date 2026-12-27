#pragma once
// Loop-safety bounds for every feedback path in the engine.
// AGENTS.md §7 (in-loop soft-clipper + magnitude-clamped state), docs/DSP_RULES.md
// §1-§4, docs/audio-safety.md §1.3-§1.5. Header-only, no allocation, no locks.
//
// Both helpers are total: non-finite input is caught with a bitwise test, never
// with std::isnan/std::isfinite, because /fp:fast is enabled in Release builds.
#include <cmath>
#include <cstdint>
#include <cstring>

namespace aether {

// Basis for the values below (AGENTS.md §1: no assumptions; docs/DSP_RULES.md §7
// asks for a stated basis per constant). The vendored core already declares its
// own scale limit, Engine.inc:12:
//     constexpr float kWatchdogEnergy = 1e4f;  // (m/s)^2, anything above is a
//                                              // numerical blow-up
// i.e. a mean-square string velocity of 1e4 (100 m/s RMS) is, by the core's own
// statement, past the point where a render is still valid. The loop signals here
// are NOT normalised audio: strings carry velocity waves in m/s, the bridge
// junction carries newtons, mode amplitudes are in their own units. A normalised
// soft-clipper ceiling (0.35-1.0, as docs/DSP_RULES.md §2 quotes for a generic
// delay loop) or AGENTS.md §7's example state bound of 100 would therefore
// truncate musical content in this engine and change the instrument, which
// docs/agent-workflow.md §4 forbids. Instead both bounds sit at 1e4 in amplitude:
// 100x above the core's own declared blow-up velocity, i.e. >= 40 dB beyond
// anything a performance can produce, while still bounding every loop well inside
// float range. The rule's intent (bounded loop, state reset on invalid) is met;
// only its example numbers, which were written for normalised audio, are not
// reused verbatim.
inline constexpr float kLoopKnee    = 5.0e3f;
inline constexpr float kLoopCeiling = 1.0e4f;

// Recursive filter / mode state: same magnitude basis as above.
inline constexpr float kStateCeiling = 1.0e4f;

inline bool finiteFloat(float v) noexcept
{
    std::uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return (bits & 0x7F800000u) != 0x7F800000u;
}

inline bool finiteDouble(double v) noexcept
{
    std::uint64_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return (bits & 0x7FF0000000000000ULL) != 0x7FF0000000000000ULL;
}

// Odd-symmetric static soft-clipper: identity up to kLoopKnee, then a tanh
// shoulder with asymptote kLoopCeiling. C1 at the knee, |f(x)| <= kLoopCeiling,
// f(-x) = -f(x) so it can never inject DC into a loop.
inline float softClipLoop(float x) noexcept
{
    if (! finiteFloat(x))
        return 0.0f;

    const float a = std::fabs(x);
    if (a <= kLoopKnee)
        return x;

    constexpr float k = kLoopCeiling - kLoopKnee;
    const float o = kLoopKnee + k * std::tanh((a - kLoopKnee) / k);
    return (x < 0.0f) ? -o : o;
}

// Soundboard velocity that returns into the string junctions of a zone: a real
// feedback path, measured (DESIGN.md 9, `bench_bus.cpp`).
//   single fff note, plugin defaults            peak 3e-4 - 4e-4
//   7-note fff chord, plugin defaults           peak 1.0e-3 - 1.4e-3
//   loudest legitimate case in the hash render  up to ~1.5e-2
//   the stiffness runaway (Iron Cathedral)      peak 3.7e-2
// The ceiling has to sit above the last normal case: 3.0e-2 keeps the reference
// render bit-identical (hash d00ca5bd2be111c2, verified), so this clamp provably
// never colours normal playing. It bounds the runaway to 3.0e-2 instead of
// 3.7e-2 - that is only 1.2x, because normal peaks and the runaway overlap.
// Same shape as softClipLoop: identity below the knee, C1 shoulder, odd
// symmetric so it cannot inject DC into the loop.
inline constexpr float kBusKnee    = 2.0e-3f;
inline constexpr float kBusCeiling = 4.0e-3f;

inline float softClipBus(float x) noexcept
{
    if (! finiteFloat(x))
        return 0.0f;

    const float a = std::fabs(x);
    if (a <= kBusKnee)
        return x;

    constexpr float k = kBusCeiling - kBusKnee;
    const float o = kBusKnee + k * (1.0f - std::exp(-(a - kBusKnee) / k));
    return (x < 0.0f) ? -o : o;
}

// Bounded-state guard (AGENTS.md §7 wording, bitwise finite test as well).
inline float sanitizeState(float v) noexcept
{
    if (! finiteFloat(v))
        return 0.0f;
    return (v >= -kStateCeiling && v <= kStateCeiling) ? v : 0.0f;
}

inline double sanitizeState(double v) noexcept
{
    if (! finiteDouble(v))
        return 0.0;
    return (v >= -static_cast<double>(kStateCeiling) && v <= static_cast<double>(kStateCeiling)) ? v : 0.0;
}

} // namespace aether
