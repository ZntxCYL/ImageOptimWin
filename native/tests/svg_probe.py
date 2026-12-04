#!/usr/bin/env python3
"""Non-destructive SVG compatibility and size probe, using a pinned native CLI.

Only generated fixtures are passed to the engine or the optional browser.
Never run the optimiser in-place. Pixel equality is a regression check, not a
claim of arbitrary SVG equivalence (scripts, external resources, animation,
fonts, embedding and other renderers require additional tests).
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import time
import xml.etree.ElementTree as ET

NS = "http://www.w3.org/2000/svg"
SVG = f'<svg xmlns="{NS}" width="128" height="128" viewBox="0 0 128 128">'
FIXTURES = {
    "basic": SVG + '''
    <!-- redundant export metadata -->
    <metadata>Example exporter</metadata>
    <g opacity="1" stroke="none">
      <rect x="10.000" y="12.000" width="100.000" height="70.000" fill="#ff0000"/>
      <circle cx="64" cy="64" r="15" fill="#ffffff"/>
    </g></svg>''',
    "gradient_clip": SVG + '''
    <defs>
      <linearGradient id="paint" x1="0" y1="0" x2="1" y2="1">
        <stop offset="0" stop-color="#ff0000"/><stop offset="1" stop-color="#0000ff"/>
      </linearGradient>
      <clipPath id="clip"><rect x="6" y="9" width="105" height="91" rx="8"/></clipPath>
    </defs>
    <g clip-path="url(#clip)" opacity="0.8">
      <path fill="url(#paint)" d="M 0 0 H 128 V 128 H 0 Z"/>
    </g></svg>''',
    "references": SVG + '''
    <defs><g id="shape"><path d="M0 0 L40 0 L40 40 L0 40 Z" fill="#aabbcc"/></g></defs>
    <use href="#shape" x="10" y="10"/>
    <use href="#shape" x="60" y="50" transform="rotate(10 80 70)"/>
    </svg>''',
    "styles_text": SVG + '''
    <style>.shape { fill: #112233; stroke: #abcdef; stroke-width: 2; }</style>
    <rect class="shape" x="10" y="10" width="108" height="108"/>
    <text x="15" y="65" fill="white" font-family="sans-serif" font-size="12"
          xml:space="preserve">A  B<tspan> C</tspan></text>
    </svg>''',
    "precision": SVG + '''
    <g transform="translate(0.123456,0.654321)">
      <path fill="#abcdef" d="M 10.123456 10.654321 C 30.234567 40.456789 80.987654 2.345678 115.678901 95.123456 Z"/>
    </g></svg>''',
}

def render(browser, source, screenshot, profile):
    subprocess.run([
        str(browser), "--headless", "--disable-gpu", "--no-first-run",
        "--no-default-browser-check", "--disable-background-networking",
        "--disable-extensions", "--disable-sync", "--hide-scrollbars",
        "--window-size=256,256", "--force-device-scale-factor=1",
        f"--user-data-dir={profile}", f"--screenshot={screenshot}",
        source.as_uri()
    ], check=True, capture_output=True, timeout=35)
    if not screenshot.is_file():
        raise RuntimeError("Browser failed to produce screenshot")

def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--engine", required=True, type=Path)
    parser.add_argument("--browser", type=Path)
    args = parser.parse_args()
    engine = args.engine.resolve(strict=True)
    version = subprocess.run([str(engine), "--version"], check=True, capture_output=True, text=True, timeout=10).stdout.strip()
    print("Engine:", version, "binary bytes:", engine.stat().st_size, flush=True)
    rows = []
    with tempfile.TemporaryDirectory(prefix="imageoptim-svg-probe-") as tmp:
        root = Path(tmp)
        for name, xml in FIXTURES.items():
            source = root / f"{name}.svg"
            candidate = root / f"{name}.candidate.svg"
            source.write_text(xml, encoding="utf-8")
            old = source.read_bytes()
            started = time.perf_counter()
            result = subprocess.run([str(engine), str(source), "--preset", "safe", "--no-config", "-o", str(candidate)], capture_output=True, timeout=20)
            elapsed = (time.perf_counter() - started)*1000
            if result.returncode:
                raise RuntimeError(f"{name}: engine exit {result.returncode}: {result.stderr[:400]!r}")
            assert source.read_bytes() == old, f"{name}: original was changed"
            new = candidate.read_bytes()
            assert new and ET.fromstring(new).tag == f"{{{NS}}}svg", f"{name}: invalid SVG output"
            pixels = None
            if args.browser:
                from PIL import Image, ImageChops
                a, b = root / f"{name}.before.png", root / f"{name}.after.png"
                profile = root / "browser-profile"
                render(args.browser, source, a, profile)
                render(args.browser, candidate, b, profile)
                with Image.open(a) as before, Image.open(b) as after:
                    before, after = before.convert("RGB"), after.convert("RGB")
                    assert before.size == after.size
                    pixels = ImageChops.difference(before, after).getbbox() is None
            row = dict(name=name, before=len(old), after=len(new), ms=round(elapsed,1), pixel_equal=pixels, input_sha256=hashlib.sha256(old).hexdigest())
            rows.append(row)
            print(json.dumps(row, ensure_ascii=False), flush=True)
        malformed = root / "malformed.svg"
        malformed.write_text('<svg><path', encoding="utf-8")
        old = malformed.read_bytes()
        result = subprocess.run([str(engine), str(malformed), "--preset", "safe", "--no-config", "-o", str(root/"malformed-out.svg")], capture_output=True, timeout=20)
        assert malformed.read_bytes() == old
        print("Malformed SVG engine exit:", result.returncode, flush=True)
        # A malformed candidate must never be accepted by a real application.
        if result.returncode == 0:
            try:
                ET.parse(root/"malformed-out.svg")
            except (ET.ParseError, OSError):
                print("Malformed result requires application-side XML rejection")
            else:
                print("Engine repaired malformed input; production must reject malformed original")
        before, after = sum(r["before"] for r in rows), sum(r["after"] for r in rows)
        print(f"Total {before} -> {after} bytes ({100*(1-after/before):.2f}% reduction)")
        if args.browser and not all(r["pixel_equal"] for r in rows):
            raise SystemExit("Pixel difference detected: do not approve engine for automatic replacement.")
    print("PASS: source unchanged and well-formed fixture candidates")
if __name__ == "__main__":
    main()
