"""Move finished artwork from the staging folder (build/ui/stage) into assets.

    python ship.py compressor bat mic_ribbon_8 ...    the pictures and the layout.json entries of these ids
    python ship.py --all                              everything that is staged

Every file is moved into place in one step, so the program and git never see half of it.
"""
import json
import os
import shutil
import sys
import time

import nyzlib as nz

STAGE = nz.STAGE or os.path.join(nz.BUILD, "stage")


def put(src, dst):
    tmp = os.path.join(nz.BUILD, os.path.basename(dst) + ".%d.tmp" % os.getpid())
    shutil.copyfile(src, tmp)
    for k in range(40):
        try:
            os.replace(tmp, dst)
            return print("shipped", os.path.relpath(dst, nz.ROOT))
        except PermissionError:                            # Windows: somebody is reading the old one
            time.sleep(0.25)
    raise SystemExit("cannot replace " + dst)


def span(text, name, device):
    """Where the entry of a device (block) or sprite (one line) stands in layout.json; None if it is not there."""
    base = text.index('"devices": {' if device else '"sprites": {')
    i = text.find('\n    "%s":' % name, base)
    if i < 0:
        return None
    return i + 1, text.index("\n    }" if device else "\n", i + 1) + (6 if device else 0)


def main(names):
    with open(os.path.join(STAGE, "layout.json"), encoding="utf-8") as f:
        new = f.read()
    L = json.loads(new)
    live = os.path.join(nz.ASSETS, "layout.json")
    everything = names == ["--all"]
    if everything:
        names = list(L["devices"]) + list(L["sprites"])
    with open(live, encoding="utf-8") as f:
        old = f.read()
    for n in names:
        dev = n in L["devices"]
        e = L["devices"][n] if dev else L["sprites"][n]
        for p in [e[k] for k in ("image", "shadow", "tubeGlow", "lineGlow", "file") if k in e]:
            if os.path.exists(os.path.join(STAGE, p)):
                put(os.path.join(STAGE, p), os.path.join(nz.ASSETS, p))
            elif not os.path.exists(os.path.join(nz.ASSETS, p)):
                raise SystemExit("no picture for " + n)
        a, b = span(new, n, dev)
        at = span(old, n, dev)
        if at:
            old = old[:at[0]] + new[a:b].rstrip(",") + ("," if old[:at[1]].endswith(",") else "") + old[at[1]:]
        else:                                              # a new sprite goes to the top of the list
            i = old.index("\n", old.index('"sprites": {')) + 1
            old = old[:i] + new[a:b].rstrip(",") + ",\n" + old[i:]
    if everything:
        old = new                                          # notes and screens too
    json.loads(old)
    tmp = os.path.join(nz.BUILD, "layout.next.json")
    with open(tmp, "w", encoding="utf-8", newline="\n") as f:
        f.write(old)
    put(tmp, live)


if __name__ == "__main__":
    main(sys.argv[1:])
