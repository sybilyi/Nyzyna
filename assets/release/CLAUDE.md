# Nyzyna presets: instruction for Claude

Nyzyna is a bass guitar processor for Windows, a program and a VST3 plug-in. With this file you can make a preset for it from
a wish such as "warm fingers for a ballad" or "the bass of this song". Nothing else is needed: no source code, no build.

## 1. What to do

1. Understand the sound: song, style, fingers or pick, clean or overdriven. For a song, find out from interviews and rig rundowns
   which amp, cabinet, pedals, tuning and technique were used, and translate them into the controls of section 5. Without access
   to the web use what you know and say so.
2. Take the closest sound of section 4 and change it.
3. Save it as `<Name>.nyzyna` in the presets folder (section 2) and check it (section 3). Do not replace a file that is there
   unless the player asks for it.
4. Tell the player its name, the tuning and technique it is meant for, and which values are known and which are your own choice.
   They click the name of the preset at the top of the window and choose it from the list; no restart is needed. After a
   correction by you they choose it again.

## 2. Where the file goes

The presets folder is the one this file lies in, when there are `.nyzyna` files beside it or it is called `Presets`.
Otherwise this finds it (PowerShell):

```powershell
$n = "$env:APPDATA\Nyzyna"; $own = $null
if (Test-Path "$n\settings.xml") { $own = ([xml](Get-Content "$n\settings.xml" -Raw -Encoding UTF8)).PROPERTIES.VALUE | Where-Object name -eq presetFolder | ForEach-Object val }
if ($own -and (Test-Path $own)) { $own } elseif (Test-Path "$n\Presets") { "$n\Presets" } else { "not there yet" }
```

- **"not there yet": ask the player to start Nyzyna once**, it makes the folder. Never make `%APPDATA%\Nyzyna` yourself: Windows gives
  some apps, the Claude app among them, a private copy of a new folder there, and Nyzyna would not see your file.
- You cannot reach the player's files (a chat in the browser): give them the `.nyzyna` file to download. In Nyzyna:
  `⋮` next to `Save As` > `Import preset…`.
- The player can open the folder with `⋮` > `Open presets folder` and take another one with `⋮` > `Choose presets folder`.

## 3. The file

One JSON text in UTF-8:

```json
{
 "format": 1, "name": "Dirty Fingers", "tags": ["rock", "fingers"],
 "params": {
  "amp.select": 1, "drive.character": 1, "drive.drive": 5.5, "drive.blend": 55,
  "compressor.on": 1, "compressor.comp": 45,
  "cab.type": 1, "micA.source": 3,
  "eq9.hpf": 35, "out.gain": 3.5
 }
}
```

- Only what differs from the default has to be in `params`. **A missing control takes its default**, not its present value.
- Values are in the units shown on screen (dB, Hz, ms, %), never 0..1.
- Switches are `0` or `1`. Lists are the **number** of the entry, counted from 0; a text such as `"Modern"` is ignored.
- **A misspelt id is skipped without a message**, a value outside the range is moved to its end. So check every file.
- A pedal sounds only with its `.on` at 1; all pedals are off by default. One amp works at a time: `amp.select`, or Nyzyna Capture with `capture.on`.
- Not part of a preset: `bypass`, `in.stereo`, tempo, metronome, tuner, MIDI, locks. A locked control keeps its value.
- `name` up to 80 characters, each tag up to 40. The file name is what favourites and projects remember.
- Own impulse response: `"ir": [{ "name": "Room", "data": "<the WAV file in standard Base64>" }, {}]`, first entry for mic A,
  second for mic B, plus `"micA.source": 9`. WAV, mono or stereo, up to 30 s, the first 0.2 s are used.
- Model of an amp the player has as a file: `"nam": { "name": "My Amp", "data": "<the .nam file in standard Base64>" }`, plus
  `"capture.on": 1`. When it was made with a cabinet, add `"cab.on": 0`. The key `tone3000` instead names a model the player loaded
  from TONE3000: copy it unchanged from a preset of theirs, never invent one.

Check every file (PowerShell, in the presets folder, with the name of your file in the first line; where there is no PowerShell,
compare every id and range with section 5 in your own way):

