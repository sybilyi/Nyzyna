"""Host test: REAPER loads the VST3, opens its window, changes parameters, saves, loads and renders.

Uses a private profile and "Dummy Audio" on a hidden desktop: nothing is seen or heard, the user's own REAPER settings are not touched.
    python tests/host/reaper.py
"""
import array, ctypes, ctypes.wintypes as wt, math, os, shutil, struct, sys, wave
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
WORK = ROOT / "build" / ("reaper" + os.environ.get("RUN", ""))
EXE = Path(r"C:\Program Files\REAPER (x64)\reaper.exe")
PLUGIN = ROOT / "build/rel/Nyzyna_artefacts/Release/VST3/Nyzyna.vst3"

k32, u32 = ctypes.WinDLL("kernel32", use_last_error=True), ctypes.WinDLL("user32", use_last_error=True)
u32.CreateDesktopW.restype = wt.HANDLE
u32.CreateDesktopW.argtypes = [wt.LPCWSTR, wt.LPVOID, wt.LPVOID, wt.DWORD, wt.DWORD, wt.LPVOID]


class Startup(ctypes.Structure):
    _fields_ = [("cb", wt.DWORD), ("r", wt.LPWSTR), ("desktop", wt.LPWSTR), ("title", wt.LPWSTR), ("x", wt.DWORD), ("y", wt.DWORD), ("w", wt.DWORD),
                ("h", wt.DWORD), ("cx", wt.DWORD), ("cy", wt.DWORD), ("fill", wt.DWORD), ("flags", wt.DWORD), ("show", wt.WORD), ("cb2", wt.WORD),
                ("r2", wt.LPVOID), ("i", wt.HANDLE), ("o", wt.HANDLE), ("e", wt.HANDLE)]


class Info(ctypes.Structure):
    _fields_ = [("process", wt.HANDLE), ("thread", wt.HANDLE), ("pid", wt.DWORD), ("tid", wt.DWORD)]


def windows(desktop):
    """Titles of the visible windows and of the texts inside dialogs: they explain a hang."""
    found, proto = [], ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)

    def text(h):
        b = ctypes.create_unicode_buffer(300)
        u32.GetWindowTextW(wt.HWND(h), b, 300)
        return b.value

    def top(h, _):
        if u32.IsWindowVisible(wt.HWND(h)):
            c = ctypes.create_unicode_buffer(100)
            u32.GetClassNameW(wt.HWND(h), c, 100)
            found.append("[%s] %s" % (c.value, text(h)))
            if c.value == "#32770":
                u32.EnumChildWindows(wt.HWND(h), child, 0)
        return True

    child = proto(lambda h, _: bool(found.append("   " + text(h)) or True))
    u32.EnumDesktopWindows(wt.HANDLE(desktop), proto(top), 0)
    return found


def hidden(args, seconds):
    """Runs a program on a desktop of its own and returns its exit code, None after a timeout."""
    desktop = u32.CreateDesktopW("nyzyna_test" + os.environ.get("RUN", ""), None, None, 0, 0x10000000, None)
    if not desktop:
        raise ctypes.WinError(ctypes.get_last_error())
    s, p = Startup(), Info()
    s.cb, s.desktop = ctypes.sizeof(s), "winsta0\\nyzyna_test" + os.environ.get("RUN", "")
    line = ctypes.create_unicode_buffer(" ".join('"%s"' % a if " " in str(a) else str(a) for a in args))
    if not k32.CreateProcessW(None, line, None, None, False, 0, None, str(WORK), ctypes.byref(s), ctypes.byref(p)):
        raise ctypes.WinError(ctypes.get_last_error())
    code = wt.DWORD()
    if k32.WaitForSingleObject(wt.HANDLE(p.process), int(seconds * 1000)) != 0:
        print("still open after %d s: %s" % (seconds, "; ".join(windows(desktop))))
        k32.TerminateProcess(wt.HANDLE(p.process), 99)
        return None
    k32.GetExitCodeProcess(wt.HANDLE(p.process), ctypes.byref(code))
    return code.value


def write_input(path, rate=48000):
    x = array.array("h")
    for i in range(rate * 3):
        t = i / rate % 0.75
        v = int(9000 * math.exp(-3 * t) * (math.sin(2 * math.pi * 55 * t) + 0.4 * math.sin(2 * math.pi * 110 * t)))
        x.extend((v, v))
    with wave.open(str(path), "wb") as w:
        w.setparams((2, 2, rate, 0, "NONE", ""))
        w.writeframes(x.tobytes())


