"""Starts the standalone program with its own settings folder and photographs its window. It runs on a
desktop of its own: nothing appears on the screen, mouse and focus stay with the user.

python scripts/shot.py pre.png=472,26 cab.png=600,26;170,300
"""
import argparse, ctypes as C, os, sys, time
from ctypes import wintypes as W
from pathlib import Path
from PIL import Image

root = Path(__file__).resolve().parent.parent
u, g, k = C.windll.user32, C.windll.gdi32, C.windll.kernel32
C.windll.shcore.SetProcessDpiAwareness(2)

class Program:
    """The standalone program on the desktop "nyzyna-test", which nobody sees."""
    class SI(C.Structure): _fields_ = [("cb", W.DWORD), ("a", W.LPWSTR), ("desktop", W.LPWSTR), ("t", W.LPWSTR)] + [(f"n{i}", W.DWORD) for i in range(8)] + [("show", W.WORD), ("cb2", W.WORD), ("b", C.c_void_p)] + [(f"h{i}", W.HANDLE) for i in range(3)]
    class PI(C.Structure): _fields_ = [("process", W.HANDLE), ("thread", W.HANDLE), ("pid", W.DWORD), ("tid", W.DWORD)]
    def __init__(self, exe, arguments, home):
        u.CreateDesktopW.restype = C.c_void_p
        if not u.SetThreadDesktop(C.c_void_p(u.CreateDesktopW("nyzyna-test", None, None, 0, 0x10000000, None))): sys.exit("no desktop for the test")
        os.environ["NYZYNA_HOME"] = str(home)
        si, pi = self.SI(), self.PI(); si.cb = C.sizeof(si); si.desktop = "winsta0\\nyzyna-test"
        if not k.CreateProcessW(None, C.create_unicode_buffer(" ".join([f'"{exe}"', *arguments])), None, None, False, 0, None, None, C.byref(si), C.byref(pi)): sys.exit("the program does not start")
        self.handle, self.pid = W.HANDLE(pi.process), pi.pid
    def wait(self, seconds):
        """exit code, None while it runs"""
        code = W.DWORD(); done = k.WaitForSingleObject(self.handle, int(seconds * 1000)) == 0
        return k.GetExitCodeProcess(self.handle, C.byref(code)) and code.value if done else None
    def kill(self): k.TerminateProcess(self.handle, 1)

def window_of(pid):
    found = []
    @C.WINFUNCTYPE(W.BOOL, W.HWND, W.LPARAM)
    def each(h, _):
        p = W.DWORD(); u.GetWindowThreadProcessId(h, C.byref(p))
        if p.value == pid and u.IsWindowVisible(h):
            n = C.create_unicode_buffer(200); u.GetWindowTextW(h, n, 200)
            r = W.RECT(); u.GetClientRect(h, C.byref(r))
            if n.value and r.right > 300: found.append((r.right * r.bottom, h))
        return True
    u.EnumWindows(each, 0)
    return max(found)[1] if found else None  # the keyboard layout list of Windows can be one of them

def photograph(h):
    r = W.RECT(); u.GetClientRect(h, C.byref(r)); w, hh = r.right, r.bottom
    u.GetDC.restype = g.CreateCompatibleDC.restype = g.CreateCompatibleBitmap.restype = C.c_void_p
    dc = C.c_void_p(u.GetDC(h)); mem = C.c_void_p(g.CreateCompatibleDC(dc)); bmp = C.c_void_p(g.CreateCompatibleBitmap(dc, w, hh))
    g.SelectObject(mem, bmp); u.PrintWindow(h, mem, 3)  # client area, full content
    class BI(C.Structure): _fields_ = [("s", W.DWORD), ("w", C.c_long), ("h", C.c_long), ("p", W.WORD), ("b", W.WORD), ("c", W.DWORD), ("i", W.DWORD), ("x", C.c_long), ("y", C.c_long), ("u", W.DWORD), ("v", W.DWORD)]
    bi = BI(40, w, -hh, 1, 32, 0, 0, 0, 0, 0, 0); buf = C.create_string_buffer(w * hh * 4)
    g.GetDIBits(mem, bmp, 0, hh, buf, C.byref(bi), 0)
    g.DeleteObject(bmp); g.DeleteDC(mem); u.ReleaseDC(h, dc)
    return Image.frombuffer("RGB", (w, hh), buf, "raw", "BGRX", 0, 1)

def send(h, action):
    """x,y click; x,y,dy drag vertically; r:x,y right click; k:code key; design units of the 1200 x 800 window"""
    r = W.RECT(); u.GetClientRect(h, C.byref(r)); f = r.right / 1200
    if action.startswith("k:"):
        for m in (0x0100, 0x0101): u.PostMessageW(h, m, int(action[2:], 0), 0)
        return
    right = action.startswith("r:"); v = [float(t) for t in action.removeprefix("r:").split(",")]
    at = lambda x, y: (int(y * f) << 16) | (int(x * f) & 0xffff)
    down, up, held = (0x0204, 0x0205, 2) if right else (0x0201, 0x0202, 1)
    u.PostMessageW(h, 0x0200, 0, at(*v[:2])); u.PostMessageW(h, down, held, at(*v[:2]))  # no pause: the real mouse is elsewhere
    end = (v[0], v[1] + (v[2] if len(v) > 2 else 0))
    if len(v) > 2:
        for i in range(1, 9): u.PostMessageW(h, 0x0200, held, at(v[0], v[1] + v[2] * i / 8)); time.sleep(0.01)
    u.PostMessageW(h, up, 0, at(*end))

if __name__ == "__main__":
    a = argparse.ArgumentParser(); a.add_argument("steps", nargs="+", help="out.png or out.png=action;action"); a.add_argument("--audio", action="store_true")
    a.add_argument("--wait", type=float, default=2.5); a.add_argument("--home", default=str(root / "build" / "home"))
    a = a.parse_args()
    exe = root / "build/rel/Nyzyna_artefacts/Release/Standalone/Nyzyna.exe"
    os.makedirs(a.home, exist_ok=True)
    p = Program(exe, [] if a.audio else ["--no-audio"], a.home)
    try:
        time.sleep(a.wait); h = window_of(p.pid)
        if h is None: sys.exit(f"no window, exit code {p.wait(0)}")
        for step in a.steps:
            out, _, actions = step.partition("=")
            for x in filter(None, actions.split(";")): send(h, x); time.sleep(0.25)
            time.sleep(0.7); img = photograph(h); img.save(out); print(out, img.size)
        u.PostMessageW(h, 0x0010, 0, 0); print("exit", p.wait(8))
    finally:
        if p.wait(0) is None: p.kill()
