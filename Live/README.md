# Shed Live v0.1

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
  songs/
    Crawl/
      song.json               <- tempo map, markers, routing, end mode
      01_Drums.wav            <- stems: mono or stereo, any rate (24-bit 48k is ideal)
      02_Keys.wav
      Crawl.mid               <- optional: program changes for the Kemper, lights, etc.
  interludes/
    Rain.wav                  <- loops between songs, fades out when the next song starts
```

Paths inside sets are relative, so you can copy the whole folder between Mac, Windows and
(later) the Pi and it still works.

## song.json

```json
{
  "name": "Crawl",
  "tempo": [ { "bar": 1, "bpm": 120, "num": 4, "den": 4 },
             { "bar": 33, "bpm": 140, "num": 4, "den": 4 } ],
  "countInBars": 1,
  "markers": [ { "bar": 1, "name": "Intro" },
               { "bar": 9, "name": "Verse", "cue": "cues/verse.wav" },
               { "bar": 41, "name": "Outro", "vamp": true } ],
  "stems": [ { "name": "Drums", "file": "01_Drums.wav", "out": [1] },
             { "name": "Keys",  "file": "02_Keys.wav",  "out": [3, 4], "gainDb": -2 } ],
  "click": { "mode": "generate", "out": [17], "gainDb": -6 },
  "cues":  { "out": [18], "leadBars": 1 },
  "midi": "Crawl.mid",
  "end": { "mode": "stop", "gapSeconds": 5 }
}
```

- **Outputs are 1-based**, just like the channel numbers on the mixer. A stereo stem with
  one output uses that output and the next one. A mono stem with two outputs plays on both.
- **Tempo** is in quarter notes per minute. The click ticks once per denominator note,
  so 6/8 gives six eighth-note clicks and an accent on 1. The stems are never
  time-stretched: the tempo map just has to describe them as they were rendered.
- **click.mode**: `generate` (built from the tempo map), `file` (`"file": "click.wav"`,
  played like a stem), or `off`. A generated click can go to any output, so send it only to
  the in-ear mixes.
- **Cues**: an audio file on a marker starts `leadBars` before that marker. Cues follow the
  click output unless `cues.out` is set.
- **MIDI**: anything at the very top of the file (time 0) goes out the moment Play is hit,
  before the count-in, so the Kemper has time to change presets. Everything else plays
  on time, with the audio output latency taken into account.
- **Vamp**: a marker with `"vamp": true` loops its section, up to the next marker, until
  someone hits **Continue**. The current pass then finishes and the song carries on.
  Loops are gapless because those sections are kept in RAM.

## End modes

| mode    | what happens when the song ends |
|---------|---------------------------------|
| `stop`  | the next song loads and waits for Play |
| `segue` | the next song starts on the very next sample, with no count-in |
| `gap`   | the next song starts by itself after `gapSeconds` (Play starts it sooner) |
| `vamp`  | the last section (from the last marker) loops until Continue, then stops |

Each song has a default, and a set can override it per entry. The same song can segue in
one set and stop in another.

## Set file

```json
{
  "name": "Friday",
  "items": [
    { "song": "songs/Crawl" },
    { "interlude": "interludes/Rain.wav", "out": [5, 6], "gainDb": -6, "fadeSeconds": 4 },
    { "song": "songs/Gravel", "end": "segue" },
    { "song": "songs/Ash", "end": "gap", "gapSeconds": 3 }
  ]
}
```

An **interlude** starts by itself when the song before it ends, loops, and fades out once
Play is hit for the next song. (Interludes are held in RAM, so keep them under a few
minutes.)

## Controls

- **Drummer's controller**: Settings → *Drummer controller* → Learn, then press the
  button. CC (value ≥ 64), program change and note-on all work, so a Morningstar-style
  board is fine. Actions: Play, Stop, Play/Stop, Next, Previous, Continue.
- **Keys**: Space = play/stop, Enter = play, Esc = stop, arrows = prev/next,
  C = continue, F11 = full screen.
- Next/Prev and set editing are locked while a song is playing, so a stray stomp can't
  derail the show. Stop always works.
- Shed Live reopens the last set on launch. `"Shed Live" --fullscreen /path/to/set.json`
  boots straight into a show.

## Getting songs in

**Song from WAVs** turns a folder of rendered stems into a song, the way the LP-16 did:
`01_Drums.wav` / `Drums_01.wav` go to that output, the rest fill the gaps alphabetically,
stereo files take two outputs, and the click goes on the next free output. Then edit
`song.json` to set the real tempo map, markers and end mode. (Exporting straight from
Shed is on the list.)

## Test bench

`ShedLiveRender` runs the engine with no audio device:

```sh
ShedLiveRender demo demo-show
ShedLiveRender render "demo-show/Demo Set.json" out.wav --seconds 60 --continue-at 30
```

It writes every output to one multichannel WAV and logs transport changes and MIDI.
CI runs it on every build.

## Not in v0.1 yet

- Export from Shed (song folder + song.json written from the arrangement)
- Editing routing, tempo and markers inside Shed Live (it's song.json for now)
- Spoken/generated cues (cues are audio files for now)
- Small-screen layout for the Pi + 5" display, and a Pi/Linux image
- DMX/lighting beyond MIDI