```powershell
$file = "My Sound.nyzyna"; $known = @{}
foreach ($line in Get-Content CLAUDE.md -Encoding UTF8) { if ($line -match '^\| `(\w+)`') { $device = $Matches[1]
  foreach ($m in [regex]::Matches($line, '`(\w+)` (-?[\d.]+)\.\.(-?[\d.]+) \(')) { $known["$device." + $m.Groups[1].Value] = [double]$m.Groups[2].Value, [double]$m.Groups[3].Value } } }
$all = @((Get-Content $file -Raw -Encoding UTF8 | ConvertFrom-Json).params.PSObject.Properties)
$bad = @($all | Where-Object { $r = $known[$_.Name]; -not $r -or $_.Value -is [string] -or $_.Value -lt $r[0] -or $_.Value -gt $r[1] } | ForEach-Object Name)
if ($bad) { "wrong: " + ($bad -join ", ") } else { "ok, $($all.Count) controls" }
```

## 4. Sounds to start from

These are the factory presets. They are equally loud, thanks to `out.gain`: the more distortion, the less of it a sound needs.
Take the value of the closest one; the player corrects it by ear.

Warm Clean: amp 300, clean, soft, fingers

```json
{"format": 1, "name": "Warm Clean", "tags": ["clean", "warm", "fingers"], "params": {"amp.select": 0, "in.gain": 0, "compressor.on": 1, "compressor.comp": 38, "compressor.level": 0, "compressor.blend": 85, "amp300.gain": 3.2, "amp300.bass": 5.6, "amp300.mid": 4.8, "amp300.treble": 4.4, "amp300.master": 5, "cab.type": 0, "cab.tweeter": 22, "micA.source": 4, "micA.position": 42, "micA.distance": 35, "micB.on": 1, "micB.source": 1, "micB.position": 30, "micB.distance": 30, "micB.level": -6, "eq9.hpf": 32, "eq9.band4": -1.2, "eq9.band5": -0.7, "eq9.band7": 0.7, "eq9.band8": 0.5, "out.gain": 8.8}}
```

Growling Rock: amp Drive, rock with a pick, growl

```json
{"format": 1, "name": "Growling Rock", "tags": ["rock", "growl", "pick"], "params": {"amp.select": 1, "gate.on": 1, "gate.threshold": -66, "compressor.on": 1, "compressor.comp": 45, "compressor.blend": 100, "drive.character": 1, "drive.drive": 5.4, "drive.blend": 58, "drive.level": 5, "drive.master": 5, "drive.attack": 2, "drive.grunt": 1, "drive.bass": 2, "drive.loMids": -1.5, "drive.loMidsFreq": 1, "drive.hiMids": 3, "drive.hiMidsFreq": 1, "drive.treble": 1, "cab.type": 1, "cab.tweeter": 30, "micA.source": 3, "micA.position": 28, "micA.distance": 28, "micB.on": 1, "micB.source": 2, "micB.position": 20, "micB.distance": 30, "micB.level": -5, "eq9.hpf": 38, "eq9.lpf": 9000, "eq9.band4": -1.6, "eq9.band5": -1, "out.gain": 3.6}}
```

Wide Chorus: amp 300, wide clean sound, chorus, doubler

```json
{"format": 1, "name": "Wide Chorus", "tags": ["chorus", "wide", "clean"], "params": {"amp.select": 0, "compressor.on": 1, "compressor.comp": 48, "compressor.blend": 100, "amp300.gain": 2.6, "amp300.bass": 5.4, "amp300.mid": 5.2, "amp300.treble": 5.8, "amp300.master": 5, "cab.type": 0, "cab.tweeter": 45, "micA.source": 6, "micA.position": 38, "micA.distance": 45, "micA.pan": -35, "micB.on": 1, "micB.source": 0, "micB.position": 45, "micB.distance": 40, "micB.pan": 35, "doubler.on": 1, "doubler.spread": 45, "chorus.on": 1, "chorus.rate": 0.7, "chorus.depth": 55, "chorus.mix": 45, "chorus.stereo": 1, "reverb.on": 1, "reverb.size": 35, "reverb.tone": 45, "reverb.mix": 12, "eq9.hpf": 34, "out.gain": 10.4}}
```

Pneuma Intro: amp Drive, overdrive with a clean core and a rhythmic delay

