// 剪气口 VST3 — 跨平台底座（实现）
#include "jqk_plat.h"

#include <cstdarg>
#include <cstdint>
#include <cstring>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <io.h>
#include <stdlib.h>
#else
#include <dlfcn.h>
#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
extern char** environ;
#endif

namespace JQK {
namespace plat {

// ====================================================================
// 字符串
// ====================================================================
#if defined(_WIN32)

std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return std::wstring();
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    if (n <= 0) return std::wstring();
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
    return w;
}

std::string WideToLocal(const std::wstring& w) {
    if (w.empty()) return std::string();
    int n = WideCharToMultiByte(CP_ACP, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return std::string();
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_ACP, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

#else

static void AppendUtf8(std::string& out, unsigned int cp) {
    if (cp <= 0x7F) {
        out.push_back((char)cp);
    } else if (cp <= 0x7FF) {
        out.push_back((char)(0xC0 | (cp >> 6)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back((char)(0xE0 | (cp >> 12)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        out.push_back((char)(0xF0 | (cp >> 18)));
        out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    }
}

std::string WideToUtf8(const std::wstring& w) {
    std::string out;
    out.reserve(w.size() * 2);
    for (size_t i = 0; i < w.size(); ++i) {
        unsigned int cp = (unsigned int)(unsigned long)w[i];
        if (sizeof(wchar_t) == 2 && cp >= 0xD800 && cp <= 0xDBFF && i + 1 < w.size()) {
            unsigned int lo = (unsigned int)(unsigned long)w[i + 1];
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
                cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                ++i;
            }
        }
        AppendUtf8(out, cp);
    }
    return out;
}

std::wstring Utf8ToWide(const std::string& s) {
    std::wstring w;
    w.reserve(s.size());
    size_t i = 0;
    while (i < s.size()) {
        unsigned char b = (unsigned char)s[i];
        unsigned int cp = 0;
        int extra = 0;
        if (b < 0x80) { cp = b; }
        else if ((b & 0xE0) == 0xC0) { cp = b & 0x1F; extra = 1; }
        else if ((b & 0xF0) == 0xE0) { cp = b & 0x0F; extra = 2; }
        else if ((b & 0xF8) == 0xF0) { cp = b & 0x07; extra = 3; }
        else { ++i; continue; }
        if (i + (size_t)extra >= s.size()) break;
        for (int k = 1; k <= extra; ++k) {
            cp = (cp << 6) | ((unsigned char)s[i + (size_t)k] & 0x3F);
        }
        i += (size_t)extra + 1;
        if (cp >= 0x10000 && sizeof(wchar_t) == 2) {
            cp -= 0x10000;
            w.push_back((wchar_t)(0xD800 | (cp >> 10)));
            w.push_back((wchar_t)(0xDC00 | (cp & 0x3FF)));
        } else {
            w.push_back((wchar_t)cp);
        }
    }
    return w;
}

std::string WideToLocal(const std::wstring& w) { return WideToUtf8(w); }

#endif

// ====================================================================
// 路径
// ====================================================================
#if defined(_WIN32)

std::wstring TempDir() {
    wchar_t buf[MAX_PATH * 2] = {0};
    DWORD n = GetTempPathW(MAX_PATH * 2, buf);
    if (n == 0 || n >= MAX_PATH * 2) return std::wstring();
    std::wstring s(buf);
    while (!s.empty() && (s.back() == L'\\' || s.back() == L'/')) s.pop_back();
    return s;
}

std::wstring ModuleDir() {
    HMODULE hm = nullptr;
    if (!GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                            GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                            (LPCWSTR)(void*)&ModuleDir, &hm) || !hm) return std::wstring();
    wchar_t p[MAX_PATH * 2] = {0};
    DWORD n = GetModuleFileNameW(hm, p, MAX_PATH * 2);
    if (n == 0 || n >= MAX_PATH * 2) return std::wstring();
    std::wstring s(p);
    size_t k = s.find_last_of(L"\\/");
    return k == std::wstring::npos ? std::wstring() : s.substr(0, k);
}

std::wstring GetEnvStr(const wchar_t* name) {
    wchar_t buf[4096] = {0};
    DWORD n = GetEnvironmentVariableW(name, buf, 4096);
    if (n == 0 || n >= 4096) return std::wstring();
    return std::wstring(buf);
}

std::wstring JoinPath(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    std::wstring r = a;
    if (r.back() != L'\\' && r.back() != L'/') r.push_back(L'\\');
    r += b;
    return r;
}

bool FileExists(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

bool DirExists(const std::wstring& p) {
    const DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

bool MakeDir(const std::wstring& p) {
    if (p.empty()) return false;
    if (DirExists(p)) return true;
    return CreateDirectoryW(p.c_str(), nullptr) != 0;
}

bool RemoveFile(const std::wstring& p) {
    return DeleteFileW(p.c_str()) != 0;
}

FILE* OpenRead(const std::wstring& p) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, p.c_str(), L"rb") != 0) return nullptr;
    return f;
}

FILE* OpenWrite(const std::wstring& p) {
    FILE* f = nullptr;
    if (_wfopen_s(&f, p.c_str(), L"wb") != 0) return nullptr;
    return f;
}

unsigned long ProcessId() { return (unsigned long)GetCurrentProcessId(); }
unsigned long long TickMs() { return (unsigned long long)GetTickCount64(); }
const char* ArchName() { return "x64"; };

#else

std::wstring TempDir() {
    const char* t = getenv("TMPDIR");
    if (!t || !*t) t = "/tmp";
    std::string s(t);
    while (!s.empty() && s.back() == '/') s.pop_back();
    return Utf8ToWide(s);
}

std::wstring ModuleDir() {
    Dl_info info{};
    if (!dladdr((void*)&ModuleDir, &info) || !info.dli_fname) return std::wstring();
    std::string s(info.dli_fname);
    size_t k = s.find_last_of('/');
    return k == std::string::npos ? std::wstring() : Utf8ToWide(s.substr(0, k));
}

std::wstring GetEnvStr(const wchar_t* name) {
    std::string k = WideToUtf8(name);
    const char* v = getenv(k.c_str());
    return v ? Utf8ToWide(v) : std::wstring();
}

std::wstring JoinPath(const std::wstring& a, const std::wstring& b) {
    if (a.empty()) return b;
    if (b.empty()) return a;
    std::wstring r = a;
    if (r.back() != L'/' && r.back() != L'\\') r.push_back(L'/');
    r += b;
    return r;
}

bool FileExists(const std::wstring& p) {
    struct stat st{};
    return stat(WideToUtf8(p).c_str(), &st) == 0 && S_ISREG(st.st_mode);
}

bool DirExists(const std::wstring& p) {
    struct stat st{};
    return stat(WideToUtf8(p).c_str(), &st) == 0 && S_ISDIR(st.st_mode);
}

bool MakeDir(const std::wstring& p) {
    if (p.empty()) return false;
    if (DirExists(p)) return true;
    return mkdir(WideToUtf8(p).c_str(), 0755) == 0;
}

bool RemoveFile(const std::wstring& p) { return unlink(WideToUtf8(p).c_str()) == 0; }

FILE* OpenRead(const std::wstring& p) { return fopen(WideToUtf8(p).c_str(), "rb"); }
FILE* OpenWrite(const std::wstring& p) { return fopen(WideToUtf8(p).c_str(), "wb"); }

unsigned long ProcessId() { return (unsigned long)getpid(); }

unsigned long long TickMs() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000ULL + (unsigned long long)(ts.tv_nsec / 1000000);
}

const char* ArchName() {
#if defined(__aarch64__) || defined(__arm64__)
    return "arm64";
#else
    return "x64";
#endif
}

#endif

// ====================================================================
// 文本文件
// ====================================================================
std::string ReadTextFile(const std::wstring& p) {
    FILE* f = OpenRead(p);
    if (!f) return std::string();
    std::string out;
    char buf[8192];
    size_t n = 0;
    while ((n = fread(buf, 1, sizeof(buf), f)) > 0) out.append(buf, n);
    fclose(f);
    return out;
}

bool WriteTextFile(const std::wstring& p, const std::string& bytes) {
    FILE* f = OpenWrite(p);
    if (!f) return false;
    bool ok = bytes.empty() || fwrite(bytes.data(), 1, bytes.size(), f) == bytes.size();
    fclose(f);
    return ok;
}

// ====================================================================
// 日志
// ====================================================================
static FILE* OpenAppendFile(const std::wstring& p) {
#if defined(_WIN32)
    FILE* f = nullptr;
    if (_wfopen_s(&f, p.c_str(), L"a") != 0) return nullptr;
    return f;
#else
    return fopen(WideToUtf8(p).c_str(), "a");
#endif
}

void Log(const char* fmt, ...) {
    const std::wstring dir = TempDir();
    if (dir.empty()) return;
    const std::wstring p = JoinPath(dir, L"jqk_vst3.log");
    FILE* f = OpenAppendFile(p);
    if (!f) return;
    char buf[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    fputs(buf, f);
    fputc('\n', f);
    fclose(f);
}

// ====================================================================
// 子进程
// ====================================================================
#if defined(_WIN32)

static std::wstring QuoteArg(const std::wstring& s) {
    return L"\"" + s + L"\"";
}

// 用当前环境构造一份新的环境块，envAdd 覆盖同名项
static std::wstring BuildEnvBlock(const std::vector<std::pair<std::wstring, std::wstring>>& envAdd) {
    std::vector<std::pair<std::wstring, std::wstring>> items;
    LPWCH env = GetEnvironmentStringsW();
    if (env) {
        for (LPWCH p = env; *p; p += wcslen(p) + 1) {
            // 跳过 =C:=C:\... 这类驱动变量（名字为空）
            if (p[0] == L'=') continue;
            const wchar_t* eq = wcschr(p, L'=');
            if (!eq) continue;
            items.push_back(std::make_pair(std::wstring(p, (size_t)(eq - p)),
                                           std::wstring(eq + 1)));
        }
        FreeEnvironmentStringsW(env);
    }
    for (size_t i = 0; i < envAdd.size(); ++i) {
        bool done = false;
        for (size_t k = 0; k < items.size(); ++k) {
            if (_wcsicmp(items[k].first.c_str(), envAdd[i].first.c_str()) == 0) {
                items[k].second = envAdd[i].second;
                done = true;
                break;
            }
        }
        if (!done) items.push_back(envAdd[i]);
    }
    std::wstring block;
    for (size_t i = 0; i < items.size(); ++i) {
        if (items[i].first.empty()) continue;
        block += items[i].first;
        block.push_back(L'=');
        block += items[i].second;
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    return block;
}

Child::~Child() { Kill(); }

bool Child::Start(const std::wstring& exe,
                  const std::vector<std::wstring>& args,
                  const std::wstring& cwd,
                  const std::vector<std::pair<std::wstring, std::wstring>>& envAdd) {
    if (mProc) return true;

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE inR = nullptr, inW = nullptr, outR = nullptr, outW = nullptr;
    if (!CreatePipe(&inR, &inW, &sa, 0)) return false;
    if (!CreatePipe(&outR, &outW, &sa, 0)) {
        CloseHandle(inR); CloseHandle(inW);
        return false;
    }
    SetHandleInformation(inW, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(outR, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput = inR;
    si.hStdOutput = outW;
    si.hStdError = outW;

    std::wstring cmd = QuoteArg(exe);
    for (size_t i = 0; i < args.size(); ++i) { cmd += L" "; cmd += QuoteArg(args[i]); }
    std::vector<wchar_t> cl(cmd.begin(), cmd.end());
    cl.push_back(L'\0');

    std::wstring envBlock = BuildEnvBlock(envAdd);

    // 关键：传给 lpEnvironment 的是 Unicode 块，必须同时给 CREATE_UNICODE_ENVIRONMENT，
    // 否则系统按 ANSI 解析该块，CreateProcessW 直接返回 ERROR_INVALID_PARAMETER(87)。
    const DWORD kFlags = CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT;

    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(exe.c_str(), cl.data(), nullptr, nullptr, TRUE,
                                   kFlags, envBlock.empty() ? nullptr : envBlock.data(),
                                   cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
    CloseHandle(inR);
    CloseHandle(outW);
    if (!ok) {
        const DWORD e = GetLastError();
        Log("[plat] CreateProcess failed err=%lu envLen=%d exe=%s",
            (unsigned long)e, (int)envBlock.size(), WideToUtf8(exe).c_str());
        CloseHandle(inW);
        CloseHandle(outR);
        return false;
    }
    mProc = pi.hProcess;
    CloseHandle(pi.hThread);
    mIn = inW;
    mOut = outR;
    Log("[plat] child started pid=%lu", (unsigned long)pi.dwProcessId);
    return true;
}

bool Child::WriteLine(const std::string& s) {
    if (!mIn) return false;
    std::string t = s;
    if (t.empty() || t.back() != '\n') t.push_back('\n');
    DWORD w = 0;
    return WriteFile((HANDLE)mIn, t.data(), (DWORD)t.size(), &w, nullptr) && w == (DWORD)t.size();
}

std::string Child::ReadLine() {
    std::string s;
    if (!mOut) return s;
    char c = 0;
    DWORD r = 0;
    while (ReadFile((HANDLE)mOut, &c, 1, &r, nullptr) && r == 1) {
        if (c == '\n') break;
        if (c != '\r') s.push_back(c);
    }
    return s;
}

void Child::Kill() {
    if (mIn) { CloseHandle((HANDLE)mIn); mIn = nullptr; }
    if (mOut) { CloseHandle((HANDLE)mOut); mOut = nullptr; }
    if (mProc) {
        HANDLE h = (HANDLE)mProc;
        if (WaitForSingleObject(h, 3000) == WAIT_TIMEOUT) TerminateProcess(h, 0);
        CloseHandle(h);
        mProc = nullptr;
    }
}

int RunCapture(const std::wstring& exe,
               const std::vector<std::wstring>& args,
               const std::wstring& cwd,
               const std::vector<std::pair<std::wstring, std::wstring>>& envAdd,
               const std::wstring& outFile,
               const std::wstring& errFile,
               long long timeoutMs) {
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hOut = CreateFileW(outFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE hErr = CreateFileW(errFile.c_str(), GENERIC_WRITE, FILE_SHARE_READ, &sa,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    HANDLE hIn = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                             OPEN_EXISTING, 0, nullptr);

    if (hOut == INVALID_HANDLE_VALUE || hErr == INVALID_HANDLE_VALUE || hIn == INVALID_HANDLE_VALUE) {
        if (hOut != INVALID_HANDLE_VALUE) CloseHandle(hOut);
        if (hErr != INVALID_HANDLE_VALUE) CloseHandle(hErr);
        if (hIn != INVALID_HANDLE_VALUE) CloseHandle(hIn);
        Log("[plat] RunCapture cannot open std handles");
        return -1;
    }

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = hOut;
    si.hStdError = hErr;
    si.hStdInput = hIn;

    std::wstring cmd = QuoteArg(exe);
    for (size_t i = 0; i < args.size(); ++i) { cmd += L" "; cmd += QuoteArg(args[i]); }
    std::vector<wchar_t> cl(cmd.begin(), cmd.end());
    cl.push_back(L'\0');

    std::wstring envBlock = BuildEnvBlock(envAdd);

    PROCESS_INFORMATION pi{};
    const DWORD kFlags = CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT;
    const BOOL ok = CreateProcessW(exe.c_str(), cl.data(), nullptr, nullptr, TRUE,
                                   kFlags, envBlock.empty() ? nullptr : envBlock.data(),
                                   cwd.empty() ? nullptr : cwd.c_str(), &si, &pi);
    CloseHandle(hOut);
    CloseHandle(hErr);
    CloseHandle(hIn);
    if (!ok) {
        Log("[plat] RunCapture CreateProcess failed err=%lu", (unsigned long)GetLastError());
        return -1;
    }
    CloseHandle(pi.hThread);

    int code = -1;
    if (WaitForSingleObject(pi.hProcess, (DWORD)timeoutMs) == WAIT_TIMEOUT) {
        TerminateProcess(pi.hProcess, 0);
        code = -1;
    } else {
        DWORD c = 1;
        if (GetExitCodeProcess(pi.hProcess, &c)) code = (int)c;
    }
    CloseHandle(pi.hProcess);
    return code;
}

#else  // ======== macOS / POSIX ========

static std::vector<std::string> BuildEnvp(const std::vector<std::pair<std::wstring, std::wstring>>& envAdd) {
    std::vector<std::string> out;
    for (char** e = environ; e && *e; ++e) out.push_back(std::string(*e));
    for (size_t i = 0; i < envAdd.size(); ++i) {
        std::string key = WideToUtf8(envAdd[i].first);
        std::string want = key + "=" + WideToUtf8(envAdd[i].second);
        std::string prefix = key + "=";
        bool done = false;
        for (size_t k = 0; k < out.size(); ++k) {
            if (out[k].size() >= prefix.size() && out[k].compare(0, prefix.size(), prefix) == 0) {
                out[k] = want;
                done = true;
                break;
            }
        }
        if (!done) out.push_back(want);
    }
    return out;
}

static std::vector<char*> MakeArgv(const std::wstring& exe, const std::vector<std::wstring>& args,
                                   std::vector<std::string>& store) {
    store.clear();
    store.push_back(WideToUtf8(exe));
    for (size_t i = 0; i < args.size(); ++i) store.push_back(WideToUtf8(args[i]));
    std::vector<char*> argv;
    argv.reserve(store.size() + 1);
    for (size_t i = 0; i < store.size(); ++i) argv.push_back(&store[i][0]);
    argv.push_back(nullptr);
    return argv;
}

static std::vector<char*> MakeEnvp(std::vector<std::string>& store) {
    std::vector<char*> envp;
    envp.reserve(store.size() + 1);
    for (size_t i = 0; i < store.size(); ++i) envp.push_back(&store[i][0]);
    envp.push_back(nullptr);
    return envp;
}

Child::~Child() { Kill(); }

bool Child::Start(const std::wstring& exe,
                  const std::vector<std::wstring>& args,
                  const std::wstring& cwd,
                  const std::vector<std::pair<std::wstring, std::wstring>>& envAdd) {
    if (mProc) return true;

    int inPipe[2] = {-1, -1};
    int outPipe[2] = {-1, -1};
    if (pipe(inPipe) != 0) return false;
    if (pipe(outPipe) != 0) {
        close(inPipe[0]); close(inPipe[1]);
        return false;
    }

    std::vector<std::string> argStore;
    std::vector<char*> argv = MakeArgv(exe, args, argStore);
    std::vector<std::string> envStore = BuildEnvp(envAdd);
    std::vector<char*> envp = MakeEnvp(envStore);

    const std::string exeUtf8 = WideToUtf8(exe);
    const std::string cwdUtf8 = WideToUtf8(cwd);

    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_adddup2(&fa, inPipe[0], 0);
    posix_spawn_file_actions_adddup2(&fa, outPipe[1], 1);
    posix_spawn_file_actions_adddup2(&fa, outPipe[1], 2);
    posix_spawn_file_actions_addclose(&fa, inPipe[1]);
    posix_spawn_file_actions_addclose(&fa, outPipe[0]);
    if (!cwdUtf8.empty()) {
        posix_spawn_file_actions_addchdir_np(&fa, cwdUtf8.c_str());
    }

    pid_t pid = 0;
    int rc = posix_spawn(&pid, exeUtf8.c_str(), &fa, nullptr, argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&fa);

    close(inPipe[0]);
    close(outPipe[1]);

    if (rc != 0) {
        close(inPipe[1]);
        close(outPipe[0]);
        Log("[plat] posix_spawn failed rc=%d errno=%d", rc, errno);
        return false;
    }
    mProc = (void*)(intptr_t)pid;
    mIn = (void*)(intptr_t)inPipe[1];
    mOut = (void*)(intptr_t)outPipe[0];
    Log("[plat] child started pid=%d", (int)pid);
    return true;
}

bool Child::WriteLine(const std::string& s) {
    if (!mIn) return false;
    std::string t = s;
    if (t.empty() || t.back() != '\n') t.push_back('\n');
    int fd = (int)(intptr_t)mIn;
    size_t off = 0;
    while (off < t.size()) {
        ssize_t n = write(fd, t.data() + off, t.size() - off);
        if (n <= 0) return false;
        off += (size_t)n;
    }
    return true;
}

std::string Child::ReadLine() {
    std::string s;
    if (!mOut) return s;
    int fd = (int)(intptr_t)mOut;
    char c = 0;
    while (read(fd, &c, 1) == 1) {
        if (c == '\n') break;
        if (c != '\r') s.push_back(c);
    }
    return s;
}

void Child::Kill() {
    if (mIn) { close((int)(intptr_t)mIn); mIn = nullptr; }
    if (mOut) { close((int)(intptr_t)mOut); mOut = nullptr; }
    if (mProc) {
        pid_t pid = (pid_t)(intptr_t)mProc;
        for (int i = 0; i < 30; ++i) {
            int st = 0;
            pid_t r = waitpid(pid, &st, WNOHANG);
            if (r == pid || r == -1) { mProc = nullptr; return; }
            struct timespec ts{0, 100 * 1000 * 1000};
            nanosleep(&ts, nullptr);
        }
        kill(pid, SIGKILL);
        waitpid(pid, nullptr, 0);
        mProc = nullptr;
    }
}

int RunCapture(const std::wstring& exe,
               const std::vector<std::wstring>& args,
               const std::wstring& cwd,
               const std::vector<std::pair<std::wstring, std::wstring>>& envAdd,
               const std::wstring& outFile,
               const std::wstring& errFile,
               long long timeoutMs) {
    std::vector<std::string> argStore;
    std::vector<char*> argv = MakeArgv(exe, args, argStore);
    std::vector<std::string> envStore = BuildEnvp(envAdd);
    std::vector<char*> envp = MakeEnvp(envStore);

    posix_spawn_file_actions_t fa;
    posix_spawn_file_actions_init(&fa);
    posix_spawn_file_actions_addopen(&fa, 0, "/dev/null", O_RDONLY, 0);
    std::string outs = WideToUtf8(outFile);
    std::string errs = WideToUtf8(errFile);
    posix_spawn_file_actions_addopen(&fa, 1, outs.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    posix_spawn_file_actions_addopen(&fa, 2, errs.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
    const std::string cwdUtf8 = WideToUtf8(cwd);
    if (!cwdUtf8.empty()) {
        posix_spawn_file_actions_addchdir_np(&fa, cwdUtf8.c_str());
    }

    const std::string exeUtf8 = WideToUtf8(exe);
    pid_t pid = 0;
    int rc = posix_spawn(&pid, exeUtf8.c_str(), &fa, nullptr, argv.data(), envp.data());
    posix_spawn_file_actions_destroy(&fa);
    if (rc != 0) {
        Log("[plat] RunCapture posix_spawn failed rc=%d errno=%d", rc, errno);
        return -1;
    }

    // 带超时的等待
    const unsigned long long deadline = TickMs() + (unsigned long long)timeoutMs;
    int st = 0;
    while (TickMs() < deadline) {
        pid_t r = waitpid(pid, &st, WNOHANG);
        if (r == pid) {
            if (WIFEXITED(st)) return WEXITSTATUS(st);
            return -1;
        }
        if (r == -1) return -1;
        struct timespec ts{0, 50 * 1000 * 1000};
        nanosleep(&ts, nullptr);
    }
    kill(pid, SIGKILL);
    waitpid(pid, nullptr, 0);
    return -1;
}

#endif

} // namespace plat
} // namespace JQK
