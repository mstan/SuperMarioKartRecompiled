#!/usr/bin/env python3
"""Align and compare two deterministic SNES stereo WAV captures."""

import argparse
import json
import math
import wave
from pathlib import Path

import numpy as np


def load_wav(path: Path) -> tuple[int, np.ndarray]:
    with wave.open(str(path), "rb") as stream:
        if stream.getnchannels() != 2:
            raise ValueError(f"{path}: expected stereo WAV")
        if stream.getsampwidth() != 2:
            raise ValueError(f"{path}: expected signed 16-bit PCM")
        if stream.getcomptype() != "NONE":
            raise ValueError(f"{path}: expected uncompressed PCM")
        rate = stream.getframerate()
        frames = stream.readframes(stream.getnframes())
    samples = np.frombuffer(frames, dtype="<i2").reshape(-1, 2)
    return rate, samples.astype(np.float64)


def normalized_correlation(left: np.ndarray, right: np.ndarray) -> float:
    left = left - np.mean(left)
    right = right - np.mean(right)
    denominator = np.linalg.norm(left) * np.linalg.norm(right)
    return float(np.dot(left, right) / denominator) if denominator else 0.0


def overlap_for_lag(
    native: np.ndarray, reference: np.ndarray, lag: int
) -> tuple[np.ndarray, np.ndarray]:
    native_start = max(0, -lag)
    reference_start = max(0, lag)
    count = min(
        len(native) - native_start,
        len(reference) - reference_start,
    )
    return (
        native[native_start : native_start + count],
        reference[reference_start : reference_start + count],
    )


def make_envelope(samples: np.ndarray, block: int) -> np.ndarray:
    mono_energy = np.mean(np.square(samples), axis=1)
    count = len(mono_energy) // block
    if not count:
        return np.empty(0, dtype=np.float64)
    return np.sqrt(mono_energy[: count * block].reshape(count, block).mean(axis=1))


def find_best_lag(
    native: np.ndarray, reference: np.ndarray, maximum_lag: int
) -> tuple[int, float]:
    best_lag = 0
    best_correlation = -math.inf
    for lag in range(-maximum_lag, maximum_lag + 1):
        left, right = overlap_for_lag(native, reference, lag)
        if len(left) < 2:
            continue
        correlation = normalized_correlation(left, right)
        if correlation > best_correlation:
            best_lag = lag
            best_correlation = correlation
    return best_lag, best_correlation


def refine_sample_lag(
    native: np.ndarray,
    reference: np.ndarray,
    estimated_lag: int,
    radius: int,
    rate: int,
) -> tuple[int, float]:
    native_mono = np.mean(native, axis=1)
    reference_mono = np.mean(reference, axis=1)
    base_native, base_reference = overlap_for_lag(
        native_mono, reference_mono, estimated_lag
    )
    energy_block = min(rate * 2, len(base_native))
    if energy_block < rate // 2:
        return estimated_lag, 0.0
    cumulative_energy = np.concatenate(
        ([0.0], np.cumsum(np.square(base_native), dtype=np.float64))
    )
    energy = cumulative_energy[energy_block:] - cumulative_energy[:-energy_block]
    window_start = int(np.argmax(energy))
    native_origin = max(0, -estimated_lag) + window_start
    best_lag = estimated_lag
    best_correlation = -math.inf
    for lag in range(estimated_lag - radius, estimated_lag + radius + 1):
        reference_origin = native_origin + lag
        if (
            reference_origin < 0
            or reference_origin + energy_block > len(reference_mono)
        ):
            continue
        left = native_mono[native_origin : native_origin + energy_block]
        right = reference_mono[
            reference_origin : reference_origin + energy_block
        ]
        correlation = normalized_correlation(left, right)
        if correlation > best_correlation:
            best_lag = lag
            best_correlation = correlation
    return best_lag, best_correlation


def spectral_correlation(left: np.ndarray, right: np.ndarray) -> float:
    count = min(len(left), len(right), 1 << 20)
    if count < 1024:
        return 0.0
    left = left[:count] * np.hanning(count)
    right = right[:count] * np.hanning(count)
    left_spectrum = np.log1p(np.abs(np.fft.rfft(left, n=count)))
    right_spectrum = np.log1p(np.abs(np.fft.rfft(right, n=count)))
    return normalized_correlation(left_spectrum, right_spectrum)


