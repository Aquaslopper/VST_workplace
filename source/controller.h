#pragma once
#include "public.sdk/source/vst/vsteditcontroller.h"

class Controller : public Steinberg::Vst::EditController {
public:
    static Steinberg::FUnknown* createInstance (void*) { return static_cast<Steinberg::Vst::IEditController*> (new Controller); }

    Steinberg::tresult PLUGIN_API initialize (Steinberg::FUnknown* context) override;
    // Headless: no plugin view; the host exposes the registered parameters.
    Steinberg::IPlugView* PLUGIN_API createView (Steinberg::FIDString name) override;
    // Reads the processor's state so the host parameters follow preset/project loads.
    Steinberg::tresult PLUGIN_API setComponentState (Steinberg::IBStream* state) override;
};
