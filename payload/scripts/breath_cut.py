#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""breath_cut.py —— 配音干声气口静音（一条命令跑完）

流程：
  1. 体检：先判断这条素材里到底有没有"可剪的气口"（气口相对语音的电平）
  2. 检测：Respiro-en（INTERSPEECH 2024）分块跑两遍（15s / 6s），概率取并集
  3. 修边：只在噪声性帧上扩展尾巴；起点整体后移（默认 150ms，保护上一句句尾与泛音）
  4. 静音：在原采样格式上把气口段写成 0，文件头逐字节照搬，时长/采样率/声道/位深一律不动
  5. 输出：处理后的文件 + 气口时间码 CSV

用法：
  python3 breath_cut.py <输入音频> [-o 输出文件] [--shift 0.15] [--thr 0.01] [--minlen 6] [--dry-run]

要点（血泪版）：
  · 只在"干声"上灵。压过/限过/贴过效果的素材，气口被压平，检出率会掉一个数量级。
  · MP3 源无法就地改，必须重编码一次（必掉密度）；正式交付走 WAV。
  · 起点后移越大，前一句句尾留得越完整，但气口开头会留一点声。
"""
import sys, os, subprocess, struct, csv, statistics, tempfile
# Windows 上 stdout 被接成管道时会退回 GBK，打印中文文件名就崩；统一成 UTF-8
try:
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
MODEL_DIR = os.path.join(HERE, '..', 'models', 'respiro')
sys.path.insert(0, MODEL_DIR)
sys.path.insert(0, HERE)

import torch
import np_mel
from model_only import DetectionNet

SR_DET = 16000
CHUNKS = (15.0, 6.0)


def sh(cmd):
    subprocess.run(cmd, check=True, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def probe(path):
    """优先 ffprobe；离线包里没有 ffprobe 时，退回解析 ffmpeg -i 的输出。"""
    try:
        out = subprocess.run(['ffprobe', '-v', 'error', '-show_entries',
                              'stream=codec_name,sample_rate,channels,bits_per_sample',
                              '-of', 'default=nw=1', path],
                             capture_output=True, text=True).stdout
        info = {}
        for line in out.strip().splitlines():
            if '=' in line:
                k, v = line.split('=', 1)
                info[k.strip()] = v.strip()
        if info.get('sample_rate'):
            return info
    except FileNotFoundError:
        pass
    return _probe_via_ffmpeg(path)


def _probe_via_ffmpeg(path):
    import re
    r = subprocess.run(['ffmpeg', '-hide_banner', '-i', path],
                       capture_output=True, text=True)
    txt = (r.stderr or '') + (r.stdout or '')
    info = {}
    m = re.search(r'Stream #\d+:\d+.*?: Audio: ([a-z0-9_]+).*?(\d+) Hz, (mono|stereo|\d+ channels)', txt)
    if m:
        info['codec_name'] = m.group(1)
        info['sample_rate'] = m.group(2)
        ch = m.group(3)
        info['channels'] = '1' if ch == 'mono' else ('2' if ch == 'stereo' else ch.split()[0])
    bm = re.search(r'(s16|s32|s24|flt|fltp|u8)', txt)
    if bm:
        info['bits_per_sample'] = {'s16': '16', 's32': '32', 's24': '24',
                                   'flt': '32', 'fltp': '32', 'u8': '8'}[bm.group(1)]
    if 'sample_rate' not in info:
        info['sample_rate'] = '48000'
    if 'channels' not in info:
        info['channels'] = '1'
    return info


def decode(path, rate, channels, out_raw):
    sh(['ffmpeg', '-v', 'error', '-y', '-i', path, '-f', 'f32le',
        '-ac', str(channels), '-ar', str(rate), out_raw])
    return np.fromfile(out_raw, dtype='<f4')


def load_model():
    m = DetectionNet()
    ck = torch.load(os.path.join(MODEL_DIR, 'respiro-en.pt'), map_location='cpu', weights_only=False)
    m.load_state_dict(ck['model'] if 'model' in ck else ck)
    m.eval()
    return m


def detect(wav16, model):
    dur = len(wav16) / SR_DET
    acc = np.zeros(int(dur * 100) + 10, dtype=np.float32)
    with torch.no_grad():
        for CH in CHUNKS:
            t = 0.0
            while t < dur - 0.2:
                a = int(t * SR_DET); b = min(len(wav16), int((t + CH) * SR_DET))
                f, l = np_mel.feature_extractor_np(wav16[a:b])
                o = model(f, l)[0].numpy()
                i = int(t * 100)
                acc[i:i + len(o)] = np.maximum(acc[i:i + len(o)], o)
                t += CH
    return acc


def readiness(probs, mono16):
    """体检：气口相对语音的电平。返回 (可用?, 描述)"""
    n = min(len(probs), len(mono16) // 160)
    db = 20 * np.log10(np.maximum(np.sqrt((mono16[:n * 160].reshape(n, 160) ** 2).mean(1)), 1e-9))
    speech = float(np.median(db[db > -45])) if (db > -45).any() else -20.0
    lines = ['语音中位 %.1f dB' % speech]
    usable = False
    for lo, hi in [(-80, -55), (-55, -45), (-45, -35), (-35, -25), (-25, -5)]:
        m = (db >= lo) & (db < hi)
        if m.sum():
            hit = float((probs[:n][m] > 0.01).mean() * 100)
            lines.append('%4d~%4d dB: %5.1f%% 命中 (%d 帧)' % (lo, hi, hit, int(m.sum())))
            if lo >= -45 and hit > 5:
                usable = True
    return usable, ' | '.join(lines)


def seg_from_probs(probs, thr, minlen):
    idx = np.where(probs > thr)[0]
    out = []
    for sp in np.split(idx, np.where(np.diff(idx) != 1)[0] + 1):
        if len(sp) >= minlen:
            out.append((sp[0] * 0.01, sp[-1] * 0.01))
    return out


def refine(segs, mono, rate, shift):
    hop = int(0.01 * rate)
    n = len(mono) // hop
    fr = mono[:n * hop].reshape(n, hop)
    db = 20 * np.log10(np.maximum(np.sqrt((fr ** 2).mean(1)), 1e-9))
    zcr = np.abs(np.diff(np.sign(fr), axis=1)).mean(1)
    floor = float(np.percentile(db, 10))
    out = []
    for t0, t1 in segs:
        s = max(0, min(n - 1, int(t0 * 100)))
        e = max(s + 1, min(n, int(t1 * 100)))
        k = e
        lim = min(n - 1, e + 25)          # 尾巴最多再吃 250ms
        while k < lim and zcr[k] > 0.15 and db[k] > floor + 6:
            k += 1
        out.append((s / 100.0, (k + 1) / 100.0))
    out.sort()
    merged = []
    for a, b in out:
        if merged and a <= merged[-1][1] + 0.02:
            merged[-1] = (merged[-1][0], max(merged[-1][1], b))
        else:
            merged.append((a, b))
    return merged


def polish(segs, mono, rate, tail_cap=0.5):
    """两处修正（2026-12-04 老板反馈）：
    ① 句尾留得多 → 沿着真正的静音把段尾往后延，直到下一句字头能量起来
    ② 两句间隔小、剪不干净 → 同上延满整段停顿；过响的段判为误检直接剔除
    返回 (new_segs, dropped, extended_ms)
    """
    hop = int(0.01 * rate)
    n = len(mono) // hop
    if n < 4:
        return segs, 0, 0, 0
    fr = mono[:n * hop].reshape(n, hop)
    db = 20 * np.log10(np.maximum(np.sqrt((fr ** 2).mean(1)), 1e-9))
    floor = float(np.percentile(db, 10))
    loud = db[db > floor + 10]
    speech = float(np.median(loud)) if len(loud) else floor + 25
    thr_sil = max(floor + 6, speech - 8)      # 低于此值视为静音（沿停顿延到下一句字头）
    thr_skip = speech - 10                     # 段本身响于此 → 误检
    thr_dense = speech - 10                    # 高于此值视为人声
    cap = int(tail_cap * 100)

    out = []
    dropped = 0
    extended = 0
    trimmed = 0
    moved = 0
    guard = 2          # 20ms 保护（最后一个人声帧之后）
    back = 20          # 最多往回找 200ms
    for t0, t1 in segs:
        s = max(0, min(n - 1, int(t0 * 100)))
        e = max(s + 1, min(n, int(t1 * 100)))
        if float(np.median(db[s:e])) > thr_skip:
            dropped += 1
            continue
        # ① 精确起点：从模型起点往回找最后一个“人声帧”，再留 20ms 保护
        lst = None
        for side in range(0, min(back, s) + 1):
            k = s - side
            if db[k] > thr_dense:
                lst = k
                break
        s2 = s
        if lst is not None and lst + guard < e:
            s2 = lst + guard
            if s2 < s:
                moved += (s - s2) * 10
        # 终点：从起点往后找第一处“人声抬头”，再回退 40ms 保护字头；
        # 不受模型 t1 影响（模型常常把字头算进气口）
        lim = min(n - 1, max(e, int(t0 * 100)) + cap)
        j = s2
        while j < lim and db[j] < thr_sil:
            j += 1
        end = max(s2 + 1, j - 4)
        if end > e:
            extended += (end - e) * 10
        if end < e:
            trimmed += (e - end) * 10
        if (end - s2) < 6:      # <60ms 的细缝不值得切，切了容易出"断"
            continue
        out.append((s2 / 100.0, end / 100.0))

    out.sort()
    merged = []
    for a, b in out:
        if merged and a <= merged[-1][1] + 0.02:
            merged[-1] = (merged[-1][0], max(merged[-1][1], b))
        else:
            merged.append((a, b))
    return merged, dropped, extended, trimmed


def fill_pauses(segs, mono, rate, min_ms=50, guard_ms=20, thr_off=12, zcr_min=0.15):
    """把每一段“真正的停顿”整段静音（不管模型有没有报）。
    专门解决：模型漏报、句尾/句首残留、短间隙剪不干净。
    停顿 = 连续低于 speech-thr_off dB 且长度 ≥ min_ms，且两侧都有人声。
    """
    hop = int(0.01 * rate)
    n = len(mono) // hop
    if n < 4:
        return segs
    fr = mono[:n * hop].reshape(n, hop)
    db = 20 * np.log10(np.maximum(np.sqrt((fr ** 2).mean(1)), 1e-9))
    floor = float(np.percentile(db, 10))
    loud = db[db > floor + 10]
    speech = float(np.median(loud)) if len(loud) else floor + 25
    thr = speech - thr_off
    dense = speech - 10
    g = guard_ms // 10
    need = max(2, min_ms // 10)

    out = list(segs)
    i = 0
    while i < n:
        if db[i] < thr:
            j = i
            while j < n and db[j] < thr:
                j += 1
            if (j - i) >= need:
                # 两侧必须有人声，避免整段空白或文件头尾
                lhs = db[max(0, i - 30):i]
                rhs = db[j:min(n, j + 30)]
                span = fr[i:j]
                zcr = float(np.mean(np.abs(np.diff(np.sign(span), axis=1)) > 0)) if j > i else 0.0
                if len(lhs) and len(rhs) and np.median(lhs) > dense and np.median(rhs) > dense \
                        and zcr >= zcr_min:
                    s = max(0.0, (i - 2) / 100.0)
                    e = min(n / 100.0, (j - 4) / 100.0)
                    if e - s >= 0.05:      # <50ms 不切，避免出"断"
                        out.append((s, e))
            i = j
        else:
            i += 1

    out.sort()
    merged = []
    for a, b in out:
        if merged and a <= merged[-1][1] + 0.02:
            merged[-1] = (merged[-1][0], max(merged[-1][1], b))
        else:
            merged.append((a, b))
    return merged


def head_only_segs(mono, rate, model_segs=None, thr_off=12, max_ms=1500, min_ms=30, end_guard_ms=20, peak_rel=None, start_late_ms=0):
    """句首气口（12:38 修订）：以模型检出的呼吸段为候选，再把每段边界
    推到左右各自的最低点，只切这个鼓包；不做"必须有停顿/必须有字头"的限制，
    否则连读处的呼吸会整批漏掉。
    model_segs: [(t0,t1)] 模型给的呼吸区间；None 时退回包络检测。
    """
    hop = int(0.01 * rate)
    n = len(mono) // hop
    if n < 8:
        return []
    fr = mono[:n * hop].reshape(n, hop)
    db = 20 * np.log10(np.maximum(np.sqrt((fr ** 2).mean(1)), 1e-9))
    dbs = np.convolve(db, np.ones(5) / 5.0, mode='same')
    floor = float(np.percentile(db, 10))
    loud = db[db > floor + 10]
    speech = float(np.median(loud)) if len(loud) else floor + 25
    thr_voice = speech - 2
    out = []

    if model_segs:
        for t0, t1 in model_segs:
            a = max(1, min(n - 2, int(t0 * 100)))
            b = max(a + 1, min(n - 1, int(t1 * 100)))
            # 边界往外推到左右各自的局部最低点（最多各 150ms）
            wa = a
            lim = max(1, a - 15)
            while wa > lim and dbs[wa - 1] <= dbs[wa] + 0.8:
                wa -= 1
            wb = b
            lim2 = min(n - 1, b + 15)
            while wb < lim2 and dbs[wb + 1] <= dbs[wb] + 0.8:
                wb += 1
            wb = max(wa + 3, wb - int(end_guard_ms / 10))   # 字头前留余地，避免突兀
            if start_late_ms > 0:
                wa = min(wb - 3, wa + int(start_late_ms / 10))   # 起点后移 → 多留前一个字尾
            w = (wb - wa) * 10
            if w < min_ms or w > max_ms:
                continue
            if float(np.median(db[wa:wb + 1])) > thr_voice:   # 用中位判断：绝不碰语音
                continue
            if peak_rel is not None and float(np.max(db[wa:wb + 1])) < speech + peak_rel:
                continue   # 太轻的呼吸/底噪不触发（老板 15:04 要求）
            out.append((wa / 100.0, (wb + 1) / 100.0))
    else:
        return []

    out.sort()
    merged = []
    for a, b in out:
        if merged and a <= merged[-1][1] + 0.02:
            merged[-1] = (merged[-1][0], max(merged[-1][1], b))
        else:
            merged.append((a, b))
    return merged


    def bumps(seg, base_db):
        """seg: 停顿段的平滑包络。返回各鼓包的 (左界, 右界)。
        规则：鼓包 = 高于本地底噪 6dB 的连续段，且两侧各有 ≥3 帧安静垫底，
        宽度 60–300ms，峰值必须明显低于说话电平（真呼吸，不是语音）。
        """
        res = []
        m = len(seg)
        if m < 8:
            return res
        thr_b = base_db + rise_db
        i = 0
        while i < m:
            if seg[i] >= thr_b:
                j = i
                while j + 1 < m and seg[j + 1] >= thr_b:
                    j += 1
                # 两侧安静垫底
                left_pad = i
                right_pad = m - 1 - j
                w = (j - i + 1) * 10
                if left_pad >= 2 and right_pad >= 2 and 50 <= w <= 320:
                    res.append((max(0, i - 1), min(m - 1, j + 1)))
                i = j + 1
            else:
                i += 1
        return res

    out = []
    for j in range(1, n):
        if not (db[j] >= onset_thr and db[j - 1] < onset_thr):
            continue
        k = j
        steps = 0
        while k > 0 and db[k - 1] < sil and steps < back:
            k -= 1
            steps += 1
        if j - k < 8:
            continue
        seg = dbs[k:j - guard] if j - guard > k + 3 else dbs[k:j]
        if len(seg) < 8:
            continue
        base_db = float(np.percentile(seg, 15))
        for a, b in bumps(seg, base_db):
            ga, gb = k + a, k + b
            if float(np.max(db[ga:gb + 1])) > onset_thr:   # 安全阀：绝不碰语音电平
                continue
            out.append((ga / 100.0, gb / 100.0))

    out.sort()
    merged = []
    for a, b in out:
        if merged and a <= merged[-1][1] + 0.02:
            merged[-1] = (merged[-1][0], max(merged[-1][1], b))
        else:
            merged.append((a, b))
    return merged


def apply_mute(x2d, segs, rate, shift, gate_db=None):
    """把气口段写成纯零。
    入口：8ms 线性淡入到零（防爆音）；
    出口：不淡回原音量，而是退到最近的零交叉点硬切（老板 12-04 反馈：淡回原音量会在句尾重新露一口气）。
    """
    rin = int(0.008 * rate)
    mono = x2d[:, 0] if x2d.ndim > 1 else x2d
    for t0, t1 in segs:
        dur = max(0.001, t1 - t0)
        # polish 已给出精确起点；这里只留 20ms 小保护（避免咬到前一句尾巴的衰减）
        sh_ms = min(0.02, 0.2 * dur)
        a = max(0, int((t0 + sh_ms) * rate))
        b = min(len(x2d), int(t1 * rate))
        nn = b - a
        if nn <= 0:
            continue
        # 出口对齐零交叉，避免残留半步波形
        zr = None
        for d in range(0, min(int(0.005 * rate), b - a)):
            i = b - d
            if i <= 0 or i >= len(mono):
                break
            if (mono[i - 1] <= 0) != (mono[i] <= 0):
                zr = i
                break
        if zr:
            b = zr
            nn = b - a
        g = np.ones(nn, dtype=np.float32)
        r1 = min(rin, nn); g[:r1] = np.linspace(0, 1, r1, endpoint=False)
        mul = 1.0 - g
        if gate_db is not None:
            # 不写纯零：最多压到 gate_db（保留房间底噪的"活气"）
            floor_mul = 10.0 ** (gate_db / 20.0)
            mul = np.maximum(mul, floor_mul)
        x2d[a:b] *= mul[:, None]
    return x2d


def pinknoise(n, rng):
    """FFT 法生成 1/f 噪声"""
    spec = np.fft.rfft(rng.standard_normal(n))
    f = np.fft.rfftfreq(n, 1.0 / 48000.0)
    f[0] = f[1] if len(f) > 1 else 1.0
    spec = spec / np.sqrt(f)
    out = np.fft.irfft(spec, n)
    return out / (np.max(np.abs(out)) + 1e-12)


def fill_pink(x2d, segs, rate, rel_db=-6.0, seed=20261204):
    """把静音段填极低粉噪（老板 15:20 定：保持到零但补底噪，避免过干净）"""
    ch_n = x2d.shape[1] if x2d.ndim > 1 else 1
    mono = x2d[:, 0] if x2d.ndim > 1 else x2d
    hop = int(0.01 * rate)
    n = len(mono) // hop
    fr = mono[:n * hop].reshape(n, hop)
    db = 20 * np.log10(np.maximum(np.sqrt((fr ** 2).mean(1)), 1e-9))
    floor = float(np.percentile(db, 15))
    target = floor + rel_db
    rng = np.random.default_rng(seed)
    for t0, t1 in segs:
        a = max(0, int(t0 * rate)); b = min(len(x2d), int(t1 * rate))
        nn = b - a
        if nn <= 0:
            continue
        for c in range(ch_n):
            p = pinknoise(nn, rng)
            p *= 10 ** (target / 20.0) / (np.sqrt(np.mean(p ** 2)) + 1e-12)
            x2d[a:b, c] = p.astype(x2d.dtype)
        # 8ms 淡入淡出，避免接缝
        r = min(int(0.008 * rate), nn // 2)
        if r > 0:
            ramp = np.linspace(0, 1, r, endpoint=False)[:, None]
            x2d[a:a + r] *= ramp
            x2d[b - r:b] *= ramp[::-1]
    return x2d


def write_zero_bytes(src, dst, segs, rate, bps, ch):
    """把气口区间对应的字节清零，其余字节逐字节照抄（16/24bit 用）。"""
    b = bytearray(open(src, 'rb').read())
    i, di, dsz = 12, None, None
    while i < len(b) - 8:
        cid = bytes(b[i:i + 4]); sz = struct.unpack('<I', b[i + 4:i + 8])[0]
        if cid == b'data':
            di, dsz = i, sz
            break
        i += 8 + sz + (sz & 1)
    if di is None:
        raise RuntimeError('找不到 data chunk')
    off = di + 8
    bps_bytes = bps // 8
    frame_bytes = bps_bytes * ch
    nframes = dsz // frame_bytes
    for t0, t1 in segs:
        dur = max(0.001, t1 - t0)
        sh = min(0.02, 0.2 * dur)          # 与 apply_mute 同口径的小保护
        a = max(0, int((t0 + sh) * rate))
        bb = min(nframes, int(t1 * rate))
        if bb <= a:
            continue
        s0 = off + a * frame_bytes
        s1 = off + bb * frame_bytes
        b[s0:s1] = b'\x00' * (s1 - s0)
    open(dst, 'wb').write(bytes(b))


def src_bitrate(path, default=320000):
    try:
        out = subprocess.run(['ffprobe', '-v', 'error', '-show_entries', 'format=bit_rate',
                              '-of', 'default=nw=1:nk=1', path],
                             capture_output=True, text=True).stdout.strip()
        v = int(out)
        return v if v > 0 else default
    except Exception:
        return default


def reencode_like_source(tmp_wav, src_path, rate, ch, out_base):
    """按输入文件的容器/码率把处理结果重新编码，返回最终输出路径。
    MP3/AAC 属有损，重编码会再掉一次密度；FLAC 无损。其余一律保留 WAV。
    """
    ext = os.path.splitext(src_path)[1].lower()
    if ext in ('.mp3',):
        dst = out_base + '.mp3'
        br = max(src_bitrate(src_path), 192000)
        sh(['ffmpeg', '-v', 'error', '-y', '-i', tmp_wav, '-c:a', 'libmp3lame',
            '-b:a', str(br), '-ar', str(rate), '-ac', str(ch), dst])
        return dst
    if ext in ('.m4a', '.aac', '.mp4'):
        dst = out_base + '.m4a'
        br = max(src_bitrate(src_path), 192000)
        sh(['ffmpeg', '-v', 'error', '-y', '-i', tmp_wav, '-c:a', 'aac',
            '-b:a', str(br), '-ar', str(rate), '-ac', str(ch), dst])
        return dst
    if ext in ('.flac',):
        dst = out_base + '.flac'
        sh(['ffmpeg', '-v', 'error', '-y', '-i', tmp_wav, '-c:a', 'flac',
            '-ar', str(rate), '-ac', str(ch), dst])
        return dst
    return None

def normalize_channel_mask(path, ch):
    """修正 WAVE_FORMAT_EXTENSIBLE 里的声道掩码。
    某些 DAW 导出的单声道会带 mask=0x2(仅右声道)，播放器照做就只响右边。
    单声道规范掩码=0x4(中置)，立体声=0x3(左|右)。mask=0(未指定)不动。
    """
    if ch not in (1, 2):
        return False
    want = 0x4 if ch == 1 else 0x3
    try:
        b = bytearray(open(path, 'rb').read())
    except Exception:
        return False
    i = 12
    while i < len(b) - 8:
        cid = bytes(b[i:i + 4]); sz = struct.unpack('<I', b[i + 4:i + 8])[0]
        if cid == b'fmt ':
            if sz < 40:
                return False
            tag = struct.unpack('<H', b[i + 8:i + 10])[0]
            if tag != 0xFFFE:
                return False
            off = i + 8 + 20
            mask = struct.unpack('<I', b[off:off + 4])[0]
            if mask in (0, want):
                return False
            b[off:off + 4] = struct.pack('<I', want)
            open(path, 'wb').write(bytes(b))
            print('声道掩码已修正 0x%x → 0x%x（%d 声道）' % (mask, want, ch))
            return True
        i += 8 + sz + (sz & 1)
    return False

def write_preserving_header(src, dst, data_f32):
    """把处理后的样本写回，文件头（含 fmt/extensible 字段）逐字节照搬；长度严格对齐原 data chunk"""
    b = bytearray(open(src, 'rb').read())
    i, di, dsz = 12, None, None
    while i < len(b) - 8:
        cid = bytes(b[i:i + 4]); sz = struct.unpack('<I', b[i + 4:i + 8])[0]
        if cid == b'data':
            di, dsz = i, sz
            break
        i += 8 + sz + (sz & 1)
    if di is None:
        raise RuntimeError('找不到 data chunk')
    off = di + 8
    need = dsz // 4                      # 原始样本数（f32 = 4 字节）
    x = np.asarray(data_f32, dtype='<f4').reshape(-1)
    if len(x) > need:
        x = x[:need]
    elif len(x) < need:
        x = np.concatenate([x, np.zeros(need - len(x), dtype='<f4')])
    b[off:off + dsz] = x.tobytes()
    open(dst, 'wb').write(bytes(b))


def main():
    args = sys.argv[1:]
    if not args:
        print(__doc__); sys.exit(1)
    src = args[0]
    def opt(name, default):
        return type(default)(args[args.index(name) + 1]) if name in args else default
    out = args[args.index('-o') + 1] if '-o' in args else os.path.splitext(src)[0] + '_气口静音.wav'
    shift = opt('--shift', 0.15)
    thr = opt('--thr', 0.01)
    minlen = opt('--minlen', 6)
    dry = '--dry-run' in args

    # —— 非 WAV 源（mp3/m4a/flac…）先解成同参数 WAV：WAV 才能逐字节改，
    #    且 MP3 本来也无法就地改（重编码必掉密度）。输出一律 WAV。
    def _is_wav(p):
        try:
            with open(p, 'rb') as f:
                h = f.read(12)
            return h[:4] == b'RIFF' and h[8:12] == b'WAVE'
        except Exception:
            return False
    orig_src = src
    tmp_src = None
    if not _is_wav(src):
        fd, tmp_src = tempfile.mkstemp(suffix='.wav'); os.close(fd)
        sh(['ffmpeg', '-v', 'error', '-y', '-i', src, '-c:a', 'pcm_s24le', tmp_src])
        print('源不是 WAV，已解码为临时 WAV 处理（输出仍为 WAV）')
        src = tmp_src
    info = probe(src)
    rate = int(info.get('sample_rate', 48000))
    ch = int(info.get('channels', 1))
    print('输入 %s ｜ %s Hz ｜ %s 声道 ｜ %s bit' % (os.path.basename(src), rate, ch, info.get('bits_per_sample', '?')))

    raw = os.path.join(tempfile.gettempdir(), '_bc_%d.bin' % os.getpid())
    x = decode(src, rate, ch, raw).reshape(-1, ch)
    os.unlink(raw)
    mono = x.mean(axis=1)

    # 检测用 16k 单声道
    raw16 = os.path.join(tempfile.gettempdir(), '_bc16_%d.bin' % os.getpid())
    sh(['ffmpeg', '-v', 'error', '-y', '-i', src, '-ac', '1', '-ar', str(SR_DET), '-f', 'f32le', raw16])
    wav16 = np.fromfile(raw16, dtype='<f4'); os.unlink(raw16)

    model = load_model()
    probs = detect(wav16, model)
    ok, rep = readiness(probs, wav16)
    print('体检：', rep)
    if not ok:
        print('⚠ 这条素材里没有"可剪的气口"（气口比语音低太多，或压缩把气口压平了）。')
        print('  继续硬剪没有意义。建议换干声，或先在 DAW 里确认气口可闻。')

    segs = seg_from_probs(probs, thr, minlen)
    raw_segs = list(segs)
    segs = refine(segs, mono, rate, shift)
    tail_cap = opt('--tail', 0.5)
    segs, dropped, extended, trimmed = polish(segs, mono, rate, tail_cap)
    mode = args[args.index('--mode') + 1] if '--mode' in args else 'breath'
    if mode == 'head':
        before = len(segs)
        pr = float(args[args.index('--peak-rel') + 1]) if '--peak-rel' in args else None
        guard_ms = float(args[args.index('--guard') + 1]) if '--guard' in args else 20.0
        late_ms = float(args[args.index('--startlate') + 1]) if '--startlate' in args else 0.0
        segs = head_only_segs(mono, rate, model_segs=raw_segs, peak_rel=pr,
                              end_guard_ms=guard_ms, start_late_ms=late_ms)
        print('句首模式：模型 %d 段 → 句首气口 %d 段' % (before, len(segs)))
    elif opt('--fill', 1):
        before = len(segs)
        segs = fill_pauses(segs, mono, rate)
        print('停顿填充：%d 段 → %d 段' % (before, len(segs)))
    total = sum(b - a for a, b in segs)
    print('气口 %d 处 ｜ 合计 %.1f 秒 ｜ 起点按人声精确对齐（保护 %.0f ms）｜ 句尾延展 %.0f ms ｜ 剔除误检 %d 处'
          % (len(segs), total, 20, extended, dropped))

    if dry:
        for a, b in segs[:20]:
            print('  %02d:%06.3f-%02d:%06.3f' % (int(a // 60), a % 60, int(b // 60), b % 60))
        return

    gate = float(args[args.index('--gate') + 1]) if '--gate' in args else None
    apply_mute(x, segs, rate, shift, gate_db=(None if gate is None else float(gate)))
    pink = float(args[args.index('--pink') + 1]) if '--pink' in args else None
    if pink is not None and x.ndim > 1:
        fill_pink(x, segs, rate, rel_db=pink)
    bps = int(info.get('bits_per_sample', 32) or 32)
    # 先写中间的 WAV；若源不是 WAV，稍后再按源格式编码出去
    target_ext = None   # 一律输出 WAV：有损格式重编码会再掉一次音质，老板已否
    write_out = out
    if target_ext and not out.lower().endswith('.wav'):
        write_out = os.path.join(tempfile.gettempdir(), '_bc_out_%d.wav' % os.getpid())
    if bps == 32:
        write_preserving_header(src, write_out, x.reshape(-1))
    else:
        # 非 32bit（16/24）：直接按字节把气口段写零，其余字节原样保留
        # —— 不做任何重编码，逐字节保真
        write_zero_bytes(src, write_out, segs, rate, bps, ch)
    normalize_channel_mask(write_out, ch)
    # 按输入格式同步输出（WAV 进 WAV 出，MP3 进 MP3 出，采样率/声道跟随源）
    if target_ext:
        base_no_ext = os.path.splitext(out)[0]
        final = reencode_like_source(write_out, orig_src, rate, ch, base_no_ext)
        if final:
            for f in {write_out, out}:
                if f and os.path.exists(f) and f != final:
                    try:
                        os.unlink(f)
                    except Exception:
                        pass
            out = final
            print('已按输入格式输出（%s，%s Hz，%s 声道）' % (os.path.splitext(final)[1], rate, ch))
    csvp = os.path.splitext(out)[0] + '_气口清单.csv'
    with open(csvp, 'w', newline='') as f:
        w = csv.writer(f)
        w.writerow(['start_s', 'end_s', 'dur_ms'])
        for a, b in segs:
            w.writerow(['%.2f' % a, '%.2f' % b, int(round((b - a) * 1000))])
    print('输出', out)
    print('清单', csvp)


if __name__ == '__main__':
    main()
