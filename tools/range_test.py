#!/usr/bin/env python3
"""
Range test: find the maximum distance between two boards.

Maximum range = the farthest stop, walking outward, before the first stop
where packet loss is above 1 %.

Two ways to use it:

  1. Live, with the laptop board on USB (needs: pip install pyserial)

       python tools/range_test.py run --port COM5

     At every stop you type the distance in metres. The script runs
     `range <m> <s>` on the board, saves the result to the CSV straight away,
     and prints PASS / FAIL. Type q (or press Enter on an empty line) when you
     are done: it writes the graph and prints the maximum range.

  2. Afterwards, from any saved serial log or from `range csv` output pasted
     into a file (no extra packages needed)

       python tools/range_test.py plot my_log.txt

Both write <name>.csv and <name>.html (graphs plus a table) into
range_results/ unless --out says otherwise.
"""

import argparse
import csv
import datetime as dt
import html
import math
import os
import re
import sys
import time

MAX_LOSS_PCT = 1.0

FIELDS = [
    "distance_m", "peer", "seconds", "expected", "sent", "received", "lost", "loss_pct",
    "rssi_min_dbm", "rssi_mean_dbm", "rssi_max_dbm", "longest_gap_ms", "result",
]

ANSI = re.compile(r"\x1b\[[0-9;?]*[A-Za-z]")
RANGE_LINE = re.compile(r"RANGE,([^\r\n]*)")


# ---- reading results ---------------------------------------------------------

def parse_range_line(text):
    """One `RANGE,...` line from the board -> dict, or None."""
    m = RANGE_LINE.search(ANSI.sub("", text))
    if not m:
        return None
    parts = m.group(1).strip().split(",")
    if len(parts) != len(FIELDS):
        return None
    return dict(zip(FIELDS, parts))


def load_rows(path):
    """Rows from our own CSV, or from any text containing RANGE lines."""
    with open(path, encoding="utf-8", errors="replace") as f:
        text = f.read()

    first = text.lstrip().splitlines()[0] if text.strip() else ""
    if first.startswith("distance_m,") or ",distance_m," in first:
        return [dict(r) for r in csv.DictReader(text.splitlines())]

    rows = []
    for line in text.splitlines():
        row = parse_range_line(line)
        if row:
            rows.append(row)
    return rows


def num(value, kind=float):
    try:
        return kind(value)
    except (TypeError, ValueError):
        return None


# ---- the maths ---------------------------------------------------------------

def combine(rows):
    """
    Stops at the same distance (and from the same board) are added together.
    A stop where nothing at all arrived has no peer: it counts against every
    board, since none of them got through.
    """
    peers = sorted({r["peer"] for r in rows if r.get("peer", "") != ""}, key=lambda p: int(p))
    if not peers:
        peers = [""]

    series = {}
    for peer in peers:
        points = {}
        for r in rows:
            if r.get("peer", "") not in (peer, ""):
                continue
            d = num(r["distance_m"], int)
            if d is None:
                continue
            p = points.setdefault(d, {
                "distance_m": d, "expected": 0, "sent": 0, "received": 0, "seconds": 0,
                "rssi_min": None, "rssi_max": None, "rssi_weighted": 0.0,
                "longest_gap_ms": 0, "stops": 0,
            })
            sent = num(r["sent"], int) or 0
            received = num(r["received"], int) or 0
            p["sent"] += sent
            p["expected"] += num(r.get("expected"), int) or 0
            p["received"] += received
            p["seconds"] += num(r["seconds"], int) or 0
            p["stops"] += 1
            p["longest_gap_ms"] = max(p["longest_gap_ms"], num(r["longest_gap_ms"], int) or 0)
            lo, mean, hi = (num(r["rssi_min_dbm"]), num(r["rssi_mean_dbm"]), num(r["rssi_max_dbm"]))
            if received and mean is not None:
                p["rssi_weighted"] += mean * received
                p["rssi_min"] = lo if p["rssi_min"] is None else min(p["rssi_min"], lo)
                p["rssi_max"] = hi if p["rssi_max"] is None else max(p["rssi_max"], hi)

        out = []
        for d in sorted(points):
            p = points[d]
            # Counted against the bundles the far board sent or the bundles the
            # stops should hold, whichever is more: time it was quiet or out of
            # reach is loss too. Same rule as the firmware.
            p["total"] = max(p["sent"], p["expected"])
            p["lost"] = p["total"] - p["received"]
            p["loss_pct"] = 100.0 if p["total"] == 0 else 100.0 * p["lost"] / p["total"]
            p["rssi_mean"] = p["rssi_weighted"] / p["received"] if p["received"] else None
            p["passes"] = p["received"] > 0 and p["lost"] * 100 <= p["total"] * MAX_LOSS_PCT
            out.append(p)
        series[peer] = out
    return series


