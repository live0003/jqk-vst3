// 剪气口 VST3 — 跨平台底座
//
// 路径统一用 std::wstring 承载：Windows 下是 UTF-16，macOS 下是 UTF-32(UTF-8 语义)。
// 所有系统调用都收在这里，业务代码不出现 windows.h / unistd.h。
#pragma once

#include <cstdio>
#include <string>
#include <utility>
#include <vector>

namespace JQK {
namespace plat {

// ---- 字符串 ----
std::string  WideToUtf8(const std::wstring& w);
std::wstring Utf8ToWide(const std::string& s);
// 写本地文本文件/命令行用：Windows 转 ANSI(GBK)，macOS 原样 UTF-8
std::string  WideToLocal(const std::wstring& w);

// ---- 路径 ----
std::wstring TempDir();                    // 无尾分隔符
std::wstring ModuleDir();                  // 当前模块(DLL/dylib)所在目录
std::wstring GetEnvStr(const wchar_t* name);
std::wstring JoinPath(const std::wstring& a, const std::wstring& b);
bool FileExists(const std::wstring& p);
bool DirExists(const std::wstring& p);
bool MakeDir(const std::wstring& p);
bool RemoveFile(const std::wstring& p);

// ---- 文件 ----
FILE* OpenRead(const std::wstring& p);      // "rb"，失败返回 null
FILE* OpenWrite(const std::wstring& p);     // "wb"，失败返回 null
std::string ReadTextFile(const std::wstring& p);          // 内容按 UTF-8 返回
bool WriteTextFile(const std::wstring& p, const std::string& bytes); // 字节原样写

// ---- 杂项 ----
unsigned long ProcessId();
unsigned long long TickMs();
void Log(const char* fmt, ...);             // 追加到 <tmp>/jqk_vst3.log
// 当前运行架构：Windows 恒为 "x64"；macOS 为 "arm64" 或 "x64"
// （通用二进制里每份 slice 独立编译，因此运行时自动返回正确值）
const char* ArchName();

// ---- 常驻子进程（stdin/stdout 走管道）----
class Child {
public:
    ~Child();
    // exe + args，工作目录 cwd，envAdd 是额外环境变量（覆盖同名项）
    bool Start(const std::wstring& exe,
               const std::vector<std::wstring>& args,
               const std::wstring& cwd,
               const std::vector<std::pair<std::wstring, std::wstring>>& envAdd);
    bool WriteLine(const std::string& s);
    std::string ReadLine();                // 读到 \n 或 EOF
    void Kill();
    bool Valid() const { return mProc != nullptr; }

private:
    void* mProc = nullptr;
    void* mIn = nullptr;
    void* mOut = nullptr;
};

// ---- 一次性子进程：跑完等待，stdout/stderr 落文件 ----
// 返回退出码；-1 表示启动失败或超时
int RunCapture(const std::wstring& exe,
               const std::vector<std::wstring>& args,
               const std::wstring& cwd,
               const std::vector<std::pair<std::wstring, std::wstring>>& envAdd,
               const std::wstring& outFile,
               const std::wstring& errFile,
               long long timeoutMs);

} // namespace plat
} // namespace JQK
