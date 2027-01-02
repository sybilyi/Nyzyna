# Nyzyna

Bass guitar processor for Windows 10/11, 64 bit: a standalone program and a VST3 plug-in with the same sound and look.
Own sound code in C++20, JUCE as the shell. The interface, code, comments and commits are in English.

## 1. Presets and all controls

@assets/release/CLAUDE.md

That file ([assets/release/CLAUDE.md](assets/release/CLAUDE.md)) explains the format of a preset, the folder, the check of a file, the factory
sounds and all 131 controls. It is part of the download, and the program puts it into the presets folder, so it has to make sense
without this repository. The source of the controls is `src/params/ParamTable.h`; the test `instruction_for_claude_is_right`
compares the two.

- `Session::presetFolder()` is `%APPDATA%\Nyzyna\Presets` or the folder the player chose (`presetFolder` in `settings.xml`). The first
  window makes it and writes `CLAUDE.md`; a newer version replaces that file only when nobody has edited it.

## 2. A new factory preset

1. Put it into `assets/presets` with the next number, for example `09_my_sound.nyzyna`, and into section 4 of `assets/release/CLAUDE.md`.
2. Raise `kFactory` in `tests/app/test_session.cpp` by one.
3. `bash scripts/build.sh`, then `bash scripts/tests.sh app factory_presets`. The log
   `build/log/factory_presets_are_equally_loud_and_safe.txt` shows the loudness with the test bass: about -23 dB RMS. It has to be
   within 2 dB of `Warm Clean`; add the difference to `out.gain` and build again.

## 3. Everything the program does

Signal path: input or test bass > Input > Gate > Transpose > Compressor > Auto Wah > Digital Wah > Octaver > Overdrive > Fuzz >
amp > cabinet > equaliser > Doubler > Chorus > Delay > Reverb > Output > metronome click. The order is fixed; every switch fades, nothing clicks.

- **Screens:** pedals before the amp, amp, cabinet, equaliser, pedals after. Level meters at input and output. Any window size from 30 % to the whole screen: drag the bottom right corner, or take one of five from the list.
- **Amps and cabinets:** four amps, one active. The fourth, Nyzyna Capture, plays the player's `.nam` files (NAM models of real amps: WaveNet, its
  nested sizes, LSTM): load, drop into the window, next file of the folder. Microphones are dragged over the speakers; two slots, each with an own IR (WAV) if wanted.
  Split shows a live spectrum with handles for its bands. The line of the equaliser meets every fader and grows dark where HPF and LPF cut.
- **TONE3000**, second tab of the presets window: own search in the catalogue of NAM models; the player's key and one sign-in (OAuth, PKCE). Presets
  and projects keep a reference (`tone3000`), never the file. A public release with it needs the permission of TONE3000.
- **Pedals** have fixed places and are switched with the foot switch, any number at a time. The delay has Tap Tempo.
- **Presets:** eight factory sounds, own ones; save, save as, delete, import, export, previous and next, search, tags, favourites.
  The list follows the folder while it is open. `⋮`: open the presets folder, choose another one.
- **Knobs:** drag, Shift for fine steps, mouse wheel, arrow keys, double click for the default; right click: enter a value, lock, MIDI Learn.
- **Toggles:** every click goes to the next position, a click on a text beside the lever to that one; the lever can be pulled.
- **History:** undo, redo, a list of steps to jump to. Ctrl+Z, Ctrl+Y, Ctrl+S.
- **Tuner:** 26 tunings for 4, 5 and 6 strings down to F♯0, or Chromatic; cents or hertz; reference 420 to 460 Hz; Mute; Live tuner in the bottom bar.
- **Metronome** (program only): 40 to 240 BPM, Tap, volume, 21 time signatures from 2/4 to 13/4 and 3/8 to 12/8 with groupings, five sounds.
  In the plug-in the tempo comes from the host.
- **MIDI:** controllers, notes and program changes switch pedals and turn knobs; also next and previous preset, tap tempo, tuner mute.
  A program change without an assignment opens the preset with that number in the list: factory ones first, then own ones by name.
- **Test Bass** plays a built-in bass line instead of the input.
- **Settings** (program only): driver (ASIO and Windows audio), output, pair of output channels, input, input channel, sample rate, buffer, latency,
  updates: asks GitHub once at the start of the program and on `Check for updates`; `Update` downloads, checks size and SHA-256, replaces the running program, offers a restart.
- **Files:** `%APPDATA%\Nyzyna` holds `Presets` (or the folder of your choice), `IR`, `NAM`, `settings.xml` and `state.json`. The environment variable `NYZYNA_HOME` names
  another folder instead, useful for tests. `TONE3000` in it has the encrypted sign-in and photos.
  The program goes online only for updates and TONE3000, the plug-in only for TONE3000.

## 4. Code, build, tests

```
src/params/ParamTable.h   the only list of parameters; sound, plug-in, interface, presets and tests read it
src/dsp/                  one device per file pair; core/ has filters, smoothing, oversampling, FFT; no JUCE
src/engine/Chain          the signal path; no JUCE
src/app/                  Session: presets, undo, locks, IR files, MIDI, tempo, saving. Processor: the plug-in. AudioHost: sound card. Updater. Tone3000: account, search, download
src/ui/                   the interface, 1200 x 800 units scaled as a whole; talks to Session only
assets/                   presets, fonts, pictures, test bass, layout.json; blender/ renders the pictures; release/ texts for the download
```

Needs Visual Studio 2022 build tools, CMake, Ninja, Python, Git Bash, and in `third_party/`: `JUCE` 9.0.7, `nam` (NeuralAmpModelerCore 0.6.2),
`eigen` 5.0.1, `audiodsptools` (only for the tests). The build script patches the first two.

```
bash scripts/build.sh             everything, into build/rel
bash scripts/tests.sh engine      the sound chain
bash scripts/tests.sh app         program and interface, pictures of every screen in build/shots; NYZ_ONLINE=1: the update from GitHub too
bash scripts/t.sh <name>          one device, tests/dsp/test_<name>.cpp
python tests/host/reaper.py       the plug-in inside REAPER
python scripts/release.py         release/Nyzyna-<version> and the ZIP files; commit first
```

- Parameter ids are written into presets and projects: never rename or reuse one, only append. A new control needs a row in
  `ParamTable.h`, its use in `Chain::apply`, its place in the interface and a line in `assets/release/CLAUDE.md`.
- `capture.on` stands beside `amp.select` and not in it, so that automation recorded with three amps keeps its meaning: use `Session::amp()`, `setAmp()`.
- The audio thread must not allocate, lock or touch files. The tests check it.
- Names, pictures and sounds are our own. Licences of JUCE, the fonts and other parts stay in the download (`THIRD-PARTY.txt`).
- `docs/`, `.claude/`, `build/`, `release/` and `third_party/` stay on the disk and are not committed.
