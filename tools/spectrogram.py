#!/usr/bin/env python3
"""Waveform + spectrogram PNG of one or more mono 16-bit WAV files (sturmovik --wav output).

  tools/spectrogram.py out.png a.wav [b.wav ...] [--title T] [--fmax HZ]
"""
import argparse
import wave

import numpy as np
import matplotlib
matplotlib.use('Agg')
import matplotlib.pyplot as plt


def load(path):
    with wave.open(path) as w:
        rate = w.getframerate()
        x = np.frombuffer(w.readframes(w.getnframes()), dtype='<i2').astype(np.float32) / 32768
    return rate, x


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('png')
    ap.add_argument('wavs', nargs='+')
    ap.add_argument('--title', default='')
    ap.add_argument('--fmax', type=float, default=6000)
    ap.add_argument('--labels', help='comma-separated row labels')
    a = ap.parse_args()
    labels = a.labels.split(',') if a.labels else a.wavs
    n = len(a.wavs)
    single = n == 1
    fig, axes = plt.subplots(n * 2 if single else n, 1, figsize=(12, 4.5 if single else 1.1 * n + 1),
                             squeeze=False, gridspec_kw={'height_ratios': [1, 3]} if single else None)
    axes = axes[:, 0]
    for i, (p, lab) in enumerate(zip(a.wavs, labels)):
        rate, x = load(p)
        t = np.arange(len(x)) / rate
        if single:
            axes[0].plot(t, x, lw=0.3, color='#335')
            axes[0].set_xlim(0, t[-1] if len(t) else 1)
            axes[0].set_ylim(-1, 1)
            axes[0].set_ylabel('amp')
            ax = axes[1]
        else:
            ax = axes[i]
        ax.specgram(x + 1e-9, NFFT=2048 if single else 1024, Fs=rate, noverlap=1536 if single else 768,
                    cmap='magma', vmin=-120, vmax=-20)
        ax.set_ylim(0, a.fmax)
        if single:
            ax.set_xlabel('s')
            ax.set_ylabel('Hz')
        else:
            ax.set_ylabel(lab, rotation=0, ha='right', va='center', fontsize=8)
            ax.set_yticks([])
            ax.set_xlim(0, max(t[-1] if len(t) else 1, 0.1))
            if i != n - 1:
                ax.set_xticks([])
    if a.title:
        fig.suptitle(a.title)
    fig.tight_layout()
    fig.savefig(a.png, dpi=110)


if __name__ == '__main__':
    main()
