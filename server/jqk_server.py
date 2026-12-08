# -*- coding: utf-8 -*-
"""
剪气口常驻服务：模型只加载一次，之后按行接收任务，反复处理。
给 VST3 插件用，避免每 4 秒音频都重启一次 Python、重载 35MB 模型。

协议（stdin/stdout，UTF-8，一行一条）：
  请求:  in_path <TAB> out_path <TAB> guard_ms <TAB> late_ms <TAB> peak_rel
         peak_rel 为空表示“全部剪”
  响应:  OK <TAB> 段数 <TAB> 秒数
         或  ERR <TAB> 原因

退出：收到 "QUIT" 或 stdin 关闭。
"""
import sys, os, tempfile, platform

HERE = os.path.dirname(os.path.abspath(__file__))


def _pick_tool():
    """定位引擎根目录。插件总是通过 JQK_TOOLROOT 直接告诉我们，这里只是兜底。"""
    env = os.environ.get('JQK_TOOLROOT') or ''
    if env and os.path.isdir(os.path.join(env, 'scripts')):
        return env
    arch = 'arm64' if platform.machine() in ('arm64', 'aarch64') else 'x64'
    bases = [os.path.join(os.path.dirname(HERE), 'engine'),
             os.path.join(HERE, 'engine')]
    cands = []
    for b in bases:
        # macOS 通用二进制里两种芯片各一套引擎
        cands.append(os.path.join(b, arch))
        cands.append(b)
    for c in cands:
        if os.path.isdir(os.path.join(c, 'scripts')):
            return c
    return ''


TOOL = _pick_tool()

# 让 ffmpeg / 工具自带的 python 依赖都能找到
for p in (os.path.join(TOOL, 'bin'), os.path.join(TOOL, 'python'),
          os.path.join(TOOL, 'python', 'bin')):
    if os.path.isdir(p):
        os.environ['PATH'] = p + os.pathsep + os.environ.get('PATH', '')

sys.path.insert(0, HERE)
sys.path.insert(0, os.path.join(TOOL, 'scripts'))

import numpy as np
import torch

# 模型推理是纯 CPU 计算，线程数给足
try:
    _n = max(1, min(4, os.cpu_count() or 4))
    torch.set_num_threads(_n)
except Exception:
    pass

import breath_cut as bc

MODEL = None


def ensure_model():
    global MODEL
    if MODEL is None:
        MODEL = bc.load_model()
    return MODEL


def handle(src, out, guard_ms, late_ms, peak_rel):
    model = ensure_model()

    info = bc.probe(src)
    rate = int(info.get('sample_rate', 44100) or 44100)
    ch = int(info.get('channels', 2) or 2)
    bps = int(info.get('bits_per_sample', 24) or 24)

    tmp_raw = os.path.join(tempfile.gettempdir(), '_js_raw_%d.bin' % os.getpid())
    x = bc.decode(src, rate, ch, tmp_raw).reshape(-1, ch)
    try:
        os.unlink(tmp_raw)
    except Exception:
        pass
    mono = x.mean(axis=1)

    # 检测统一 16k 单声道
    tmp16 = os.path.join(tempfile.gettempdir(), '_js_16_%d.bin' % os.getpid())
    bc.sh(['ffmpeg', '-v', 'error', '-y', '-i', src, '-ac', '1',
           '-ar', str(bc.SR_DET), '-f', 'f32le', tmp16])
    wav16 = np.fromfile(tmp16, dtype='<f4')
    try:
        os.unlink(tmp16)
    except Exception:
        pass

    probs = bc.detect(wav16, model)
    raw_segs = list(bc.seg_from_probs(probs, 0.001, 2))

    segs = bc.head_only_segs(mono, rate, model_segs=raw_segs,
                             peak_rel=peak_rel,
                             end_guard_ms=guard_ms,
                             start_late_ms=late_ms)
    total = sum(b - a for a, b in segs)

    # 一律按字节把气口段写零，其余逐字节不动。
    # 32bit float 也走这条（全零字节就是 0.0f），这样才和面板链一致：
    # 面板对 MP3 源先转 24bit 再 write_zero_bytes，硬写零、不做淡入。
    bc.write_zero_bytes(src, out, segs, rate, bps, ch)

    return len(segs), total


def main():
    def say(s):
        sys.stdout.buffer.write((s + '\n').encode('utf-8'))
        sys.stdout.buffer.flush()

    # 先把模型热起来，第一条请求就不用等加载
    try:
        ensure_model()
    except Exception as e:
        say('ERR\tmodel load failed: %s' % e)

    for raw in sys.stdin.buffer:
        line = raw.decode('utf-8', 'replace').strip()
        if not line:
            continue
        if line == 'QUIT':
            break
        try:
            parts = line.split('\t')
            src = parts[0]
            out = parts[1]
            guard = float(parts[2]) if len(parts) > 2 and parts[2] else 20.0
            late = float(parts[3]) if len(parts) > 3 and parts[3] else 0.0
            pr = float(parts[4]) if len(parts) > 4 and parts[4] else None
            n, sec = handle(src, out, guard, late, pr)
            say('OK\t%d\t%.3f' % (n, sec))
        except Exception as e:
            say('ERR\t%s' % str(e).replace('\n', ' '))


if __name__ == '__main__':
    main()
