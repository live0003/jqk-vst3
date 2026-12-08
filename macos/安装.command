#!/bin/bash
# 剪气口 macOS 安装脚本
set -u

cd "$(dirname "$0")" || exit 1

APP="JQKCut.vst3"
DEST="$HOME/Library/Audio/Plug-Ins/VST3"

echo "======================================"
echo " 剪气口 JQK Cut · macOS 安装"
echo "======================================"
echo

if [ ! -d "$APP" ]; then
  echo "!! 当前目录里没有 $APP"
  echo "   请把本脚本和 JQKCut.vst3 放在同一个文件夹里再运行。"
  echo
  read -n 1 -s -r -p "按任意键关闭..."
  exit 1
fi

mkdir -p "$DEST" || exit 1

echo "正在安装到：$DEST"
rm -rf "$DEST/$APP"
if cp -R "$APP" "$DEST/"; then
  echo "  ✓ 文件已复制"
else
  echo "!! 复制失败"
  read -n 1 -s -r -p "按任意键关闭..."
  exit 1
fi

# 去掉隔离标记，避免被系统拦下
xattr -dr com.apple.quarantine "$DEST/$APP" 2>/dev/null
# 本地签名，保证能加载（主二进制 + 整个包，失败也不影响继续）
codesign --force --sign - "$DEST/$APP/Contents/MacOS/JQKCut" 2>/dev/null
codesign --force --deep --sign - "$DEST/$APP" 2>/dev/null

chmod +x "$DEST/$APP/Contents/Resources/engine"/*/bin/ffmpeg 2>/dev/null
chmod +x "$DEST/$APP/Contents/Resources/engine"/*/python/bin/python3 2>/dev/null

echo "  ✓ 已去掉隔离标记并完成本地签名"
echo
echo "======================================"
echo " 装好了。"
echo
echo " 下一步：打开 Audition（2022 或更新版本）"
echo " 效果 → 音频效果 → JQK Audio → JQK Cut"
echo
echo " 如果菜单里没出现，先退出 Audition 再重新打开。"
echo "======================================"
echo
read -n 1 -s -r -p "按任意键关闭..."
echo
