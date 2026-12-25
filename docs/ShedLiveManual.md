SHED LIVE - USER MANUAL
=======================

Shed Live plays your backing tracks at shows: stems out to any outputs on your
interface or mixer, a click and cues for the in-ears, MIDI to your amps, switchers
and lights, and a setlist you run from a foot controller.


1. THE BIG PICTURE
------------------

  Song      One folder per song: its stems (WAV/AIFF/FLAC), an optional MIDI file,
            and a song file named after the song (Crawl/Crawl.json). You set a
            song up once, in the song editor.

  Library   The folder all your songs live in (Settings > Defaults > Song library).
            Importing a song copies its stems into Library/<Song name>/, so the
            whole show can be copied to another computer in one go.

  Set       A setlist file (Friday.json) that points at songs in the library, in
            order, plus interludes. The same song can be in many sets. Fix it once
            and every set gets the fix.

  Interlude An audio file that loops between songs (rain, a drone, crowd noise) and
            fades out when you start the next song.


2. FIRST TIME SETUP
-------------------

  Settings > Audio
    Pick your interface. Windows: choose ASIO and your interface's driver for
    all its channels. Mac: Core Audio. Linux: ALSA, pick the "hw:" device.
    Turn on every output you need.

  Settings > Defaults
    Click output     where the click goes unless a song says otherwise (e.g. 17)
    Cue output       where spoken/audio cues go (blank = same as the click)
    Count-in         bars of click before each song (a song or set can override)
    Countdown ring   when the ring turns yellow and red (seconds left)
    Load into RAM    leave this on. Songs start instantly and jumps are gapless.
                     Turn it off only on a machine that's short on memory.
    Song library     the folder your imported songs go into

  Settings > MIDI out
    Main MIDI out    anything not routed somewhere else goes here
    MIDI clock       Off / While playing / Always, and which output it goes to.
                     "While playing" is the safe choice. Use "Always" if the
                     Kemper's delays drift between songs.
    Channel routing  send each MIDI channel to its own device, e.g. 1 = Kemper,
                     2 = switcher, 10 = lights (DMXIS: use the IAC Driver on Mac
                     or loopMIDI on Windows and point a channel at it)

  Settings > Playback controller
    Hit Learn next to an action, then press the button on your controller
    (foot controller, pad, anything that sends CC, program change or notes).
    Actions: Play, Stop, Play/Stop, Next song, Previous song, Continue,
    Jump to next section, Jump to previous section.


3. MAKING A SET
---------------

  1. New Set. Save it in your show folder (e.g. My Show/Friday.json).
  2. Add songs:
       - Import Song: pick a folder of stems (or a single full mix), or
       - drag folders / audio files from Finder or Explorer onto the set list, or
       - + Song: add a song that's already in your library.
     A folder that isn't set up yet opens the song editor first.
  3. Arrange it:
       - drag rows up and down to reorder
       - double-click a row to rename it
       - right-click a row: Edit song / Rename / Remove
       - "Ends:" sets how that song ends in this set (see 6)
       - + Interlude adds a looping bed between songs
  The set saves itself every time you change it.


