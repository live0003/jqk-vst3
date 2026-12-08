//------------------------------------------------------------------------
// 剪气口 VST3 — 工厂入口
//------------------------------------------------------------------------
#include "public.sdk/source/main/pluginfactory.h"

#include "plugids.h"
#include "jqk_processor.h"
#include "jqk_controller.h"

#define stringPluginName     "JQK Cut"
#define stringCompanyName    "JQK Audio"
#define stringCompanyWeb     "https://localhost"
#define stringCompanyEmail   "mailto:none@localhost"
#define stringPluginVersion  "0.1.0"
#define stringSdkVersion     "VST 3.8.1"

using namespace Steinberg::Vst;

BEGIN_FACTORY_DEF (stringCompanyName, stringCompanyWeb, stringCompanyEmail)

    DEF_CLASS2 (INLINE_UID_FROM_FUID (JQK::kProcessorUID),
                PClassInfo::kManyInstances,
                kVstAudioEffectClass,
                stringPluginName,
                Vst::kDistributable,
                "Fx",
                stringPluginVersion,
                stringSdkVersion,
                JQK::Processor::createInstance)

    DEF_CLASS2 (INLINE_UID_FROM_FUID (JQK::kControllerUID),
                PClassInfo::kManyInstances,
                kVstComponentControllerClass,
                stringPluginName " Controller",
                0,
                "",
                stringPluginVersion,
                stringSdkVersion,
                JQK::Controller::createInstance)

END_FACTORY
