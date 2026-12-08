#!/usr/bin/env bash
# 剪气口 macOS 组装脚本
#
# 前提：已经在 build/VST3/Release/JQKCut.vst3 编好插件（通用二进制）。
# 做三件事：
#   1. 为 arm64 和 x64 各下载一套独立 Python（含 torch + numpy）和静态 ffmpeg
#   2. 把两套引擎塞进 JQKCut.vst3/Contents/Resources/engine/<arch>/
#   3. 做 ad-hoc 签名，打成可分发的 zip
set -euo pipefail
shopt -s nullglob

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUNDLE="$ROOT/build/VST3/Release/JQKCut.vst3"
WORK="$ROOT/build-macos"
PAYLOAD="$ROOT/payload"
# 下载物缓存（CI 由 actions/cache 挂载；本地没有就从零下载）
CACHE="${JQK_CACHE_DIR:-$HOME/jqk-cache}"
mkdir -p "$CACHE"

if [ ! -d "$BUNDLE" ]; then
  BUNDLE=$(find "$ROOT/build" -maxdepth 5 -type d -name 'JQKCut.vst3' | head -n 1 || true)
fi
if [ ! -d "$BUNDLE" ]; then
  echo "!! 找不到 JQKCut.vst3，先跑 cmake --build ... --target JQKCut"
  exit 1
fi
echo "插件包: $BUNDLE"

rm -rf "$WORK"
mkdir -p "$WORK"

RES="$BUNDLE/Contents/Resources"
mkdir -p "$RES"
cp "$ROOT/server/jqk_server.py" "$RES/jqk_server.py"

# ---------- Python（python-build-standalone 预编译包） ----------
# 固定 release tag 直下，不走 GitHub API（CI 里无 token 调 API 易被限流，查不到资产）
PBS_TAG="20261201"
PBS_VER="3.11.18"
fetch_python() {
  local pbs_arch="$1" dest="$2"
  local url="https://github.com/astral-sh/python-build-standalone/releases/download/${PBS_TAG}/cpython-${PBS_VER}%2B${PBS_TAG}-${pbs_arch}-apple-darwin-install_only.tar.gz"
  local tgz="$CACHE/cpython-${PBS_VER}-${pbs_arch}.tar.gz"
  if [ ! -s "$tgz" ]; then
    echo "   python <- $url"
    curl -fsSL -o "$tgz" "$url"
  else
    echo "   python <- 缓存命中 ($(du -h "$tgz" | cut -f1))"
  fi
  mkdir -p "$dest"
  tar -xz -f "$tgz" -C "$dest"
  # 解压出来是 python/ 目录
  if [ ! -x "$dest/python/bin/python3" ]; then
    echo "!! $dest/python/bin/python3 不存在"
    exit 1
  fi
}

