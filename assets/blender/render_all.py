"""Rebuild all interface artwork with one command (system Python 3.12: numpy, scipy, Pillow, fontTools).

    python assets/blender/render_all.py                 build what is out of date, verify, compose the previews
    python assets/blender/render_all.py compressor bat  only these devices or sprites
    python assets/blender/render_all.py --force         everything from scratch
    python assets/blender/render_all.py --check         verify the shipped files only

With NYZ_STAGE set, layout.json and pictures of that folder are used and written instead of the shipped ones; ship.py
moves them over.

Three stages per job, each with a stamp (hash of its inputs) in build/ui/stamps.json:
    print   make_prints.py   lettering, contour lines, cut-out masks      -> build/ui/prints
    render  render.py        Blender, Cycles, OptiX                       -> build/ui/raw
    finish  finish.py        tone curve, glow layers, atlas, WebP         -> assets/img
Blender is taken from the environment variable BLENDER_EXE or from PATH; its user folder is kept
inside this project (build/blender_user).
"""
import hashlib
import json
import os
import subprocess
import sys
import time

import numpy as np
from PIL import Image

import nyzlib as nz

BLENDER = os.environ.get("BLENDER_EXE", "blender")
STAMPS = os.path.join(nz.BUILD, "stamps.json")
GLOW_ONLY = ("lamp_glow", "lamp_small_glow", "jewel_glow")    # painted by finish.py, nothing to render


def digest(*parts):
    h = hashlib.sha1()
    for p in parts:
        if isinstance(p, str) and os.path.isfile(p):
            with open(p, "rb") as f:
                h.update(f.read())
        else:
            h.update(json.dumps(p, sort_keys=True).encode())
    return h.hexdigest()


def src(name):
    return os.path.join(nz.HERE, name)


def outputs(layout, job):
    if job in layout["devices"]:
        d = layout["devices"][job]
        return [d[k] for k in ("image", "shadow", "tubeGlow", "lineGlow") if k in d]
    return [layout["sprites"][job]["file"]]


def raws(layout, job):
    if job in GLOW_ONLY:
        return []
    d = layout["devices"].get(job)
    names = [job]
    if d:
        names += [job + "_shadow"] + ([job + "_bare"] if d["controls"] else []) + ([job + "_glow"] if "tubeGlow" in d else [])
    return [os.path.join(nz.RAW, n + ".npy") for n in names]


def run(cmd, env=None):
    p = subprocess.run(cmd, env=env, cwd=nz.HERE, capture_output=True, text=True, errors="replace")
    out = p.stdout + p.stderr
    if p.returncode or "Traceback" in out:
        raise SystemExit("FAILED: %s\n%s" % (" ".join(cmd[:6]), out[-4000:]))
    return out


def blender(jobs):
    """One Blender process for a few jobs, so the memory is freed in between. Two processes side by side were measured
    and are not faster: one already keeps the card busy."""
    env = dict(os.environ, BLENDER_USER_RESOURCES=os.path.join(nz.ROOT, "build", "blender_user"))
    os.makedirs(env["BLENDER_USER_RESOURCES"], exist_ok=True)
    out = run([BLENDER, "-b", "--factory-startup", "-noaudio", "--python-exit-code", "1", "-P", src("render.py"), "--"] + jobs, env)
    for line in out.splitlines():
        if line.startswith("JOB"):
            print("  " + line, flush=True)


