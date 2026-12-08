// 剪气口 VST3 — 与 Python 引擎的桥（实现）
#include "jqk_engine.h"
#include "plugids.h"
#include "jqk_plat.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace JQK {

#if defined(_WIN32)
static const wchar_t  kPathSep  = L';';
static const wchar_t* kPyRel    = L"python\\python.exe";
static const wchar_t* kPyDirRel = L"python";
#else
static const wchar_t  kPathSep  = L':';
static const wchar_t* kPyRel    = L"python/bin/python3";
static const wchar_t* kPyDirRel = L"python/bin";
#endif

static void Put32(std::vector<uint8_t>& v, uint32_t x) {
    v.push_back((uint8_t)(x & 0xFF));
    v.push_back((uint8_t)((x >> 8) & 0xFF));
    v.push_back((uint8_t)((x >> 16) & 0xFF));
    v.push_back((uint8_t)((x >> 24) & 0xFF));
}
static void Put16(std::vector<uint8_t>& v, uint16_t x) {
    v.push_back((uint8_t)(x & 0xFF));
    v.push_back((uint8_t)((x >> 8) & 0xFF));
}

bool WriteWav24(const std::wstring& path,
                const std::vector<std::vector<float>>& chans,
                int sampleRate) {
    const int nch = (int)chans.size();
    if (nch <= 0) return false;
    const int n = (int)chans[0].size();
    if (n <= 0) return false;

    const uint32_t dataBytes = (uint32_t)n * nch * 4;
    std::vector<uint8_t> hdr;
    hdr.reserve(44);
    hdr.insert(hdr.end(), { 'R','I','F','F' });
    Put32(hdr, 36 + dataBytes);
    hdr.insert(hdr.end(), { 'W','A','V','E','f','m','t',' ' });
    Put32(hdr, 16);
    // IEEE float 32bit：不再把超过 0dBFS 的峰值削平。
    // 干声是 MP3 来的，解码后峰值常到 1.2 左右，24bit 存不下会被 clamp，
    // 一削波形 dB 就变，边界气口的判定会跟着翻（实测差 4 处）。
    Put16(hdr, 3);                       // IEEE float
    Put16(hdr, (uint16_t)nch);
    Put32(hdr, (uint32_t)sampleRate);
    Put32(hdr, (uint32_t)(sampleRate * nch * 4));
    Put16(hdr, (uint16_t)(nch * 4));
    Put16(hdr, 32);
    hdr.insert(hdr.end(), { 'd','a','t','a' });
    Put32(hdr, dataBytes);

    FILE* f = plat::OpenWrite(path);
    if (!f) return false;

    bool ok = fwrite(hdr.data(), 1, hdr.size(), f) == hdr.size();

    if (ok) {
        // 交错写，按块，避免一次分配过大
        const int block = 4096;
        std::vector<uint8_t> buf;
        buf.resize((size_t)block * nch * 4);
        for (int start = 0; start < n; start += block) {
            const int cnt = (std::min)(block, n - start);
            uint8_t* p = buf.data();
            for (int i = 0; i < cnt; ++i) {
                for (int c = 0; c < nch; ++c) {
                    const float fv = chans[c][start + i];
                    memcpy(p, &fv, 4);
                    p += 4;
                }
            }
            if (fwrite(buf.data(), 1, (size_t)cnt * nch * 4, f) != (size_t)cnt * nch * 4) {
                ok = false;
                break;
            }
        }
    }
    fclose(f);
    return ok;
}

