#!/usr/bin/env python3
"""Generate report figures from the committed Mini 2 measurements.

This uses Pillow rather than a plotting dependency so a fresh clone can
reproduce the figures with the bundled Python environment. It never edits raw
CSV or result files.
"""
from __future__ import annotations

import csv
import math
from pathlib import Path

from PIL import Image, ImageDraw, ImageFont


ROOT = Path(__file__).resolve().parents[1]
DATA = ROOT / "work" / "data"
OUT = ROOT / "report" / "figures"
WIDTH, HEIGHT = 1200, 720
NAVY = (24, 43, 68)
BLUE = (41, 105, 176)
TEAL = (0, 135, 140)
ORANGE = (221, 119, 38)
RED = (181, 63, 66)
GRAY = (92, 103, 115)
LIGHT = (235, 240, 245)
WHITE = (255, 255, 255)


def font(size: int, bold: bool = False):
    candidates = [
        "/System/Library/Fonts/Supplemental/Arial Bold.ttf" if bold else "/System/Library/Fonts/Supplemental/Arial.ttf",
        "/Library/Fonts/Arial Bold.ttf" if bold else "/Library/Fonts/Arial.ttf",
    ]
    for candidate in candidates:
        if Path(candidate).exists():
            return ImageFont.truetype(candidate, size)
    return ImageFont.load_default()


TITLE = font(30, True)
SUBTITLE = font(18)
LABEL = font(18, True)
BODY = font(16)
SMALL = font(14)


def canvas(title: str, subtitle: str = ""):
    image = Image.new("RGB", (WIDTH, HEIGHT), WHITE)
    draw = ImageDraw.Draw(image)
    draw.rectangle((0, 0, WIDTH, 86), fill=NAVY)
    draw.text((42, 20), title, fill=WHITE, font=TITLE)
    if subtitle:
        draw.text((44, 92), subtitle, fill=GRAY, font=SUBTITLE)
    return image, draw


def save(image: Image.Image, name: str):
    OUT.mkdir(parents=True, exist_ok=True)
    image.save(OUT / name, format="PNG", optimize=True)


def axes(draw, left=100, top=160, right=1120, bottom=620, ylabel="", xlabel=""):
    draw.line((left, top, left, bottom), fill=NAVY, width=3)
    draw.line((left, bottom, right, bottom), fill=NAVY, width=3)
    if ylabel:
        draw.text((22, top + 180), ylabel, fill=NAVY, font=LABEL)
    if xlabel:
        draw.text((right - 260, bottom + 30), xlabel, fill=NAVY, font=LABEL)
    return left, top, right, bottom


def bar_chart(name, title, subtitle, labels, values, colors, ylabel, value_fmt=lambda x: str(x)):
    image, draw = canvas(title, subtitle)
    left, top, right, bottom = axes(draw, ylabel=ylabel)
    vmax = max(values) * 1.18
    slot = (right - left) / len(values)
    for i, (label, value, color) in enumerate(zip(labels, values, colors)):
        x0 = left + slot * i + slot * 0.18
        x1 = left + slot * (i + 1) - slot * 0.18
        y1 = bottom - (bottom - top) * value / vmax
        draw.rectangle((x0, y1, x1, bottom), fill=color)
        text = value_fmt(value)
        tw = draw.textbbox((0, 0), text, font=LABEL)[2]
        draw.text(((x0 + x1 - tw) / 2, y1 - 30), text, fill=NAVY, font=LABEL)
        for line, y in zip(label.split("\n"), [bottom + 12, bottom + 32]):
            tw = draw.textbbox((0, 0), line, font=SMALL)[2]
            draw.text(((x0 + x1 - tw) / 2, y), line, fill=GRAY, font=SMALL)
    save(image, name)


def read_summary():
    path = ROOT / "report" / "figures" / "cross-summary.csv"
    with path.open(newline="") as handle:
        return list(csv.DictReader(handle))


def median(rows, experiment, operation, scope="cross-host", size=None, npes=None):
    selected = [r for r in rows if r["experiment"] == experiment and r["operation"] == operation and r["scope"] == scope]
    if size is not None:
        selected = [r for r in selected if int(r["size_bytes"]) == size]
    if npes is not None:
        selected = [r for r in selected if int(r["npes"]) == npes]
    if not selected:
        raise ValueError((experiment, operation, scope, size, npes))
    return float(selected[0]["median"])


def e3(rows):
    labels = ["Owner PE0\n(local)", "Remote PE1", "Remote PE2"]
    values = [
        median(rows, "E3", "fetch_add_contended_pe0") / 1000,
        median(rows, "E3", "fetch_add_contended_pe1") / 1000,
        median(rows, "E3", "fetch_add_contended_pe2") / 1000,
    ]
    bar_chart("fig-e3.png", "E3: atomic cost follows ownership", "Cross-host median time per contended fetch-add", labels, values,
              [TEAL, BLUE, ORANGE], "microseconds", lambda x: "<0.1 µs" if x < 0.1 else f"{x:.0f} µs")


