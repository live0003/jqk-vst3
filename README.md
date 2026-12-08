# 剪气口 JQK Cut — VST3 插件

把本地「去气口」引擎包成 VST3，在 Adobe Audition（2022 及更新）里直接当效果器用。
Windows 与 macOS 通用；macOS 版是 Apple 芯片 + Intel 的通用二进制。

## 它是怎么工作的

宿主加载插件 → 插件声明 1006 秒延迟 → 宿主把整段音频"喂"进来 →
插件把音频攒下来写进临时 WAV，交给自带的 Python 引擎（Respiro 模型）判气口 →
引擎把气口的采样写零，其余采样一个字节都不动 → 插件把结果交还宿主。

结果是：时长不变、首尾不丢、峰值不削，只删气口那几处。模型常驻，只加载一次。

## 目录

```
source/            插件本体
  jqk_plat.*         跨平台底座：字符串、路径、文件、子进程、日志
  jqk_engine.*       与 Python 引擎的协议桥（常驻子进程）
  jqk_processor.*    音频处理与延迟对齐
  jqk_controller.*   三个参数（轻呼吸门槛 / 字头保护 / 字尾）
server/            常驻引擎服务（stdin/stdout 行协议）
tools/             引擎自测程序（不需要宿主）
payload/           随插件分发的引擎内容：脚本 + 模型 + 说明
macos/             macOS 组装脚本与安装脚本
.github/           GitHub Actions：云端 Mac 编通用二进制并打 zip
```

## Windows 构建

需要 VS 2022 Build Tools、CMake 3.25+，VST3 SDK 3.8.1 放在 `sdk/`。

```powershell
cmake -S . -B build
cmake --build build --config Release --target JQKCut --parallel 4
```

产物：`build/VST3/Release/JQKCut.vst3/Contents/x86_64-win/JQKCut.vst3`

引擎自测（不装宿主也能验证 python + torch + ffmpeg 整条链）：

```powershell
cmake --build build --config Release --target jqk_engine_test --parallel 4
build\Release\jqk_engine_test.exe <输入.wav> <输出.wav> 20 0
```

## macOS 构建（走 GitHub Actions，不需要 Mac）

推到 `main`，或手动点 `Actions → 构建 macOS 版 → Run workflow`。
跑完在 Actions 页面下载 artifact `JQK-Cut-macOS`，里面就是最终 zip。

CI 依次做：

1. 拉 VST3 SDK 3.8.1（含 vstgui 子模块）
2. `cmake` 配 `arm64;x86_64`，一次编出通用二进制
3. 为两种芯片各准备一套独立 Python（python-build-standalone 3.11）
4. 装对应架构的 torch / numpy —— Apple 芯片 torch 2.6.0，Intel 只能 2.2.2
5. 下载 macOS 静态 ffmpeg
6. 塞进 `JQKCut.vst3/Contents/Resources/engine/<arch>/`
7. 真跑一遍引擎自测（20 秒素材）
8. ad-hoc 签名，打 zip

## 需要注意

- Intel Mac 只能用 torch 2.2.2（PyTorch 从 2.3 起不再发 macOS x86_64 包），
  推理结果和 Apple 芯片可能有毫秒级差异。
- 没有 Apple 开发者账号，不做公证。首次安装要右键打开，或由安装脚本清掉 quarantine。
- Audition 3.0 不能用：它不认 VST3，延迟补偿也不可靠。
