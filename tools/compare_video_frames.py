#!/usr/bin/env python3
"""Compare native RGBA frame captures with each other and snesref."""

from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import sys

import numpy as np
from PIL import Image, ImageDraw


WIDTH = 256
HEIGHT = 224
FRAME_RE = re.compile(r"frame_(\d+)\.raw$")


def load_frame(path: Path) -> np.ndarray:
    data = np.fromfile(path, dtype=np.uint8)
    expected = WIDTH * HEIGHT * 4
    if data.size != expected:
        raise ValueError(f"{path}: expected {expected} bytes, got {data.size}")
    return data.reshape(HEIGHT, WIDTH, 4)


def captured_frames(directory: Path) -> dict[int, Path]:
    frames: dict[int, Path] = {}
    for path in directory.glob("frame_*.raw"):
        match = FRAME_RE.match(path.name)
        if match:
            frames[int(match.group(1))] = path
    return frames


def image_metrics(left: np.ndarray, right: np.ndarray) -> dict[str, float | int]:
    delta = np.abs(left[:, :, :3].astype(np.int16) - right[:, :, :3])
    return {
        "mean_absolute_error": float(delta.mean()),
        "maximum_absolute_error": int(delta.max()),
        "different_channel_fraction": float(np.count_nonzero(delta) / delta.size),
    }


def best_reference(
    native: np.ndarray,
    frame_number: int,
    reference_paths: dict[int, Path],
    radius: int,
) -> tuple[int, np.ndarray, dict[str, float | int]]:
    candidates = [
        number
        for number in reference_paths
        if abs(number - frame_number) <= radius
    ]
    if not candidates:
        raise ValueError(
            f"no reference capture within {radius} frames of {frame_number}"
        )
    compared = []
    for number in sorted(candidates):
        image = load_frame(reference_paths[number])
        metrics = image_metrics(native, image)
        compared.append((metrics["mean_absolute_error"], number, image, metrics))
    _, number, image, metrics = min(compared, key=lambda item: item[0])
    return number, image, metrics


def add_contact_row(
    sheet: Image.Image,
    row: int,
    frame_number: int,
    hle: np.ndarray,
    lle: np.ndarray,
    reference_number: int,
    reference: np.ndarray,
) -> None:
    draw = ImageDraw.Draw(sheet)
    label_height = 18
    y = row * (HEIGHT + label_height)
    images = (
        ("HLE", hle),
        ("LLE", lle),
        (f"snesref {reference_number}", reference),
    )
    for column, (label, pixels) in enumerate(images):
        x = column * WIDTH
        draw.rectangle((x, y, x + WIDTH, y + label_height), fill=(24, 24, 24))
        draw.text((x + 4, y + 3), f"frame {frame_number} {label}", fill="white")
        sheet.paste(Image.fromarray(pixels, "RGBA"), (x, y + label_height))


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser()
    parser.add_argument("hle_dir", type=Path)
    parser.add_argument("lle_dir", type=Path)
    parser.add_argument("reference_dir", type=Path)
    parser.add_argument("--frames", type=int, nargs="+")
    parser.add_argument("--search-radius", type=int, default=30)
    parser.add_argument("--json", type=Path)
    parser.add_argument("--contact-sheet", type=Path)
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    try:
        hle_paths = captured_frames(args.hle_dir)
        lle_paths = captured_frames(args.lle_dir)
        reference_paths = captured_frames(args.reference_dir)
        selected = args.frames or sorted(set(hle_paths) & set(lle_paths))
        if not selected:
            raise ValueError("no common HLE/LLE captures found")
        missing = [
            number
            for number in selected
            if number not in hle_paths or number not in lle_paths
        ]
        if missing:
            raise ValueError(f"missing native captures for frames: {missing}")

        results = []
        contact_rows = []
        for number in selected:
            hle = load_frame(hle_paths[number])
            lle = load_frame(lle_paths[number])
            reference_number, reference, reference_metrics = best_reference(
                hle, number, reference_paths, args.search_radius
            )
            results.append(
                {
                    "frame": number,
                    "hle_vs_lle": image_metrics(hle, lle),
                    "best_reference_frame": reference_number,
                    "hle_vs_reference": reference_metrics,
                    "lle_vs_reference": image_metrics(lle, reference),
                }
            )
            contact_rows.append((number, hle, lle, reference_number, reference))
    except (OSError, ValueError) as exc:
        print(f"compare_video_frames: {exc}", file=sys.stderr)
        return 2

    report = {
        "width": WIDTH,
        "height": HEIGHT,
        "reference_search_radius": args.search_radius,
        "frames": results,
    }
    rendered = json.dumps(report, indent=2)
    print(rendered)
    if args.json:
        args.json.parent.mkdir(parents=True, exist_ok=True)
        args.json.write_text(rendered + "\n", encoding="utf-8")
    if args.contact_sheet:
        label_height = 18
        sheet = Image.new(
            "RGB",
            (WIDTH * 3, (HEIGHT + label_height) * len(contact_rows)),
            (24, 24, 24),
        )
        for row, values in enumerate(contact_rows):
            add_contact_row(sheet, row, *values)
        args.contact_sheet.parent.mkdir(parents=True, exist_ok=True)
        sheet.save(args.contact_sheet)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
