// 剪气口 VST3 — 参数落盘
#include "jqk_params.h"
#include "jqk_plat.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace JQK {

void ParamsFilePath(wchar_t* buf, int cap)
{
    if (!buf || cap <= 0) return;
    buf[0] = 0;
    const std::wstring dir = plat::TempDir();
    if (dir.empty()) return;
    const std::wstring p = plat::JoinPath(dir, L"jqk_params.ini");
    if ((int)p.size() + 1 > cap) return;
    wcsncpy(buf, p.c_str(), (size_t)cap - 1);
    buf[cap - 1] = 0;
}

void SaveParams(int guard, int late, int peak)
{
    wchar_t p[1024] = { 0 };
    ParamsFilePath(p, 1024);
    if (!p[0]) return;

    FILE* f = plat::OpenWrite(p);
    if (!f) return;
    fprintf(f, "guard=%d\nlate=%d\npeak=%d\n", guard, late, peak);
    fflush(f);
    fclose(f);
}

bool LoadParams(int& guard, int& late, int& peak)
{
    wchar_t p[1024] = { 0 };
    ParamsFilePath(p, 1024);
    if (!p[0]) return false;

    FILE* f = plat::OpenRead(p);
    if (!f) return false;

    int g = guard, l = late, pk = peak;
    bool any = false;
    char line[128];
    while (fgets(line, sizeof(line), f)) {
        int v = 0;
        if (sscanf(line, "guard=%d", &v) == 1) { g = v; any = true; }
        else if (sscanf(line, "late=%d", &v) == 1) { l = v; any = true; }
        else if (sscanf(line, "peak=%d", &v) == 1) { pk = v; any = true; }
    }
    fclose(f);

    if (!any) return false;
    guard = g;
    late = l;
    peak = pk;
    return true;
}

} // namespace JQK