```json
{"format": 1, "name": "Pneuma Intro", "tags": ["metal", "tool", "delay", "pick"], "params": {"amp.select": 1, "compressor.on": 1, "compressor.comp": 42, "compressor.blend": 100, "drive.character": 0, "drive.drive": 6.4, "drive.blend": 52, "drive.level": 5, "drive.master": 5, "drive.attack": 2, "drive.grunt": 1, "drive.bass": 1, "drive.loMids": 2, "drive.loMidsFreq": 2, "drive.hiMids": 4, "drive.hiMidsFreq": 0, "drive.treble": 2, "cab.type": 1, "cab.tweeter": 28, "micA.source": 3, "micA.position": 30, "micA.distance": 25, "micB.on": 1, "micB.source": 2, "micB.position": 22, "micB.distance": 25, "micB.level": -5, "delay.on": 1, "delay.time": 525, "delay.mix": 38, "delay.feedback": 14, "delay.tone": 62, "delay.tapeSat": 0, "delay.tapeMod": 0, "eq9.hpf": 34, "out.gain": 2.6}}
```

Floods Intro: amp 300, singing mids, light chorus and reverb

```json
{"format": 1, "name": "Floods Intro", "tags": ["metal", "pantera", "chorus", "pick"], "params": {"amp.select": 0, "compressor.on": 1, "compressor.comp": 50, "compressor.blend": 100, "amp300.gain": 5.4, "amp300.bass": 5.4, "amp300.mid": 7.2, "amp300.treble": 5.6, "amp300.master": 5.6, "cab.type": 1, "cab.tweeter": 24, "micA.source": 3, "micA.position": 32, "micA.distance": 28, "micB.on": 1, "micB.source": 1, "micB.position": 30, "micB.distance": 30, "micB.level": -6, "chorus.on": 1, "chorus.rate": 0.5, "chorus.depth": 38, "chorus.mix": 30, "chorus.stereo": 1, "reverb.on": 1, "reverb.size": 42, "reverb.tone": 42, "reverb.mix": 12, "eq9.hpf": 34, "eq9.band6": 3, "eq9.band7": 2, "out.gain": -1.1}}
```

Bell Tolls Intro: amp 300, fuzz and wah

```json
{"format": 1, "name": "Bell Tolls Intro", "tags": ["metal", "metallica", "fuzz", "wah", "fingers"], "params": {"amp.select": 0, "compressor.on": 1, "compressor.comp": 40, "compressor.blend": 100, "autowah.on": 1, "autowah.sensitivity": 46, "autowah.range": 62, "autowah.attack": 18, "autowah.decay": 420, "gate.on": 1, "gate.threshold": -64, "fuzz.on": 1, "fuzz.gain": 66, "fuzz.level": 50, "fuzz.tone": 58, "fuzz.mix": 84, "amp300.gain": 4.5, "amp300.bass": 4, "amp300.mid": 7.5, "amp300.treble": 6, "amp300.master": 5, "cab.type": 0, "cab.tweeter": 0, "micA.source": 0, "micA.position": 28, "micA.distance": 22, "reverb.on": 1, "reverb.size": 48, "reverb.tone": 45, "reverb.mix": 16, "eq9.hpf": 55, "eq9.lpf": 7500, "out.gain": 9.0}}
```

Ace of Spades: amp 300, everything in the mids, amp at full power

```json
{"format": 1, "name": "Ace of Spades", "tags": ["metal", "motorhead", "overdrive", "pick"], "params": {"amp.select": 0, "gate.on": 1, "gate.threshold": -64, "overdrive.on": 1, "overdrive.drive": 52, "overdrive.tone": 62, "overdrive.level": 68, "amp300.gain": 8, "amp300.bass": 0.5, "amp300.mid": 10, "amp300.treble": 4, "amp300.master": 8, "cab.type": 1, "cab.tweeter": 0, "micA.source": 0, "micA.position": 22, "micA.distance": 20, "eq9.hpf": 85, "eq9.band2": -4, "eq9.band3": -4, "eq9.band5": 2, "eq9.band6": 5, "eq9.band7": 4, "eq9.band8": 2, "eq9.lpf": 8500, "out.gain": 3.0}}
```

Freak on a Leash: amp Drive, scooped slap with a click, clean path only

```json
{"format": 1, "name": "Freak on a Leash", "tags": ["metal", "korn", "slap", "fingers"], "params": {"amp.select": 1, "compressor.on": 1, "compressor.comp": 55, "compressor.blend": 100, "drive.character": 1, "drive.distortion": 0, "drive.blend": 0, "drive.master": 5, "drive.bass": 5, "drive.loMids": -9, "drive.loMidsFreq": 1, "drive.hiMids": 4, "drive.hiMidsFreq": 2, "drive.treble": 7, "cab.type": 1, "cab.tweeter": 100, "micA.source": 4, "micA.position": 20, "micA.distance": 20, "eq9.hpf": 30, "eq9.band1": 2, "eq9.band2": 3, "eq9.band3": -3, "eq9.band4": -8, "eq9.band5": -9, "eq9.band6": -5, "eq9.band7": 0, "eq9.band8": 4, "eq9.band9": 6, "out.gain": 8.7}}
```

