#include "processor.h"
#include "plugids.h"
#include "base/source/fstreamer.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include <algorithm>
#include <cstring>

#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
#include <xmmintrin.h>
#endif

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

class ScopedNoDenormals {
public:
    ScopedNoDenormals () noexcept {
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
        oldCsr = _mm_getcsr ();
        _mm_setcsr (oldCsr | 0x8040); // DAZ | FTZ
#elif defined(__aarch64__)
        __asm__ volatile ("mrs %0, fpcr" : "=r" (oldFpcr));
        __asm__ volatile ("msr fpcr, %0" : : "r" (oldFpcr | (1ULL << 24)));
#endif
    }

    ~ScopedNoDenormals () {
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
        _mm_setcsr (oldCsr);
#elif defined(__aarch64__)
        __asm__ volatile ("msr fpcr, %0" : : "r" (oldFpcr));
#endif
    }

private:
#if defined(__x86_64__) || defined(__i386__) || defined(_M_X64) || defined(_M_IX86)
    unsigned int oldCsr = 0;
#elif defined(__aarch64__)
    unsigned long long oldFpcr = 0;
#endif
};

} // namespace

Processor::Processor () {
    setControllerClass (controllerID);
    for (int i = 0; i < Params::kCount; ++i)
        normalized[i].store (Params::kTable[i].toNormalized (Params::kTable[i].def), std::memory_order_relaxed);
}

tresult PLUGIN_API Processor::initialize (FUnknown* context) {
    tresult result = AudioEffect::initialize (context);
    if (result != kResultOk) return result;
    addAudioInput (STR16 ("Input"), SpeakerArr::kStereo);
    addAudioOutput (STR16 ("Output"), SpeakerArr::kStereo);
    return kResultOk;
}

tresult PLUGIN_API Processor::setBusArrangements (SpeakerArrangement* inputs, int32 numInputs,
    SpeakerArrangement* outputs, int32 numOutputs) {
    if (numInputs != 1 || numOutputs != 1 || inputs[0] != outputs[0] ||
        (inputs[0] != SpeakerArr::kMono && inputs[0] != SpeakerArr::kStereo)) return kResultFalse;
    return AudioEffect::setBusArrangements (inputs, numInputs, outputs, numOutputs);
}

tresult PLUGIN_API Processor::setupProcessing (ProcessSetup& setup) {
    sampleRate = setup.sampleRate;
    reverb.setup (setup.sampleRate);
    return AudioEffect::setupProcessing (setup);
}

tresult PLUGIN_API Processor::setActive (TBool state) {
    if (state) reverb.reset ();
    return AudioEffect::setActive (state);
}

uint32 PLUGIN_API Processor::getTailSamples () {
    return tailSamples.load (std::memory_order_relaxed);
}

void Processor::applyParam (ParamID id, ParamValue value) {
    for (int i = 0; i < Params::kCount; ++i)
        if (Params::kTable[i].id == id) { normalized[i].store (value, std::memory_order_relaxed); return; }
}

tresult PLUGIN_API Processor::getState (IBStream* state) {
    IBStreamer streamer (state, kLittleEndian);
    if (!streamer.writeInt32 (Params::kStateVersion)) return kResultFalse;
    for (int i = 0; i < Params::kCount; ++i)
        if (!streamer.writeDouble (normalized[i].load (std::memory_order_relaxed))) return kResultFalse;
    return kResultTrue;
}

tresult PLUGIN_API Processor::setState (IBStream* state) {
    IBStreamer streamer (state, kLittleEndian);
    int32 version = 0;
    if (!streamer.readInt32 (version) || version != Params::kStateVersion) return kResultFalse;
    for (int i = 0; i < Params::kCount; ++i) {
        double value = 0.;
        if (!streamer.readDouble (value)) return kResultFalse;
        normalized[i].store (value, std::memory_order_relaxed);
    }
    return kResultTrue;
}

