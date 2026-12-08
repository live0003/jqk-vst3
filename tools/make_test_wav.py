#!/usr/bin/env python3
"""生成一段 20 秒测试音频：有声-静音-有声-静音-有声，用来验证剪气口引擎。

用法：python3 make_test_wav.py 输出路径.wav
"""
import math
import struct
import sys
import wave

SR = 44100
DUR = 20.0
AMP = 0.12
# 有声音的区间与对应频率；区间之外一律静音
VOICED = ((0.0, 6.0, 220.0), (9.0, 14.0, 330.0), (17.0, 20.0, 440.0))


def main(path):
    frames = bytearray()
    for i in range(int(SR * DUR)):
        t = i / SR
        amp = 0.0
        for start, end, freq in VOICED:
            if start <= t < end:
                amp = AMP * math.sin(2.0 * math.pi * freq * t)
                break
        v = int(max(-1.0, min(1.0, amp)) * 32767)
        frames += struct.pack("<hh", v, v)
    with wave.open(path, "wb") as w:
        w.setnchannels(2)
        w.setsampwidth(2)
        w.setframerate(SR)
        w.writeframes(bytes(frames))
    print(f"写入 {path}: {DUR}s / {SR}Hz / 立体声 / 16bit")


if __name__ == "__main__":
    main(sys.argv[1] if len(sys.argv) > 1 else "test_in.wav")
