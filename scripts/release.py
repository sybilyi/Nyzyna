"""Puts the finished program into release/Nyzyna-<version> and packs it as a ZIP.

    python scripts/release.py        (after scripts/build.sh)
"""
import re, shutil, subprocess, sys, zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILT = ROOT / "build/rel/Nyzyna_artefacts/Release"
JUCE = ROOT / "third_party/JUCE/modules"
VERSION = re.search(r"project\s*\(\s*\w+\s+VERSION\s+([\d.]+)", (ROOT / "CMakeLists.txt").read_text(encoding="utf-8"))[1]

# Parts by others that end up inside the program, with the folder their licence lies in.
PARTS = [
    ("JUCE 9.0.7, used under the GNU AGPLv3 (see LICENSE.txt)", None),
    ("VST3 SDK (MIT)", "juce_audio_processors_headless/format_types/VST3_SDK"),
    ("ASIO SDK, used under the GNU GPLv3", "juce_audio_devices/native/asio"),
    ("zlib", "juce_core/zip/zlib"),
    ("HarfBuzz", "juce_graphics/fonts/harfbuzz"),
    ("SheenBidi", "juce_graphics/unicode/sheenbidi"),
    ("LunaSVG", "juce_graphics/drawables/lunasvg"),
    ("PlutoVG", "juce_graphics/drawables/lunasvg/plutovg"),
    ("libpng", "juce_graphics/image_formats/pnglib"),
    ("Independent JPEG Group's jpeglib", "juce_graphics/image_formats/jpglib"),
    ("libwebp", "juce_graphics/image_formats/libwebp"),
    ("FLAC", "juce_audio_formats/codecs/flac"),
    ("libogg", "juce_audio_formats/codecs/ogg"),
    ("libvorbis", "juce_audio_formats/codecs/vorbis"),
    ("Opus", "juce_audio_formats/codecs/opus/opus"),
    ("opusfile", "juce_audio_formats/codecs/opus/opusfile"),
    ("libopusenc", "juce_audio_formats/codecs/opus/libopusenc"),
]


NAM = ROOT / "third_party/nam"
EIGEN = ROOT / "third_party/eigen"
MIT = """Permission is hereby granted, free of charge, to any person obtaining a copy of this software and associated documentation
files (the "Software"), to deal in the Software without restriction, including without limitation the rights to use, copy,
modify, merge, publish, distribute, sublicense, and/or sell copies of the Software, and to permit persons to whom the Software
is furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES
OF MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE
LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE."""


def capture_parts():
    """The player for .nam files."""
    read = lambda p: p.read_text(encoding="utf-8").strip()
    json = read(NAM / "Dependencies/nlohmann/json.hpp")
    owners = sorted(set(re.findall(r"SPDX-FileCopyrightText: (.+)", json)))
    if "SPDX-License-Identifier: MIT" not in json or not owners:
        sys.exit("the licence of nlohmann/json has changed")
    return [
        ("NeuralAmpModelerCore 0.6.2 (MIT), changed: it refuses files with too few weights", read(NAM / "LICENSE")),
        ("Eigen 5.0.1 (MPL 2.0, one file Apache 2.0), unchanged. Source: https://gitlab.com/libeigen/eigen",
         read(EIGEN / "COPYING.MPL2") + "\n\n" + read(EIGEN / "COPYING.APACHE")),
        ("JSON for Modern C++ (MIT)", "\n".join("Copyright " + o for o in owners) + "\n\n" + MIT),
    ]


def licence(folder):
    names = re.compile(r"(?i)^(flac )?(licen[cs]e|copying|copyright)([._-].*)?$")
    found = sorted((p for p in folder.rglob("*") if p.is_file() and names.match(p.name)), key=lambda p: (len(p.parts), p.name))
    if found:
        return found[0].read_text(encoding="utf-8", errors="replace").strip()
    readme = folder / "README"  # the JPEG group keeps its terms in a chapter of the readme
    if readme.exists():
        m = re.search(r"^LEGAL ISSUES\n=+\n(.*?)\n[A-Z ]+\n=+\n", readme.read_text(encoding="utf-8", errors="replace"), re.S | re.M)
        if m:
            return "This software is based in part on the work of the Independent JPEG Group.\n\n" + m[1].strip()
    return None


def main():
    out = ROOT / "release" / f"Nyzyna-{VERSION}"
    exe, vst = BUILT / "Standalone/Nyzyna.exe", BUILT / "VST3/Nyzyna.vst3"
    for p in (exe, vst / "Contents/x86_64-win/Nyzyna.vst3"):
        if not p.exists():
            sys.exit(f"missing: {p}")
    if out.exists():
        shutil.rmtree(out)  # only ever written by this script
    out.mkdir(parents=True)
    shutil.copy2(exe, out)
    shutil.copytree(vst, out / "Nyzyna.vst3")
    for name in ("README.txt", "Install VST3.cmd"):
        text = (ROOT / "assets/release" / name).read_text(encoding="utf-8")
        (out / name).write_bytes(text.replace("\n", "\r\n").encode("ascii"))
    shutil.copy2(ROOT / "LICENSE", out / "LICENSE.txt")
    shutil.copy2(ROOT / "assets/release/CLAUDE.md", out)

    blocks = []
    for title, folder in PARTS:
        text = "" if folder is None else licence(JUCE / folder)
        if text is None:
            sys.exit(f"no licence text found for {title}")
        blocks.append((title, text))
    blocks += capture_parts()
    for f in sorted((ROOT / "assets/fonts").glob("*-OFL.txt")):
        blocks.append((f"Typeface {f.name[:-8]}", f.read_text(encoding="utf-8").strip()))
    line = "=" * 100
    (out / "THIRD-PARTY.txt").write_text("\n\n".join(f"{line}\n{t}\n{line}\n{x}" for t, x in blocks) + "\n", encoding="utf-8", newline="\r\n")

    archive = out.parent / f"{out.name}.zip"
    with zipfile.ZipFile(archive, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for p in sorted(out.rglob("*")):
            z.write(p, Path(out.name) / p.relative_to(out))
    # The AGPL wants the source to travel with the program.
    source = out.parent / f"{out.name}-source.zip"
    subprocess.run(["git", "archive", f"--prefix={out.name}-source/", "-o", str(source), "HEAD",
                    "CMakeLists.txt", "LICENSE", "src", "assets", "scripts", "tests"], cwd=ROOT, check=True)
    size = lambda p: f"{p.stat().st_size / 1e6:.1f} MB"
    print(f"{out}\n  Nyzyna.exe {size(exe)}\n{archive} {size(archive)}\n{source} {size(source)}")


if __name__ == "__main__":
    main()
