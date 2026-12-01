#pragma once
#include "public.sdk/source/vst/vsteditcontroller.h"

class Controller : public Steinberg::Vst::EditController {
public:
    static Steinberg::FUnknown* createInstance(void*) { return static_cast<Steinberg::Vst::IEditController*>(new Controller); }
};
