"""Plot the one-second CSV from rate_comparison_tests --trace using only Python."""

import argparse
import csv
import math
from pathlib import Path


PAIRS = [
    (("draw", "Steady draw"), ("periodic_draw", "Draw with periodic error")),
    (("fill", "Steady fill"), ("periodic_fill", "Fill with periodic error")),
    (("slowdown", "Slower draw"), ("idle_stop", "Draw stops while idle")),
    (("refill", "Steady refill"), ("slower_fill", "Slower refill")),
    (("reversal", "Refill turns into draw"), ("balance", "Draw reaches balance")),
]
# Draw the widest line first so exactly overlapping estimates remain visible.
SERIES = [
    ("reference", "Clean reference", "#9ba9ba", 7, "none"),
    ("primary", "Primary", "#1266a3", 4.5, "none"),
    ("distance", "Distance only", "#e48d10", 3, "none"),
    ("hybrid", "Hybrid", "#74175a", 2, "6 4"),
]
WIDTH, HEIGHT = 505, 138


def load_traces(path, period, offset):
    traces = {key: [] for pair in PAIRS for key, _ in pair}
    radar = {key for pair in PAIRS[3:] for key, _ in pair}
    with path.open(encoding="utf-8-sig", newline="") as source:
        for row in csv.DictReader(source):
            key = row["case"]
            if key in radar:
                change = 0 if key == "refill" else 30 + offset
                if float(row["period_s"]) != period or float(row["change_s"]) != change:
                    continue
            if key not in traces:
                continue
            if int(row["t"]) != len(traces[key]):
                raise ValueError(f"Expected consecutive one-second ticks for {key}")
            traces[key].append([float(row[f"{name}_gpm"]) for name, *_ in SERIES])
    for key, rows in traces.items():
        if len(rows) != (151 if key in radar else 181):
            raise ValueError(f"Missing or incomplete trace for {key}")
    return traces


def ticks(rows):
    values = [v for row in rows for v in row if math.isfinite(v)]
    lo, hi = min(values), max(values)
    step = next(s for s in (0.1, 0.25, 0.5, 1, 2, 5, 10) if hi - lo <= 5 * s)
    first, last = math.floor(lo / step), math.ceil(hi / step)
    if last - first < 3:
        first, last = first - 1, last + 1
    return [i * step for i in range(first, last + 1)]


def steps(values, x, y):
    # Hold each sample to the next tick. Resume with a new path after a gap.
    path = []
    previous = None
    for t, value in enumerate(values):
        if value == previous:
            continue
        if previous is not None:
            path.append(f"H{x(t):.2f}")
        if math.isfinite(value):
            path.append(f"V{y(value):.2f}" if previous is not None else f"M{x(t):.2f} {y(value):.2f}")
            previous = value
        else:
            previous = None
    if previous is not None:
        path.append(f"H{WIDTH}")
    return "".join(path)


def label(x, y, text, style="tick", anchor="start"):
    return f'<text x="{x}" y="{y}" class="{style}" text-anchor="{anchor}">{text}</text>'


def line(path, series):
    _, _, color, width, dash = series
    return (f'<path d="{path}" stroke="{color}" stroke-width="{width}" '
            f'stroke-dasharray="{dash}" stroke-linejoin="round" fill="none"/>')


def panel(title, rows, marks, left, top):
    end = len(rows) - 1

    def x(t):
        return WIDTH * t / end

    def y(v):
        return 7 + (HEIGHT - 14) * (marks[-1] - v) / (marks[-1] - marks[0])

    yield f'<g transform="translate({left} {top})">'
    yield label(0, -15, title, "case")
    supported = sum(math.isfinite(row[2]) for row in rows)
    yield label(WIDTH, -15, f"Distance available at {supported}/{len(rows)} ticks", anchor="end")
    for t in range(0, end + 1, 30):
        yield f'<path d="M{x(t):.2f} 0v{HEIGHT}" stroke="#e5ebf2"/>'
        yield label(round(x(t)), HEIGHT + 20, f"{t} s", anchor="middle")
    for mark in marks:
        color = "#8ba0b6" if mark == 0 else "#dce4ed"
        yield f'<path d="M0 {y(mark):.2f}h{WIDTH}" stroke="{color}"/>'
        yield label(-10, round(y(mark)) + 5, f"{mark:g}", anchor="end")
    for series, values in zip(SERIES, zip(*rows)):
        path = steps(values, x, y)
        if path:
            yield line(path, series)
    yield "</g>"


def render(traces, period, offset):
    yield """<svg xmlns="http://www.w3.org/2000/svg" width="1200" height="1332" viewBox="0 0 1200 1332">
<title>Tank net discharge on synthetic traces</title>
<style>
text { font: 14px 'Segoe UI',Arial,sans-serif; fill: #223650 }
.title { font-size: 28px; font-weight: 700 }
.section { font-size: 17px; font-weight: 600; fill: #145a68 }
.case { font-size: 17px; font-weight: 600 }
.tick { font-size: 13px; fill: #516379 }
</style>
<rect width="1200" height="1332" fill="white"/>"""
    yield label(35, 41, "Tank net discharge  ·  US gal/min", "title")
    yield label(35, 69, "Positive rates mean drawdown. Negative rates mean refill. Gaps indicate unavailable estimates.", "note")
    for series, left in zip(SERIES, (35, 280, 480, 710)):
        yield line(f"M{left} 99h48", series)
        yield label(left + 59, 104, series[1], "note")
    yield label(35, 146, "Synthetic levels  ·  Observations every 5 s  ·  Changes at 60 s", "section")
    ripple = f"±4 mm ripple every {period:g} s" if period else "No ripple"
    yield label(35, 855, f"Filtered radar  ·  10 Hz, 1 mm resolution  ·  {ripple}  ·  Changes at {30 + offset:.1f} s", "section")
    for pair, top in zip(PAIRS, (201, 421, 641, 910, 1130)):
        shared = ticks(traces[pair[0][0]] + traces[pair[1][0]])
        for (key, title), left in zip(pair, (66, 662)):
            rows = traces[key]
            # Show small refill oscillations at a readable scale.
            marks = ticks(rows) if key == "refill" else shared
            yield from panel(title, rows, marks, left, top)
    yield "</svg>"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("trace", type=Path)
    parser.add_argument("svg", type=Path)
    parser.add_argument("--period", type=float, default=6.6, choices=(0, 1.7, 2, 2.6, 3.9, 5.2, 6.6, 8))
    parser.add_argument("--offset", type=float, default=0, choices=[i / 10 for i in range(30)])
    args = parser.parse_args()
    traces = load_traces(args.trace, args.period, args.offset)
    args.svg.write_text("\n".join(render(traces, args.period, args.offset)) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
