// 剪气口 VST3 — Controller（参数 + 界面）
#pragma once

#include "public.sdk/source/vst/vsteditcontroller.h"
#include "vstgui/vstgui.h"

namespace JQK {

// 供 Processor 读取的当前参数（同进程，UI 线程写入）
extern int g_guardMs;
extern int g_startlateMs;
extern int g_peakMode;

class Controller : public Steinberg::Vst::EditController {
public:
    Controller();

    static Steinberg::FUnknown* createInstance(void*) {
        return (Steinberg::Vst::IEditController*)new Controller();
    }

    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) override;
    Steinberg::IPlugView* PLUGIN_API createView(const char* name) override;
    Steinberg::tresult PLUGIN_API setParamNormalized(Steinberg::Vst::ParamID tag,
                                                     Steinberg::Vst::ParamValue value) override;

    void setStatusLabel(VSTGUI::CTextLabel* label) { mStatus = label; }
    void syncFromParams();

private:
    void updateStatusText();

    VSTGUI::CTextLabel* mStatus = nullptr;
    int mSegs = 0;
    bool mDone = false;
};

} // namespace JQK
