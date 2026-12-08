// 剪气口 VST3 — Processor
#pragma once

#include "public.sdk/source/vst/vstaudioeffect.h"

#include <vector>

namespace JQK {

class Processor : public Steinberg::Vst::AudioEffect {
public:
    Processor();

    static Steinberg::FUnknown* createInstance(void*) {
        return (Steinberg::Vst::IAudioProcessor*)new Processor();
    }

    Steinberg::tresult PLUGIN_API initialize(Steinberg::FUnknown* context) override;
    Steinberg::tresult PLUGIN_API setActive(Steinberg::TBool state) override;
    Steinberg::tresult PLUGIN_API setProcessing(Steinberg::TBool state) override;
    Steinberg::tresult PLUGIN_API setupProcessing(Steinberg::Vst::ProcessSetup& setup) override;
    Steinberg::uint32 PLUGIN_API getLatencySamples() override;
    Steinberg::tresult PLUGIN_API process(Steinberg::Vst::ProcessData& data) override;

private:
    Steinberg::tresult passthrough(Steinberg::Vst::ProcessData& data);

    // 处理“下一段”：窗口 = [已处理位置-历史, 已处理位置+段长)
    // 只把窗口内 [已处理位置, +段长) 的结果收下
    bool ProcessSegment(Steinberg::int32 nch, Steinberg::Vst::IParameterChanges* outParams);

    void ResetBuffers(Steinberg::int32 nch);

    std::vector<std::vector<float>> mIn;   // 累积输入，按声道
    std::vector<std::vector<float>> mOut;  // 已处理结果，索引 = 输入帧号
    size_t mDone = 0;                      // 已处理到的输入帧
    size_t mOutClock = 0;                  // 已经写出多少帧（输入时钟）
    int mTotalSegs = 0;                    // 累计气口处数

    int mDelay = 0;   // 上报给宿主的延迟帧数 = 历史 + 段长 + 前瞻
    int mHist = 0;    // 历史上下文帧数
    int mSeg = 0;     // 每段长度帧数
    int mLook = 0;    // 段尾向后多看的前瞻帧数
    size_t mPeriod = 0;   // 检测到的输入循环周期（0 = 尚未检测到）

    bool   mArmed = false;
    double mSampleRate = 44100.0;
};

} // namespace JQK