bool ReadWavFloat(const std::wstring& path,
                  std::vector<float>& interleaved,
                  int& channels, int& frames, int& sampleRate) {
    FILE* f = plat::OpenRead(path);
    if (!f) return false;

    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return false; }
    long long total = ftell(f);
    if (total < 44) { fclose(f); return false; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return false; }

    std::vector<uint8_t> buf((size_t)total);
    const size_t rd = fread(buf.data(), 1, buf.size(), f);
    fclose(f);
    if (rd < 44) return false;
    buf.resize(rd);

    if (memcmp(buf.data(), "RIFF", 4) != 0 || memcmp(buf.data() + 8, "WAVE", 4) != 0) return false;

    uint16_t fmt = 0, nch = 0, bits = 0;
    uint32_t sr = 0;
    size_t dataOff = 0, dataLen = 0;

    size_t p = 12;
    while (p + 8 <= buf.size()) {
        char id[5] = { 0 };
        memcpy(id, buf.data() + p, 4);
        uint32_t len = 0;
        memcpy(&len, buf.data() + p + 4, 4);
        if (memcmp(id, "fmt ", 4) == 0) {
            if (p + 8 + 16 <= buf.size()) {
                memcpy(&fmt, buf.data() + p + 8, 2);
                memcpy(&nch, buf.data() + p + 10, 2);
                memcpy(&sr, buf.data() + p + 12, 4);
                memcpy(&bits, buf.data() + p + 22, 2);
                // WAVE_FORMAT_EXTENSIBLE：真实格式在 SubFormat GUID 前两字节
                if (fmt == 0xFFFE && p + 8 + 26 <= buf.size()) {
                    uint16_t sub = 0;
                    memcpy(&sub, buf.data() + p + 8 + 24, 2);
                    if (sub) fmt = sub;
                }
            }
        } else if (memcmp(id, "data", 4) == 0) {
            dataOff = p + 8;
            dataLen = len;
            break;
        }
        p += 8 + len + (len & 1);
    }
    if (dataOff == 0 || nch == 0 || bits == 0) return false;
    if (dataOff + dataLen > buf.size()) dataLen = buf.size() - dataOff;

    channels = nch;
    sampleRate = (int)sr;

    const size_t bytesPerSample = bits / 8;
    const size_t framesCount = dataLen / (bytesPerSample * nch);
    frames = (int)framesCount;
    interleaved.assign(framesCount * nch, 0.0f);

    const uint8_t* d = buf.data() + dataOff;
    for (size_t i = 0; i < framesCount * nch; ++i) {
        float v = 0.0f;
        if (fmt == 3 && bits == 32) {
            float fv;
            memcpy(&fv, d + i * 4, 4);
            v = fv;
        } else if (fmt == 1 && bits == 16) {
            int16_t s;
            memcpy(&s, d + i * 2, 2);
            v = s / 32768.0f;
        } else if (fmt == 1 && bits == 24) {
            const uint8_t* q = d + i * 3;
            int32_t s = (int32_t)(q[0] | (q[1] << 8) | (q[2] << 16));
            if (s & 0x800000) s |= ~0xFFFFFF;
            v = s / 8388608.0f;
        } else if (fmt == 1 && bits == 32) {
            int32_t s;
            memcpy(&s, d + i * 4, 4);
            v = (float)(s / 2147483648.0);
        } else {
            return false;
        }
        interleaved[i] = v;
    }
    return true;
}

// ...\JQKCut.vst3\Contents\x86_64-win  ->  ...\JQKCut.vst3\Contents
static std::wstring ContentsDir() {
    const std::wstring d = plat::ModuleDir();
    if (d.empty()) return std::wstring();
    size_t k = d.find_last_of(L"\\/");
    if (k == std::wstring::npos) return std::wstring();
    return d.substr(0, k);
}

// ...\JQKCut.vst3\Contents\Resources
static std::wstring ResourcesDir() {
    const std::wstring c = ContentsDir();
    if (c.empty()) return std::wstring();
    return plat::JoinPath(c, L"Resources");
}

std::wstring ToolRoot() {
    std::wstring env = plat::GetEnvStr(L"JQK_TOOLROOT");
    while (!env.empty() && (env.back() == L'\\' || env.back() == L'/')) env.pop_back();
    if (!env.empty()) return env;

    // 自包含模式：插件包内 Contents/Resources/engine
    // macOS 通用二进制里 arm64 与 x64 各要一套 Python，所以优先找 engine/<arch>/
    const std::wstring r = ResourcesDir();
    if (!r.empty()) {
        const std::wstring base = plat::JoinPath(r, L"engine");
        const std::wstring arch = plat::JoinPath(base, plat::Utf8ToWide(plat::ArchName()));
        if (plat::FileExists(plat::JoinPath(arch, kPyRel))) return arch;
        if (plat::FileExists(plat::JoinPath(base, kPyRel))) return base;
    }
    return std::wstring(kDefaultToolRoot);
}