def read_float_wav(path):
    b = path.read_bytes()
    at, data = 12, b""
    while at + 8 <= len(b):
        tag, size = b[at:at + 4], struct.unpack("<I", b[at + 4:at + 8])[0]
        if tag == b"data":
            data = b[at + 8:at + 8 + size]
        at += 8 + size + size % 2
    return array.array("f", data[:len(data) // 4 * 4])


def db(x):
    return 10 * math.log10(sum(v * v for v in x) / max(1, len(x)) + 1e-30)


SCRIPT = r"""
local f = io.open([[@PROOF@]], "w")
local ok, err = pcall(function()
  reaper.InsertMedia([[@INPUT@]], 1)
  local tr = reaper.GetTrack(0, 0)
  local fx = reaper.TrackFX_AddByName(tr, "VST3:Nyzyna", false, -1)
  f:write("fx=", fx, "\n")
  f:write("params=", reaper.TrackFX_GetNumParams(tr, fx), "\n")
  for i = 1, @EDITORS@ do reaper.TrackFX_Show(tr, fx, 3); reaper.TrackFX_Show(tr, fx, 2) end
  f:write("editor=ok\n")
  local set = 0
  for i = 0, reaper.TrackFX_GetNumParams(tr, fx) - 1 do
    local _, name = reaper.TrackFX_GetParamName(tr, fx, i, "")
    if name == "300 Gain" then reaper.TrackFX_SetParamNormalized(tr, fx, i, 0.8); set = set + 1 end
    if name == "Compressor On" then reaper.TrackFX_SetParamNormalized(tr, fx, i, 1); set = set + 1 end
    if name == "Transpose" then
      reaper.TrackFX_SetParamNormalized(tr, fx, i, 0.5 - 5 / 24); set = set + 1
      local _, text = reaper.TrackFX_GetFormattedParamValue(tr, fx, i, "")
      f:write("transpose=", text, "\n")
    end
  end
  f:write("set=", set, "\n")
  reaper.GetSetProjectInfo_String(0, "RENDER_FILE", [[@RENDER@]], true)
  reaper.GetSetProjectInfo_String(0, "RENDER_FORMAT", "ZXZhdyAAAA==", true)
  reaper.Main_SaveProjectEx(0, [[@PROJECT@]], 8)
end)
-- Adding the track is itself an edit that REAPER notes after the script. So save again and see whether the plugin
-- alone makes an untouched project count as changed.
local t0, step = reaper.time_precise(), 0
local function wait()
  if reaper.time_precise() - t0 < 1.5 then return reaper.defer(wait) end
  t0, step = reaper.time_precise(), step + 1
  if step == 1 then
    reaper.Main_SaveProjectEx(0, [[@PROJECT@]], 8)
    return reaper.defer(wait)
  end
  f:write("dirty=", reaper.IsProjectDirty(0), "\n")
  f:write(ok and "done\n" or ("error=" .. tostring(err) .. "\n")); f:close()
  reaper.Main_SaveProjectEx(0, [[@PROJECT@]], 8)
  reaper.Main_OnCommand(40004, 0)
end
wait()
"""


def main():
    if WORK.exists():
        shutil.rmtree(WORK)  # only ever written by this script
    for d in ("cfg", "vst3", "home"):
        (WORK / d).mkdir(parents=True)
    shutil.copytree(PLUGIN, WORK / "vst3" / PLUGIN.name)
    ini = WORK / "cfg" / "reaper.ini"
    ini.write_text("[REAPER]\nvstpath64=%s\nvstfullstate=49989\nclap_path_win64=\nverchk=0\nloadlastproj=0\n[audioconfig]\nmode=4\n" % (WORK / "vst3"))
    os.environ["NYZYNA_HOME"] = str(WORK / "home")
    names = {"EDITORS": os.environ.get("EDITORS", "10"), "PROOF": WORK / "proof.txt", "INPUT": WORK / "in.wav", "RENDER": WORK / "out.wav", "PROJECT": WORK / "t.rpp"}
    write_input(names["INPUT"])
    text = SCRIPT
    for k, v in names.items():
        text = text.replace("@%s@" % k, str(v))
    (WORK / "test.lua").write_text(text)
    base = [EXE, "-newinst", "-noactivate", "-nosplash", "-cfgfile", ini]

    bad = []

    def check(ok, what):
        print(("ok    " if ok else "FAIL  ") + what)
        if not ok:
            bad.append(what)

    code = hidden(base + ["-new", WORK / "test.lua"], 25)
    proof = names["PROOF"].read_text() if names["PROOF"].exists() else ""
    print(proof.replace("\n", "  "))
    check(code == 0, "REAPER ran the script and closed, exit code %s" % code)
    check("fx=0" in proof and "done" in proof, "plugin found, window opened and closed ten times, project saved")
    check("dirty=0" in proof, "an untouched project stays unchanged")
    check("set=3" in proof, "parameters found by name")
    renders = []
    for n in range(2):
        if names["RENDER"].exists():
            names["RENDER"].unlink()
        code = hidden(base + ["-renderproject", names["PROJECT"]], 60)
        check(code == 0 and names["RENDER"].exists(), "render %d of the reopened project, exit code %s" % (n + 1, code))
        if names["RENDER"].exists():
            renders.append(read_float_wav(names["RENDER"]))
    if len(renders) == 2:
        a, b = renders
        with wave.open(str(names["INPUT"])) as w:
            dry = [v / 32768 for v in array.array("h", w.readframes(w.getnframes()))]
        n = min(len(a), len(b), len(dry))
        diff = max(abs(x - y) for x, y in zip(a[:n], b[:n]))
        check(all(math.isfinite(v) for v in a) and max(map(abs, a)) < 2, "render is clean, peak %.2f, level %.1f dB, input %.1f dB" % (max(map(abs, a)), db(a), db(dry)))
        check(db([x - y for x, y in zip(a[:n], dry[:n])]) > db(dry) - 20, "render differs from the input: the plugin was in the path")
        check(diff < 1e-4, "two renders are equal, largest difference %.1e" % diff)
    print("%d failures" % len(bad))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
