#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""numpy 版 librosa 等价特征（mel + zcr + 方差），避免依赖 numba"""
import numpy as np

SR = 16000
N_FFT = int(SR*0.025)   # 400
HOP = int(SR*0.01)      # 160
N_MELS = 128

F_SP = 200.0/3.0
MIN_LOG_HZ = 1000.0
MIN_LOG_MEL = MIN_LOG_HZ/F_SP
LOGSTEP = np.log(6.4)/27.0

def hz_to_mel(f):
    """librosa 默认 htk=False 的 Slaney 刻度"""
    f = np.asarray(f, dtype=float)
    mel = f/F_SP
    log_t = f >= MIN_LOG_HZ
    mel = np.where(log_t, MIN_LOG_MEL + np.log(np.maximum(f, 1e-9)/MIN_LOG_HZ)/LOGSTEP, mel)
    return mel

def mel_to_hz(m):
    m = np.asarray(m, dtype=float)
    f = F_SP*m
    log_t = m >= MIN_LOG_MEL
    f = np.where(log_t, MIN_LOG_HZ*np.exp(LOGSTEP*(m-MIN_LOG_MEL)), f)
    return f

def mel_filterbank(sr=SR, n_fft=N_FFT, n_mels=N_MELS, fmin=0.0, fmax=None):
    if fmax is None: fmax = sr/2.0
    mels = np.linspace(hz_to_mel(fmin), hz_to_mel(fmax), n_mels+2)
    hz = mel_to_hz(mels)
    freqs = np.fft.rfftfreq(n_fft, 1.0/sr)
    fb = np.zeros((n_mels, len(freqs)))
    for i in range(n_mels):
        lo, ce, hi = hz[i], hz[i+1], hz[i+2]
        left = (freqs - lo)/(ce - lo + 1e-12)
        right = (hi - freqs)/(hi - ce + 1e-12)
        fb[i] = np.maximum(0, np.minimum(left, right))
    # slaney 面积归一化
    enorm = 2.0/(hz[2:n_mels+2] - hz[:n_mels])
    fb *= enorm[:, None]
    return fb.astype(np.float32)

_FB = None
def melspectrogram_db(wav, sr=SR):
    global _FB
    if _FB is None: _FB = mel_filterbank(sr)
    if len(wav) < N_FFT:
        wav = np.pad(wav, (0, N_FFT-len(wav)))
    # center=True, reflect pad
    pad = N_FFT//2
    y = np.pad(wav, (pad, pad), mode='reflect')
    n = 1 + (len(y) - N_FFT)//HOP
    idx = np.arange(N_FFT)[None, :] + HOP*np.arange(n)[:, None]
    frames = y[idx] * np.hanning(N_FFT)[None, :]
    spec = np.fft.rfft(frames, n=N_FFT, axis=1)
    power = np.abs(spec)**2
    mel = (power @ _FB.T).T   # [n_mels, frames]
    # power_to_db(ref=max, top_db=80)
    ref = np.max(mel)
    log_spec = 10.0*np.log10(np.maximum(1e-10, mel)) - 10.0*np.log10(np.maximum(1e-10, ref))
    log_spec = np.maximum(log_spec, log_spec.max() - 80.0)
    return log_spec.astype(np.float32)

def zcr(wav, win=N_FFT, hop=HOP):
    pad = win//2
    y = np.pad(wav, (pad, pad), mode='constant')
    n = 1 + (len(y)-win)//hop
    idx = np.arange(win)[None, :] + hop*np.arange(n)[:, None]
    f = np.sign(y[idx])
    return (np.sum(np.abs(f[:, 1:] - f[:, :-1]), axis=1)*0.5/win).astype(np.float32)

def feature_extractor_np(wav, sr=SR):
    import torch
    mel = melspectrogram_db(wav, sr)
    z = zcr(wav)
    v = np.var(mel, axis=0).astype(np.float32)
    L = min(mel.shape[1], len(z), len(v))
    mel = mel[:, :L]; z = z[:L]; v = v[:L]
    m = torch.tensor(mel).unsqueeze(0)
    zz = torch.tensor(z).unsqueeze(0).unsqueeze(1).expand(-1, 128, -1)
    vv = torch.tensor(v).unsqueeze(0).unsqueeze(1).expand(-1, m.shape[1], -1)
    feature = torch.stack((m, vv, zz), dim=1)
    return feature, torch.tensor([L])
