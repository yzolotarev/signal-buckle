#include "controller.h"
#include "ids.h"
#include "processor.h"
#include "public.sdk/source/main/pluginfactory.h"
#include "pluginterfaces/vst/ivstaudioprocessor.h"
#include "pluginterfaces/vst/ivsteditcontroller.h"

using namespace Steinberg;
using namespace Steinberg::Vst;

BEGIN_FACTORY_DEF(SB_VENDOR, SB_URL, SB_EMAIL)

DEF_CLASS2(INLINE_UID_FROM_FUID(SignalBuckle::kProcessorUID), PClassInfo::kManyInstances, kVstAudioEffectClass,
           SB_PLUGIN_NAME, Vst::kDistributable, "Fx|Modulation", SB_VERSION_STR, kVstVersionString,
           SignalBuckle::Processor::createInstance)

DEF_CLASS2(INLINE_UID_FROM_FUID(SignalBuckle::kControllerUID), PClassInfo::kManyInstances,
           kVstComponentControllerClass, SB_PLUGIN_NAME "Controller", 0, "", SB_VERSION_STR, kVstVersionString,
           SignalBuckle::Controller::createInstance)

END_FACTORY
