#!/usr/bin/env python3
"""
Renders a crisp Shields-compatible 20px SVG badge for the current RasPutWin release tag
so README.md and the GitHub Wiki never depend on img.shields.io's GitHub API endpoint
(which frequently exceeds GitHub Camo's 4-second origin proxy timeout).

SPDX-License-Identifier: BSD-2-Clause-Patent
"""

from __future__ import annotations

import html
import sys
from pathlib import Path


def approx_verdana_11_width(text: str) -> int:
    # Tuned character widths matching Shields.io's Verdana 11px metrics
    narrow = set("iIl1.,:;-|! ")
    wide = set("mwMW@%")
    total = 0.0
    for ch in text:
        if ch in narrow:
            total += 4.2
        elif ch in wide:
            total += 9.2
        elif ch.isupper():
            total += 7.4
        else:
            total += 6.3
    return int(round(total))


def render_badge_svg(label: str, message: str, color: str = "#0969da") -> str:
    lw = approx_verdana_11_width(label) + 12
    mw = approx_verdana_11_width(message) + 12
    total_w = lw + mw
    lx = lw * 5
    mx = (lw + mw / 2.0) * 10
    ltlen = (lw - 10) * 10
    mtlen = (mw - 10) * 10

    esc_label = html.escape(label)
    esc_msg = html.escape(message)
    esc_color = html.escape(color)

    return f"""<svg xmlns="http://www.w3.org/2000/svg" width="{total_w}" height="20" role="img" aria-label="{esc_label}: {esc_msg}">
  <title>{esc_label}: {esc_msg}</title>
  <linearGradient id="s" x2="0" y2="100%">
    <stop offset="0" stop-color="#bbb" stop-opacity=".1"/>
    <stop offset="1" stop-opacity=".1"/>
  </linearGradient>
  <clipPath id="r">
    <rect width="{total_w}" height="20" rx="3" fill="#fff"/>
  </clipPath>
  <g clip-path="url(#r)">
    <rect width="{lw}" height="20" fill="#555"/>
    <rect x="{lw}" width="{mw}" height="20" fill="{esc_color}"/>
    <rect width="{total_w}" height="20" fill="url(#s)"/>
  </g>
  <g fill="#fff" text-anchor="middle" font-family="Verdana,Geneva,DejaVu Sans,sans-serif" text-rendering="geometricPrecision" font-size="110">
    <text aria-hidden="true" x="{lx}" y="150" fill="#010101" fill-opacity=".3" transform="scale(.1)" textLength="{ltlen}">{esc_label}</text>
    <text x="{lx}" y="140" transform="scale(.1)" fill="#fff" textLength="{ltlen}">{esc_label}</text>
    <text aria-hidden="true" x="{int(round(mx))}" y="150" fill="#010101" fill-opacity=".3" transform="scale(.1)" textLength="{mtlen}">{esc_msg}</text>
    <text x="{int(round(mx))}" y="140" transform="scale(.1)" fill="#fff" textLength="{mtlen}">{esc_msg}</text>
  </g>
</svg>
"""


def main() -> None:
    if len(sys.argv) < 3:
        print(f"Usage: {sys.argv[0]} <message> <output-svg-path> [label] [color]", file=sys.stderr)
        sys.exit(1)
    msg = sys.argv[1].strip()
    out_path = Path(sys.argv[2])
    label = sys.argv[3].strip() if len(sys.argv) >= 4 else "Release"
    color = sys.argv[4].strip() if len(sys.argv) >= 5 else "#0969da"
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(render_badge_svg(label, msg, color), encoding="utf-8")
    print(f"Wrote badge ({label}: {msg}) -> {out_path}")


if __name__ == "__main__":
    main()