def max_range(points):
    """(max range in m or None, first failing point or None, a pass beyond the first fail?)"""
    best = None
    for i, p in enumerate(points):
        if not p["passes"]:
            later = any(q["passes"] for q in points[i + 1:])
            return best, p, later
        best = p["distance_m"]
    return best, None, False


def verdict_text(peer, points):
    best, fail, later = max_range(points)
    who = f"node {peer}" if peer != "" else "the other board"
    if best is None and fail is not None:
        s = f"No stop passed: loss from {who} was {fail['loss_pct']:.2f} % already at {fail['distance_m']} m."
    elif best is None:
        s = "No stops measured."
    elif fail is None:
        s = (f"Maximum range from {who}: at least {best} m. Every stop passed, "
             f"so walk farther to find the limit.")
    else:
        s = (f"Maximum range from {who}: {best} m. "
             f"First stop over {MAX_LOSS_PCT:g} %: {fail['distance_m']} m ({fail['loss_pct']:.2f} % lost).")
    if later:
        s += " A farther stop passed again, so the edge is patchy there: repeat the stops around it."
    return s


# ---- writing results ---------------------------------------------------------

def write_csv(rows, path):
    with open(path, "w", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, fieldnames=["time"] + FIELDS, extrasaction="ignore")
        w.writeheader()
        for r in rows:
            w.writerow({"time": r.get("time", ""), **r})


def nice_step(span, target=6):
    raw = span / max(target, 1)
    mag = 10 ** math.floor(math.log10(raw)) if raw > 0 else 1
    for m in (1, 2, 2.5, 5, 10):
        if raw <= m * mag:
            return m * mag
    return 10 * mag


SERIES_LIGHT = ["#2a78d6", "#eb6834", "#1baf7a", "#eda100"]
SERIES_DARK = ["#3987e5", "#d95926", "#199e70", "#c98500"]

CSS = """
.viz-root {
  color-scheme: light;
  --page: #f9f9f7; --surface-1: #fcfcfb; --text-primary: #0b0b0b; --text-secondary: #52514e;
  --muted: #898781; --grid: #e1e0d9; --axis: #c3c2b7; --critical: #d03b3b; --good: #006300;
  --border: rgba(11,11,11,0.10);
  %LIGHT%
}
@media (prefers-color-scheme: dark) {
  :root:where(:not([data-theme="light"])) .viz-root {
    color-scheme: dark;
    --page: #0d0d0d; --surface-1: #1a1a19; --text-primary: #f0efec; --text-secondary: #c3c2b7;
    --muted: #898781; --grid: #2c2c2a; --axis: #383835; --critical: #e66767; --good: #0ca30c;
    --border: rgba(255,255,255,0.10);
    %DARK%
  }
}
:root[data-theme="dark"] .viz-root {
  color-scheme: dark;
  --page: #0d0d0d; --surface-1: #1a1a19; --text-primary: #f0efec; --text-secondary: #c3c2b7;
  --muted: #898781; --grid: #2c2c2a; --axis: #383835; --critical: #e66767; --good: #0ca30c;
  --border: rgba(255,255,255,0.10);
  %DARK%
}
html, body { margin: 0; }
body.viz-root { background: var(--page); color: var(--text-primary);
  font: 14px/1.45 system-ui, -apple-system, "Segoe UI", sans-serif; }
main { max-width: 860px; margin: 0 auto; padding: 32px 20px 48px; }
h1 { font-size: 22px; margin: 0 0 4px; }
.sub { color: var(--text-secondary); margin: 0 0 20px; }
.headline { font-size: 17px; font-weight: 600; margin: 0 0 4px; }
.card { background: var(--surface-1); border: 1px solid var(--border); border-radius: 12px;
  padding: 16px 16px 8px; margin: 0 0 16px; }
.card h2 { font-size: 15px; margin: 0 0 2px; }
.card p { color: var(--text-secondary); margin: 0 0 8px; font-size: 13px; }
svg { display: block; width: 100%; height: auto; overflow: visible; }
svg text { font: 11px system-ui, -apple-system, "Segoe UI", sans-serif; fill: var(--muted); }
svg .lbl { fill: var(--text-secondary); font-size: 12px; }
.grid { stroke: var(--grid); stroke-width: 1; }
.axis { stroke: var(--axis); stroke-width: 1; }
.limit { stroke: var(--critical); stroke-width: 1.5; stroke-dasharray: 5 4; }
.edge { stroke: var(--text-secondary); stroke-width: 1; stroke-dasharray: 2 3; }
.hit { fill: transparent; cursor: default; }
.hit:hover + .dot, .dot:hover { r: 6; }
.legend { display: flex; gap: 16px; color: var(--text-secondary); font-size: 13px; margin: 4px 0 8px; }
.sw { display: inline-block; width: 10px; height: 10px; border-radius: 50%; margin-right: 6px; vertical-align: -1px; }
table { width: 100%; border-collapse: collapse; font-size: 13px; font-variant-numeric: tabular-nums; }
th, td { text-align: right; padding: 6px 8px; border-bottom: 1px solid var(--grid); }
th { color: var(--text-secondary); font-weight: 600; }
td:first-child, th:first-child { text-align: left; }
.pass { color: var(--good); font-weight: 600; }
.fail { color: var(--critical); font-weight: 600; }
"""


