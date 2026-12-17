#!/usr/bin/env python3
"""Detect discontinuities in a master-recorded steady hi-hat sequence.

The recorder may start between tracker ticks, so this script locates the first
hit and refines every later expected hit locally.  It deliberately keeps raw
level for click detection; only the stacked onset display is normalised.
"""
import argparse
import csv
import json
from pathlib import Path

import matplotlib.pyplot as plt
import numpy as np
from scipy import signal
from scipy.io import wavfile


def read_audio(path):
    rate, audio = wavfile.read(path)
    audio = np.asarray(audio)
    if audio.ndim == 2:
        source_dtype = audio.dtype
        audio = audio.astype(np.float64).mean(axis=1)
    else:
        source_dtype = audio.dtype
        audio = audio.astype(np.float64)
    if np.issubdtype(source_dtype, np.integer):
        audio /= float(np.iinfo(source_dtype).max + 1)
    return rate, audio


def robust_threshold(values, deviations=8.0):
    median = float(np.median(values))
    mad = float(np.median(np.abs(values - median)))
    return median + deviations * max(1.4826 * mad, 1.0e-12), median, mad


def local_energy(samples, window):
    return np.convolve(samples * samples, np.ones(window) / window, mode="same")


def locate_onsets(samples, rate, interval_samples, count, lead_samples):
    sos = signal.butter(4, min(0.98, 8000.0 / (rate * 0.5)), btype="highpass", output="sos")
    high = signal.sosfiltfilt(sos, samples)
    energy = local_energy(high, max(1, int(rate * 0.001)))
    initial_end = min(len(samples), lead_samples + interval_samples)
    first = lead_samples + int(np.argmax(energy[lead_samples:initial_end]))
    search = max(1, int(rate * 0.015))
    onsets = []
    for index in range(count):
        expected = first + index * interval_samples
        if expected >= len(samples):
            break
        begin, end = max(0, expected - search), min(len(samples), expected + search)
        onsets.append(begin + int(np.argmax(energy[begin:end])))
    return np.asarray(onsets, dtype=int), high, energy


