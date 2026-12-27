# Shed — a tiny Reaper-ish DAW (JUCE 8)

Audio + MIDI tracks, VST3/LV2/AU hosting, a piano roll, recording, and WAV/MP3 mix + stem export.
~2,500 lines of C++. No undo, no automation, no mercy.

**Also in here: [Shed Live](Live/README.md)**, a backing-track player for gigs (stems, click, MIDI, setlists,
drummer foot control). It builds from the same CMake project as the `ShedLive` target.

## Build

Needs CMake ≥ 3.22, a C++17 compiler, and JUCE 8 dropped into this folder:

```sh
git clone --depth 1 --branch 8.0.4 https://github.com/juce-framework/JUCE.git
```

### Linux (Debian/Ubuntu)
```sh
sudo apt install build-essential cmake ninja-build git lame \
  libasound2-dev libjack-jackd2-dev libfreetype-dev libfontconfig1-dev \
  libx11-dev libxcomposite-dev libxcursor-dev libxext-dev libxinerama-dev \
  libxrandr-dev libxrender-dev libgl1-mesa-dev
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release          # add -DSHED_JACK=ON for JACK/PipeWire-JACK
cmake --build build
./build/Shed_artefacts/Release/Shed
```
(Release uses LTO — the link takes a few minutes. Use `-DCMAKE_BUILD_TYPE=RelWithDebInfo` or Debug if you're iterating.)

### macOS
`brew install cmake lame`, then the same cmake lines (use `-G Xcode` if you like). App ends up in `build/Shed_artefacts/Release/Shed.app`.

### Windows
VS 2022 + CMake: `cmake -B build` then open `build/Shed.sln` or `cmake --build build --config Release`.
For MP3, drop `lame.exe` next to `Shed.exe` (or point to it under Options).

## Using it

1. **Options → Audio/MIDI settings** – pick your interface. All MIDI inputs are enabled by default.
2. **Options → Plugin Manager** – `Options... → Scan for new or updated VST3 plug-ins` (and LV2/AU). The list is saved.
3. **Track menu** (Ctrl+T / Ctrl+M) adds audio or MIDI tracks.
4. Track header: **M**ute **S**olo **R**ecord-arm **I**nput-monitor (through the track FX), volume, pan, FX chain, input select.
   On a MIDI track the first plugin is the instrument; anything after it is FX.
5. **Recording**: arm tracks, hit **R** (or Rec). Audio goes to `~/Music/Shed/Recordings` as 24-bit WAV and is shifted by
   the device's reported latency. MIDI tracks record notes, controllers (sustain pedal included), pitch bend, channel
   pressure and program changes from every enabled MIDI input. A take that starts inside an existing clip is merged into
   it (overdub); turn that off under **Options → MIDI recording: overdub** to get a new clip per take.
6. **MIDI editing**: double-click an empty MIDI lane to make a 4-bar clip, double-click a clip to open the piano roll.
   - Click empty space to add a note (drag to set its length). Ctrl+drag or right-drag draws a selection box
     (add Shift to extend it); Ctrl+click (Cmd+click on a Mac) adds/removes single notes; Ctrl+A selects all, Esc selects none.
   - Dragging any selected note moves the whole selection; dragging a right edge resizes it; Alt+drag changes velocity.
     Shift while dragging ignores the grid.
   - Up/Down transpose (Shift = octave), Left/Right nudge by the grid (Shift = a bar), Del deletes.
   - Ctrl+C / X / V copy, cut and paste (paste goes to the playhead when it's inside the clip, otherwise right after
     the selection); Ctrl+D duplicates the selection right after itself. Pasting past the end extends the clip.
   - **Q** or the Quantize button quantizes the selection (or everything) with strength / swing / note-end settings from
     the **Edit** menu (also on right-click in empty space), which also has Transpose, Velocity (scale / add / randomize),
     Humanize, Legato, selection tools and *Export clip as MIDI file*.
   - The lane at the bottom edits Velocity, Program change, any CC, Pitch bend or Channel pressure.
   - Clicking notes/keys previews through the instrument. Space plays/stops from the piano roll too.
   - **View** menu: ghost notes (the track's other clips, faintly), scale highlighting (pick a scale and key), and
     General MIDI drum names on the keyboard (Superior Drummer / EZdrummer basics follow it).
   - Starting playback in the middle of a note retriggers it, and the latest program / CC / bend value before that
     point is sent first (so a mid-song start still gets the right Kemper patch).
7. **Undo / redo**: Ctrl+Z / Ctrl+Shift+Z (or Ctrl+Y), from the main window or a piano roll, covers every clip and note
   edit (moves, trims, splits, deletes, imports, recordings, piano roll edits). Deleting a track or loading a project
   starts a fresh history.
8. **MIDI files**: drop `.mid` files on the lanes (the first part lands on the MIDI track you drop it on, the rest get
   new tracks; an empty project takes the file's tempo) or use **File → Import MIDI file**. Export a clip from its
   right-click menu or the piano roll's Edit menu, or a whole track from the track header's right-click menu.
9. **Mixer** (X, or the Mixer button): a strip per track with volume, pan, mute/solo, plugins, sends and an output
   (master or a bus), plus bus strips and a master strip.
   - **Buses**: **+ Bus** (or Track → Add bus). Point a channel's output at a bus (drum bus), or add a **send** to one
     (shared reverb); right-click a send for pre-fader or remove. Buses have their own plugins, volume and mute and play
     into the master.
   - **Master FX**: plugins on the master strip process the whole mix (a limiter or glue compressor before export).
   - **Multi-out instruments** (Superior Drummer, Kontakt...): right-click the MIDI track header (or use the strip's FX
     menu) → *Multiple outputs*. Shed turns on every output the plugin offers and gives each one its own channel, named
     by the plugin and folded under the track in the mixer (click "8 outs" to open/close the folder). Route kit pieces
     to separate outputs inside the instrument first (in SD3: the mixer's output routing / a multi-channel preset).
     Each output channel gets its own plugins, sends and output.
   - The arrange view stays clean: still one MIDI track per instrument.
10. **Arranging**: drag clips (also between tracks of the same type), drag the right edge to trim, S splits at the playhead,
   Del deletes, drop audio files onto lanes to import. Ctrl+wheel zooms, Shift+wheel scrolls. Shift while dragging = no snap.
   **N** (or Insert) puts a MIDI clip exactly the length of the time selection on the selected MIDI track
   (4 bars at the playhead with no selection).
11. **File → Export** (Ctrl+E): master mix as WAV and/or MP3, and stems. The stem list has every track, every
   output of a multi-out instrument and every bus, each with a **mono / stereo** choice. Shed pre-picks mono for mono
   outputs and for names like kick, snare, bass or vocal (*Auto*), or set them all at once. A stem is that channel's
   own output after its plugins, volume and pan (no sends, no master FX); a bus stem is everything that reaches the bus.
   Rendering is offline (faster than realtime, plugins put in non-realtime mode) from 0 to the last clip + 2 s tail.
   MP3 uses the `lame` binary; 320 kbps CBR by default.

Projects save as `.shed` (XML) with plugin state embedded. Audio is referenced by absolute path, not copied.

## Code map

| File | What |
|---|---|
| `Engine.*` | Data model, audio callback, mixer, plugin hosting, recording, offline render, save/load |
| `ArrangeView.*` | Track headers, ruler, clip lanes, drag/drop |
| `PianoRoll.*` | MIDI editor window: note grid, selection tools, controller lane |
| `MidiIO.*` | Standard MIDI file import / export |
| `Mixer.*` | Mixer window: track / sub-output / bus / master strips |
| `ExportDialog.*` | Export window: mix + per-channel stems, mono/stereo |
| `PluginScanner.*` | Out-of-process plugin scanning (worker mode of the Shed executable) |
| `MainComponent.*` | Transport bar, menus, dialogs, export job, editor windows |

Threading model is deliberately dumb: one `CriticalSection`. The audio thread *try*-locks it and outputs silence for that
block if the GUI is mid-edit, so it never blocks.

## Known limits (aka the to-do list)
- No VST2 (Steinberg pulled the SDK) — VST3, LV2 (Linux), AU (macOS) only.
- No automation, sidechain routing or plugin delay compensation. Buses play into the master only (no bus-to-bus).
  Undo covers clips and notes, not mixer, plugin or song/marker changes.
- Every MIDI track plays on channel 1, so a multi-timbral Kontakt (different instruments on different channels)
  only plays the channel 1 instrument.
- The main timeline plays at one tempo; tempo changes live in songs (Songs menu) for Shed Live export.
- Plugins are scanned in a separate worker process (a copy of Shed), so a plugin that crashes during the scan only
  takes the worker down; it's marked as failed and the scan carries on. Loading a plugin into a project still happens
  inside Shed.
- Audio clips are loaded fully into RAM.

## Prebuilt binaries (GitHub Actions)

`.github/workflows/build.yml` builds macOS (universal arm64+x86_64), Windows x64 and Linux on every push to `main`;
grab them from the run's **Artifacts**. Push a tag like `v0.1.0` and it also attaches them to a GitHub Release.

- **macOS**: the app is ad-hoc signed, not notarized. First launch: right-click → Open, or
  `xattr -dr com.apple.quarantine Shed.app`. For MP3 export: `brew install lame`.
- **Windows**: static runtime, no installer — just run `Shed.exe`. SmartScreen will complain ("More info → Run anyway").
  For MP3 export put `lame.exe` next to it.

## License

Shed and Shed Live are licensed under the **GNU GPL v3** (see `LICENSE`). Windows builds can include
ASIO support via Steinberg's ASIO SDK, which is used under its GPLv3 license option; the SDK is
downloaded at build time and is not part of this repository.
