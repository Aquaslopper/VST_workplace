#pragma once
#include <atomic>
#include "public.sdk/source/vst/vstaudioeffect.h"
#include "params.h"
#include "reverb.h"

class Processor : public Steinberg::Vst::AudioEffect {
public:
    Processor ();
    static Steinberg::FUnknown* createInstance (void*) { return static_cast<Steinberg::Vst::IAudioProcessor*> (new Processor); }

    Steinberg::tresult PLUGIN_API initialize (Steinberg::FUnknown* context) override;
    Steinberg::tresult PLUGIN_API setBusArrangements (Steinberg::Vst::SpeakerArrangement* inputs, Steinberg::int32 numInputs,
        Steinberg::Vst::SpeakerArrangement* outputs, Steinberg::int32 numOutputs) override;
    Steinberg::tresult PLUGIN_API setupProcessing (Steinberg::Vst::ProcessSetup& setup) override;
    Steinberg::tresult PLUGIN_API setActive (Steinberg::TBool state) override;
    Steinberg::tresult PLUGIN_API process (Steinberg::Vst::ProcessData& data) override;
    Steinberg::uint32 PLUGIN_API getTailSamples () override;
    Steinberg::tresult PLUGIN_API getState (Steinberg::IBStream* state) override;
    Steinberg::tresult PLUGIN_API setState (Steinberg::IBStream* state) override;

private:
    void applyParam (Steinberg::Vst::ParamID id, Steinberg::Vst::ParamValue normalized);

    Reverb reverb;
    double sampleRate = 48000.0;   // set in setupProcessing(), read in process()
    // Current parameter values (normalized). Written by the host thread (setState) or the audio
    // thread (process), read on the audio thread; atomics keep that race-free.
    std::atomic<Steinberg::Vst::ParamValue> normalized[Params::kCount];
    std::atomic<Steinberg::uint32> tailSamples { 0 };
};