# ---------- torch + numpy ----------
install_deps() {
  local dest="$1" torch_ver="$2"; shift 2
  local wheels="$dest/_wheels"
  local cw="$CACHE/wheels-${torch_ver}"
  rm -rf "$wheels"; mkdir -p "$wheels"
  if [ -n "$(find "$cw" -maxdepth 1 -name '*.whl' 2>/dev/null | head -n 1)" ]; then
    echo "   wheel 缓存命中 ($cw)"
    cp "$cw"/*.whl "$wheels"/
  else
    echo "   下载 torch $torch_ver / torchaudio / numpy ($*)"
    python3 -m pip download -q -d "$wheels" \
      --only-binary=:all: --no-cache-dir \
      "$@" --abi none --abi cp311 \
      --python-version 311 --implementation cp \
      "numpy==1.26.4" "torch==$torch_ver" "torchaudio==$torch_ver"
    mkdir -p "$cw"
    cp "$wheels"/*.whl "$cw"/
  fi
  # wheel 本身就是 zip，解压到 site-packages 即可用（不经过 pip 的平台校验）
  local site
  site=$(find "$dest/python/lib" -maxdepth 2 -type d -name site-packages | head -n 1)
  if [ -z "$site" ]; then
    site="$dest/python/lib/python3.11/site-packages"
    mkdir -p "$site"
  fi
  for whl in "$wheels"/*.whl; do
    unzip -q -o "$whl" -d "$site"
  done
  if [ ! -e "$site/torch/__init__.py" ]; then
    echo "!! torch 没装进去（$site）"
    exit 1
  fi
  rm -rf "$wheels"
}

# ---------- 静态 ffmpeg ----------
fetch_ffmpeg() {
  local farch="$1" engine="$2"
  mkdir -p "$engine/bin"
  local out="$engine/bin/ffmpeg"
  local base="https://github.com/eugeneware/ffmpeg-static/releases/download/b6.1.1"
  local gz="$CACHE/ffmpeg-darwin-$farch.gz"
  if [ ! -s "$gz" ]; then
    curl -fsSL -o "$gz" "$base/ffmpeg-darwin-$farch.gz"
  fi
  if gunzip -c "$gz" > "$out"; then
    chmod +x "$out"
    local sz
    sz=$(stat -f%z "$out")
    if [ "$sz" -lt 1000000 ]; then
      echo "!! ffmpeg 内容异常（$sz 字节）"
      exit 1
    fi
    echo "   ffmpeg <- darwin-$farch ($sz 字节)"
    return 0
  fi
  echo "!! $farch 的静态 ffmpeg 下载失败"
  exit 1
}

build_engine() {
  local arch="$1" pbs="$2" farch="$3" torch_ver="$4"
  shift 4
  local engine="$RES/engine/$arch"
  echo "== 引擎 $arch"
  mkdir -p "$engine"
  fetch_python "$pbs" "$engine"
  install_deps "$engine" "$torch_ver" "$@"
  cp -R "$PAYLOAD/scripts" "$engine/scripts"
  mkdir -p "$engine/models"
  cp -R "$PAYLOAD/models/respiro" "$engine/models/respiro"
  find "$engine" -name '__pycache__' -type d -prune -exec rm -rf {} + 2>/dev/null || true
  fetch_ffmpeg "$farch" "$engine"
  du -sh "$engine" || true
}

# Apple 芯片：torch 2.6.0，和 Windows 版完全一致
build_engine arm64 aarch64 arm64 2.6.0 \
  --platform macosx_11_0_arm64 --platform macosx_12_0_arm64 \
  --platform macosx_14_0_arm64 --platform macosx_10_9_universal2

# Intel Mac：PyTorch 早就停了 x86_64 的版本，2.2.2 是最后一个能用的
build_engine x64 x86_64 x64 2.2.2 \
  --platform macosx_10_9_x86_64 --platform macosx_10_13_x86_64 \
  --platform macosx_11_0_x86_64 --platform macosx_12_0_x86_64 \
  --platform macosx_10_9_universal2

# ---------- 签名 ----------
echo "== ad-hoc 签名"
xattr -cr "$BUNDLE" || true
# 主二进制先签一遍，再用 --deep 补内层；个别第三方 dylib 签不了不算致命
codesign --force --sign - "$BUNDLE/Contents/MacOS/JQKCut" || true
codesign --force --deep --sign - "$BUNDLE" || echo "   (deep 签名有报错，主二进制已签)"

# ---------- 打包 ----------
echo "== 打包"
STAGE="$WORK/剪气口_macOS"
mkdir -p "$STAGE"
cp -R "$BUNDLE" "$STAGE/JQKCut.vst3"
cp "$ROOT/macos/安装.command" "$STAGE/安装.command"
cp "$ROOT/macos/使用说明.txt" "$STAGE/使用说明.txt"
chmod +x "$STAGE/安装.command"

cd "$WORK"
zip -qry "剪气口_macOS.zip" "剪气口_macOS"
echo "== 完成：$WORK/剪气口_macOS.zip ($(du -h "剪气口_macOS.zip" | cut -f1))"
