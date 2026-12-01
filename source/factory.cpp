#include "processor.h"
#include "controller.h"
#include "plugids.h"
#include "version.h"
#include "public.sdk/source/main/pluginfactory.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

BEGIN_FACTORY_DEF("Audio Plugin Project", "https://github.com/Aquaslopper/VST_workplace", "")
    DEF_CLASS2(INLINE_UID_FROM_FUID(processorID), PClassInfo::kManyInstances,
        kVstAudioEffectClass, "Reverb Plugin 1", Vst::kDistributable, "Fx",
        PLUGIN_VERSION, kVstVersionString, Processor::createInstance)
    DEF_CLASS2(INLINE_UID_FROM_FUID(controllerID), PClassInfo::kManyInstances,
        kVstComponentControllerClass, "Reverb Plugin 1 Controller", 0, "",
        PLUGIN_VERSION, kVstVersionString, Controller::createInstance)
END_FACTORY
