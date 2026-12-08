#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""jqk_postcheck.py —— 剪后体检 + 把气口写成 Audition 标记

用法:
    python jqk_postcheck.py <剪后.wav> <气口清单.csv> [--quiet]

做两件事:
  1. 逐段体检（不改音频）:
     · 段内残留 —— 写完零之后段中间还有没有能量
     · 起音距离 —— 段尾到下一个字起音有多远，太近就是咬字风险
     · 前字尾   —— 段首之前那一下是不是切在上一字的衰减里
  2. 把每处气口写成 WAV 里的标记（_PMX + cue/labl 两套都写），
     Audition 打开就能在标记面板看到，并写进 "CuePoint Markers" 轨。

输出的体检行给面板读，标记自动写回同一个 wav（先写临时文件再替换）。
"""
import sys, os, csv, struct, subprocess, tempfile

try:
    sys.stdout.reconfigure(encoding='utf-8', errors='replace')
    sys.stderr.reconfigure(encoding='utf-8', errors='replace')
except Exception:
    pass

import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
_ff = os.path.join(HERE, '..', 'bin', 'ffmpeg.exe')
FFMPEG = _ff if os.path.exists(_ff) else 'ffmpeg'

SR = 16000          # 分析用采样率
HOP = 160           # 10ms 一帧
SOUND = -15.0       # 相对语音中位电平，超过这么多算"有声音"
RESID_OK = -70.0    # 段内 RMS 低于此值视为干净
RESID_WARN = -45.0  # 高于此值视为明显没剪干净
GAP_BAD = 20        # 起音距离 < 20ms 判咬字风险
GAP_WARN = 50       # 20~50ms 判需要抽查


def decode16(path):
    tmp = os.path.join(tempfile.gettempdir(), '_jqk_chk_%d.bin' % os.getpid())
    subprocess.run([FFMPEG, '-v', 'error', '-y', '-i', path, '-ac', '1',
                    '-ar', str(SR), '-f', 'f32le', tmp], check=True)
    x = np.fromfile(tmp, dtype='<f4')
    try:
        os.unlink(tmp)
    except OSError:
        pass
    return x


def frame_db(x):
    n = len(x) // HOP
    if n < 8:
        return np.array([])
    fr = x[:n * HOP].reshape(n, HOP)
    return 20 * np.log10(np.maximum(np.sqrt((fr ** 2).mean(1)), 1e-9))


def load_csv(path):
    segs = []
    with open(path, encoding='utf-8') as f:
        for row in csv.DictReader(f):
            try:
                s = float(row.get('start_s') or 0)
                e = float(row.get('end_s') or 0)
            except (TypeError, ValueError):
                continue
            if e > s:
                segs.append((s, e))
    return segs


def wav_meta(d):
    if d[:4] != b'RIFF' or d[8:12] != b'WAVE':
        raise ValueError('不是 WAV')
    pos = 12
    fmt = None
    while pos + 8 <= len(d):
        cid = d[pos:pos + 4]
        sz = struct.unpack('<I', d[pos + 4:pos + 8])[0]
        body = d[pos + 8:pos + 8 + sz]
        if cid == b'fmt ':
            fmt = body
        pos += 8 + sz + (sz & 1)
    if fmt is None:
        raise ValueError('缺 fmt 块')
    ch, rate = struct.unpack('<HI', fmt[2:8])
    bits = struct.unpack('<H', fmt[14:16])[0] if len(fmt) >= 16 else 16
    return ch, rate, bits


def chunk(cid, body):
    out = cid + struct.pack('<I', len(body)) + body
    if len(body) % 2:
        out += b'\x00'
    return out


def xmp_block(marks, rate, bits):
    typ = {16: '16Int', 24: '24Int', 32: '32Float'}.get(bits, '16Int')
    li = []
    for name, t, _lvl in marks:
        li.append(
            '        <rdf:li rdf:parseType="Resource">\n'
            '         <xmpDM:startTime>%d</xmpDM:startTime>\n'
            '         <xmpDM:name>%s</xmpDM:name>\n'
            '         <xmpDM:type>Cue</xmpDM:type>\n'
            '        </rdf:li>' % (int(round(t * rate)), esc(name)))
    head = (
        '<?xpacket begin="\ufeff" id="W5M0MpCehiHzreSzNTczkc9d"?>\n'
        '<x:xmpmeta xmlns:x="adobe:ns:meta/" x:xmptk="Adobe XMP Core 5.6-c140">\n'
        ' <rdf:RDF xmlns:rdf="http://www.w3.org/1999/02/22-rdf-syntax-ns#">\n'
        '  <rdf:Description rdf:about=""\n'
        '    xmlns:xmpDM="http://ns.adobe.com/xmp/1.0/DynamicMedia/"\n'
        '    xmlns:xmp="http://ns.adobe.com/xap/1.0/"\n'
        '    xmp:CreatorTool="jqk_postcheck"\n'
        '    xmpDM:audioSampleRate="%d"\n'
        '    xmpDM:audioSampleType="%s">\n'
        '   <xmpDM:Tracks>\n'
        '    <rdf:Bag>\n'
        '     <rdf:li rdf:parseType="Resource">\n'
        '      <xmpDM:trackName>CuePoint Markers</xmpDM:trackName>\n'
        '      <xmpDM:trackType>Flexible</xmpDM:trackType>\n'
        '      <xmpDM:frameRate>f%d</xmpDM:frameRate>\n'
        '      <xmpDM:markers>\n'
        '       <rdf:Seq>\n' % (rate, typ, rate))
    tail = (
        '\n       </rdf:Seq>\n'
        '      </xmpDM:markers>\n'
        '     </rdf:li>\n'
        '    </rdf:Bag>\n'
        '   </xmpDM:Tracks>\n'
        '  </rdf:Description>\n'
        ' </rdf:RDF>\n'
        '</x:xmpmeta>\n'
        '<?xpacket end="w"?>')
    return (head + '\n'.join(li) + tail).encode('utf-8')


def esc(s):
    return (s.replace('&', '&amp;').replace('<', '&lt;')
             .replace('>', '&gt;').replace('"', '&quot;'))


def cue_blocks(marks, rate):
    pts = b''
    for i, (_n, t, _l) in enumerate(marks):
        pts += struct.pack('<II4sIII', i + 1, 0, b'data', 0, 0, int(round(t * rate)))
    cue = struct.pack('<I', len(marks)) + pts
    adtl = b''
    for i, (n, _t, _l) in enumerate(marks):
        raw = n.encode('utf-8') + b'\x00'
        if len(raw) % 2:
            raw += b'\x00'
        adtl += b'labl' + struct.pack('<I', 4 + len(raw)) + struct.pack('<I', i + 1) + raw
    return cue, adtl


def write_markers(wav_path, marks):
    """把标记写进 wav：重排 fmt/data，去掉旧的 cue/LIST/_PMX，再追加新块"""
    d = open(wav_path, 'rb').read()
    ch_n, rate, bits = wav_meta(d)
    pos = 12
    fmt = data = None
    while pos + 8 <= len(d):
        cid = d[pos:pos + 4]
        sz = struct.unpack('<I', d[pos + 4:pos + 8])[0]
        body = d[pos + 8:pos + 8 + sz]
        if cid == b'fmt ':
            fmt = body
        elif cid == b'data':
            data = body
        pos += 8 + sz + (sz & 1)
    if fmt is None or data is None:
        raise ValueError('wav 结构异常')
    payload = chunk(b'fmt ', fmt) + chunk(b'data', data)
    cue, adtl = cue_blocks(marks, rate)
    payload += chunk(b'cue ', cue) + chunk(b'LIST', b'adtl' + adtl)
    payload += chunk(b'_PMX', xmp_block(marks, rate, bits))
    out = b'RIFF' + struct.pack('<I', len(payload) + 4) + b'WAVE' + payload
    tmp = wav_path + '.jqk_tmp'
    with open(tmp, 'wb') as f:
        f.write(out)
    os.replace(tmp, wav_path)
    return len(out)


def dump_wave_json(x, rows, out_path, cols=1600):
    """把包络压成每列一对 min/max，连同气口等级一起给界面画图"""
    import json
    n = len(x)
    dur = n / float(SR)
    step = max(1, n // cols)
    pk = []
    for i in range(0, n, step):
        seg = x[i:i + step]
        if len(seg) == 0:
            break
        pk.append(round(float(seg.min()), 4))
        pk.append(round(float(seg.max()), 4))
    data = {
        'dur': round(dur, 3),
        'sr': SR,
        'cols': len(pk) // 2,
        'peaks': pk,
        'segs': [{'s': round(r[5], 3),
                  'e': round(r[5] + r[1] / 1000.0, 3),
                  'ms': r[1],
                  'lvl': r[2],
                  'why': '，'.join(r[4])} for r in rows],
    }
    with open(out_path, 'w', encoding='utf-8') as f:
        json.dump(data, f, ensure_ascii=False, separators=(',', ':'))
    return out_path


def main():
    args = [a for a in sys.argv[1:] if not a.startswith('--')]
    nomark = '--no-mark' in sys.argv
    if len(args) < 2:
        print(__doc__)
        return 1
    wav, csv_path = args[0], args[1]

    segs = load_csv(csv_path)
    if not segs:
        print('体检：清单里没有气口段')
        return 0

    x = decode16(wav)
    db = frame_db(x)
    if len(db) == 0:
        print('体检：音频太短，跳过')
        return 0

    floor = float(np.percentile(db, 10))
    loud = db[db > floor + 10]
    speech = float(np.median(loud)) if len(loud) else floor + 25
    voice_gate = speech + SOUND

    rows = []
    n_ok = n_warn = n_bad = 0
    for s, e in segs:
        a = max(0, int(round(s * 100)))
        b = min(len(db) - 1, int(round(e * 100)))
        dur_ms = int(round((e - s) * 1000))
        if b <= a:
            continue

        # 1) 写零是否真的写进去了：看段中间那一段的能量中位数
        pad = max(1, int((b - a) * 0.2))
        mid = db[a + pad:b - pad + 1]
        resid = float(np.median(mid)) if len(mid) else -120.0

        # 2) 切进字头：段尾最后 3 帧（写零范围内）是否已经到语音电平
        tail = db[max(0, b - 3):b]
        bite = int((tail > speech - 12).sum()) if len(tail) else 0

        # 3) 切进前一字尾：段首前 2 帧是否还在语音电平
        head = db[max(0, a - 2):a]
        pre = int((head > speech - 12).sum()) if len(head) else 0

        lvl = 0   # 0 干净 1 注意 2 需确认
        why = []
        if resid > RESID_WARN:
            lvl = 2
            why.append('段内中位 %.0fdB，没写干净' % resid)
        elif resid > RESID_OK:
            lvl = max(lvl, 1)
            why.append('段内中位 %.0fdB，有轻微残留' % resid)
        if bite >= 2:
            lvl = 2
            why.append('段尾已是语音电平，切进字头')
        elif bite == 1:
            lvl = max(lvl, 1)
            why.append('段尾擦着字头')
        if pre >= 2:
            lvl = max(lvl, 1)
            why.append('切进前一字尾巴')

        if lvl == 2:
            n_bad += 1
        elif lvl == 1:
            n_warn += 1
        else:
            n_ok += 1

        tag = ''
        if lvl == 2:
            tag = ' ! '
        elif lvl == 1:
            tag = ' ? '
        name = ('%s气口 %dms' % (tag, dur_ms)).strip()
        ts = '%02d:%05.2f' % (int(s // 60), s % 60)
        rows.append((ts, dur_ms, lvl, name, why, s))

    print('体检：%d 处干净 ｜ %d 处注意 ｜ %d 处需确认' % (n_ok, n_warn, n_bad))
    for ts, dur_ms, lvl, name, why, _s in rows:
        if lvl == 0:
            continue
        print('  %s 气口 %dms  %s' % (ts, dur_ms, '，'.join(why)))

    if not nomark:
        try:
            size = write_markers(wav, [(r[3], r[5], r[2]) for r in rows])
            print('已写入 %d 个标记（Audition 打开即可看到，%d 字节）' % (len(rows), size))
        except Exception as ex:
            print('⚠ 写标记失败：%s（音频本身没问题）' % ex)

    # 给界面画波形用：包络 + 每处气口的等级
    try:
        js = dump_wave_json(x, rows, os.path.splitext(wav)[0] + '_波形.json')
        print('波形数据：%s' % js)
    except Exception as ex:
        print('⚠ 波形数据生成失败：%s' % ex)

    return 0


if __name__ == '__main__':
    sys.exit(main())