## 5. All controls

Written as `id` min..max (default). The full id is `<device>.<control>`, for example `compressor.comp`, and `drive.bass` or
`drive.distBass` for the rows that continue a device. The sound runs through
Input, Gate, Transpose, the pedals before the amp, amp, cabinet, equaliser, Doubler, the pedals after the cabinet, Output.

**Input and output**

| Device | Controls |
| --- | --- |
| `in` | `gain` -24..24 (0) dB; `stereo` 0..1 (0) mono or stereo input, not in presets |
| `gate` | `on` 0..1 (0); `threshold` -80..-20 (-60) dB |
| `transpose` | `semitones` -12..12 (0), whole steps; 0 adds no latency |
| `doubler` | `on` 0..1 (0); `spread` 0..100 (50) %. Two copies 7 cents apart, left and right; mono input only |
| `out` | `gain` -24..24 (0) dB |
| `amp` | `select` 0..2 (0): 0 Nyzyna 300, 1 Nyzyna Drive, 2 Nyzyna Split. For Nyzyna Capture see `capture` |

**Pedals before the amp**, in this order

| Device | Controls |
| --- | --- |
| `compressor` | `on` 0..1 (0); `comp` 0..100 (40) more compression and make-up gain; `level` -12..12 (0) dB; `blend` 0..100 (100) % compressed |
| `autowah` | `on` 0..1 (0); `sensitivity` 0..100 (50) how far a note opens it; `range` 0..100 (60); `attack` 1..100 (10) ms; `decay` 30..1000 (200) ms |
| `digitalwah` | `on` 0..1 (0); `step1` 0..100 (45); `step2` 0..100 (70); `step3` 0..100 (35); `step4` 0..100 (85); `step5` 0..100 (50); `step6` 0..100 (65); `step7` 0..100 (100); `step8` 0..100 (25) filter heights played in tempo; `interval` 0..2 (1): 1/4, 1/8, 1/16 |
| `octaver` | `on` 0..1 (0); `octave1` 0..100 (70) one octave down; `octave2` 0..100 (0) two octaves down; `dry` 0..100 (100). Single notes only |
| `overdrive` | `on` 0..1 (0); `drive` 0..100 (45); `tone` 0..100 (50); `level` 0..100 (50). Keeps the clean lows |
| `fuzz` | `on` 0..1 (0); `gain` 0..100 (60); `level` 0..100 (50); `tone` 0..100 (50); `mix` 0..100 (100) % |

**Amps.** Only the controls of the selected amp are heard. `power` 0 lets the signal pass the amp unchanged.

| Device | Controls |
| --- | --- |
| `amp300` | All-tube head. `power` 0..1 (1); `gain` 0..10 (4); `bass` 0..10 (5); `mid` 0..10 (5); `treble` 0..10 (5); `master` 0..10 (5), power stage distortion when high |
| `drive` | Overdriven path next to a clean one. `power` 0..1 (1); `character` 0..1 (1): Vintage, Modern; `drive` 0..10 (4); `level` 0..10 (5) of the overdriven path; `blend` 0..100 (50) %, 0 clean, 100 overdriven; `master` 0..10 (5); `attack` 0..2 (1) treble before the overdrive: Cut, Flat, Boost; `grunt` 0..2 (1) bass before the overdrive: Cut, Flat, Boost; `distortion` 0..1 (1), 0 = clean path only |
| `drive`, equaliser | `bass` -12..12 (0); `loMids` -12..12 (0); `hiMids` -12..12 (0); `treble` -12..12 (0) dB; `loMidsFreq` 0..2 (1): 200, 400, 800 Hz; `hiMidsFreq` 0..2 (1): 1, 2, 4 kHz; `eqLink` 0..1 (1): 1 = for both paths, 0 = these for the clean path and the next row for the overdriven one |
| `drive`, second equaliser | `distBass` -12..12 (0); `distLoMids` -12..12 (0); `distHiMids` -12..12 (0); `distTreble` -12..12 (0) dB; `distLoMidsFreq` 0..2 (1); `distHiMidsFreq` 0..2 (1) |
| `split` | Three bands. `power` 0..1 (1). Low: `lowOn` 0..1 (1); `compression` 0..100 (50); `lowPass` 70..400 (200) Hz; `lowLevel` -24..12 (0) dB. Mid around 400 Hz: `midOn` 0..1 (1); `midDrive` 0..100 (50); `midLevel` -24..12 (-6) dB. High: `highOn` 0..1 (1); `highDrive` 0..100 (50); `highPass` 100..2000 (800) Hz; `highLevel` -24..12 (-6) dB |
| `capture` | Plays a `.nam` file, the model of a real amp. `on` 0..1 (0): 1 = this amp instead of the one in `amp.select`; `power` 0..1 (1); `input` -24..24 (0) dB, more = more distortion; `output` -24..24 (0) dB; `normalize` 0..1 (1) makes all models about equally loud. Without a file the signal passes |

