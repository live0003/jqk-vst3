// 剪气口 VST3 — 参数落盘（跨实例 / 跨进程持久化）
#pragma once

namespace JQK {

void ParamsFilePath(wchar_t* buf, int cap);

void SaveParams(int guard, int late, int peak);

// 成功读到文件返回 true，并写入 out 参数
bool LoadParams(int& guard, int& late, int& peak);

} // namespace JQK