def svg_loss(series, colors, width=820, height=300):
    """Loss in % against distance, log scale, 0 shown at the floor."""
    left, right, top, bottom = 56, 20, 16, 40
    pw, ph = width - left - right, height - top - bottom
    floor, ceil = 0.05, 100.0
    all_pts = [p for pts in series.values() for p in pts]
    xmax = max([p["distance_m"] for p in all_pts] + [1])
    step = nice_step(xmax)
    xmax = math.ceil(xmax * 1.04 / step) * step

    def x(d):
        return left + pw * d / xmax

    def y(loss):
        v = min(max(loss, floor), ceil)
        return top + ph * (1 - (math.log10(v) - math.log10(floor)) / (math.log10(ceil) - math.log10(floor)))

    out = [f'<svg viewBox="0 0 {width} {height}" role="img" aria-label="Packet loss against distance">']
    for v, label in ((floor, "0"), (0.1, "0.1"), (1, "1"), (10, "10"), (100, "100")):
        out.append(f'<line class="grid" x1="{left}" x2="{left + pw}" y1="{y(v):.1f}" y2="{y(v):.1f}"/>')
        out.append(f'<text x="{left - 8}" y="{y(v) + 4:.1f}" text-anchor="end">{label}</text>')
    out.append(f'<text class="lbl" x="{left - 40}" y="{top + ph / 2}" transform="rotate(-90 {left - 40} {top + ph / 2})" text-anchor="middle">Packet loss (%)</text>')
    d = 0
    while d <= xmax + 1e-9:
        out.append(f'<text x="{x(d):.1f}" y="{top + ph + 18}" text-anchor="middle">{d:g}</text>')
        d += step
    out.append(f'<line class="axis" x1="{left}" x2="{left + pw}" y1="{top + ph}" y2="{top + ph}"/>')
    out.append(f'<text class="lbl" x="{left + pw / 2}" y="{height - 4}" text-anchor="middle">Distance (m)</text>')

    out.append(f'<line class="limit" x1="{left}" x2="{left + pw}" y1="{y(MAX_LOSS_PCT):.1f}" y2="{y(MAX_LOSS_PCT):.1f}"/>')
    out.append(f'<text x="{left + pw - 4}" y="{y(MAX_LOSS_PCT) - 6:.1f}" text-anchor="end" style="fill:var(--critical)">{MAX_LOSS_PCT:g} % limit</text>')

    for i, (peer, pts) in enumerate(series.items()):
        best, _, _ = max_range(pts)
        if best is not None and len(series) == 1:
            out.append(f'<line class="edge" x1="{x(best):.1f}" x2="{x(best):.1f}" y1="{top}" y2="{top + ph}"/>')
            out.append(f'<text class="lbl" x="{x(best) + 6:.1f}" y="{top + 12}">max range {best} m</text>')
        path = " ".join(f'{"M" if j == 0 else "L"}{x(p["distance_m"]):.1f},{y(p["loss_pct"]):.1f}' for j, p in enumerate(pts))
        out.append(f'<path d="{path}" fill="none" stroke="var(--s{i})" stroke-width="2" stroke-linejoin="round"/>')
        for p in pts:
            cx, cy = x(p["distance_m"]), y(p["loss_pct"])
            tip = (f'{p["distance_m"]} m: {p["loss_pct"]:.2f} % lost ({p["lost"]} of {p["total"]}), '
                   f'longest gap {p["longest_gap_ms"]} ms, {"PASS" if p["passes"] else "FAIL"}')
            out.append(f'<g><title>{html.escape(tip)}</title><circle class="hit" cx="{cx:.1f}" cy="{cy:.1f}" r="12"/>')
            if p["passes"]:
                out.append(f'<circle class="dot" cx="{cx:.1f}" cy="{cy:.1f}" r="4.5" fill="var(--s{i})" stroke="var(--surface-1)" stroke-width="2"/></g>')
            else:
                # A failing stop is a cross, so it does not rely on colour alone
                out.append(f'<path d="M{cx - 5:.1f},{cy - 5:.1f}L{cx + 5:.1f},{cy + 5:.1f}M{cx - 5:.1f},{cy + 5:.1f}L{cx + 5:.1f},{cy - 5:.1f}" '
                           f'stroke="var(--critical)" stroke-width="2.5" stroke-linecap="round"/></g>')
    out.append("</svg>")
    return "\n".join(out)