def e4(rows):
    labels = ["2 PEs\nTCP", "3 PEs\nTCP", "6 PEs\nTCP", "3 PEs\ncross-host"]
    values = [
        10400.938 / 1000,
        29235.625 / 1000,
        72932.395 / 1000,
        median(rows, "E4", "barrier_all") / 1000,
    ]
    bar_chart("fig-e4.png", "E4: barriers pay for the network", "Median barrier time; co-located TCP values are from the same Mac session", labels, values,
              [TEAL, TEAL, TEAL, ORANGE], "microseconds", lambda x: f"{x:.0f} µs")


def e5(rows):
    labels = ["Co-located\nPGAS", "Co-located\nserver", "Cross-host\nPGAS", "Cross-host\nserver*"]
    values = [
        11388.021 / 1000,
        23899.635 / 1000,
        median(rows, "E5", "pgas_visibility") / 1000,
        median(rows, "E5", "server_visibility") / 1000,
    ]
    bar_chart("fig-e5.png", "E5: direct visibility versus a server path", "*Cross-host server used a WSL2 reader; do not form a cross-host ratio", labels, values,
              [TEAL, ORANGE, BLUE, RED], "microseconds", lambda x: f"{x:.0f} µs")


def e9():
    bar_chart("fig-e9.png", "E9: the global limit is correct but not fair", "700 requests per PE; total accepted = exactly 1,000", ["PE0", "PE1", "PE2"], [700, 241, 59], [TEAL, BLUE, ORANGE], "accepted requests")


def footprint():
    image, draw = canvas("Footprint: a small zero-dependency core", "macOS release build; source size is reported separately in lines")
    left, top, right, bottom = axes(draw, right=650, ylabel="library size (KB)")
    labels = ["Static\nlibrary", "Shared\nlibrary"]
    values = [174528 / 1024, 158224 / 1024]
    colors = [BLUE, TEAL]
    vmax = 210
    slot = (right - left) / len(values)
    for i, (label, value, color) in enumerate(zip(labels, values, colors)):
        x0 = left + slot * i + slot * 0.25
        x1 = left + slot * (i + 1) - slot * 0.25
        y1 = bottom - (bottom - top) * value / vmax
        draw.rectangle((x0, y1, x1, bottom), fill=color)
        text = f"{value:.0f} KB"
        tw = draw.textbbox((0, 0), text, font=LABEL)[2]
        draw.text(((x0 + x1 - tw) / 2, y1 - 30), text, fill=NAVY, font=LABEL)
        for line, y in zip(label.split("\n"), [bottom + 12, bottom + 32]):
            tw = draw.textbbox((0, 0), line, font=SMALL)[2]
            draw.text(((x0 + x1 - tw) / 2, y), line, fill=GRAY, font=SMALL)
    draw.rounded_rectangle((720, 215, 1080, 485), radius=18, fill=LIGHT, outline=NAVY, width=3)
    draw.text((755, 250), "Source footprint", fill=NAVY, font=LABEL)
    draw.text((755, 300), "2,178 lines", fill=ORANGE, font=TITLE)
    draw.text((755, 360), "+ 433 app lines", fill=GRAY, font=BODY)
    draw.text((755, 395), "+ 595 benchmark lines", fill=GRAY, font=BODY)
    draw.text((755, 430), "+ 1,547 test lines", fill=GRAY, font=BODY)
    save(image, "fig-footprint.png")


def architecture():
    image, draw = canvas("Peer-to-peer PGAS architecture", "Every process owns memory and participates in the transport")
    boxes = [(80, 220, "PE 0\napplication + heap"), (440, 220, "PE 1\napplication + heap"), (800, 220, "PE 2\napplication + heap")]
    for x, y, label in boxes:
        draw.rounded_rectangle((x, y, x + 280, y + 170), radius=18, outline=NAVY, width=4, fill=LIGHT)
        draw.text((x + 35, y + 38), label, fill=NAVY, font=LABEL, spacing=8)
        draw.text((x + 35, y + 112), "Runtime + TCP", fill=GRAY, font=BODY)
    for x0, x1 in [(360, 440), (720, 800)]:
        draw.line((x0, 305, x1, 305), fill=ORANGE, width=6)
        draw.polygon([(x1, 305), (x1 - 16, 295), (x1 - 16, 315)], fill=ORANGE)
        draw.line((x1, 345, x0, 345), fill=ORANGE, width=6)
        draw.polygon([(x0, 345), (x0 + 16, 335), (x0 + 16, 355)], fill=ORANGE)
    draw.text((80, 485), "Symmetric heap: remote put/get/atomic", fill=NAVY, font=LABEL)
    draw.text((80, 530), "Explicit synchronization: fence, quiet, barrier, wait_until", fill=GRAY, font=BODY)
    draw.text((80, 575), "No broker, cache server, queue, or single coordinator", fill=GRAY, font=BODY)
    save(image, "fig-architecture.png")


def main():
    rows = read_summary()
    e3(rows)
    e4(rows)
    e5(rows)
    e9()
    footprint()
    architecture()


if __name__ == "__main__":
    main()
