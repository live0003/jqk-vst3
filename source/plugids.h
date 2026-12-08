// 剪气口 VST3 — 公共 ID 与常量
#pragma once

#include "pluginterfaces/base/funknown.h"
#include "pluginterfaces/vst/vsttypes.h"

namespace JQK {

static const Steinberg::FUID kProcessorUID (0x4A514B31, 0x00010000, 0x00000001, 0x00000001);
static const Steinberg::FUID kControllerUID (0x4A514B31, 0x00010000, 0x00000002, 0x00000002);

// 参数 ID
enum : Steinberg::Vst::ParamID {
    kParamPeak  = 100,   // 轻呼吸门槛 0..3
    kParamGuard = 101,   // 字头保护 0..2 -> 20/40/60 ms
    kParamTail  = 102,   // 字尾保留 0..6 -> 50/0/40/80/120/160/200 ms
    kParamSegs  = 110,   // 输出：气口处数（值 × 1000）
    kParamDone  = 111,   // 输出：0 未处理 / 1 已处理
};

// processor -> controller 的状态消息
static const char* const kMsgStatus = "jqk_status";

// 门槛档位
static const int kPeakValues[4] = { 0, -25, -30, -35 };

// 字头保护（ms）
static const int kGuardValues[3] = { 20, 40, 60 };

// 字尾保留（ms）
static const int kTailValues[7] = { 50, 0, 40, 80, 120, 160, 200 };

// 工具根目录（可用环境变量 JQK_TOOLROOT 覆盖）
static const wchar_t* const kDefaultToolRoot =
    L"D:\\\u526A\u6C14\u53E3\u5DE5\u5177_Windows_\u6B63\u5F0F\u7248_v1.9\\\u526A\u6C14\u53E3\u5DE5\u5177_Windows";

} // namespace JQK