def verify(layout):
    """Every file exists, has the size the layout promises, no frame is empty or cut off by its border."""
    bad, total = [], 0
    ppu = layout["pixelsPerUnit"]
    for did, d in layout["devices"].items():
        l, t, r, b = d["margin"]
        want = ((d["size"][0] + l + r) * ppu, (d["size"][1] + t + b) * ppu)
        for k in ("image", "tubeGlow", "lineGlow", "shadow"):
            if k not in d:
                continue
            p = nz.find_image(d[k])
            if not os.path.exists(p):
                bad.append("%s: %s is missing" % (did, d[k]))
                continue
            total += os.path.getsize(p)
            with Image.open(p) as im:
                if k != "shadow" and im.size != want:
                    bad.append("%s: %s is %s, layout wants %s" % (did, k, im.size, want))
        for c in d["controls"]:
            sp = layout["sprites"].get(c["sprite"])
            if sp is None:
                bad.append("%s.%s: unknown sprite %s" % (did, c["param"], c["sprite"]))
            elif any(s >= sp["frames"] for s in c.get("states", [])):
                bad.append("%s.%s: state outside of %s" % (did, c["param"], c["sprite"]))
    for sid, sp in layout["sprites"].items():
        p = nz.find_image(sp["file"])
        if not os.path.exists(p):
            bad.append("%s: %s is missing" % (sid, sp["file"]))
            continue
        total += os.path.getsize(p)
        with Image.open(p) as im:
            rgba = np.asarray(im.convert("RGBA"))
        a = rgba[..., 3]
        w, h = sp["frame"]
        rows = -(-sp["frames"] // sp["cols"])
        if a.shape != (rows * h, sp["cols"] * w):
            bad.append("%s: atlas is %s" % (sid, a.shape[::-1]))
            continue
        cover, seen = [], set()
        for i in range(sp["frames"]):
            y, x = divmod(i, sp["cols"])
            f = a[y * h:(y + 1) * h, x * w:(x + 1) * w]
            cover.append((f > 128).mean())
            seen.add(rgba[y * h:(y + 1) * h, x * w:(x + 1) * w].tobytes())
            if max(f[:2].max(), f[-2:].max(), f[:, :2].max(), f[:, -2:].max()) > 2:
                bad.append("%s: frame %d touches its border" % (sid, i))
        if sid not in GLOW_ONLY and (min(cover) < 0.03 or max(cover) - min(cover) > 0.06):
            bad.append("%s: alpha coverage of the frames runs from %.3f to %.3f" % (sid, min(cover), max(cover)))
        if len(seen) != sp["frames"]:                      # a draft strip repeats its few rendered angles
            bad.append("%s: only %d of %d frames are different" % (sid, len(seen), sp["frames"]))
        print("  %-18s %3d frames, coverage %.3f to %.3f" % (sid, sp["frames"], min(cover), max(cover)))
    drafts = [j for j in list(layout["devices"]) + list(layout["sprites"]) if os.path.exists(os.path.join(nz.RAW, j + ".draft"))]
    if drafts:
        bad.append("draft quality: " + ", ".join(drafts))
    print("  all images together: %.1f MB" % (total / 1e6))
    if bad:
        raise SystemExit("VERIFY FAILED\n  " + "\n  ".join(bad))
    print("  verify: ok")


def main():
    args = sys.argv[1:]
    force = "--force" in args
    layout = nz.load_layout()
    if "--check" in args:
        return verify(layout)
    everything = list(layout["devices"]) + list(layout["sprites"])
    jobs = [a for a in args if not a.startswith("--")] or everything
    unknown = [j for j in jobs if j not in everything]
    if unknown:
        raise SystemExit("not in layout.json: " + ", ".join(unknown))
    stamps = {}
    if os.path.exists(STAMPS):
        with open(STAMPS, encoding="utf-8") as f:
            stamps = json.load(f)

    def keep(stage, job, value):
        stamps.setdefault(stage, {})[job] = value
        os.makedirs(nz.BUILD, exist_ok=True)
        with open(STAMPS, "w", encoding="utf-8") as f:
            json.dump(stamps, f, indent=1, sort_keys=True)

    def entry(job):
        return layout["devices"].get(job) or layout["sprites"][job]

    t0 = time.time()
    want = {j: digest(src("make_prints.py"), src("nyzlib.py"), entry(j)) for j in jobs if j in layout["devices"]}
    todo = [j for j, v in want.items() if force or stamps.get("print", {}).get(j) != v]
    print("print:  %d of %d" % (len(todo), len(want)), flush=True)
    for j in todo:
        run([sys.executable, src("make_prints.py"), j])
        keep("print", j, want[j])

    want = {j: digest(src("render.py"), src("nyzlib.py"), src("make_prints.py"), entry(j)) for j in jobs if j not in GLOW_ONLY}
    todo = [j for j, v in want.items() if force or stamps.get("render", {}).get(j) != v or not all(map(os.path.exists, raws(layout, j)))]
    print("render: %d of %d" % (len(todo), len(want)), flush=True)
    for i in range(0, len(todo), 4):
        blender(todo[i:i + 4])
        for j in todo[i:i + 4]:
            keep("render", j, want[j])

    todo = []
    for j in jobs:
        v = digest(src("finish.py"), src("nyzlib.py"), entry(j), stamps.get("render", {}).get(j, ""))
        if force or j in want and want[j] != stamps.get("rendered_for", {}).get(j) or stamps.get("finish", {}).get(j) != v \
                or not all(os.path.exists(os.path.join(nz.STAGE or nz.ASSETS, o)) for o in outputs(layout, j)):
            todo.append((j, v))
    print("finish: %d of %d" % (len(todo), len(jobs)), flush=True)
    for j, v in todo:
        print("  " + run([sys.executable, src("finish.py"), j]).strip().replace("\n", "\n  "), flush=True)
        keep("finish", j, v)
        if j in want:
            keep("rendered_for", j, want[j])

    print("verify:")
    verify(layout)
    print("previews:")
    print(run([sys.executable, src("compose_preview.py")]))
    print("done in %.0f s" % (time.time() - t0))


if __name__ == "__main__":
    main()