const wchar_t* PythonRelPath() { return kPyRel; }

static std::wstring ServerScript() {
    std::wstring env = plat::GetEnvStr(L"JQK_SERVER");
    if (!env.empty()) return env;
    // 自包含模式：插件包内 Contents/Resources/jqk_server.py
    const std::wstring r = ResourcesDir();
    if (!r.empty()) {
        const std::wstring s = plat::JoinPath(r, L"jqk_server.py");
        if (plat::FileExists(s)) return s;
    }
#if defined(_WIN32)
    return L"D:\\jqk-vst3\\server\\jqk_server.py";
#else
    return std::wstring();
#endif
}

// 解析日志里的“气口 N 处 ｜ 合计 X 秒”
static void ParseSummary(const std::string& detail, int& segsOut, double& secOut) {
    size_t p = detail.find("气口 ");
    if (p == std::string::npos) return;
    int n = 0;
    if (sscanf(detail.c_str() + p, "气口 %d", &n) == 1) segsOut = n;
    size_t q = detail.find("合计 ", p);
    if (q != std::string::npos) {
        double s = 0.0;
        if (sscanf(detail.c_str() + q, "合计 %lf", &s) == 1) secOut = s;
    }
}

EngineResult RunCut(const std::wstring& inWav,
                    const std::wstring& outWav,
                    int guardMs, int startlateMs, int peakMode) {
    EngineResult r;
    const std::wstring root = ToolRoot();
    const std::wstring py = plat::JoinPath(root, kPyRel);
    const std::wstring core = plat::JoinPath(plat::JoinPath(root, L"scripts"), L"breath_cut.py");

    if (!plat::FileExists(py)) {
        r.message = L"找不到引擎：" + py;
        return r;
    }

    const std::wstring tmp = plat::JoinPath(plat::TempDir(), L"jqk_vst3");
    plat::MakeDir(tmp);

    const std::wstring logPath = plat::JoinPath(tmp, L"run.log");
    const std::wstring errPath = plat::JoinPath(tmp, L"run.err");
    plat::RemoveFile(logPath);
    plat::RemoveFile(errPath);

    std::vector<std::wstring> args;
    args.push_back(core);
    args.push_back(inWav);
    args.push_back(L"-o");
    args.push_back(outWav);
    args.push_back(L"--mode");
    args.push_back(L"head");
    args.push_back(L"--thr");
    args.push_back(L"0.001");
    args.push_back(L"--minlen");
    args.push_back(L"2");
    args.push_back(L"--guard");
    args.push_back(std::to_wstring(guardMs));
    args.push_back(L"--startlate");
    args.push_back(std::to_wstring(startlateMs));
    if (peakMode < 0) {
        args.push_back(L"--peak-rel");
        args.push_back(std::to_wstring(peakMode));
    }

    std::wstring pathVal = plat::JoinPath(root, L"bin");
    pathVal += kPathSep;
    pathVal += plat::JoinPath(root, kPyDirRel);
    const std::wstring oldPath = plat::GetEnvStr(L"PATH");
    if (!oldPath.empty()) {
        pathVal += kPathSep;
        pathVal += oldPath;
    }

    std::vector<std::pair<std::wstring, std::wstring>> env;
    env.push_back(std::make_pair(std::wstring(L"PATH"), pathVal));
    env.push_back(std::make_pair(std::wstring(L"PYTHONUNBUFFERED"), std::wstring(L"1")));
    env.push_back(std::make_pair(std::wstring(L"PYTHONIOENCODING"), std::wstring(L"utf-8")));
    env.push_back(std::make_pair(std::wstring(L"JQK_TOOLROOT"), root));

    const int code = plat::RunCapture(py, args, root, env, logPath, errPath, 600000);

    const std::string logTxt = plat::ReadTextFile(logPath);
    const std::string errTxt = plat::ReadTextFile(errPath);
    std::string detail = logTxt;
    if (!errTxt.empty()) detail += "\n[stderr] " + errTxt;

    ParseSummary(detail, r.segs, r.seconds);
    r.detail = plat::Utf8ToWide(detail);

    // 输出文件存在即算成功（与面板一致，不依赖退出码）
    const bool exists = plat::FileExists(outWav);

    if (exists) {
        r.ok = true;
        if (detail.find("Traceback") != std::string::npos) {
            r.ok = false;
            r.message = L"引擎报错，见日志";
        } else {
            wchar_t buf2[160];
            swprintf(buf2, 160, L"%d 处 · %.1f 秒", r.segs, r.seconds);
            r.message = buf2;
        }
    } else {
        r.message = (code != 0) ? L"引擎未产出文件" : L"没有生成输出";
        if (!errTxt.empty()) {
            size_t nl = errTxt.find_last_of("\r\n");
            std::string tail = (nl == std::string::npos) ? errTxt : errTxt.substr(nl + 1);
            r.message += L"：" + plat::Utf8ToWide(tail);
        }
    }
    return r;
}

