#include "processor.h"
#include "plugids.h"
#include <cstring>

using namespace Steinberg;
using namespace Steinberg::Vst;

Processor::Processor() { setControllerClass(controllerID); }

tresult PLUGIN_API Processor::initialize(FUnknown* context) {
    tresult result = AudioEffect::initialize(context);
    if (result != kResultOk) return result;
    addAudioInput(STR16("Input"), SpeakerArr::kStereo);
    addAudioOutput(STR16("Output"), SpeakerArr::kStereo);
    return kResultOk;
}

tresult PLUGIN_API Processor::setBusArrangements(SpeakerArrangement* inputs, int32 numInputs,
    SpeakerArrangement* outputs, int32 numOutputs) {
    if (numInputs != 1 || numOutputs != 1 || inputs[0] != outputs[0] ||
        (inputs[0] != SpeakerArr::kMono && inputs[0] != SpeakerArr::kStereo)) return kResultFalse;
    return AudioEffect::setBusArrangements(inputs, numInputs, outputs, numOutputs);
}

tresult PLUGIN_API Processor::process(ProcessData& data) {
    if (data.numInputs == 0 || data.numOutputs == 0 || data.numSamples == 0) return kResultOk;
    auto& input = data.inputs[0];
    auto& output = data.outputs[0];
    output.silenceFlags = input.silenceFlags;
    for (int32 channel = 0; channel < output.numChannels && channel < input.numChannels; ++channel) {
        if (input.channelBuffers32[channel] != output.channelBuffers32[channel])
            std::memcpy(output.channelBuffers32[channel], input.channelBuffers32[channel], data.numSamples * sizeof(Sample32));
    }
    return kResultOk;
}