def svg_rssi(series, width=820, height=260):
    """Mean RSSI with a min-to-max whisker, against distance."""
    left, right, top, bottom = 56, 20, 16, 40
    pw, ph = width - left - right, height - top - bottom
    all_pts = [p for pts in series.values() for p in pts]
    have = [p for p in all_pts if p["rssi_mean"] is not None]
    xmax = max([p["distance_m"] for p in all_pts] + [1])
    step = nice_step(xmax)
    xmax = math.ceil(xmax * 1.04 / step) * step
    if have:
        lo = min(p["rssi_min"] for p in have)
        hi = max(p["rssi_max"] for p in have)
    else:
        lo, hi = -110, -40
    ystep = nice_step(max(hi - lo, 10), 5)
    lo = math.floor((lo - 2) / ystep) * ystep
    hi = math.ceil((hi + 2) / ystep) * ystep

    def x(d):
        return left + pw * d / xmax

    def y(v):
        return top + ph * (1 - (v - lo) / (hi - lo))

    out = [f'<svg viewBox="0 0 {width} {height}" role="img" aria-label="Signal strength against distance">']
    v = lo
    while v <= hi + 1e-9:
        out.append(f'<line class="grid" x1="{left}" x2="{left + pw}" y1="{y(v):.1f}" y2="{y(v):.1f}"/>')
        out.append(f'<text x="{left - 8}" y="{y(v) + 4:.1f}" text-anchor="end">{v:g}</text>')
        v += ystep
    out.append(f'<text class="lbl" x="{left - 40}" y="{top + ph / 2}" transform="rotate(-90 {left - 40} {top + ph / 2})" text-anchor="middle">RSSI (dBm)</text>')
    d = 0
    while d <= xmax + 1e-9:
        out.append(f'<text x="{x(d):.1f}" y="{top + ph + 18}" text-anchor="middle">{d:g}</text>')
        d += step
    out.append(f'<line class="axis" x1="{left}" x2="{left + pw}" y1="{top + ph}" y2="{top + ph}"/>')
    out.append(f'<text class="lbl" x="{left + pw / 2}" y="{height - 4}" text-anchor="middle">Distance (m)</text>')

    for i, (peer, pts) in enumerate(series.items()):
        pts = [p for p in pts if p["rssi_mean"] is not None]
        if not pts:
            continue
        path = " ".join(f'{"M" if j == 0 else "L"}{x(p["distance_m"]):.1f},{y(p["rssi_mean"]):.1f}' for j, p in enumerate(pts))
        out.append(f'<path d="{path}" fill="none" stroke="var(--s{i})" stroke-width="2" stroke-linejoin="round"/>')
        for p in pts:
            cx = x(p["distance_m"])
            tip = (f'{p["distance_m"]} m: RSSI mean {p["rssi_mean"]:.1f} dBm, '
                   f'min {p["rssi_min"]:g}, max {p["rssi_max"]:g}')
            out.append(f'<g><title>{html.escape(tip)}</title>')
            out.append(f'<line x1="{cx:.1f}" x2="{cx:.1f}" y1="{y(p["rssi_min"]):.1f}" y2="{y(p["rssi_max"]):.1f}" stroke="var(--s{i})" stroke-width="2" stroke-linecap="round" opacity="0.45"/>')
            out.append(f'<circle class="hit" cx="{cx:.1f}" cy="{y(p["rssi_mean"]):.1f}" r="12"/>')
            out.append(f'<circle class="dot" cx="{cx:.1f}" cy="{y(p["rssi_mean"]):.1f}" r="4.5" fill="var(--s{i})" stroke="var(--surface-1)" stroke-width="2"/></g>')
    out.append("</svg>")
    return "\n".join(out)


