// 剪气口 VST3 — 与 Python 引擎的桥
#pragma once

#include "jqk_plat.h"

#include <string>
#include <vector>

namespace JQK {

struct EngineResult {
    bool ok = false;
    int  segs = 0;            // 气口处数（解析日志）
    double seconds = 0.0;     // 合计秒数
    std::wstring message;     // 给界面看的简短结论
    std::wstring detail;      // 完整日志（用于排查）
};

// 写 32bit float WAV（交错）
bool WriteWav24(const std::wstring& path,
                const std::vector<std::vector<float>>& chans,
                int sampleRate);

// 读 WAV 为交错 float（支持 PCM16/24/32/FLOAT32）
bool ReadWavFloat(const std::wstring& path,
                  std::vector<float>& interleaved,
                  int& channels, int& frames, int& sampleRate);

// 工具根目录
std::wstring ToolRoot();

// 引擎 Python 可执行文件的相对路径（相对 ToolRoot）
const wchar_t* PythonRelPath();

// 调 python 跑 breath_cut.py（一次性，慢）
EngineResult RunCut(const std::wstring& inWav,
                    const std::wstring& outWav,
                    int guardMs, int startlateMs, int peakMode);

// 常驻引擎：模型只加载一次，之后每段处理几十毫秒级
class EngineClient {
public:
    ~EngineClient();
    bool Process(const std::wstring& inWav, const std::wstring& outWav,
                 int guardMs, int startlateMs, int peakMode,
                 int& segs, double& seconds);
    void Shutdown();

private:
    bool Start();

    plat::Child mChild;
};

} // namespace JQK