def drift_metrics(
    native: np.ndarray,
    reference: np.ndarray,
    rate: int,
    lag: int,
    window_seconds: float = 5.0,
) -> dict[str, float | int]:
    block = max(1, rate // 200)
    native_envelope = make_envelope(native, block)
    reference_envelope = make_envelope(reference, block)
    center_lag = round(lag / block)
    window = max(1, round(window_seconds * rate / block))
    search_radius = max(1, round(0.100 * rate / block))
    local_lags = []
    for start in range(0, min(len(native_envelope), len(reference_envelope)), window):
        end = start + window
        if end > len(native_envelope):
            break
        native_window = native_envelope[start:end]
        best_lag = center_lag
        best_correlation = -math.inf
        for candidate in range(
            center_lag - search_radius, center_lag + search_radius + 1
        ):
            reference_start = start + candidate
            reference_end = reference_start + window
            if reference_start < 0 or reference_end > len(reference_envelope):
                continue
            correlation = normalized_correlation(
                native_window,
                reference_envelope[reference_start:reference_end],
            )
            if correlation > best_correlation:
                best_lag = candidate
                best_correlation = correlation
        if best_correlation > 0.1:
            local_lags.append(best_lag * block)
    if not local_lags:
        return {"windows": 0, "span_samples": 0, "span_ms": 0.0}
    span = max(local_lags) - min(local_lags)
    return {
        "windows": len(local_lags),
        "minimum_samples": min(local_lags),
        "maximum_samples": max(local_lags),
        "span_samples": span,
        "span_ms": span * 1000.0 / rate,
    }


def compare(args: argparse.Namespace) -> dict:
    native_rate, native = load_wav(args.native)
    reference_rate, reference = load_wav(args.reference)
    if native_rate != reference_rate:
        raise ValueError(
            f"sample-rate mismatch: {native_rate} Hz versus {reference_rate} Hz"
        )
    rate = native_rate
    block = max(1, rate // 200)
    native_envelope = make_envelope(native, block)
    reference_envelope = make_envelope(reference, block)
    envelope_lag, envelope_correlation = find_best_lag(
        native_envelope,
        reference_envelope,
        round(args.max_lag_seconds * rate / block),
    )
    estimated_lag = envelope_lag * block
    lag, refinement_correlation = refine_sample_lag(
        native,
        reference,
        estimated_lag,
        block,
        rate,
    )
    aligned_native, aligned_reference = overlap_for_lag(native, reference, lag)
    trim = round(args.trim_seconds * rate)
    if trim:
        aligned_native = aligned_native[trim:]
        aligned_reference = aligned_reference[trim:]
    if args.duration_seconds:
        count = round(args.duration_seconds * rate)
        aligned_native = aligned_native[:count]
        aligned_reference = aligned_reference[:count]
    if len(aligned_native) < rate:
        raise ValueError("aligned comparison contains less than one second")

    difference = aligned_native - aligned_reference
    native_rms = np.sqrt(np.mean(np.square(aligned_native), axis=0))
    reference_rms = np.sqrt(np.mean(np.square(aligned_reference), axis=0))
    rmse = np.sqrt(np.mean(np.square(difference), axis=0))
    correlations = [
        normalized_correlation(aligned_native[:, channel], aligned_reference[:, channel])
        for channel in range(2)
    ]
    exact = float(np.mean(aligned_native == aligned_reference))
    gain = [
        float(
            np.dot(aligned_native[:, channel], aligned_reference[:, channel])
            / max(np.dot(aligned_native[:, channel], aligned_native[:, channel]), 1.0)
        )
        for channel in range(2)
    ]
    result = {
        "native": str(args.native),
        "reference": str(args.reference),
        "sample_rate": rate,
        "native_frames": len(native),
        "reference_frames": len(reference),
        "aligned_frames": len(aligned_native),
        "lag_samples": lag,
        "lag_ms": lag * 1000.0 / rate,
        "lag_meaning": "positive means reference audio occurs later",
        "envelope_correlation": envelope_correlation,
        "refinement_correlation": refinement_correlation,
        "channel_correlation": correlations,
        "native_rms": native_rms.tolist(),
        "reference_rms": reference_rms.tolist(),
        "rmse": rmse.tolist(),
        "normalized_rmse": (
            rmse / np.maximum(reference_rms, 1.0)
        ).tolist(),
        "peak_absolute_error": int(np.max(np.abs(difference))),
        "exact_sample_fraction": exact,
        "native_to_reference_gain": gain,
        "spectral_correlation": [
            spectral_correlation(
                aligned_native[:, channel],
                aligned_reference[:, channel],
            )
            for channel in range(2)
        ],
        "timing_drift": drift_metrics(native, reference, rate, lag),
    }
    return result


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("native", type=Path)
    parser.add_argument("reference", type=Path)
    parser.add_argument("--max-lag-seconds", type=float, default=2.0)
    parser.add_argument(
        "--trim-seconds",
        type=float,
        default=2.0,
        help="discard this much aligned startup audio before metrics",
    )
    parser.add_argument("--duration-seconds", type=float)
    parser.add_argument("--json", type=Path, help="also write metrics as JSON")
    args = parser.parse_args()
    result = compare(args)
    encoded = json.dumps(result, indent=2)
    print(encoded)
    if args.json:
        args.json.write_text(encoded + "\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