**Cabinet and microphones.** The low band of Split goes around the cabinet.

| Device | Controls |
| --- | --- |
| `cab` | `on` 0..1 (1); `type` 0..1 (0): 2x10, 8x10. Split has a cabinet of its own and ignores the rest: `tweeter` 0..100 (35); `reflex` 0..1 (0) bass reflex, 8x10 only |
| `micA` | `on` 0..1 (1); `source` 0..9 (0) see below, 9 = own IR; `position` 0..100 (35), 0 centre of the cone, bright, 100 edge, warm; `distance` 0..100 (33): 0 = 1.5 cm, 33 = 5 cm, 50 = 9.5 cm, 100 = 60 cm; `level` -24..12 (0) dB; `pan` -100..100 (0); `phase` 0..1 (0) inverted |
| `micB` | the same: `on` 0..1 (0); `source` 0..9 (1); `position` 0..100 (60); `distance` 0..100 (33); `level` -24..12 (0) dB; `pan` -100..100 (0); `phase` 0..1 (0) |

| `source` | 0 | 1 | 2 | 3 | 4 | 5 | 6 | 7 | 8 |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| 2x10 | Stage Dynamic | Round Kick | Scooped Kick | Broadcast Dynamic | Studio Dynamic | Figure-8 Ribbon | Large FET Condenser | | |
| 8x10 | Stage Dynamic | Round Kick | Scooped Kick | Broadcast Dynamic | Studio Dynamic | Figure-8 Ribbon | Large FET Condenser | Hyper Dynamic | Small Condenser |
| Split | Stage Dynamic | Scooped Kick | Studio Dynamic | Hyper Dynamic | Hyper Ribbon | Small Condenser | | | |

**Equaliser**, the same for all amps

| Device | Controls |
| --- | --- |
| `eq` | `on` 0..1 (1) |
| `eq9` | dB: `band1` -12..12 (0) 32 Hz; `band2` -12..12 (0) 65 Hz; `band3` -12..12 (0) 125 Hz; `band4` -12..12 (0) 250 Hz; `band5` -12..12 (0) 500 Hz; `band6` -12..12 (0) 1 kHz; `band7` -12..12 (0) 2 kHz; `band8` -12..12 (0) 3.5 kHz; `band9` -12..12 (0) 5 kHz; `hpf` 20..500 (20) Hz, 20 = off; `lpf` 1000..20000 (20000) Hz, 20000 = off; both 12 dB per octave |

**Pedals after the cabinet**, in this order

| Device | Controls |
| --- | --- |
| `chorus` | `on` 0..1 (0); `rate` 0.05..8 (0.8) Hz; `depth` 0..100 (45); `mix` 0..100 (40) %; `stereo` 0..1 (1). Leaves everything below 180 Hz alone |
| `delay` | `on` 0..1 (0); `mix` 0..100 (25) %; `time` 7..6000 (380) ms, used while `sync` is 0; `sync` 0..1 (0); `division` 0..12 (7), used while `sync` is 1: 1/16T, 1/16, 1/16D, 1/8T, 1/8, 1/8D, 1/4T, 1/4, 1/4D, 1/2T, 1/2, 1/2D, 1/1 (T triplet, D dotted); `feedback` 0..100 (30); `tone` 0..100 (50); `pingPong` 0..1 (0); `tapeSat` 0..100 (20); `tapeMod` 0..100 (15) |
| `reverb` | `on` 0..1 (0); `size` 0..100 (45); `tone` 0..100 (50); `mix` 0..100 (20) % |

`bypass` 0..1 (0) belongs to the host and is not in presets.