def write_html(rows, path, title):
    series = combine(rows)
    colors_l = "".join(f"--s{i}: {c}; " for i, c in enumerate(SERIES_LIGHT))
    colors_d = "".join(f"--s{i}: {c}; " for i, c in enumerate(SERIES_DARK))
    css = CSS.replace("%LIGHT%", colors_l).replace("%DARK%", colors_d)

    verdicts = "".join(f'<p class="headline">{html.escape(verdict_text(p, pts))}</p>' for p, pts in series.items())
    legend = ""
    if len(series) > 1:
        legend = '<div class="legend">' + "".join(
            f'<span><span class="sw" style="background:var(--s{i})"></span>node {html.escape(p or "?")}</span>'
            for i, p in enumerate(series)) + "</div>"

    rows_html = []
    for peer, pts in series.items():
        for p in pts:
            rssi = (f'{p["rssi_min"]:g} / {p["rssi_mean"]:.1f} / {p["rssi_max"]:g}'
                    if p["rssi_mean"] is not None else "-")
            rows_html.append(
                f'<tr><td>{p["distance_m"]}</td><td>{html.escape(peer or "-")}</td><td>{p["seconds"]}</td>'
                f'<td>{p["expected"]}</td><td>{p["sent"]}</td><td>{p["received"]}</td><td>{p["lost"]}</td>'
                f'<td>{p["loss_pct"]:.2f}</td><td>{rssi}</td><td>{p["longest_gap_ms"]}</td>'
                f'<td class="{"pass" if p["passes"] else "fail"}">{"PASS" if p["passes"] else "FAIL"}</td></tr>')

    doc = f"""<!doctype html>
<html lang="en"><head><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{html.escape(title)}</title>
<style>{css}</style></head>
<body class="viz-root"><main>
<h1>{html.escape(title)}</h1>
<p class="sub">Maximum range is the farthest stop, walking outward, before loss first goes above {MAX_LOSS_PCT:g} %.
Stops at the same distance are added together.</p>
{verdicts}
<div class="card"><h2>Packet loss</h2>
<p>Bundles lost, out of the bundles the far board sent or the bundles the stop should hold (one per 160 ms), whichever is more, so time the far board was quiet counts as lost. Log scale; a stop with no loss sits on the 0 line. A cross is a stop over the limit.</p>
{legend}{svg_loss(series, None)}</div>
<div class="card"><h2>Signal strength</h2>
<p>Mean RSSI of the bundles that arrived, with a line from the weakest to the strongest. Lost bundles have no RSSI, so near the edge the mean looks better than the link is.</p>
{legend}{svg_rssi(series)}</div>
<div class="card"><h2>All stops</h2>
<table><thead><tr><th>Distance (m)</th><th>From node</th><th>Seconds</th><th>Expected</th><th>Sent</th><th>Received</th><th>Lost</th>
<th>Loss (%)</th><th>RSSI min / mean / max (dBm)</th><th>Longest gap (ms)</th><th>Result</th></tr></thead>
<tbody>{"".join(rows_html)}</tbody></table></div>
</main></body></html>
"""
    with open(path, "w", encoding="utf-8") as f:
        f.write(doc)


def finish(rows, base):
    csv_path, html_path = base + ".csv", base + ".html"
    write_csv(rows, csv_path)
    write_html(rows, html_path, "Range test " + os.path.basename(base).replace("range_", ""))
    for peer, pts in combine(rows).items():
        print(verdict_text(peer, pts))
    print(f"CSV:   {csv_path}")
    print(f"Graph: {html_path}")


