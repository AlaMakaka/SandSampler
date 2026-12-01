SAND SAMPLER 1.0.0 — QUICK GUIDE (EN)
=====================================

A VST3 sampler for Windows x64. One sample per track, four boundary markers,
loop with ping-pong, an envelope with an adjustable tail and a library browser.

1. LOADING IT IN A DAW
----------------------
The plugin is installed into the shared VST3 folder:
    C:\Program Files\Common Files\VST3\SandSampler.vst3

Most DAWs (REAPER, Cubase, Studio One, FL Studio, Bitwig) scan this folder
automatically. If the plugin does not appear, run the plugin scan/rescan in the
DAW or add this folder to its VST3 paths manually.

If you chose another folder during setup, point the DAW at that folder instead.

The plugin is an instrument: a MIDI note sets the pitch and the sample is
stretched around its root note (C4).

2. LOADING A SAMPLE
-------------------
* Double-click a file in the browser on the right — load it.
* Single click — preview it.
* "+ ПАПКА" / "+ FOLDER" — add your own folder to the library.
* "ЗАГРУЗИТЬ" / "LOAD" — pick a file in the system dialog.
* "В ПРОВОДНИК" / "REVEAL" (or right-click / middle-click a row) — show the
  file in Windows Explorer.
* Dropping a file onto the plugin window also works.

WAV, FLAC and MP3 are supported.

3. BOUNDARIES AND LOOP
----------------------
Four markers on the waveform: START, END, LOOP FROM, LOOP TO. The same values
are available as knobs in the SAMPLE block.

LOOP turns on repeating the body of the sample.
PING-PONG plays the loop backwards on every other pass.
ONE-SHOT ignores note-off and plays the sample to the end.

4. SOUND LENGTH (THE MAIN PART)
-------------------------------
The duration is controlled by three independent parameters:

  LOOP    — the body of the hit repeats while the envelope runs;
  TAIL    — how many seconds the sound fades after note-off;
  LENGTH  — a hard limit in seconds (0 — no limit).

For a long 808: set the loop over the body first, then the tail, then the hard
limit. SEAM smooths the loop boundary and removes the click.

5. ENVELOPE
-----------
DELAY, ATTACK, HOLD, DECAY, LEVEL — a classic ADSR envelope.
TAIL — fade time after note-off.
SEAM — loop transition smoothing, in milliseconds.

6. VOICES AND FILTER
--------------------
FILTER (0 — off), CUTOFF, RESONANCE — a low-pass filter.
VOICES — polyphony.
VELOCITY SENSITIVITY — how strongly note velocity affects the level.
GLIDE — pitch glide between notes.
VOLUME, PAN — level and stereo position.

7. LIBRARY HOTKEYS
------------------
   Up / Down      pick a sample in the list
   Left / Right   move between folders
   Enter          load the selected sample
   middle-click   show the sample folder in Explorer

8. RU / EN
----------
The "RU" button in the top-right corner switches the UI language. The choice is
remembered in %APPDATA%\SandSampler\ui.txt.

9. UNINSTALLING
---------------
Start menu → SandSampler → "Uninstall SandSampler", or
Settings → Apps → SandSampler.
Close your DAW first: a locked plugin file cannot be removed.

10. TROUBLESHOOTING
-------------------
* Plugin missing in the DAW — check the scan folder and run a rescan.
* No sound — is a sample loaded ("сэмпл не загружен" / "sample not loaded" is
  shown in the top-left corner while empty)?
* Click at the loop point — increase SEAM.
* Sound cuts off — increase TAIL or LENGTH.

Project and sources: https://github.com/AlaMakaka/SandSampler
Author: Prod.BiraBeat