4. THE SONG EDITOR
------------------

  Open it with Import Song, Edit Song, or right-click > Edit song.

  Song
    Name          also renames the song file
    Count-in      Default, or 0-8 bars for this song
    Ends          stop / segue / gap / vamp (see 6), and Gap seconds
    MIDI clock    Default, or Off for this song (e.g. free-running delays)
    Countdown     yellow/red seconds for this song (blank = default)

  Tempo and time signature
    One row per change: "from bar 33: 140 BPM, 4/4". Type the BPM the way you
    count it. 6/8 is counted as two big beats by default (dotted quarter), so
    "6/8 at 60" means 60 big beats a minute. Change "Count the beat as" if you
    feel it differently.
      Detect tempo   listens to the song and fills in the BPM and bar 1
      x2 / /2        fix a guess that came out half or double
      + Tempo / time change   add another row for a change partway through

  Where bar 1 is in the audio
    How many seconds into the files bar 1 starts. Stems rendered from the top
    of a session are 0. Full mixes usually have a lead-in.
      Find bar 1     works it out using the BPM you typed in
      -bar ... +bar  nudge: a bar, a beat, 10 ms or 1 ms at a time
    If a song has an intro with no drums, Find bar 1 keeps the intro and
    tells you so ("kept the 2-bar intro"). If it's ever off, nudge it.

  Stems
    Name, Out (e.g. "3", or "3-4" for a stereo stem), level fader (-6 to +6 dB,
    double-click for 0), the dB box for exact values, Pad (-12 dB) for a big cut,
    and Mute. + Add stems adds more files.

  Markers
    Bar + name (Intro, Verse, Chorus...). Markers show up as section buttons on
    the main screen. Tick Vamp to loop that section until someone hits Continue.

  Click and cues
    Generated / audio file / off, output (pick from the list or type, blank =
    default), level slider (-6 to +6 dB, double-click for 0, box for exact),
    pattern (auto, or 1-4 clicks per beat), accent beat 1, quieter subdivisions,
    pitch.
    Secondary click: tick it for a second generated click with its own output,
    level, pattern and pitch (e.g. eighth-note ticks to the drummer's mix only).
    The Out dropdowns list the selected interface's outputs: singles and
    stereo pairs.

  MIDI
    The song's MIDI file (program changes for the Kemper, light cues...).
    The MIDI file is timed against the audio files, so export both from the same
    start (the lead-in bar included) and they line up wherever bar 1 is.
    Anything before bar 1, and anything at the very start of the file, goes out
    the moment Play is hit, before the count-in, so gear has time to switch.
    Below that: per-channel routing for this song only.

  Save writes the song file. For an import, it copies everything into your library.


5. PLAYING A SHOW
-----------------

  The main screen shows: status, song name, bar.beat (big), the countdown ring
  (time left, turns yellow then red), BPM and time signature, section buttons,
  progress, how the song ends, and what's next.

  Play           count-in, then the song
  Stop           stops right away (fades in a few ms). Play restarts the song.
  Next / Prev    move through the set (only while stopped, so a stray stomp
                 can't wreck a song)
  Continue       leave a vamp: the current pass finishes, then the song carries on
  Sections       click a section button (or use Jump next/previous section) and the
                 song jumps there on the next bar line, so it stays in time

  On the main screen, while stopped, double-click the song name, BPM or time
  signature to change it quickly.

  Lock (top bar) locks the show: playback still works, but editing, drag and
  drop, settings and file buttons are off. Lock it before the gig.

  Keys: Space = play/stop, Enter = play, Esc = stop, Left/Right = prev/next song,
  C = continue, [ ] = previous/next section, F11 = full screen.

  To boot straight into a show:  ShedLive --fullscreen /path/to/Friday.json
  (Shed Live also reopens the last set by itself.)


6. HOW SONGS END
----------------

  Stop     the next song loads and waits for Play. (Most songs.)
  Segue    the next song starts on the very next sample, no gap, no count-in.
  Gap      the next song starts by itself after the gap. Play starts it sooner.
  Vamp     the last section loops until Continue, then the song stops.
           The countdown ring counts down to the vamp instead of the file end.

  A song has a default ending, and each set can override it ("Ends:" box).


7. ROUTING TO THE STUDIOLIVE 24R (OR ANY MIXER)
-----------------------------------------------

  Connect over USB and pick the mixer as the audio device. Each Shed Live output
  is a USB channel on the mixer. On the mixer, set those channels' input source to
  USB, then send the click and cues only to the in-ear mixes and the stems wherever
  you want them. Keep the click on the same output in every song (Settings >
  Defaults) so it's always the same channel on the mixer.


8. MAKING SONGS IN SHED
-----------------------

  Shed (the DAW in the same download) can author songs and export them straight
  into Shed Live.

  The ruler has three rows above the bar numbers:
    SONGS     drag on empty space to make a song (a "region"); drag a song to move it,
              drag its edges to resize; double-click to edit; right-click to rename/delete.
    MARKERS   double-click inside a song to add a marker; drag to move (whole bars,
              hold Shift for free); right-click to rename, make it a vamp, or delete.
    TEMPO     double-click inside a song to add a tempo / time-signature change on that
              bar; right-click a change to edit or delete it.
  Grid dropdown (next to Snap): auto, bar, 1/4, 1/8, 1/16, 1/32, and triplets.
  Selecting: drag on empty timeline for a time selection, or click a bar number and
  Shift+click another to select those whole bars. Shift+click clips to select several.
  Shift+R makes a song from the selection; M adds a marker (at the selection start, or
  the playhead). Right-click the timeline for grid, snap, songs and markers.

  Program changes and CCs (Kemper, Tonex, lights...): put them in a MIDI clip on a MIDI
  track whose Shed Live channel/device is set (right-click the track). Open the clip
  (double-click) and use the lane at the bottom of the piano roll: pick "Program change"
  or "CC" + number, click to add, drag to move, double-click to type an exact number,
  right-click to delete. They export into each song's MIDI file on the track's channel.
  Events up to 4 bars before a song's bar 1 go out at the start of that song (lead-in
  switches), but never ones from inside the previous song.

  Songs menu > Songs & markers...        everything about each song in one window,
                                         including MIDI program changes / CCs by bar.
  Track right-click > Shed Live output   which output a track's stem goes to (blank =
                                         automatic pairs in track order). MIDI tracks
                                         get a MIDI channel and device instead.
  Songs menu > Export to Shed Live...    tick songs, name the set, pick your library
                                         folder. Each song becomes a folder with
                                         stems rendered from its bar 1, its MIDI file
                                         and its .json, plus a set file in the order
                                         shown.
  Songs menu > Import Shed Live set...   brings a set or song back into Shed as songs.

  Reaper sessions (.rpp), on Windows, Mac and Linux:
    File > Open, or drag an .rpp onto Shed   opens it as a new project.
    Songs menu > Import Reaper session       adds it to the open project.
    Songs menu > Export Reaper session       writes an .rpp and copies the audio into a
                                             Media folder next to it, so the folder
                                             opens on any computer.
    Paths from another OS are converted. If audio is still missing, "Locate folder..."
    searches a folder (and its subfolders) for it by name. Tempo changes and regions
    come across; effects, automation and MIDI items don't.

  Tempo and MIDI lines in Songs & markers are typed as text, one per line:
      Tempo    bar  bpm  signature     1  190  4/4     33  200  4/4
      Markers  bar  name  [vamp]       17  Chorus      1  Intro  vamp
      MIDI     bar  PC  ch  program    0.5  PC  6  21
               bar  CC  ch  cc  value  1  CC  6  50  127
  Bars before 1 (0.5 above) fire the moment Play is hit in Shed Live.


9. APPEARANCE
-------------

  Settings > Defaults > Appearance: Follow system, Dark or Light. Shed has the
  same choice under Options > Appearance.


10. TROUBLESHOOTING
-------------------

  No sound           Settings > Audio: right device, outputs turned on? Do the
                     stems' Out numbers exist on that device?
  Click is off-time  Check the BPM and "Where bar 1 is" in the song editor.
                     Find bar 1, then nudge.
  Song cuts the intro  Set "Bar 1 at" lower (or 0), or use -bar.
  MIDI not arriving  Settings > MIDI out: main out / channel routing. Is the
                     device plugged in before Shed Live starts?
  Problems           Warnings show at the bottom of the main screen
                     (missing files, unreadable stems...).
