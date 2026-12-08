// 剪气口 VST3 — 引擎桥自测（不需要宿主，也不需要 AU）
#include "jqk_engine.h"
#include "jqk_plat.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

static int Run(int argc, const wchar_t* const* argv) {
    if (argc < 3) {
        printf("用法: jqk_engine_test <输入.wav> <输出.wav> [guard] [startlate] [peakMode]\n");
        return 1;
    }
    const std::wstring in = argv[1];
    const std::wstring out = argv[2];
    const int guard = (argc > 3) ? atoi((const char*)JQK::plat::WideToUtf8(argv[3]).c_str()) : 20;
    const int late = (argc > 4) ? atoi((const char*)JQK::plat::WideToUtf8(argv[4]).c_str()) : 0;
    const int peak = (argc > 5) ? atoi((const char*)JQK::plat::WideToUtf8(argv[5]).c_str()) : 0;

    printf("工具目录: %s\n", JQK::plat::WideToLocal(JQK::ToolRoot()).c_str());

    std::vector<float> inter;
    int ch = 0, fr = 0, sr = 0;
    if (!JQK::ReadWavFloat(in, inter, ch, fr, sr)) {
        printf("读不到输入 WAV: %s\n", JQK::plat::WideToLocal(in).c_str());
        return 2;
    }
    printf("输入: %d 声道 / %d 帧 / %d Hz\n", ch, fr, sr);

    std::vector<std::vector<float>> chans((size_t)ch, std::vector<float>((size_t)fr));
    for (int c = 0; c < ch; ++c)
        for (int i = 0; i < fr; ++i)
            chans[(size_t)c][(size_t)i] = inter[(size_t)i * ch + c];

    const std::wstring tmpIn = JQK::plat::JoinPath(JQK::plat::TempDir(), L"jqk_test_in.wav");
    if (!JQK::WriteWav24(tmpIn, chans, sr)) {
        printf("写临时 WAV 失败\n");
        return 3;
    }

    // 常驻引擎：连跑 3 次，看第一次（含启动+模型加载）和后续的差距
    static JQK::EngineClient cli;
    for (int k = 0; k < 3; ++k) {
        int segs = 0;
        double sec = 0.0;
        const unsigned long long t0 = JQK::plat::TickMs();
        const bool ok2 = cli.Process(tmpIn, out, guard, late, peak, segs, sec);
        const unsigned long long t1 = JQK::plat::TickMs();
        printf("第 %d 次: ok=%d  %d 处  %.2f 秒  用时 %llu ms\n",
               k + 1, ok2 ? 1 : 0, segs, sec, (unsigned long long)(t1 - t0));
        if (!ok2) return 4;
    }

    std::vector<float> ointer;
    int och = 0, ofr = 0, osr = 0;
    if (!JQK::ReadWavFloat(out, ointer, och, ofr, osr)) {
        printf("读不到输出 WAV\n");
        return 5;
    }
    printf("输出: %d 声道 / %d 帧 / %d Hz\n", och, ofr, osr);
    printf("时长一致: %s\n", (och == ch && ofr == fr) ? "是" : "否");
    JQK::plat::RemoveFile(tmpIn);
    cli.Shutdown();
    return 0;
}

#if defined(_WIN32)
int wmain(int argc, wchar_t** argv) {
    return Run(argc, (const wchar_t* const*)argv);
}
#else
int main(int argc, char** argv) {
    std::vector<std::wstring> store((size_t)argc);
    std::vector<const wchar_t*> ptr((size_t)argc);
    for (int i = 0; i < argc; ++i) store[(size_t)i] = JQK::plat::Utf8ToWide(argv[i]);
    for (int i = 0; i < argc; ++i) ptr[(size_t)i] = store[(size_t)i].c_str();
    return Run(argc, ptr.data());
}
#endif
