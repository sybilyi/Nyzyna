"""Renders the built-in test bass: assets/audio/test_bass.flac

    python tools/make_test_bass.py            render and check (a few seconds)
    python tools/make_test_bass.py --check    check the existing file only

An original line in E minor (Dorian colour), 120 BPM, 4/4, 12 bars = 24.000 s, 48 kHz, 24 bit, mono, seamless loop.
No samples are used. Each string is a set of damped modes in two directions (along and towards the fretboard) with
stiffness, tension that rises with the amplitude, and real contact with the frets. A split-coil pickup model and its
electrical resonance turn the motion into the signal of a passive bass plugged straight into an interface.
Same seed, same file.
"""
import sys
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from pathlib import Path

import numba as nb
import numpy as np
import soundfile as sf
from scipy.signal import butter, firwin, lfilter, sosfilt, upfirdn

OUT = Path(__file__).resolve().parent.parent / "assets" / "audio" / "test_bass.flac"
SEED = 1204
SR, OVER = 48000, 4
FS = SR * OVER
DT = 1.0 / FS
BPM, BARS = 120.0, 12
STEP = 60.0 / BPM / 4  # a sixteenth
LOOP = BARS * 16 * STEP
PRE, POST = 4.5, 0.5  # seconds simulated around the loop, so that it carries its own tail and next attack
SCALE = 0.8636  # 34 inch
FRETS = 20
BLOCK = 32  # samples between two updates of the modal frequencies
TOP = 14000.0  # highest partial, Hz
PEAK_DB, NOISE_DB = -6.0, -72.0

# step:StringFret/length/velocity+type, in sixteenths from the bar line.
# F finger, V finger with vibrato, X dead note, H hammer-on, P pull-off, S slide to this fret
SCORE = """
0:E0/10/.42F 10:A2/2/.36F 12:A5/4/.44V
0:A3/12/.46V 12:A2/2/.36F 14:A0/2/.34F
0:E3/8/.44F 8:D0/4/.38F 12:D5/4/.42V
0:E5/6/.44F 6:D2/6/.46V 12:D4/1/.44F 13:D7/3/.44S
0:E0/3/.78F 3:E5/.6/.45X 4:D2/1/.74F 6:E3/2/.68F 8:A5/.6/.40X 9:E5/1/.66F 10:A2/2/.74F 12:A5/1/.70F 13:A7/2/.50H 15:A2/1/.60F
0:E0/2/.82F 2:E0/1/.60F 3:E5/.6/.42X 4:A5/1/.74F 5:A7/1/.50H 7:A2/1/.62F 8:A0/3/.78F 11:A5/.6/.40X 12:A4/2/.72F 14:D2/1/.70F 15:D4/1/.50H
0:E3/3/.80F 3:E5/.6/.42X 4:D5/1/.76F 6:D4/1/.66F 7:A5/1/.64F 8:D0/3/.74F 11:D5/.6/.38X 12:D7/2/.76F 14:D4/1/.66F 15:A5/1/.62F
0:A3/3/.80F 3:A5/.6/.42X 4:A3/1/.70F 6:D5/2/.74F 8:A2/3/.80F 11:A5/.6/.42X 12:A2/1/.72F 13:A6/1/.70F 14:D4/1/.76F 15:D7/1/.80F
0:E0/1.8/.98F 2:E0/1.8/.88F 4:E0/1.8/.94F 6:E0/1.8/.88F 8:E0/1.8/.97F 10:E0/1.8/.90F 12:E3/1.9/.96F 14:E5/1.9/.95F
0:A3/1.8/.98F 2:A3/1.8/.88F 4:A3/1.8/.92F 6:A5/1.9/.95F 8:A5/1.8/.94F 10:A5/1.8/.90F 12:A7/1.9/.99F 14:A5/1.9/.92F
0:D2/1/.92F 1:D4/1/.80F 2:D5/1/.88F 3:D7/1/.80F 4:G4/1/.92F 5:G6/1/.80F 6:G7/1/.88F 7:G9/1/.86F 8:G7/1/.92F 9:G4/1/.80F 10:D7/1/.88F 11:D5/1/.80F 12:D4/1/.90F 13:D2/.5/.82F 13.5:D4/.5/.50H 14:D2/.5/.50P 14.5:A5/.5/.84F 15:A2/1/.86F
0:E0/12.5/.80F 0:G0/12.5/.72F
"""