// ---------------- 常驻引擎（VST3 用） ----------------

EngineClient::~EngineClient() {
    Shutdown();
}

bool EngineClient::Start() {
    if (mChild.Valid()) return true;

    const std::wstring root = ToolRoot();
    const std::wstring py = plat::JoinPath(root, kPyRel);
    const std::wstring script = ServerScript();

    if (!plat::FileExists(py)) {
        plat::Log("[engine] python not found: %s", plat::WideToUtf8(py).c_str());
        return false;
    }
    if (script.empty() || !plat::FileExists(script)) {
        plat::Log("[engine] server script not found: %s", plat::WideToUtf8(script).c_str());
        return false;
    }

    std::wstring pathVal = plat::JoinPath(root, L"bin");
    pathVal += kPathSep;
    pathVal += plat::JoinPath(root, kPyDirRel);
    const std::wstring oldPath = plat::GetEnvStr(L"PATH");
    if (!oldPath.empty()) {
        pathVal += kPathSep;
        pathVal += oldPath;
    }

    std::vector<std::pair<std::wstring, std::wstring>> env;
    env.push_back(std::make_pair(std::wstring(L"PATH"), pathVal));
    env.push_back(std::make_pair(std::wstring(L"PYTHONUNBUFFERED"), std::wstring(L"1")));
    env.push_back(std::make_pair(std::wstring(L"PYTHONIOENCODING"), std::wstring(L"utf-8")));
    // 把实际使用的引擎根目录传给子进程，让 server 脚本不需要猜路径
    env.push_back(std::make_pair(std::wstring(L"JQK_TOOLROOT"), root));

    std::vector<std::wstring> args;
    args.push_back(script);

    if (!mChild.Start(py, args, root, env)) {
        plat::Log("[engine] child start failed");
        return false;
    }
    plat::Log("[engine] server started");
    return true;
}

void EngineClient::Shutdown() {
    if (mChild.Valid()) {
        mChild.WriteLine("QUIT");
        mChild.Kill();
        plat::Log("[engine] server stopped");
    }
}

bool EngineClient::Process(const std::wstring& inWav, const std::wstring& outWav,
                           int guardMs, int startlateMs, int peakMode,
                           int& segs, double& seconds) {
    if (!Start()) return false;

    char peak[32] = "";
    if (peakMode < 0) snprintf(peak, sizeof(peak), "%d", peakMode);

    std::string line = plat::WideToUtf8(inWav) + "\t" + plat::WideToUtf8(outWav) + "\t" +
                       std::to_string(guardMs) + "\t" + std::to_string(startlateMs) + "\t" +
                       peak;

    if (!mChild.WriteLine(line)) {
        Shutdown();
        return false;
    }

    const std::string resp = mChild.ReadLine();
    if (resp.empty()) {
        plat::Log("[engine] empty response, restarting");
        Shutdown();
        return false;
    }
    if (resp.size() > 3 && resp.compare(0, 2, "OK") == 0) {
        int n = 0;
        double sec = 0.0;
        if (sscanf(resp.c_str(), "OK\t%d\t%lf", &n, &sec) == 2) {
            segs = n;
            seconds = sec;
            return true;
        }
    }
    plat::Log("[engine] bad response: %s", resp.c_str());
    return false;
}

} // namespace JQK