tresult PLUGIN_API Processor::process (ProcessData& data) {
    ScopedNoDenormals noDenormals;

    // Fixed-size queue cursors: automation is applied at its sample offset without allocating.
    IParamValueQueue* queues[Params::kCount] = {};
    int32 pointIndex[Params::kCount] = {};
    int32 pointOffset[Params::kCount] = {};
    ParamValue pointValue[Params::kCount] = {};
    bool hasPoint[Params::kCount] = {};

    auto loadPoint = [&] (int i) {
        hasPoint[i] = false;
        auto* queue = queues[i];
        while (queue && pointIndex[i] < queue->getPointCount ()) {
            if (queue->getPoint (pointIndex[i], pointOffset[i], pointValue[i]) == kResultOk) {
                pointOffset[i] = std::max (0, std::min (data.numSamples, pointOffset[i]));
                hasPoint[i] = true;
                return;
            }
            ++pointIndex[i];
        }
    };

    if (data.inputParameterChanges) {
        const int32 count = data.inputParameterChanges->getParameterCount ();
        for (int32 i = 0; i < count; ++i) {
            auto* queue = data.inputParameterChanges->getParameterData (i);
            if (!queue) continue;
            const ParamID id = queue->getParameterId ();
            if (id < Params::kPreDelay || id > Params::kPower) continue;
            queues[id - 1] = queue;
        }
    }
    for (int i = 0; i < Params::kCount; ++i) loadPoint (i);

    auto consumePoint = [&] (int i) {
        applyParam ((ParamID) (i + 1), pointValue[i]);
        ++pointIndex[i];
        loadPoint (i);
    };
    auto consumeAll = [&] {
        for (int i = 0; i < Params::kCount; ++i)
            while (hasPoint[i]) consumePoint (i);
    };

    if (data.numInputs == 0 || data.numOutputs == 0 || data.numSamples == 0) {
        consumeAll ();
        return kResultOk;
    }

    auto& input = data.inputs[0];
    auto& output = data.outputs[0];
    const int32 numChannels = std::min (input.numChannels, output.numChannels);
    if (numChannels <= 0) {
        consumeAll ();
        return kResultOk;
    }
    output.silenceFlags = 0;   // the tail keeps ringing after the input goes silent

    auto processRange = [&] (int32 offset, int32 count) {
        // plain-value snapshot for this automation segment (table order == id order)
        Reverb::Params p;
        p.preDelayMs = (float) Params::kTable[Params::kPreDelay - 1].fromNormalized (normalized[Params::kPreDelay - 1].load (std::memory_order_relaxed));
        p.size       = (float) Params::kTable[Params::kSize - 1].fromNormalized (normalized[Params::kSize - 1].load (std::memory_order_relaxed)) * 0.01f;
        p.superSize  = (float) Params::kTable[Params::kSuperSize - 1].fromNormalized (normalized[Params::kSuperSize - 1].load (std::memory_order_relaxed)) * 0.01f;
        p.decay      = (float) Params::kTable[Params::kDecay - 1].fromNormalized (normalized[Params::kDecay - 1].load (std::memory_order_relaxed));
        p.wide       = (float) Params::kTable[Params::kWide - 1].fromNormalized (normalized[Params::kWide - 1].load (std::memory_order_relaxed)) * 0.01f;
        p.sub        = (float) Params::kTable[Params::kSub - 1].fromNormalized (normalized[Params::kSub - 1].load (std::memory_order_relaxed)) * 0.01f;
        p.hpHz       = (float) Params::kTable[Params::kHP - 1].fromNormalized (normalized[Params::kHP - 1].load (std::memory_order_relaxed));
        p.lpHz       = (float) Params::kTable[Params::kLP - 1].fromNormalized (normalized[Params::kLP - 1].load (std::memory_order_relaxed));
        p.mix        = (float) Params::kTable[Params::kMix - 1].fromNormalized (normalized[Params::kMix - 1].load (std::memory_order_relaxed)) * 0.01f;
        p.power      = Params::kTable[Params::kPower - 1].fromNormalized (normalized[Params::kPower - 1].load (std::memory_order_relaxed)) >= 0.5;
        reverb.setParams (p);

        float* channels[2] = { nullptr, nullptr };
        for (int32 c = 0; c < numChannels && c < 2; ++c) {
            auto* out = output.channelBuffers32[c];
            const auto* in = input.channelBuffers32[c];
            channels[c] = out + offset;
            if (in != out)
                std::memcpy (channels[c], in + offset, (size_t) count * sizeof (Sample32));
        }
        reverb.process (channels, std::min (numChannels, 2), count);
    };

    int32 position = 0;
    while (position < data.numSamples) {
        int32 next = data.numSamples;
        for (int i = 0; i < Params::kCount; ++i)
            if (hasPoint[i]) next = std::min (next, pointOffset[i]);

        if (next > position) {
            processRange (position, next - position);
            position = next;
        }
        if (position >= data.numSamples) break;

        for (int i = 0; i < Params::kCount; ++i)
            if (hasPoint[i] && pointOffset[i] <= position) consumePoint (i);
    }

    // Points at the block boundary affect the next block.
    consumeAll ();

    const double tail = reverb.tailSeconds () * 1.1 * sampleRate;
    tailSamples.store ((uint32) std::min (tail, (double) (kInfiniteTail - 1)), std::memory_order_relaxed);
    return kResultOk;
}