# --------------------------------------------------------------------------------------------------- strings

@dataclass(frozen=True)
class String:
    f0: float       # Hz
    mu: float       # kg/m
    tension: float  # N
    core: float     # m
    outer: float    # m
    B: float        # inharmonicity of the open string
    EA: float       # N
    action: float   # mm above fret 12
    eta0: float     # inner friction
    G: float        # loss at the ends, towards the fretboard, s/kg
    pickup: float   # m from the bridge
    gain: float


STRINGS = {
    "E": String(41.203, 35.43e-3, 179.4, .508e-3, 2.667e-3, 7.14e-5, 42.0e3, 1.65, .00095, 1.9e-3, .152, 1.16),
    "A": String(55.000, 23.88e-3, 215.5, .483e-3, 2.159e-3, 4.86e-5, 37.9e3, 1.95, .00055, 1.6e-3, .152, 1.0),
    "D": String(73.416, 14.21e-3, 228.5, .457e-3, 1.651e-3, 3.67e-5, 34.0e3, 1.95, .00038, 1.9e-3, .122, 0.80),
    "G": String(97.999, 6.650e-3, 190.5, .432e-3, 1.143e-3, 3.52e-5, 30.3e3, 1.85, .00046, 2.0e-3, .122, 0.66),
}
WRAP_LOSS = 0.013  # thermo-elastic loss of played-in strings; the laboratory value is 0.010
SPLIT = 0.4e-3     # the two directions are tuned slightly apart: beating and a two-stage decay
# Neck and body resonances take more energy at their own frequencies: (Hz, width, strength). They make some notes
# ring shorter than their neighbours, as on every real bass.
NUT = .33  # mm above the first fret
TUNE = -2.0  # cents; a player tunes the ringing string, which is a little lower than its hard attack
NECK = ((58, 9, 1.2), (131, 16, 1.8), (247, 28, 1.4), (420, 45, 1.0), (705, 80, 0.8))


def fret_length(fret):
    return SCALE * 2.0 ** (-fret / 12)


def gaps(s, fret):
    """Distance in m between the string and every fret above the fretted one, and the positions from the bridge."""
    def relief(x):
        return np.where(x < .52, 4 * .25 * (x / .52) * (1 - x / .52), 0.0)
    m = np.arange(fret + 1, FRETS + 1)
    x = SCALE - fret_length(m)
    slope = (s.action - NUT) / (SCALE / 2)
    start = SCALE - fret_length(fret)
    height = NUT if fret == 0 else -float(relief(start))
    line = height + (NUT + slope * SCALE - height) * (x - start) / (SCALE - start)
    return (line + relief(x)) * 1e-3, SCALE - x


