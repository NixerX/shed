# Shed Live v0.3

**New here? Read the user manual: [docs/ShedLiveManual.md](../docs/ShedLiveManual.md)** (also under Help in the app).

A backing-track player for live shows, a modern take on the Cymatic LP-16. It lives in
the Shed repo and builds alongside it. No timeline editing, no plugins: it plays stems to
whatever outputs you pick, runs the click, sends MIDI to your gear, and takes orders from
the drummer's foot controller.

It works with any audio device the OS can see (Core Audio, ASIO/WASAPI, ALSA/JACK). The
first target is a PreSonus StudioLive 24R over USB, where each output shows up as a USB
channel on the mixer.

## How a show works

```
My Show/
  Friday.json                 <- a set: an ordered list of songs and interludes
  Songs/                      <- the song library (Settings > Defaults)
    Crawl/
      Crawl.json              <- the song file, named after the song
      01_Drums.wav            <- stems: mono or stereo, any rate
      02_Keys.wav
      Crawl.mid               <- optional: program changes for the Kemper, lights, etc.
  interludes/
    Rain.wav                  <- loops between songs, fades out when the next song starts
```

Everything is done in the app. Nothing needs editing by hand:

1. **New Set**: save it in your show folder.
2. **Import Song** (or drag a folder of stems, or a full mix, onto the set list). The song editor
   opens, listens to the audio and fills in the **tempo** and **where bar 1 is**. If it heard half
   or double the tempo, hit **x2** / **/2**, then **Find bar 1**. Check the outputs, then **Save**.
   The stems are copied into `Songs/<Name>/`, so the library folder is self-contained.
3. **Arrange**: drag rows to reorder, double-click to rename, right-click for Edit / Rename / Remove,
   and use the *Ends* box for how each song ends in this set. The set saves itself as you go.
4. On the main screen, **double-click the song name, BPM or time signature** to change them.

Files from v0.1 (`song.json`, quarter-note BPM) still open. Saving one from the editor rewrites
it as `<Name>.json`.

## The song editor

- **Tempo and time signature**: one row per change (`from bar 33: 140, 4/4`). BPM is counted the way
  you feel it. 6/8 defaults to a dotted-quarter beat, so 6/8 "in two" at 60 is typed as 60, no
  multiplying by 1.5. Change *Count the beat as* if you feel it differently.
- **Where bar 1 is**: seconds into the audio. Positive skips a lead-in (full mixes), negative delays
  the stems. **Detect tempo** / **Find bar 1** do it for you (they listen to drum-named stems if there
  are any, otherwise everything). Then fine-tune with **-bar -beat -10ms -1ms +1ms +10ms +beat +bar**.
- **Stems**: name, output (`3`, or `3-4` for stereo), level, mute, **+ Add stems**.
- **Markers**: bar, name, and **Vamp** (loops that section until Continue).
- **Click**: generated / audio file / off, output (blank = the default in Settings), level,
  pattern (auto = every denominator note, or 1-4 per beat), accent beat 1, quieter subdivisions,
  and the pitches. Cue output works the same way.
- **MIDI**: the song's MIDI file, plus per-channel routing overrides for this song.

## MIDI out

Settings > **MIDI out**: a main output, plus a default device per MIDI channel (Kemper on 1,
switcher on 2, lights on 10...). A song can override any channel in its editor. Anything at the
very top of a song's MIDI file goes out the moment Play is hit, before the count-in.

## Song file reference

```json
{
  "format": "shedlive-song", "version": 2,
  "name": "Crawl",
  "tempo": [ { "bar": 1, "bpm": 120, "num": 4, "den": 4, "pulse": "quarter" },
             { "bar": 33, "bpm": 60, "num": 6, "den": 8, "pulse": "dotted-quarter" } ],
  "countInBars": 1,
  "startOffsetSec": 1.37,
  "markers": [ { "bar": 41, "name": "Outro", "vamp": true } ],
  "stems": [ { "name": "Drums", "file": "01_Drums.wav", "out": [1] } ],
  "click": { "mode": "generate", "out": [], "gainDb": -6, "subdiv": 0,
             "accentOne": true, "accentPulse": true, "accentHz": 1600, "beatHz": 1100 },
  "cues": { "out": [], "leadBars": 1 },
  "midi": "Crawl.mid",
  "midiRoutes": { "1": "Kemper", "10": "Lights interface" },
  "end": { "mode": "stop", "gapSeconds": 5 }
}
```

End modes: `stop` (next song waits for Play), `segue` (next song starts on the very next sample),
`gap` (starts itself after `gapSeconds`), `vamp` (last section loops until Continue). Sets can
override them per entry, and interludes loop until Play.

## Controls

- **Playback controller** (Settings): Learn, then press the button. CC (value >= 64), program change
  and note-on all work. Actions: Play, Stop, Play/Stop, Next, Previous, Continue.
- **Keys**: Space = play/stop, Enter = play, Esc = stop, arrows = prev/next, C = continue, F11 = full screen.
- Next/Prev and editing are locked while a song plays. Stop always works.
- `ShedLive --fullscreen /path/to/set.json` boots straight into a show.

## Audio devices

Windows builds include **ASIO** (Settings > Audio > ASIO, then the interface's driver). Mac uses
Core Audio and Linux uses ALSA (pick the `hw:` device).

## Test bench

`ShedLiveRender` runs the engine with no audio device:

```sh
ShedLiveRender demo demo-show
ShedLiveRender render "demo-show/Demo Set.json" out.wav --seconds 60 --continue-at 30
ShedLiveRender analyse some-song/*.wav            # tempo + bar 1 guess
```

It writes every output to one multichannel WAV and logs transport changes and MIDI.
CI runs it on every build.

## Not in yet

- Export from Shed (song folder and song file written from the arrangement)
- Spoken/generated cues (cues are audio files for now)
- Small-screen layout for the Pi + 5" display, and a Pi/ARM build
- DMX/lighting beyond MIDI
