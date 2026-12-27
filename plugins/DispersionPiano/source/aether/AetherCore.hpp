#pragma once
// Vendored from p-schulz/AETHERHAMMER (MIT License, Copyright (c) 2026 Patrick Schulz).
// See LICENSE-AETHERHAMMER-MIT.txt in this directory.
// Header-only unity inclusion so CMake GLOB_RECURSE, tools/headless-test/build.sh,
// and standalone DSP tests all compile identically with zero extra build scripts.

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cctype>
#include <chrono>
#include <cmath>
#include <complex>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <initializer_list>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <sstream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#if defined(_MSC_VER)
#include <intrin.h>
#include <xmmintrin.h>
#elif defined(__SSE__) || defined(__x86_64__)
#include <immintrin.h>
#include <xmmintrin.h>
#endif

#include "include/aether/Config.h"
#include "include/aether/Events.h"
#include "include/aether/Instrument.h"
#include "include/aether/InstrumentFile.h"
#include "include/aether/Noise.h"
#include "include/aether/Output.h"
#include "include/aether/Params.h"
#include "include/aether/Rng.h"
#include "include/aether/Workers.h"
#include "include/aether/Design.h"
#include "include/aether/Engine.h"

namespace aether {
inline constexpr double kAetherPi = 3.14159265358979323846;
#define AETHER_INLINE inline
#include "impl/Params.inc"
#include "impl/CalibratedGrand.inc"
#include "impl/Instrument.inc"
#include "impl/InstrumentFile.inc"
#include "impl/Noise.inc"
#include "impl/Output.inc"
#include "impl/OutputDesign.inc"
#include "impl/Design.inc"
#include "impl/Workers.inc"
#include "impl/Engine.inc"
#undef AETHER_INLINE
} // namespace aether