class Modes:
    """Everything that depends on string and fret."""

    def __init__(self, s, fret):
        self.L = L = fret_length(fret)
        f0, B = s.f0 * 2 ** (fret / 12), s.B * 2 ** (fret / 6)
        n = np.arange(1, 400)
        f = n * f0 * np.sqrt(1 + B * n * n)
        n, f = n[f < TOP].astype(float), f[f < TOP]
        self.n, self.f, self.om, self.N = n, f, 2 * np.pi * f, len(n)
        fretted = fret > 0
        rc, rw = s.core / 2, (s.outer - s.core) / 4
        deq = np.pi / 2 * ((1 + 2 / np.pi) * 2 * rw + 2 * rc)
        eta, rho = 1.8e-5, 1.2
        nu0 = n * f0
        air = nu0 / f * (2 * np.pi * eta + 2 * np.pi * deq * np.sqrt(np.pi * eta * rho * f)) / (2 * np.pi * s.mu * f)
        wrap = 4 * np.pi ** 2 * s.mu * 207e9 * np.pi * s.core ** 4 / 64 * WRAP_LOSS * nu0 ** 3 / (s.tension ** 2 * f)
        inner = np.pi * f * (air + (1.6 if fretted else 1.0) * wrap + s.eta0)
        ends = s.tension / L * (2.2 if fretted else 1.0)  # a fingertip behind the fret swallows more than the nut
        neck = .65 + sum(a / (1 + ((f - fk) / (bw / 2)) ** 2) for fk, bw, a in NECK)
        self.sig_h = inner + ends * .6e-3
        self.sig_v = inner + ends * s.G * neck
        self.gap, x = gaps(s, fret)
        self.S = np.sin(np.pi * np.outer(x, n) / L)
        self.w = np.sin(n * np.pi * s.pickup / L) * np.sinc(n * .020 / (2 * L))
        self.stretch = np.pi ** 2 * s.EA / (8 * L * L) / s.tension
        self.kick = 2 / (s.mu * L) * DT

    def shape(self, x, width):
        return np.sin(self.n * np.pi * x / self.L) * np.sinc(self.n * width / (2 * self.L))

    def pluck(self, x, width, tau, height):
        """Modes of a string pulled into a triangle at x and let go within tau seconds."""
        c = self.om * tau / np.pi
        near = np.abs(c - 1) < 1e-6
        soft = np.where(near, np.pi / 4, np.cos(c * np.pi / 2) / np.where(near, 1, 1 - c * c))
        n, L = self.n, self.L
        return 2 * height * L * L / (n * n * np.pi ** 2 * x * (L - x)) * self.shape(x, width) * soft


