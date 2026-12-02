#include "controller.h"
#include "params.h"
#include "base/source/fstreamer.h"
#include "pluginterfaces/base/ustring.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace {

// Continuous parameter with real-world display: "250 ms", "100 %", "2.0 s", "8.0 kHz".
class ReverbParam : public Parameter {
public:
    explicit ReverbParam (const Params::Info& info)
    : Parameter (info.title, (ParamID) info.id, info.units, info.toNormalized (info.def)), info (info) {}

    void toString (ParamValue valueNormalized, String128 string) const SMTG_OVERRIDE
    {
        char text[32];
        info.format (toPlain (valueNormalized), text, sizeof (text));
        UString (string, str16BufferSize (String128)).assign (text);
    }

    bool fromString (const TChar* string, ParamValue& valueNormalized) const SMTG_OVERRIDE
    {
        UString wrapper (const_cast<TChar*> (string), tstrlen (string));
        double plain = 0.;
        if (!wrapper.scanFloat (plain)) return false;
        valueNormalized = toNormalized (plain);
        return true;
    }

    ParamValue toPlain (ParamValue valueNormalized) const SMTG_OVERRIDE { return info.fromNormalized (valueNormalized); }
    ParamValue toNormalized (ParamValue plain) const SMTG_OVERRIDE { return info.toNormalized (plain); }
    int32 getPrecision () const SMTG_OVERRIDE { return info.precision; }

private:
    const Params::Info& info;
};

} // namespace

tresult PLUGIN_API Controller::initialize (FUnknown* context) {
    tresult result = EditController::initialize (context);
    if (result != kResultOk) return result;
    for (int i = 0; i < Params::kCount; ++i) {
        const Params::Info& info = Params::kTable[i];
        if (info.map == Params::Map::Switch) {
            // StringListParameter has no default-value argument in this SDK; set it explicitly.
            auto* list = new StringListParameter (info.title, (ParamID) info.id, info.units);
            list->appendString (STR16 ("Off"));
            list->appendString (STR16 ("On"));
            const ParamValue def = info.toNormalized (info.def);
            list->getInfo ().defaultNormalizedValue = def;
            list->setNormalized (def);
            parameters.addParameter (list);
        } else {
            parameters.addParameter (new ReverbParam (info));
        }
    }
    return kResultOk;
}

IPlugView* PLUGIN_API Controller::createView (FIDString name) {
    return nullptr;   // headless: no custom editor, the host shows its own parameter UI
}

tresult PLUGIN_API Controller::setComponentState (IBStream* state) {
    IBStreamer streamer (state, kLittleEndian);
    int32 version = 0;
    if (!streamer.readInt32 (version) || version != Params::kStateVersion) return kResultFalse;
    for (int i = 0; i < Params::kCount; ++i) {
        double value = 0.;
        if (!streamer.readDouble (value)) return kResultFalse;
        setParamNormalized ((ParamID) Params::kTable[i].id, value);
    }
    return kResultTrue;
}
