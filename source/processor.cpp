#include "processor.h"
#include "plugids.h"
#include "base/source/fstreamer.h"
#include "pluginterfaces/vst/ivstparameterchanges.h"
#include <algorithm>
#include <cstring>

using namespace Steinberg;
using namespace Steinberg::Vst;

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
    // parameter automation: use the last point of each queue for this block
    if (data.inputParameterChanges) {
        const int32 count = data.inputParameterChanges->getParameterCount ();
        for (int32 i = 0; i < count; ++i) {
            IParamValueQueue* queue = data.inputParameterChanges->getParameterData (i);
            if (!queue) continue;
            const int32 points = queue->getPointCount ();
            int32 sampleOffset = 0;
            ParamValue value = 0.;
            if (points > 0 && queue->getPoint (points - 1, sampleOffset, value))
                applyParam (queue->getParameterId (), value);
        }
    }
    if (data.numInputs == 0 || data.numOutputs == 0 || data.numSamples == 0) return kResultOk;

    // plain-value snapshot for this block (table order == id order)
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

    auto& input = data.inputs[0];
    auto& output = data.outputs[0];
    const int32 numChannels = std::min (input.numChannels, output.numChannels);
    if (numChannels <= 0) return kResultOk;
    float* channels[2] = { nullptr, nullptr };
    for (int32 c = 0; c < numChannels && c < 2; ++c) {
        channels[c] = output.channelBuffers32[c];
        if (input.channelBuffers32[c] != channels[c])
            std::memcpy (channels[c], input.channelBuffers32[c], (size_t) data.numSamples * sizeof (Sample32));
    }
    output.silenceFlags = 0;   // the tail keeps ringing after the input goes silent
    reverb.process (channels, std::min (numChannels, 2), data.numSamples);

    const double tail = reverb.tailSeconds () * 1.1 * sampleRate;
    tailSamples.store ((uint32) std::min (tail, (double) (kInfiniteTail - 1)), std::memory_order_relaxed);
    return kResultOk;
}
