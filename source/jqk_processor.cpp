// 剪气口 VST3 — Processor（实现）
//
// AU 是以 1024 帧一块的流式方式喂数据的，且不标记离线渲染，
// 所以插件必须自己攒数据、往后看一段再输出。
// 做法：累积输入 -> 每凑够一段（段长 4 秒，带 1.5 秒历史上下文）就跑一次引擎
// -> 结果放进输出队列；对外声明 (历史+段长) 的延迟，由宿主补偿。
#include "jqk_processor.h"
#include "jqk_engine.h"
#include "plugids.h"
#include "jqk_params.h"

#include "pluginterfaces/vst/ivstparameterchanges.h"
#include "pluginterfaces/vst/ivstprocesscontext.h"
#include "pluginterfaces/vst/vstspeaker.h"
#include "jqk_plat.h"
#include <cstring>
#include <cstdarg>
#include <cstdio>
#include <vector>
#include <cmath>

using namespace Steinberg;
using namespace Steinberg::Vst;

namespace JQK {

extern int g_guardMs;
extern int g_startlateMs;
extern int g_peakMode;

// 气口一般不超过 1 秒，留 1.5 秒历史足够把跨段的气口接上
// 段长越长，越接近“整段一次推理”。实测结尾附近的气口依赖很长上下文，
// 8 秒段仍会漏；改成 30 秒段后，20 秒以内的音频等于整段处理，结果与面板一致。
static const double kHistSec = 2.0;
static const double kSegSec = 1000.0;
static const double kLookSec = 4.0;

// 排查用日志：<tmp>/jqk_vst3.log
static void LogLine(const char* fmt, ...) {
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    plat::Log("%s", buf);
}

Processor::Processor() {
    setControllerClass(kControllerUID);
}

tresult PLUGIN_API Processor::initialize(FUnknown* context) {
    tresult r = AudioEffect::initialize(context);
    if (r != kResultOk) return r;

    addAudioInput(STR16("Stereo In"), SpeakerArr::kStereo);
    addAudioOutput(STR16("Stereo Out"), SpeakerArr::kStereo);
    return kResultOk;
}

tresult PLUGIN_API Processor::setupProcessing(ProcessSetup& setup) {
    mSampleRate = setup.sampleRate;
    mHist = (int)(kHistSec * setup.sampleRate + 0.5);
    mSeg = (int)(kSegSec * setup.sampleRate + 0.5);
    mLook = (int)(kLookSec * setup.sampleRate + 0.5);
    mDelay = mHist + mSeg + mLook;

    LogLine("[%d] setupProcessing sr=%.0f hist=%d seg=%d delay=%d",
            (int)plat::ProcessId(), mSampleRate, mHist, mSeg, mDelay);
    return AudioEffect::setupProcessing(setup);
}

uint32 PLUGIN_API Processor::getLatencySamples() {
    return (uint32)mDelay;
}

void Processor::ResetBuffers(int32 nch) {
    mIn.assign((size_t)nch, std::vector<float>());
    mOut.assign((size_t)nch, std::vector<float>());
    mDone = 0;
    mOutClock = 0;
    mTotalSegs = 0;
    mPeriod = 0;
}

tresult PLUGIN_API Processor::setActive(TBool state) {
    if (state) {
        ResetBuffers((int32)mIn.size());
    } else {
        mArmed = false;
    }
    return AudioEffect::setActive(state);
}

tresult PLUGIN_API Processor::setProcessing(TBool state) {
    mArmed = state;
    if (state) {
        LogLine("[%d] setProcessing(true) 开始", (int)plat::ProcessId());
    } else {
        LogLine("[%d] setProcessing(false) 结束 done=%.2fs late=%d",
                (int)plat::ProcessId(), mDone / mSampleRate, g_startlateMs);
        // 短素材留一份结果快照便于排查；长录音不写，避免占几百 MB 磁盘
        if (!mOut.empty() && !mOut[0].empty() && mSampleRate > 0
            && mOut[0].size() < (size_t)(120.0 * mSampleRate)) {
            const std::wstring tmpDir = plat::TempDir();
            if (!tmpDir.empty()) {
                wchar_t uniq[96];
                swprintf(uniq, 96, L"jqk_snap_late%d_%d.wav",
                         g_startlateMs, (int)plat::ProcessId());
                const std::wstring snap = plat::JoinPath(tmpDir, uniq);
                WriteWav24(snap, mOut, (int)(mSampleRate + 0.5));
            }
        }
    }
    return AudioEffect::setProcessing(state);
}

tresult Processor::passthrough(ProcessData& data) {
    if (data.numInputs == 0 || data.numOutputs == 0) return kResultOk;
    const int32 nch = data.inputs[0].numChannels;
    for (int32 c = 0; c < nch; ++c) {
        const float* in = data.inputs[0].channelBuffers32[c];
        float* out = data.outputs[0].channelBuffers32[c];
        if (!out) continue;
        if (in) memcpy(out, in, sizeof(float) * (size_t)data.numSamples);
        else memset(out, 0, sizeof(float) * (size_t)data.numSamples);
    }
    return kResultOk;
}

// AU 预滚延迟补偿时会把音频循环播放来填满延迟，于是输入里出现
// “音频 + 音频重复 + 音频重复”。这里用 10ms 能量包络做自相关，
// 找出循环周期（= 文件真实长度），把处理窗口截到第一遍结束。
static size_t DetectPeriod(const std::vector<float>& mono, double sr) {
    const size_t step = (size_t)(0.01 * sr + 0.5);
    if (step == 0) return 0;
    const size_t n = mono.size() / step;
    const size_t T = 100;                    // 模板 1 秒
    if (n < 2 * T + 10) return 0;

    std::vector<float> env(n, 0.f);
    for (size_t i = 0; i < n; ++i) {
        double s = 0.0;
        const float* p = mono.data() + i * step;
        for (size_t k = 0; k < step; ++k) s += (double)p[k] * p[k];
        env[i] = (float)std::sqrt(s / step);
    }

    size_t s0 = 0;
    for (; s0 + T < n; ++s0) if (env[s0] > 0.02f) break;
    if (s0 + T >= n) return 0;

    double a0 = 0.0;
    for (size_t i = 0; i < T; ++i) a0 += (double)env[s0 + i] * env[s0 + i];
    if (a0 <= 0.0) return 0;

    for (size_t p = T; s0 + p + T <= n; ++p) {
        double b = 0.0, ab = 0.0;
        for (size_t i = 0; i < T; ++i) {
            const double x = env[s0 + i], y = env[s0 + p + i];
            b += y * y; ab += x * y;
        }
        if (b <= 0.0) continue;
        const double c = ab / std::sqrt(a0 * b);
        // MP3 编码和循环接缝会让相关值落在 0.99 附近，阈值放宽到 0.98；
        // 同时要求周期至少 5 秒，避免把句子节奏误认成循环
        if (c > 0.98 && (p * step) >= (size_t)(5.0 * sr)) return p * step;
    }
    return 0;
}

static void AddParamChange(IParameterChanges* changes, ParamID id, ParamValue v, int32 sampleOffset) {    if (!changes) return;
    int32 idx = 0;
    IParamValueQueue* q = changes->addParameterData(id, idx);
    if (!q) return;
    int32 idx2 = 0;
    q->addPoint(sampleOffset, v, idx2);
}

bool Processor::ProcessSegment(int32 nch, IParameterChanges* outParams) {
    if (mSeg <= 0) return false;

    // 参数以桌面「剪气口」独立面板写下的文件为准。
    // AU 的编辑器控件点击不会传进插件，宿主参数不可信，这里每段重新取一次。
    {
        int fg = g_guardMs, fl = g_startlateMs, fp = g_peakMode;
        if (LoadParams(fg, fl, fp)) {
            g_guardMs = fg;
            g_startlateMs = fl;
            g_peakMode = fp;
        }
    }

    const size_t ws = (mDone > (size_t)mHist) ? (mDone - (size_t)mHist) : 0;
    const size_t we = mDone + (size_t)mSeg;
    // 窗口末尾再多送一段前瞻，让贴边界的气口也能看到后面的字头
    size_t weExt = we + (size_t)mLook;
    if (weExt > mIn[0].size()) weExt = mIn[0].size();
    if (weExt < we) return false;

    // 结尾保护：宿主的循环填充会让模型把结尾气口误判成句中气口。
    // 先找循环周期（= 文件真实长度），再把窗口截到第一遍结束。
    {
        if (mPeriod == 0) {
            mPeriod = DetectPeriod(mIn[0], mSampleRate);
            if (mPeriod > 0) {
                LogLine("[%d] period detected = %.3fs (inLen=%.2fs)",
                        (int)plat::ProcessId(), mPeriod / mSampleRate,
                        mIn[0].size() / mSampleRate);
            }
        }
        if (mPeriod > 0) {
            // 严格截到检测出的文件长度：多留哪怕 50ms 的循环内容，
            // 都会让全局底噪统计（百分位/中位数）偏移，把边界气口的判定推过去。
            const size_t lim = mPeriod;
            if (weExt > lim) weExt = lim;
        }
        const size_t minZ = (size_t)(0.5 * mSampleRate);
        const float kSilent = 1e-6f;
        size_t i = weExt;
        while (i > ws && mIn[0][i - 1] > -kSilent && mIn[0][i - 1] < kSilent) --i;
        const size_t z = weExt - i;
        LogLine("[%d] tailscan weExt=%.2fs lastNZ=%.2fs z=%.2fs inLen=%.2fs period=%.2fs",
                (int)plat::ProcessId(), weExt / mSampleRate, i / mSampleRate,
                z / mSampleRate, mIn[0].size() / mSampleRate, mPeriod / mSampleRate);
        if (z >= minZ && i > ws + minZ) {
            weExt = i + (size_t)(0.05 * mSampleRate);
            if (weExt > mIn[0].size()) weExt = mIn[0].size();
        }
    }

    const size_t win = weExt - ws;
    if (win == 0) return false;
    for (int32 c = 0; c < nch; ++c) {
        if (mIn[(size_t)c].size() < weExt) return false;
    }

    std::vector<std::vector<float>> w((size_t)nch, std::vector<float>(win));
    for (int32 c = 0; c < nch; ++c) {
        memcpy(w[(size_t)c].data(), mIn[(size_t)c].data() + ws, sizeof(float) * win);
    }

    const std::wstring dir = plat::JoinPath(plat::TempDir(), L"jqk_vst3");
    plat::MakeDir(dir);
    wchar_t uniq[96];
    swprintf(uniq, 96, L"s%d_%llu", (int)plat::ProcessId(),
             (unsigned long long)plat::TickMs());
    const std::wstring inWav = plat::JoinPath(dir, std::wstring(uniq) + L"_in.wav");
    const std::wstring outWav = plat::JoinPath(dir, std::wstring(uniq) + L"_out.wav");

    const int sr = (int)(mSampleRate + 0.5);
    bool ok = false;
    int segs = 0;
    std::vector<float> inter;
    int och = 0, ofr = 0, osr = 0;

    if (WriteWav24(inWav, w, sr)) {
        // 优先走常驻引擎（模型只加载一次）；失败则回退到一次性调用
        static EngineClient sEngine;
        int gotSegs = 0;
        double gotSec = 0.0;
        bool callOk = sEngine.Process(inWav, outWav, g_guardMs, g_startlateMs,
                                      g_peakMode, gotSegs, gotSec);
        if (!callOk) {
            EngineResult r = RunCut(inWav, outWav, g_guardMs, g_startlateMs, g_peakMode);
            gotSegs = r.segs;
            callOk = r.ok;
            LogLine("[%d]   fallback RunCut ok=%d segs=%d", (int)plat::ProcessId(),
                    (int)r.ok, r.segs);
        }
        segs = gotSegs;
        if (callOk && ReadWavFloat(outWav, inter, och, ofr, osr)
            && och == nch && ofr == (int32)win) {
            ok = true;
        }
    }

    plat::RemoveFile(inWav);
    plat::RemoveFile(outWav);

    const size_t from = mDone - ws;
    const size_t take = (size_t)mSeg;
    if (ok) {
        for (int32 c = 0; c < nch; ++c) {
            std::vector<float>& o = mOut[(size_t)c];
            o.reserve(o.size() + take);
            size_t i = from;
            for (; i < win && i < from + take; ++i) {
                o.push_back(inter[i * (size_t)nch + (size_t)c]);
            }
            // 前瞻数据不足时用原音补齐，保证每段固定输出 seg 帧
            for (; i < from + take; ++i) {
                o.push_back(mIn[(size_t)c][ws + i]);
            }
        }
    } else {
        // 失败就直通这一段，宁可不剪也不能丢音
        for (int32 c = 0; c < nch; ++c) {
            std::vector<float>& o = mOut[(size_t)c];
            const float* p = mIn[(size_t)c].data() + mDone;
            o.insert(o.end(), p, p + (size_t)mSeg);
        }
    }

    mDone = we;
    mTotalSegs += segs;
    LogLine("[%d] segment ok=%d segs=%d total=%d progress=%.2fs win=%.2fs (guard=%d late=%d peak=%d)",
            (int)plat::ProcessId(), (int)ok, segs, mTotalSegs,
            mDone / mSampleRate, win / mSampleRate, g_guardMs, g_startlateMs, g_peakMode);

    if (outParams) {
        AddParamChange(outParams, kParamSegs, (ParamValue)(mTotalSegs / 1000.0), 0);
        AddParamChange(outParams, kParamDone, 1.0, 0);
    }
    return ok;
}

tresult PLUGIN_API Processor::process(ProcessData& data) {
    const int32 n = data.numSamples;
    if (n <= 0) return kResultOk;
    if (data.numInputs == 0 || data.numOutputs == 0) return kResultOk;

    // 参数：优先用宿主送进来的参数变化（跨进程也有效），拿不到再用同进程全局
    if (data.inputParameterChanges) {
        const int32 np = data.inputParameterChanges->getParameterCount();
        for (int32 i = 0; i < np; ++i) {
            IParamValueQueue* q = data.inputParameterChanges->getParameterData(i);
            if (!q || q->getPointCount() == 0) continue;
            ParamValue v = 0.0;
            int32 off = 0;
            q->getPoint(q->getPointCount() - 1, off, v);
            const ParamID id = q->getParameterId();
            if (id == kParamPeak) {
                const int pi = (int)(v * 3.0 + 0.5);
                g_peakMode = (pi <= 0) ? 0 : kPeakValues[(pi > 3) ? 3 : pi];
            } else if (id == kParamGuard) {
                const int gi = (int)(v * 2.0 + 0.5);
                g_guardMs = kGuardValues[(gi < 0) ? 0 : ((gi > 2) ? 2 : gi)];
            } else if (id == kParamTail) {
                const int ti = (int)(v * 6.0 + 0.5);
                g_startlateMs = kTailValues[(ti < 0) ? 0 : ((ti > 6) ? 6 : ti)];
            }
            LogLine("[%d] param id=%d v=%.4f -> guard=%d late=%d peak=%d",
                    (int)plat::ProcessId(), (int)id, v, g_guardMs, g_startlateMs, g_peakMode);
        }
    }

    const int32 nch = data.inputs[0].numChannels;
    if (nch <= 0 || nch > 8) return passthrough(data);

    if ((int32)mIn.size() != nch) ResetBuffers(nch);

    // 累积输入
    const size_t baseLen = mIn[0].size();
    for (int32 c = 0; c < nch; ++c) {
        std::vector<float>& buf = mIn[(size_t)c];
        buf.resize(baseLen + (size_t)n);
        const float* in = data.inputs[0].channelBuffers32[c];
        if (in) memcpy(buf.data() + baseLen, in, sizeof(float) * (size_t)n);
        else    memset(buf.data() + baseLen, 0, sizeof(float) * (size_t)n);
    }

    // 能处理几段就处理几段（必须攒够 段长+前瞻 才能开跑，否则段边界的气口会漏）
    // 一旦确认了循环周期（= 文件真实长度）并且已处理到末尾，就不再空转
    while (mArmed && mSeg > 0 && !(mPeriod > 0 && mDone >= mPeriod)
           && mDone + (size_t)mSeg + (size_t)mLook <= mIn[0].size()) {
        ProcessSegment(nch, data.outputParameterChanges);
    }

    // 取出延迟后的结果
    if (mOutClock == 0) {
        float* o0 = (data.outputs[0].numChannels > 0) ? data.outputs[0].channelBuffers32[0] : nullptr;
        float* i0 = (data.inputs[0].numChannels > 0) ? data.inputs[0].channelBuffers32[0] : nullptr;
        LogLine("[%d] io in=%p out=%p inCh=%d outCh=%d sampleSize=%d n=%d",
                (int)plat::ProcessId(), (void*)i0, (void*)o0,
                (int)data.inputs[0].numChannels, (int)data.outputs[0].numChannels,
                (int)data.symbolicSampleSize, (int)n);
    }
    for (int32 c = 0; c < nch; ++c) {
        float* out = data.outputs[0].channelBuffers32[c];
        float* inb = data.inputs[0].channelBuffers32[c];
        if (!out && !inb) continue;
        const std::vector<float>& ob = mOut[(size_t)c];
        const std::vector<float>& ib = mIn[(size_t)c];
        for (int32 i = 0; i < n; ++i) {
            const size_t idx = mOutClock + (size_t)i;
            float v;
            if (idx < (size_t)mDelay) {
                v = 0.f;
            } else {
                const size_t src = idx - (size_t)mDelay;
                if (src < ob.size())      v = ob[src];
                else if (src < ib.size()) v = ib[src];   // 尾巴没来得及处理，先直通
                else                      v = 0.f;
            }
            if (out) out[i] = v;
            // AU 这类宿主可能只读输入缓冲：同一份结果同时写回输入
            if (inb && inb != out) inb[i] = v;
        }
    }
    mOutClock += (size_t)n;

    return kResultOk;
}

} // namespace JQK