def out_base(out_dir, name=None):
    os.makedirs(out_dir, exist_ok=True)
    name = name or "range_" + dt.datetime.now().strftime("%Y-%m-%d_%H%M%S")
    return os.path.join(out_dir, name)


# ---- live capture ---------------------------------------------------------------

def run(args):
    try:
        import serial
    except ImportError:
        sys.exit("Live mode needs pyserial:  pip install pyserial\n"
                 "Or capture the serial log yourself and use:  python tools/range_test.py plot <log>")

    port = serial.Serial(args.port, args.baud, timeout=0.2)
    base = out_base(args.out)
    rows = []

    def send(line):
        for ch in line + "\r":
            port.write(ch.encode())
            time.sleep(0.002)  # the shell can drop characters typed too fast

    send("")
    time.sleep(0.3)
    port.reset_input_buffer()

    print(f"Logging to {base}.csv")
    print("At each stop type the distance in metres, optionally followed by seconds (e.g. '150' or '150 120').")
    print("Type q, or press Enter on an empty line, to finish.\n")

    try:
        while True:
            answer = input("Distance (m): ").strip().lower()
            if answer in ("", "q", "quit", "exit"):
                break
            parts = answer.split()
            if not parts[0].isdigit() or (len(parts) > 1 and not parts[1].isdigit()):
                print("  Type a whole number of metres, e.g. 150")
                continue
            distance = int(parts[0])
            seconds = int(parts[1]) if len(parts) > 1 else args.seconds

            port.reset_input_buffer()
            send(f"range {distance} {seconds}")
            deadline = time.time() + seconds + 20
            buf = ""
            got = []
            while time.time() < deadline:
                buf += port.read(256).decode(errors="replace")
                *lines, buf = buf.split("\n")
                done = False
                for line in lines:
                    clean = ANSI.sub("", line).strip()
                    row = parse_range_line(clean)
                    if row:
                        row["time"] = dt.datetime.now().isoformat(timespec="seconds")
                        got.append(row)
                    elif "RANGE_END" in clean:
                        done = True
                    else:
                        shown = clean.replace("uart:~$", "").strip()
                        # Skip the shell's echo of our own command and the column header
                        if shown and "RANGE_HEADER" not in shown and not shown.startswith("range "):
                            print("  " + shown)
                if done:
                    break
            else:
                print("  No answer from the board. Is CONFIG_RANGE_TEST=y and the port right?")
                continue

            rows.extend(got)
            write_csv(rows, base + ".csv")  # saved after every stop, so nothing is lost
            for r in got:
                peer = f"node {r['peer']}" if r["peer"] else "nobody heard"
                print(f"  {r['result']}  {distance} m, {peer}: {r['loss_pct']} % lost "
                      f"({r['lost']} of {max(int(r['sent']), int(r['expected']))}), RSSI {r['rssi_mean_dbm'] or '-'} dBm, "
                      f"longest gap {r['longest_gap_ms']} ms")
            print()
    except KeyboardInterrupt:
        print()
    finally:
        port.close()

    if rows:
        finish(rows, base)
    else:
        print("No stops measured.")


def plot(args):
    rows = load_rows(args.file)
    if not rows:
        sys.exit(f"No RANGE lines found in {args.file}")
    name = os.path.splitext(os.path.basename(args.file))[0]
    if not name.startswith("range_"):
        name = "range_" + name
    finish(rows, out_base(args.out, name))


def main():
    ap = argparse.ArgumentParser(description="Range test: packet loss against distance.")
    sub = ap.add_subparsers(dest="cmd", required=True)

    r = sub.add_parser("run", help="measure live with the laptop board on USB")
    r.add_argument("--port", required=True, help="serial port of the laptop board, e.g. COM5")
    r.add_argument("--baud", type=int, default=115200)
    r.add_argument("--seconds", type=int, default=60, help="seconds per stop (default 60)")
    r.add_argument("--out", default="range_results", help="folder for the CSV and graph")
    r.set_defaults(func=run)

    p = sub.add_parser("plot", help="make the CSV and graph from a saved log or CSV")
    p.add_argument("file")
    p.add_argument("--out", default="range_results")
    p.set_defaults(func=plot)

    args = ap.parse_args()
    args.func(args)


if __name__ == "__main__":
    main()