@nb.njit(fastmath=True, nogil=True)
def advance(hr, hi, vr, vi, om, sig_h, sig_v, finger, landed, n, w, S, gap, stretch, kick, force, shape, along, towards, bend,
            start, end, out_h, out_v):
    """Moves one string from sample start to end and writes its displacement at the pickup."""
    N, M = len(om), len(gap)
    ch, sh, cv, sv = np.empty(N), np.empty(N), np.empty(N), np.empty(N)
    pos = start
    while pos < end:
        stop = min(end, (pos // BLOCK + 1) * BLOCK)
        energy = reach = 0.0
        for k in range(N):
            energy += n[k] * n[k] * (hr[k] * hr[k] + hi[k] * hi[k] + vr[k] * vr[k] + vi[k] * vi[k])
            reach += np.sqrt(vr[k] * vr[k] + vi[k] * vi[k])
        r = np.sqrt(1 + stretch * energy) * bend[pos // BLOCK] * DT
        for k in range(N):
            a, p = np.exp(-sig_h[k] * DT), om[k] * r * (1 - SPLIT)
            ch[k], sh[k] = a * np.cos(p), a * np.sin(p)
            a, p = np.exp(-sig_v[k] * DT), om[k] * r * (1 + SPLIT)
            cv[k], sv[k] = a * np.cos(p), a * np.sin(p)
        if pos >= landed:  # flesh lands within 8 ms, a sudden damping would click
            press = min(1.0, (pos + BLOCK - landed) / (.008 * FS))
            for k in range(N):
                a = np.exp(-finger[k] * press * DT)
                ch[k], sh[k], cv[k], sv[k] = ch[k] * a, sh[k] * a, cv[k] * a, sv[k] * a
        touching = M > 0 and reach > gap.min()
        for i in range(pos, stop):
            yh = yv = 0.0
            for k in range(N):
                a, b = hr[k], hi[k]
                hr[k], hi[k] = a * ch[k] - b * sh[k], a * sh[k] + b * ch[k]
                yh += w[k] * hr[k]
                a, b = vr[k], vi[k]
                vr[k], vi[k] = a * cv[k] - b * sv[k], a * sv[k] + b * cv[k]
                yv += w[k] * vr[k]
            out_h[i] += yh
            out_v[i] += yv
            if touching:
                for m in range(M):
                    y = 0.0
                    for k in range(N):
                        y += S[m, k] * vr[k]
                    if -y > gap[m]:
                        speed = 0.0
                        for k in range(N):
                            speed -= S[m, k] * om[k] * vi[k]
                        F = 1e6 * (-y - gap[m]) - 2 * speed
                        if F > 0:
                            for k in range(N):
                                vi[k] -= kick * F * S[m, k] / om[k]
            if force[i] != 0.0:
                F = kick * force[i]
                for k in range(N):
                    hi[k] -= F * along * shape[k] / om[k]
                    vi[k] -= F * towards * shape[k] / om[k]
        pos = stop


# ----------------------------------------------------------------------------------------------- performance

@dataclass
class Note:
    string: str
    fret: int
    t: float
    dur: float
    v: float
    kind: str
    cents: float = 0.0
    x: float = .14      # pluck position from the bridge, m
    width: float = .012  # contact of the fingertip, m
    angle: float = 25.0  # degrees out of the plane of the strings
    tau: float = .7e-3   # release time, s
    lead: float = .030   # the finger rests on the string this long before
    seed: int = 0


def read_score(text=SCORE):
    notes = []
    for bar, line in enumerate(text.strip().splitlines()):
        for item in line.split():
            step, what, length, tail = item.replace(":", "/").split("/")
            notes.append(Note(what[0], int(what[1:]), (bar * 16 + float(step)) * STEP, float(length) * STEP,
                              float(tail[:-1]), tail[-1]))
    return notes


def humanise(notes, rng):
    """Two alternating fingers with habits of their own, wandering time, uneven strength and pressure."""
    drift, finger, last, string = 0.0, 0, None, "E"
    for note in notes:
        z = rng.standard_normal(9)
        drift = .6 * drift + .8 * z[0]
        together = last is not None and abs(note.t - last[0]) < 1e-9
        shift = last[1] + .004 if together else float(np.clip(.006 * drift, -.013, .013))
        last = (note.t, shift)
        if note.t == 0:
            shift = .004  # the file starts on the beat
        if note.kind in "FVX":
            raking = "EADG".index(note.string) < "EADG".index(string)
            finger = finger if raking else 1 - finger  # the same finger falls through to the lower string
        string = note.string
        note.v = float(np.clip(note.v * (1 + .045 * z[1]) * (1.02 if finger else .97), .2, 1.0))
        note.t += shift
        note.dur = note.dur * .97 + .006 * z[2]
        note.cents = float(np.clip(1.0 * z[3], -2, 2)) if note.fret else 0.0
        note.x = .148 - .050 * note.v + (.004 if finger else -.005) + .004 * z[4]
        note.width = (.0115 if finger else .0125) + .0007 * z[5]
        note.angle = (24 if finger else 28) + 3.5 * z[6]
        note.tau = (.74 - .36 * note.v) * 1e-3 * (1 + .12 * z[7])
        note.lead = .030 + .004 * z[8]
        note.seed = int(rng.randint(1 << 30))
        if note.kind == "X":
            note.x, note.tau, note.angle = .120 + .004 * z[4], .35e-3, 38 + 3 * z[6]
    return notes


def ease(n):
    return .5 - .5 * np.cos(np.pi * (np.arange(n) + .5) / n)


class Player:
    """Plays the notes of one string over the time from t0 to t1."""

    def __init__(self, name, notes, t0, t1):
        self.s, self.t0 = STRINGS[name], t0
        self.total = int(round((t1 - t0) * FS))
        self.h, self.v, self.force = np.zeros(self.total), np.zeros(self.total), np.zeros(self.total)
        self.bend = np.ones(self.total // BLOCK + 2)
        self.notes = notes
        self.cache = {}
        self.pos, self.fret = 0, 0
        self.m = self.modes(0)
        self.zh = np.zeros(self.m.N, complex)
        self.zv = np.zeros(self.m.N, complex)
        self.touch, self.touch_x, self.landed, self.soft = None, (.13,), 0, 1.0  # decay time under a finger, where, since when
        self.shape, self.along, self.towards = np.zeros(self.m.N), 1.0, 0.0

    def mute(self, seconds, *x):
        self.touch, self.touch_x, self.landed, self.soft = seconds, x, self.pos, 1.0

    def modes(self, fret):
        if fret not in self.cache:
            self.cache[fret] = Modes(self.s, fret)
        return self.cache[fret]

    def at(self, t):
        return int(round((t - self.t0) * FS))

    def run_to(self, pos):
        pos = min(max(pos, self.pos), self.total)
        m = self.m
        extra = np.zeros(m.N)
        if self.touch is not None:  # a finger on the string: strong where the mode moves under it
            spot = np.mean([np.sin(m.n * np.pi * x / m.L) ** 2 for x in self.touch_x], axis=0)
            extra = 6.908 / self.touch * (1 + self.soft * np.sqrt(m.f / 900)) * (.35 + 1.3 * spot)
        hr, hi, vr, vi = (a.copy() for a in (self.zh.real, self.zh.imag, self.zv.real, self.zv.imag))
        if pos > self.pos and (np.abs(self.zh).sum() + np.abs(self.zv).sum() > 1e-12 or self.force[self.pos:pos].any()):
            advance(hr, hi, vr, vi, m.om, m.sig_h, m.sig_v, extra, self.landed, m.n, m.w, m.S, m.gap, m.stretch, m.kick,
                    self.force, self.shape, self.along, self.towards, self.bend, self.pos, pos, self.h, self.v)
            self.zh, self.zv = hr + 1j * hi, vr + 1j * vi
        self.pos = pos

    def fade(self, out, amount, seconds=.014):
        """Hides a jump of the resting position, which no real string can make."""
        n = min(int(seconds * FS), self.total - self.pos)
        out[self.pos:self.pos + n] += amount * (1 - ease(int(seconds * FS))[:n])

    def change_fret(self, fret):
        """The same string continues with another length: shape and speed carry over."""
        old, new = self.m, self.modes(fret)
        x = (np.arange(800) + .5) / 800 * new.L
        inside = x < old.L
        So = np.sin(np.pi * np.outer(x, old.n) / old.L) * inside[:, None]
        Sn = np.sin(np.pi * np.outer(x, new.n) / new.L) * 2 / len(x)
        end = np.sin(np.pi * old.n * new.L / old.L) if new.L < old.L else np.zeros(old.N)
        result = []
        for z, out in ((self.zh, self.h), (self.zv, self.v)):
            y = So @ z.real - (end @ z.real) * x / new.L
            u = So @ (-old.om * z.imag) - (end @ (-old.om * z.imag)) * x / new.L
            z2 = Sn.T @ y - 1j * (Sn.T @ u) / new.om
            self.fade(out, old.w @ z.real - new.w @ z2.real)
            result.append(z2)
        self.zh, self.zv = result
        self.m, self.fret = new, fret
        self.shape = np.zeros(new.N)

    def tap(self, height, tau=1.8e-3):
        """A left-hand finger drives the string down onto the fret."""
        m = self.m
        c = m.om * tau / np.pi
        soft = np.cos(c * np.pi / 2) / np.where(np.abs(c - 1) < 1e-6, 1e-6, 1 - c * c)
        a = 2 * height / (m.n * np.pi) * (-1.0) ** (m.n + 1) * soft
        self.zv = self.zv + a
        self.fade(self.v, -(m.w @ a))

    def rub(self, rng, start, end, strength, x, width, along=1.0, towards=.3, peak_late=True, windings=0.0):
        """Skin on the windings: a rough force on the string. Active until the next call."""
        a, b = max(0, start), min(self.total, end)
        if b <= a:
            return
        n = end - start
        noise = lfilter(*butter(2, [250 / (FS / 2), 7000 / (FS / 2)], "band"), rng.standard_normal(n))
        t = (np.arange(n) + .5) / n
        env = t ** 2.5 * np.minimum(1, (1 - t) * 12) if peak_late else np.sin(np.pi * t) ** 2
        ribs = 1 + (np.sin(2 * np.pi * windings * np.arange(n) / FS) if windings else 0)
        self.force[a:b] = (strength * noise * env * ribs)[a - start:b - start]
        self.shape, self.along, self.towards = self.m.shape(x, width), along, towards

    def tune(self, a, b, note):
        i, j = max(0, self.at(a) // BLOCK), min(len(self.bend), self.at(b) // BLOCK)
        if j <= i:
            return
        cents = np.full(j - i, note.cents + TUNE)
        if note.kind == "V":
            t = np.arange(j - i) * BLOCK / FS - (note.t - a) - .30
            rate = 5.1 + .25 * np.sin(1.7 * t + note.cents)
            cents += np.clip(t / .4, 0, 1) * 6 * np.sin(2 * np.pi * np.cumsum(rate) * BLOCK / FS)
        self.bend[i:j] = 2 ** (cents / 1200)

    def play(self):
        before = None
        for i, note in enumerate(self.notes):
            following = self.notes[i + 1] if i + 1 < len(self.notes) else None
            until = following.t - (following.lead if following.kind in "FVX" else 0) if following else 1e9
            rng = np.random.RandomState(note.seed)
            {"H": self.hammer, "P": self.pull, "S": self.slide}.get(note.kind, self.finger)(note, rng, until, before)
            before = note
            legato = following is not None and following.kind in "HPS" and following.t < note.t + note.dur + .06
            end = note.t + note.dur
            if not legato and end < until:
                self.run_to(self.at(end))
                self.mute(.110, self.m.L * .97, self.m.L * .8)  # the left hand lets go
                self.tap((.02 + .06 * note.v) * 1e-3 * rng.uniform(.5, 1.5), 3e-3)
        self.run_to(self.total)
        return self.h, self.v

    def finger(self, note, rng, until, before):
        lead = min(note.lead, .35 * (note.t - before.t)) if before else note.lead
        dead = note.kind == "X"
        fret = 0 if dead else note.fret  # a dead note is an open string under two flat fingers
        self.run_to(self.at(note.t - lead))
        self.mute(.045, note.x)
        self.tune(note.t - lead, until, note)
        if fret != self.fret:
            self.run_to(self.at(note.t - lead * (.55 + .15 * rng.uniform())))
            self.change_fret(fret)
            if fret:
                if before and before.fret and abs(before.fret - fret) > 1 and rng.uniform() < .6:  # shifting hand
                    self.rub(rng, self.pos, self.pos + int(.012 * FS), .05 + .1 * note.v, self.m.L * .98, .006, .7, .7,
                             peak_late=False)
                self.tap((.05 + .12 * note.v) * 1e-3 * rng.uniform(.6, 1.4), 2.5e-3)
        t0 = self.at(note.t)
        height = 3.0e-3 * note.v ** 1.5 * (1.5 if dead else 1)
        x = min(note.x, .45 * self.m.L)
        ca, sa = np.cos(np.radians(note.angle)), np.sin(np.radians(note.angle))
        slip = int(FS * rng.uniform(.005, .008))
        self.run_to(t0 - slip)
        self.rub(rng, t0 - slip, t0 + int(.0006 * FS), .55 * (.25 + note.v) * (3 if dead else 1), x, note.width * .4, ca, sa)
        self.run_to(t0)
        a = self.m.pluck(x, note.width, note.tau, height)
        for out, part in ((self.h, ca), (self.v, sa)):  # the finger pulls the string aside first
            n = min(int(.012 * FS), t0)
            if t0 <= self.total:
                out[t0 - n:t0] += (part * self.m.w @ a) * ease(int(.012 * FS))[-n:] if n else 0
        self.zh, self.zv = self.zh + ca * a, self.zv + sa * a
        self.touch = None
        if dead:
            self.mute(.100, fret_length(note.fret), fret_length(note.fret + 2.6))
            self.soft = .3
            self.landed -= int(.01 * FS)  # these fingers were there before

    def hammer(self, note, rng, until, before):
        self.run_to(self.at(note.t))
        self.tune(note.t, until, note)
        self.change_fret(note.fret)
        self.tap((.15 + .8 * note.v) * 1e-3)
        self.touch = None

    def pull(self, note, rng, until, before):
        self.run_to(self.at(note.t))
        self.tune(note.t, until, note)
        edge = self.m.L  # the finger leaves from the fret it was holding
        self.change_fret(note.fret)
        a = self.m.pluck(edge, .010, 1.0e-3, .9e-3 * (.5 + note.v))
        ca, sa = np.cos(np.radians(15)), np.sin(np.radians(15))
        for out, part in ((self.h, ca), (self.v, sa)):
            self.fade(out, -(part * self.m.w @ a))
        self.zh, self.zv = self.zh + ca * a, self.zv + sa * a
        self.touch = None

    def slide(self, note, rng, until, before):
        steps = abs(note.fret - self.fret)
        way = 1 if note.fret > self.fret else -1
        t = note.t
        for k in range(steps):
            self.run_to(self.at(t))
            if k == 0:
                self.tune(note.t, until, note)
            self.change_fret(self.fret + way)
            self.tap(.16e-3, 2.5e-3)
            pause = .028 * rng.uniform(.8, 1.2)
            n = int(pause * FS)
            self.rub(rng, self.pos, self.pos + n, .10, self.m.L * .985, .004, .7, .7, peak_late=False, windings=2250)
            t += pause
        self.touch = None


# ---------------------------------------------------------------------------------------------------- pickup

def pickup(h, v, gain):
    """Flux through the coil: stronger when the string comes closer."""
    c, s = np.cos(np.radians(20)), np.sin(np.radians(20))
    u, side = (c * v + s * h) * 1e3, (c * h - s * v) * 1e3
    return gain * (np.exp(-.30 * u) * (1 - .03 * side ** 2) - 1) / .30


def circuit(x):
    """Split coil, 10.5 kOhm, 5.9 H, with two 250 k pots, a cable and a 1 M input: resonance near 2.1 kHz."""
    R, Lp, C, RL = 10.48e3, 5.875, 492e-12, 1 / (1 / 250e3 + 1 / 250e3 + 1 / 1e6)
    k = RL / (R + RL)
    a2, a1 = Lp * C * k, (Lp / RL + R * C) * k
    wr = 1 / np.sqrt(a2)
    Kb = wr / np.tan(wr / (2 * FS))
    A0 = a2 * Kb ** 2 + a1 * Kb + 1
    b = k * np.array([1, 2, 1]) / A0
    a = np.array([1, (2 - 2 * a2 * Kb ** 2) / A0, (a2 * Kb ** 2 - a1 * Kb + 1) / A0])
    return lfilter(b, a, x)


def to_output(flux):
    x = circuit(np.diff(flux, prepend=flux[0]) * FS)
    x = sosfilt(butter(2, 12, "high", fs=FS, output="sos"), x)
    taps = firwin(385, 21500, fs=FS, window=("kaiser", 9))
    return upfirdn(taps, x, 1, OVER)[(len(taps) // 2) // OVER:][:len(x) // OVER]


def render(notes, t0, t1):
    """Signal of every string at 48 kHz, not yet scaled."""
    def one(name):
        mine = sorted((n for n in notes if n.string == name), key=lambda n: n.t)
        if not mine:
            return np.zeros(int(round((t1 - t0) * SR)))
        return to_output(pickup(*Player(name, mine, t0, t1).play(), STRINGS[name].gain))
    with ThreadPoolExecutor(4) as pool:
        return dict(zip(STRINGS, pool.map(one, STRINGS)))


def hiss(n, rng):
    """Noise of a passive bass and its cable, periodic over the loop."""
    f = np.fft.rfftfreq(n, 1 / SR)
    r = f / 2118
    colour = (1 + 60 / np.maximum(f, 20)) * (f > 15) / np.sqrt((1 - r * r) ** 2 + (r / 1.13) ** 2 + .02)
    x = np.fft.irfft(np.fft.rfft(rng.standard_normal(n)) * colour, n)
    return x / np.sqrt(np.mean(x ** 2))


def perform():
    """The loop and the seam error in dB."""
    rng = np.random.RandomState(SEED)
    notes = humanise(read_score(), rng)
    copies = [Note(**{**n.__dict__, "t": n.t + k * LOOP}) for k in (-1, 0, 1) for n in notes]
    copies = [n for n in copies if -PRE + .1 < n.t < LOOP + POST + .1]
    stems = render(copies, -PRE, LOOP + POST)
    a, n, tail = int(PRE * SR), int(round(LOOP * SR)), int((POST - .05) * SR)
    mix = sum(stems.values())
    seam = 20 * np.log10(np.abs(mix[a:a + tail] - mix[a + n:a + n + tail]).max() / np.abs(mix).max() + 1e-15)
    gain = 10 ** (PEAK_DB / 20) / np.abs(mix[a:a + n]).max()
    noise = hiss(n, rng) * 10 ** (NOISE_DB / 20)
    out = mix[a:a + n] * gain + noise
    out -= out.mean()
    out *= 10 ** (PEAK_DB / 20) / np.abs(out).max()
    return out, seam, notes, {k: v[a:a + n] * gain for k, v in stems.items()}


def check(path=OUT):
    """Reads the file back. Prints its numbers and returns False if one of them is out of range."""
    info = sf.info(path)
    x, _ = sf.read(path)

    def level(a, b):
        return 10 * np.log10(np.mean(x[int((a - 1) * 16 * STEP * SR):int(b * 16 * STEP * SR)] ** 2))

    peak, rms = 20 * np.log10(np.abs(x).max()), level(1, BARS)
    step = np.abs(np.diff(np.r_[x, x[0]]))
    rows = [
        ("format", f"{info.format} {info.subtype} {info.samplerate} Hz, {info.channels} channel",
         (info.format, info.subtype, info.samplerate, info.channels) == ("FLAC", "PCM_24", SR, 1)),
        ("length", f"{len(x)} samples", len(x) == round(LOOP * SR)),
        ("peak", f"{peak:.2f} dBFS", abs(peak - PEAK_DB) < .1),
        ("level", f"{rms:.1f} dBFS, crest {peak - rms:.1f} dB", 12 < peak - rms < 20),
        ("offset", f"{x.mean():.1e}", abs(x.mean()) < 1e-5),
        ("loud against quiet bars", f"{level(9, 11) - level(1, 4):.1f} dB", 8 < level(9, 11) - level(1, 4) < 14),
        ("step at the seam", f"{step[-1]:.1e}, median {np.median(step):.1e}", step[-1] < np.quantile(step, .9)),
        ("largest step", f"{step.max() / np.quantile(step, .999):.1f} x the 99.9th percentile",
         step.max() < 3 * np.quantile(step, .999)),
    ]
    for name, text, ok in rows:
        print(f"  {'ok  ' if ok else 'FAIL'} {name}: {text}")
    return all(ok for *_, ok in rows)


if __name__ == "__main__":
    good = True
    if "--check" not in sys.argv:
        out, seam, notes, _ = perform()
        OUT.parent.mkdir(parents=True, exist_ok=True)
        sf.write(OUT, out, SR, subtype="PCM_24")
        good = seam < -100
        print(f"{len(notes)} notes, second pass against first pass {seam:.0f} dB, {OUT.stat().st_size / 1e6:.2f} MB")
    sys.exit(0 if check() and good else 1)