def spectral_metrics(samples, rate):
    window = samples * np.hanning(len(samples))
    frequencies, _, spectrum = signal.spectrogram(window, fs=rate, nperseg=min(1024, len(samples)), noverlap=0)
    power = spectrum.mean(axis=1) if spectrum.size else np.zeros(1)
    total = max(float(power.sum()), 1.0e-20)
    centroid = float((frequencies * power).sum() / total)
    rolloff = float(frequencies[np.searchsorted(np.cumsum(power), total * 0.85)])
    return {"centroid_hz": centroid, "rolloff85_hz": rolloff,
            "bands_pct": {f"{low}-{high}": float(power[(frequencies >= low) & (frequencies < high)].sum() * 100 / total)
                          for low, high in ((0, 1000), (1000, 4000), (4000, 8000), (8000, int(rate * 0.5)))}}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--input", required=True, type=Path)
    parser.add_argument("--output", required=True, type=Path)
    parser.add_argument("--interval-ms", type=float, default=125.0)
    parser.add_argument("--count", type=int, default=256)
    parser.add_argument("--lead-ms", type=float, default=250.0)
    parser.add_argument("--minimum-impulse", type=float, default=0.01,
                        help="ignore normal low-level metal-bank edges below this raw amplitude delta")
    args = parser.parse_args()
    if args.interval_ms <= 0 or args.count < 2 or args.minimum_impulse < 0:
        parser.error("interval-ms must be positive, count at least two, and minimum-impulse non-negative")

    args.output.mkdir(parents=True, exist_ok=True)
    rate, samples = read_audio(args.input)
    interval = max(1, int(round(rate * args.interval_ms * 0.001)))
    lead = max(0, int(round(rate * args.lead_ms * 0.001)))
    onsets, high, _ = locate_onsets(samples, rate, interval, args.count, lead)
    first_difference = np.abs(np.diff(samples, prepend=samples[0]))
    second_difference = np.abs(np.diff(samples, n=2, prepend=(samples[0], samples[0])))
    local_rms = np.sqrt(local_energy(samples, max(1, int(rate * 0.001))))
    normalised_difference = first_difference / np.maximum(local_rms, 1.0e-6)
    onset_radius = max(1, int(rate * 0.003))
    near_onset = np.zeros(len(samples), dtype=bool)
    for onset in onsets:
        near_onset[max(0, onset - onset_radius):min(len(samples), onset + onset_radius + 1)] = True
    off_population = normalised_difference[~near_onset]
    off_threshold, off_median, off_mad = robust_threshold(off_population)
    # A hat's continuous metal bank has legitimate large slopes.  The
    # percentile floor prevents a tiny MAD around its steady waveform from
    # labelling every ordinary square-wave edge as a click.
    off_threshold = max(off_threshold, float(np.quantile(off_population, 0.9999)))
    click_samples, _ = signal.find_peaks(normalised_difference,
                                         height=off_threshold,
                                         distance=max(1, int(rate * 0.0005)))
    click_samples = click_samples[~near_onset[click_samples]
                                  & (first_difference[click_samples] >= args.minimum_impulse)]

    event_rows, event_windows = [], []
    onset_width = max(1, int(rate * 0.010))
    for index, onset in enumerate(onsets):
        begin, end = max(0, onset - onset_width), min(len(samples), onset + onset_width)
        window = samples[begin:end]
        if len(window) == onset_width * 2:
            event_windows.append(window / max(np.max(np.abs(window)), 1.0e-12))
        difference_begin, difference_end = max(1, onset - 2), min(len(samples), onset + 3)
        event_rows.append({"event": index, "sample": int(onset), "seconds": float(onset / rate),
                           "trigger_delta": float(first_difference[onset]),
                           "local_max_delta": float(first_difference[difference_begin:difference_end].max()),
                           "local_max_second_delta": float(second_difference[difference_begin:difference_end].max()),
                           "peak": float(np.max(np.abs(window))),
                           "crest": float(np.max(np.abs(window)) / max(np.sqrt(np.mean(window * window)), 1.0e-12)),
                           "high_rms": float(np.sqrt(np.mean(high[begin:end] ** 2)))})

    local_deltas = np.array([row["local_max_delta"] for row in event_rows])
    event_threshold, event_median, event_mad = robust_threshold(local_deltas)
    for row in event_rows:
        row["onset_outlier"] = bool(row["local_max_delta"] > event_threshold)
    median_window = np.median(np.stack(event_windows), axis=0) if event_windows else np.zeros(1)
    for row, window in zip(event_rows, event_windows):
        row["normalised_residual_rms"] = float(np.sqrt(np.mean((window - median_window) ** 2)))

    report = {"input": str(args.input), "sample_rate": rate, "samples": len(samples),
              "interval_samples": interval, "onset_count": len(onsets), "peak": float(np.max(np.abs(samples))),
              "clipped_samples": int(np.count_nonzero(np.abs(samples) >= 0.999)),
              "off_onset": {"threshold": off_threshold, "median": off_median, "mad": off_mad,
                              "minimum_impulse": args.minimum_impulse,
                              "count": int(len(click_samples)), "samples": click_samples.tolist()},
              "onset": {"threshold": event_threshold, "median": event_median, "mad": event_mad,
                        "outlier_count": int(sum(row["onset_outlier"] for row in event_rows))},
              "spectral": spectral_metrics(samples, rate), "events": event_rows}
    (args.output / "hat-click-report.json").write_text(json.dumps(report, indent=2) + "\n")
    with (args.output / "hat-click-events.csv").open("w", newline="") as handle:
        writer = csv.DictWriter(handle, fieldnames=event_rows[0].keys() if event_rows else ["event"])
        writer.writeheader()
        writer.writerows(event_rows)

    seconds = np.arange(len(samples)) / rate
    figure, axis = plt.subplots(figsize=(14, 4))
    axis.plot(seconds, samples, lw=0.35, color="#1b1b1b")
    axis.vlines(onsets / rate, -1, 1, color="#1f77b4", alpha=0.25, lw=0.5)
    axis.scatter(click_samples / rate, samples[click_samples], s=5, color="#d62728", label="off-onset candidate")
    axis.set(xlabel="seconds", ylabel="raw amplitude", title="Hi-hat master recording and detected impulses")
    if len(click_samples): axis.legend(loc="upper right")
    figure.tight_layout(); figure.savefig(args.output / "hat-click-waveform.png", dpi=160); plt.close(figure)

    figure, axes = plt.subplots(1, 2, figsize=(12, 4))
    axes[0].hist(normalised_difference, bins=200, range=(0, np.quantile(normalised_difference, 0.9999)))
    axes[0].axvline(off_threshold, color="#d62728", label="8 MAD threshold")
    axes[0].set(title="Level-normalised sample difference", xlabel="delta / local RMS"); axes[0].legend()
    if event_windows:
        time = (np.arange(len(median_window)) - onset_width) * 1000 / rate
        axes[1].plot(time, np.stack(event_windows).T, color="#1f77b4", alpha=0.08)
        axes[1].plot(time, median_window, color="#d62728", lw=1.5, label="median")
        axes[1].set(title="Normalised aligned hat onsets", xlabel="milliseconds"); axes[1].legend()
    figure.tight_layout(); figure.savefig(args.output / "hat-click-onsets.png", dpi=160); plt.close(figure)

    figure, axis = plt.subplots(figsize=(12, 4))
    nfft = min(2048, max(64, 1 << int(np.log2(max(64, rate // 20)))))
    axis.specgram(samples, NFFT=nfft, Fs=rate, noverlap=min(nfft - 1, max(0, rate // 30)), cmap="magma")
    axis.set(ylim=(0, min(20000, rate * 0.5)), xlabel="seconds", ylabel="Hz", title="Hi-hat recording spectrogram")
    figure.tight_layout(); figure.savefig(args.output / "hat-click-spectrogram.png", dpi=160); plt.close(figure)
    print(f"{len(onsets)} onsets; {len(click_samples)} off-onset candidates; "
          f"{report['onset']['outlier_count']} onset outliers")


if __name__ == "__main__":
    main()
