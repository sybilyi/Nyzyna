NYZYNA 1.4.6
Bass guitar processor for Windows 10 and 11, 64 bit
====================================================

WHAT IS IN THIS FOLDER
  Nyzyna.exe            the program, starts from any folder, needs no installation
  Nyzyna.vst3           the same as a VST3 plug-in for REAPER, Cubase, Ableton Live, ...
  Install VST3.cmd      copies the plug-in to your own VST3 folder (no administrator needed)
  CLAUDE.md             tells Claude how to make presets, see below
  LICENSE.txt           GNU AGPLv3
  THIRD-PARTY.txt       licences of the parts made by others

FIRST START
  1. Start Nyzyna.exe. Windows may say that the publisher is unknown, because the
     program is not signed: choose "More info", then "Run anyway".
  2. Press "Test Bass" at the bottom: a built-in bass line plays through the amp,
     you need no instrument for it.
  3. To play live, open "Settings", choose the ASIO driver of your audio interface as
     Driver, then Output, Input and Input channel. A buffer of 64 or 128 feels direct.
     "Output channels" sends the sound to another pair of outputs, such as 3/4.

PLUG-IN
  Run "Install VST3.cmd", or copy the folder Nyzyna.vst3 to
  C:\Program Files\Common Files\VST3. Then let your DAW scan for new plug-ins.

EVERYDAY USE
  Turn a knob           drag up or down; Shift = fine; mouse wheel; Tab and arrow keys
  Back to the default   double-click
  Toggles               click for the next position, click a text beside one for that position
  Exact value, lock,    right-click a knob
  MIDI Learn
  Undo / redo / save    Ctrl+Z / Ctrl+Y / Ctrl+S
  Tuner                 choose your tuning at the top of the tuner: 26 tunings for 4, 5 and 6
                        strings, or Chromatic for any note
  Amps                  one of the four works at a time, the bright one at the bottom, with
                        the cabinet under it; a preset remembers both. Pedals work together, in any number
  Nyzyna Capture        the fourth amp plays a .nam file, the model of a real amp. Press "Load"
                        or drop the file into the window; the arrows take the next file of the
                        same folder. No models are included, people share theirs on TONE3000.
                        When the model was made with a cabinet, switch ours off (Cabinet section).
                        A preset carries the file inside
  TONE3000              click the preset name at the top, then "TONE3000": search the amps that
                        musicians share there and play one with a click. Once: an account on
                        tone3000.com, the key from its settings (it starts with t3k_pub_), and
                        "Sign in". Presets remember which model it was, the file stays with you;
                        on another computer press "Get it from TONE3000"
  Song presets          Pneuma Intro, Floods Intro, Bell Tolls Intro, Ace of Spades, Freak on
                        a Leash: our own settings after what the players are known to use.
                        The bass, the strings and the pick do the rest
  Amp switched off      the sound goes past the amp; pedals, cabinet and EQ keep working.
                        Silence: turn Output down
  Microphones           drag them over the cabinet, or load your own IR (WAV)
  Window size           drag the corner at the bottom right to any size, or choose one
                        from the list beside it

PRESETS MADE BY CLAUDE
  CLAUDE.md explains to Claude how to make a preset. Start Nyzyna once, it makes the
  presets folder and puts CLAUDE.md there. Then
    with access to your files   open the presets folder in Claude and ask for a sound
    in the browser              attach CLAUDE.md to the chat, ask for a sound, download the
                                file and open it with the three dots > "Import preset"

NEW VERSIONS
  When the program starts, it asks GitHub once for the newest version and tells you when
  there is one. Settings > "Update" downloads it and puts it in the place of this program;
  without this button nothing is downloaded. Your presets and settings stay. Nyzyna goes
  online only for this and for TONE3000, and sends nothing about you to GitHub. The plug-in
  never looks for updates, it is updated by hand: download
  the ZIP file and run "Install VST3.cmd" again
    https://github.com/sybilyi/Nyzyna/releases/latest

YOUR FILES
  Presets, IR files, .nam files and settings are in  %APPDATA%\Nyzyna. The sign-in of
  TONE3000 lies there too, encrypted by Windows; "Sign out" deletes it
  The three dots next to "Save As" > "Open presets folder" shows the presets. A preset file
  that you put there appears in the list at once, in the program and in the plug-in.
  "Choose presets folder" takes another folder and copies your presets there; a plug-in
  that is open notices it after the next start of the DAW
  Delete that folder and this one, and nothing is left. If you installed the plug-in,
  delete Nyzyna.vst3 too: "Install VST3.cmd" puts it into
  %LOCALAPPDATA%\Programs\Common\VST3

IF SOMETHING IS WRONG
  Window empty or flickering   Settings: turn "Hardware graphics" off
  Clicks in the sound          Settings: choose a larger buffer. "Heavy model" on Nyzyna Capture:
                               this .nam file is too much for the computer, take a smaller one
  No sound                     When the audio device fails, Settings open with the reason and
                               "No audio" stands at the bottom right. When "Tuner" at the
                               bottom left is lit, a MIDI pedal has muted the sound: press
                               the pedal again, or open the tuner and close it
