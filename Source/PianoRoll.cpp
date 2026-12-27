#include "Theme.h"
#include "PianoRoll.h"
#include "MidiIO.h"

using namespace juce;

namespace
{
    constexpr int rowH = 14;
    constexpr int keysW = 58, drumKeysW = 150;

    bool isBlack (int note)
    {
        const int n = note % 12;
        return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
    }

    // Letter keys arrive lowercase on Linux and uppercase elsewhere; normalise to uppercase.
    int keyCode (const KeyPress& k)
    {
        int c = k.getKeyCode();
        if (c >= 'a' && c <= 'z') c = c - 'a' + 'A';
        return c;
    }

    // Settings shared by every piano roll window (remembered for the session)
    struct RollSettings
    {
        double qStrength = 1.0;   // 0..1
        double qSwing = 0.0;      // 0..1 (0.66 ~ triplet feel)
        bool qEnds = false;       // also quantize note ends
        double transpose = 12;
        double velScale = 100.0, velOffset = 0.0, velRandom = 0.0;
        double humTiming = 10.0, humVel = 8.0;   // % of grid, velocity +/-
        bool ghosts = true;       // show the track's other clips faintly
        bool drumNames = false;   // GM drum names on the keyboard
        int scale = 0;            // index into scales (0 = off)
        int scaleRoot = 0;        // 0 = C
    };
    RollSettings settings;

    // Note clipboard, shared between piano roll windows. Starts are relative to the earliest copied note.
    std::vector<MidiNote> clipboard;

    struct Scale { const char* name; int mask; };   // bit n = semitone n above the root is in the scale
    const Scale scales[] = {
        { "Off", 0xfff },
        { "Major", 0b101010110101 }, { "Natural minor", 0b010110101101 }, { "Harmonic minor", 0b100110101101 },
        { "Major pentatonic", 0b001010010101 }, { "Minor pentatonic", 0b010010101001 }, { "Blues", 0b010011101001 },
        { "Dorian", 0b011010101101 }, { "Phrygian", 0b010110101011 }, { "Lydian", 0b101011010101 },
        { "Mixolydian", 0b011010110101 }, { "Locrian", 0b010101101011 }
    };
    constexpr int numScales = (int) (sizeof (scales) / sizeof (scales[0]));
    const char* rootNames[] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

    bool inScale (int note)
    {
        const int i = jlimit (0, numScales - 1, settings.scale);
        return (scales[i].mask >> ((note - settings.scaleRoot + 120) % 12)) & 1;
    }

    // General MIDI drum map (Superior Drummer, EZdrummer, Addictive Drums etc. follow it for the basics)
    String drumName (int n)
    {
        static const char* gm[] = {
            "Kick 2", "Kick", "Side stick", "Snare", "Clap", "Snare 2", "Low floor tom", "Hi-hat closed",
            "High floor tom", "Hi-hat pedal", "Low tom", "Hi-hat open", "Low-mid tom", "Hi-mid tom", "Crash",
            "High tom", "Ride", "China", "Ride bell", "Tambourine", "Splash", "Cowbell", "Crash 2", "Vibraslap",
            "Ride 2", "High bongo", "Low bongo", "Mute high conga", "Open high conga", "Low conga", "High timbale",
            "Low timbale", "High agogo", "Low agogo", "Cabasa", "Maracas", "Short whistle", "Long whistle",
            "Short guiro", "Long guiro", "Claves", "High wood block", "Low wood block", "Mute cuica", "Open cuica",
            "Mute triangle", "Open triangle" };
        return n >= 35 && n <= 81 ? String (gm[n - 35]) : String();
    }
}

class SyncViewport : public Viewport
{
public:
    std::function<void()> onScroll;
    void visibleAreaChanged (const Rectangle<int>&) override { if (onScroll) onScroll(); }
};

//==============================================================================
class NoteGrid : public Component
{
public:
    NoteGrid (Engine& e, MidiClip& c) : engine (e), clip (c)
    {
        setWantsKeyboardFocus (true);
        updateSize();
    }

    ~NoteGrid() override
    {
        if (editing) engine.endEdit ("Edit notes");
    }

    std::function<void()> onSelectionChanged;   // anything changed: notes, selection or clip length
    std::function<void (bool)> onUndoRedo;
    std::function<void (int)> onShowMenu;        // x position in this component
    double ppb = 80.0;
    double grid = 0.25;
    double lastLength = 0.25;

    void updateSize()
    {
        setSize ((int) ((clip.length + 16.0) * ppb), 128 * rowH);
    }

    int trackIndex() const
    {
        int idx = -1;
        engine.findTrackForMidiClip (&clip, &idx);
        return idx;
    }

    double xToBeat (int x) const { return x / ppb; }
    int noteAtY (int y) const { return jlimit (0, 127, 127 - y / rowH); }
    Rectangle<float> noteRect (const MidiNote& n) const
    {
        return { (float) (n.start * ppb), (float) ((127 - n.note) * rowH),
                 (float) jmax (3.0, n.length * ppb), (float) rowH - 1.0f };
    }

    int hitNote (Point<int> p) const
    {
        for (int i = (int) clip.notes.size(); --i >= 0;)
            if (noteRect (clip.notes[(size_t) i]).contains (p.toFloat()))
                return i;
        return -1;
    }

    double snapDown (double b) const { return std::floor (b / grid + 1.0e-6) * grid; }
    double snapNear (double b) const { return std::round (b / grid) * grid; }
    double snapUp (double b) const   { return std::ceil (b / grid - 1.0e-6) * grid; }

    //--------------------------------------------------------------------------
    // selection
    int numSelected() const
    {
        int n = 0;
        for (auto& nt : clip.notes) n += nt.sel ? 1 : 0;
        return n;
    }
    int firstSelected() const
    {
        for (size_t i = 0; i < clip.notes.size(); ++i) if (clip.notes[i].sel) return (int) i;
        return -1;
    }
    void selectAll (bool s) { for (auto& n : clip.notes) n.sel = s; changed(); }
    void invertSelection()  { for (auto& n : clip.notes) n.sel = ! n.sel; changed(); }
    void selectSamePitch()
    {
        std::bitset<128> pitches;
        for (auto& n : clip.notes) if (n.sel) pitches.set ((size_t) n.note);
        for (auto& n : clip.notes) n.sel = pitches[(size_t) n.note];
        changed();
    }

    // The notes an edit command works on: the selection, or every note if nothing is selected
    template <typename Fn> void forTargets (Fn&& fn)
    {
        const bool any = numSelected() > 0;
        for (auto& n : clip.notes) if (! any || n.sel) fn (n);
    }

    void ensureLength (double endBeat)
    {
        if (endBeat <= clip.length + 1.0e-9) return;
        clip.length = std::ceil ((endBeat - 1.0e-9) / 4.0) * 4.0;
        updateSize();
    }

    //--------------------------------------------------------------------------
    // edit commands (each is one undo step)
    void deleteSelected()
    {
        if (numSelected() == 0) return;
        Engine::ScopedEdit undo (engine, "Delete notes");
        const ScopedLock sl (engine.getLock());
        clip.notes.erase (std::remove_if (clip.notes.begin(), clip.notes.end(), [] (auto& n) { return n.sel; }), clip.notes.end());
        changed();
    }

    void copySelected (bool cut)
    {
        if (numSelected() == 0) return;
        clipboard.clear();
        double first = 1.0e12;
        for (auto& n : clip.notes) if (n.sel) first = jmin (first, n.start);
        for (auto n : clip.notes) if (n.sel) { n.start -= first; n.sel = false; clipboard.push_back (n); }
        if (cut) deleteSelected();
    }

    void paste()
    {
        if (clipboard.empty()) return;
        // at the playhead if it's inside this clip, otherwise right after the selection (or at the clip start)
        double at = 0.0;
        const double rel = engine.secondsToBeats (engine.getPlayPosition() / engine.getSampleRate()) - clip.start;
        if (rel >= 0.0 && rel < clip.length) at = snapDown (rel);
        else if (numSelected() > 0)
        {
            double end = 0.0;
            for (auto& n : clip.notes) if (n.sel) end = jmax (end, n.start + n.length);
            at = snapUp (end);
        }
        insertNotes (clipboard, at, "Paste notes");
    }

    void duplicateSelected()
    {
        if (numSelected() == 0) return;
        double first = 1.0e12, end = 0.0;
        for (auto& n : clip.notes) if (n.sel) { first = jmin (first, n.start); end = jmax (end, n.start + n.length); }
        std::vector<MidiNote> sel;
        for (auto n : clip.notes) if (n.sel) { n.start -= first; sel.push_back (n); }
        insertNotes (sel, first + jmax (grid, snapUp (end - first)), "Duplicate notes");
    }

    void insertNotes (const std::vector<MidiNote>& src, double at, const String& what)
    {
        Engine::ScopedEdit undo (engine, what);
        const ScopedLock sl (engine.getLock());
        for (auto& n : clip.notes) n.sel = false;
        double end = 0.0;
        for (auto n : src)
        {
            n.start += at;
            n.sel = true;
            clip.notes.push_back (n);
            end = jmax (end, n.start + n.length);
        }
        ensureLength (end);
        changed();
    }

    void transpose (int semis)
    {
        Engine::ScopedEdit undo (engine, "Transpose");
        const ScopedLock sl (engine.getLock());
        forTargets ([semis] (MidiNote& n) { n.note = jlimit (0, 127, n.note + semis); });
        changed();
    }

    void nudge (double beats)
    {
        Engine::ScopedEdit undo (engine, "Move notes");
        const ScopedLock sl (engine.getLock());
        double first = 1.0e12;
        forTargets ([&] (MidiNote& n) { first = jmin (first, n.start); });
        const double d = jmax (-first, beats);
        forTargets ([d] (MidiNote& n) { n.start += d; });
        changed();
    }

    void quantize (double strength, double swing, bool ends)
    {
        Engine::ScopedEdit undo (engine, "Quantize");
        const ScopedLock sl (engine.getLock());
        auto q = [&] (double b)
        {
            const double k = std::round (b / grid);
            const double target = k * grid + (((int64) k) % 2 != 0 ? swing * grid * 0.5 : 0.0);
            return b + (target - b) * strength;
        };
        const bool all = numSelected() == 0;
        forTargets ([&] (MidiNote& n)
        {
            const double end = n.start + n.length;
            n.start = jmax (0.0, q (n.start));
            n.length = ends ? jmax (grid * 0.25, q (end) - n.start) : n.length;
        });
        if (all)
            for (auto& k : clip.ctls) k.start = jlimit (0.0, clip.length, q (k.start));
        changed();
    }

    void velocity (double scalePct, double offset, double randomRange)
    {
        Engine::ScopedEdit undo (engine, "Velocity");
        const ScopedLock sl (engine.getLock());
        Random rnd;
        forTargets ([&] (MidiNote& n)
        {
            const double r = randomRange > 0.0 ? (rnd.nextDouble() * 2.0 - 1.0) * randomRange : 0.0;
            n.velocity = jlimit (1, 127, (int) std::round (n.velocity * scalePct / 100.0 + offset + r));
        });
        changed();
    }

    void humanize (double timingPctOfGrid, double velRange)
    {
        Engine::ScopedEdit undo (engine, "Humanize");
        const ScopedLock sl (engine.getLock());
        Random rnd;
        forTargets ([&] (MidiNote& n)
        {
            n.start = jmax (0.0, n.start + (rnd.nextDouble() * 2.0 - 1.0) * grid * timingPctOfGrid / 100.0);
            n.velocity = jlimit (1, 127, (int) std::round (n.velocity + (rnd.nextDouble() * 2.0 - 1.0) * velRange));
        });
        changed();
    }

    // Each note lasts until the next (later-starting) note; chords stay chords.
    void legato()
    {
        Engine::ScopedEdit undo (engine, "Legato");
        const ScopedLock sl (engine.getLock());
        std::vector<MidiNote*> ts;
        forTargets ([&] (MidiNote& n) { ts.push_back (&n); });
        std::sort (ts.begin(), ts.end(), [] (auto* a, auto* b) { return a->start < b->start; });
        for (size_t i = 0; i < ts.size(); ++i)
            for (size_t j = i + 1; j < ts.size(); ++j)
                if (ts[j]->start > ts[i]->start + 1.0e-6) { ts[i]->length = ts[j]->start - ts[i]->start; break; }
        changed();
    }

    //--------------------------------------------------------------------------
    void paint (Graphics& g) override
    {
        auto clipR = g.getClipBounds();
        for (int n = 0; n < 128; ++n)
        {
            const int y = (127 - n) * rowH;
            if (y > clipR.getBottom() || y + rowH < clipR.getY()) continue;
            if (settings.scale > 0)
                g.setColour (! inScale (n) ? shedtheme::pick (0xff1f1f23, 0xffcdd0d6)
                                           : (n - settings.scaleRoot + 120) % 12 == 0 ? shedtheme::pick (0xff343a44, 0xfff4f1e4)
                                                                                      : shedtheme::pick (0xff30303a, 0xfff1f2f4));
            else
                g.setColour (isBlack (n) ? shedtheme::pick (0xff26262b, 0xffd9dce2) : shedtheme::pick (0xff2e2e34, 0xffeceef1));
            g.fillRect (clipR.getX(), y, clipR.getWidth(), rowH);
            if (n % 12 == 0)
            {
                g.setColour (Colours::black.withAlpha (0.6f));
                g.drawHorizontalLine (y + rowH - 1, (float) clipR.getX(), (float) clipR.getRight());
            }
        }

        // ghost notes: the track's other clips, where they fall relative to this one
        if (settings.ghosts)
            if (auto* tr = engine.findTrackForMidiClip (&clip))
            {
                g.setColour (shedtheme::text().withAlpha (0.13f));
                for (auto* other : tr->midiClips)
                {
                    if (other == &clip) continue;
                    const double off = other->start - clip.start;
                    for (auto& n : other->notes)
                    {
                        if (n.start >= other->length) continue;
                        MidiNote ghost = n;
                        ghost.start += off;
                        ghost.length = jmin (n.length, other->length - n.start);
                        auto r = noteRect (ghost);
                        if (r.getRight() < 0 || ! r.toNearestInt().intersects (clipR)) continue;
                        g.fillRoundedRectangle (r, 2.0f);
                    }
                }
            }

        // vertical grid
        const double totalBeats = getWidth() / ppb;
        const double step = (grid * ppb < 6.0) ? 1.0 : grid;
        const int firstLine = (int) std::floor (xToBeat (clipR.getX()) / step);
        for (int i = firstLine; i * step <= totalBeats; ++i)
        {
            const double b = i * step;
            const float x = (float) (b * ppb);
            if (x > clipR.getRight()) break;
            const bool bar = std::fmod (b + 1.0e-9, 4.0) < 1.0e-6;
            const bool beat = std::fmod (b + 1.0e-9, 1.0) < 1.0e-6;
            g.setColour (shedtheme::text().withAlpha (bar ? 0.22f : beat ? 0.1f : 0.05f));
            g.drawVerticalLine ((int) x, (float) clipR.getY(), (float) clipR.getBottom());
        }

        // past clip end
        const float endX = (float) (clip.length * ppb);
        g.setColour (Colours::black.withAlpha (0.45f));
        g.fillRect (endX, (float) clipR.getY(), (float) getWidth() - endX, (float) clipR.getHeight());
        g.setColour (Colour (0xffff9040));
        g.drawVerticalLine ((int) endX, (float) clipR.getY(), (float) clipR.getBottom());

        // notes
        for (auto& n : clip.notes)
        {
            auto r = noteRect (n);
            if (! r.toNearestInt().intersects (clipR)) continue;
            const float v = n.velocity / 127.0f;
            auto col = Colour (0xff3a7bd5).interpolatedWith (Colour (0xffff5a36), v);
            if (n.sel) col = col.brighter (0.45f);
            if (n.start >= clip.length) col = col.withAlpha (0.35f);
            g.setColour (col);
            g.fillRoundedRectangle (r, 2.0f);
            g.setColour (n.sel ? shedtheme::text() : Colours::black.withAlpha (0.6f));
            g.drawRoundedRectangle (r, 2.0f, n.sel ? 2.0f : 1.0f);
        }

        if (mode == Marquee)
        {
            g.setColour (shedtheme::accent().withAlpha (0.15f));
            g.fillRect (marquee);
            g.setColour (shedtheme::accent());
            g.drawRect (marquee, 1);
        }

        // playhead
        if (engine.isPlaying())
        {
            const double beat = engine.secondsToBeats (engine.getPlayPosition() / engine.getSampleRate()) - clip.start;
            if (beat >= 0 && beat <= clip.length + 16)
            {
                g.setColour (Colour (0xffff5050));
                g.drawVerticalLine ((int) (beat * ppb), (float) clipR.getY(), (float) clipR.getBottom());
            }
        }
    }

    void preview (int note, int vel, bool on)
    {
        const int t = trackIndex();
        if (t >= 0) engine.previewNote (t, note, vel, on);
    }

    void stopPreview()
    {
        if (previewing >= 0) preview (previewing, 0, false);
        previewing = -1;
    }

    //--------------------------------------------------------------------------
    void startEdit()
    {
        if (editing) return;
        engine.beginEdit();
        editing = true;
    }
    void finishEdit (const String& what)
    {
        if (! editing) return;
        editing = false;
        engine.endEdit (what);
    }

    void mouseDown (const MouseEvent& e) override
    {
        grabKeyboardFocus();
        const int hit = hitNote (e.getPosition());
        const bool cmd = e.mods.isCommandDown() || e.mods.isCtrlDown();
        mode = None;
        dragIndex = -1;

        if (e.mods.isPopupMenu())
        {
            if (hit >= 0)
            {
                // right-click a note: delete it (or the whole selection if it's part of one)
                if (clip.notes[(size_t) hit].sel && numSelected() > 1) { deleteSelected(); return; }
                Engine::ScopedEdit undo (engine, "Delete note");
                const ScopedLock sl (engine.getLock());
                clip.notes.erase (clip.notes.begin() + hit);
                changed();
                return;
            }
            beginMarquee (e, e.mods.isShiftDown());   // right-drag = box select; a plain right-click shows the menu
            rightButton = true;
            return;
        }
        rightButton = false;

        if (hit >= 0)
        {
            auto& n = clip.notes[(size_t) hit];
            if (cmd) n.sel = ! n.sel;
            else if (! n.sel) { for (auto& o : clip.notes) o.sel = false; n.sel = true; }
            if (! n.sel) { changed(); return; }

            dragIndex = hit;
            origNotes = clip.notes;
            const auto r = noteRect (n);
            if (e.mods.isAltDown())          mode = Velocity;
            else if (e.x > r.getRight() - 6) mode = Resize;
            else                             mode = Move;
            startEdit();
        }
        else if (cmd)
        {
            beginMarquee (e, e.mods.isShiftDown());
            return;
        }
        else
        {
            startEdit();
            const ScopedLock sl (engine.getLock());
            for (auto& o : clip.notes) o.sel = false;
            MidiNote n;
            n.note = noteAtY (e.y);
            n.start = jmax (0.0, snapDown (xToBeat (e.x)));
            n.length = lastLength;
            n.velocity = 100;
            n.sel = true;
            clip.notes.push_back (n);
            dragIndex = (int) clip.notes.size() - 1;
            origNotes = clip.notes;
            mode = Create;
        }

        stopPreview();
        previewing = clip.notes[(size_t) dragIndex].note;
        preview (previewing, clip.notes[(size_t) dragIndex].velocity, true);
        changed();
    }

    void beginMarquee (const MouseEvent& e, bool additive)
    {
        mode = Marquee;
        marqueeStart = e.getPosition();
        marquee = { marqueeStart, marqueeStart };
        baseSelection.clear();
        for (auto& n : clip.notes) baseSelection.push_back (additive && n.sel);
        if (! additive) for (auto& n : clip.notes) n.sel = false;
        changed();
    }

    void mouseDrag (const MouseEvent& e) override
    {
        if (mode == Marquee)
        {
            marquee = Rectangle<int> (marqueeStart, e.getPosition());
            const auto mr = marquee.toFloat();
            for (size_t i = 0; i < clip.notes.size(); ++i)
                clip.notes[i].sel = (i < baseSelection.size() && baseSelection[i]) || noteRect (clip.notes[i]).intersects (mr);
            changed();
            return;
        }
        if (mode == None || ! isPositiveAndBelow (dragIndex, (int) clip.notes.size())
            || origNotes.size() != clip.notes.size()) return;

        const ScopedLock sl (engine.getLock());
        const auto& anchor = origNotes[(size_t) dragIndex];
        const double dBeats = e.getDistanceFromDragStartX() / ppb;
        const bool free = e.mods.isShiftDown();

        if (mode == Move)
        {
            // snap the note that was grabbed; move every selected note by the same amount
            double s = anchor.start + dBeats;
            s = free ? s : snapNear (s);
            double dStart = s - anchor.start;
            int dNote = -(int) std::round (e.getDistanceFromDragStartY() / (double) rowH);
            double minStart = 1.0e12;
            int lo = 127, hi = 0;
            for (size_t i = 0; i < origNotes.size(); ++i)
                if (clip.notes[i].sel) { minStart = jmin (minStart, origNotes[i].start); lo = jmin (lo, origNotes[i].note); hi = jmax (hi, origNotes[i].note); }
            dStart = jmax (dStart, -minStart);
            dNote = jlimit (-lo, 127 - hi, dNote);
            for (size_t i = 0; i < origNotes.size(); ++i)
                if (clip.notes[i].sel)
                {
                    clip.notes[i].start = origNotes[i].start + dStart;
                    clip.notes[i].note = origNotes[i].note + dNote;
                }
            const int newNote = anchor.note + dNote;
            if (newNote != previewing)
            {
                stopPreview();
                previewing = newNote;
                preview (newNote, anchor.velocity, true);
            }
        }
        else if (mode == Resize)
        {
            double endB = anchor.start + anchor.length + dBeats;
            endB = free ? endB : snapUp (endB);
            const double dLen = endB - (anchor.start + anchor.length);
            const double minLen = free ? 1.0 / 64.0 : grid;
            for (size_t i = 0; i < origNotes.size(); ++i)
                if (clip.notes[i].sel)
                    clip.notes[i].length = jmax (jmin (minLen, origNotes[i].length), origNotes[i].length + dLen);
        }
        else if (mode == Create)
        {
            double endB = xToBeat (e.x);
            endB = free ? endB : snapUp (endB);
            auto& n = clip.notes[(size_t) dragIndex];
            n.length = jmax (free ? 1.0 / 64.0 : grid, endB - n.start);
        }
        else if (mode == Velocity)
        {
            const int dv = -e.getDistanceFromDragStartY();
            for (size_t i = 0; i < origNotes.size(); ++i)
                if (clip.notes[i].sel)
                    clip.notes[i].velocity = jlimit (1, 127, origNotes[i].velocity + dv);
        }
        changed();
    }

    void mouseUp (const MouseEvent& e) override
    {
        stopPreview();
        if (mode == Marquee)
        {
            const bool click = e.getDistanceFromDragStart() < 4;
            mode = None;
            repaint();
            if (click && rightButton && onShowMenu) onShowMenu (e.x);
            return;
        }
        if (isPositiveAndBelow (dragIndex, (int) clip.notes.size()) && (mode == Resize || mode == Create))
            lastLength = clip.notes[(size_t) dragIndex].length;
        const auto m = mode;
        mode = None;
        finishEdit (m == Create ? "Add note" : m == Resize ? "Resize notes" : m == Velocity ? "Velocity" : "Move notes");
        changed();
    }

    void mouseDoubleClick (const MouseEvent& e) override
    {
        const int hit = hitNote (e.getPosition());
        if (hit < 0) return;
        Engine::ScopedEdit undo (engine, "Delete note");
        const ScopedLock sl (engine.getLock());
        clip.notes.erase (clip.notes.begin() + hit);
        changed();
    }

    void mouseMove (const MouseEvent& e) override
    {
        const int hit = hitNote (e.getPosition());
        if (hit >= 0 && e.x > noteRect (clip.notes[(size_t) hit]).getRight() - 6)
            setMouseCursor (MouseCursor::LeftRightResizeCursor);
        else
            setMouseCursor (hit >= 0 ? MouseCursor::DraggingHandCursor : MouseCursor::NormalCursor);
    }

    bool keyPressed (const KeyPress& k) override
    {
        const int code = keyCode (k);
        const auto mods = k.getModifiers();
        const bool cmd = mods.isCommandDown() || mods.isCtrlDown();
        const bool shift = mods.isShiftDown();

        if (cmd)
        {
            if (code == 'Z') { if (onUndoRedo) onUndoRedo (shift); return true; }
            if (code == 'Y') { if (onUndoRedo) onUndoRedo (true); return true; }
            if (code == 'A') { selectAll (true); return true; }
            if (code == 'C') { copySelected (false); return true; }
            if (code == 'X') { copySelected (true); return true; }
            if (code == 'V') { paste(); return true; }
            if (code == 'D') { duplicateSelected(); return true; }
            if (code == 'I') { invertSelection(); return true; }
            return false;
        }

        if (code == KeyPress::spaceKey)  { if (engine.isPlaying()) engine.stop(); else engine.play(); return true; }
        if (code == KeyPress::escapeKey) { selectAll (false); return true; }
        if (code == 'Q') { quantize (settings.qStrength, settings.qSwing, settings.qEnds); return true; }

        if (numSelected() == 0) return false;
        if (code == KeyPress::deleteKey || code == KeyPress::backspaceKey) deleteSelected();
        else if (code == KeyPress::upKey)    transpose (shift ? 12 : 1);
        else if (code == KeyPress::downKey)  transpose (shift ? -12 : -1);
        else if (code == KeyPress::leftKey)  nudge (shift ? -4.0 : -grid);
        else if (code == KeyPress::rightKey) nudge (shift ? 4.0 : grid);
        else return false;
        return true;
    }

    void changed()
    {
        if (auto* tr = engine.findTrackForMidiClip (&clip)) tr->needNotesOff = true;
        repaint();
        if (onSelectionChanged) onSelectionChanged();
    }

    Engine& engine;
    MidiClip& clip;
    enum Mode { None, Move, Resize, Create, Velocity, Marquee } mode = None;
    std::vector<MidiNote> origNotes;
    std::vector<bool> baseSelection;
    Point<int> marqueeStart;
    Rectangle<int> marquee;
    int dragIndex = -1;
    int previewing = -1;
    bool editing = false, rightButton = false;
};

//==============================================================================
class KeyboardStrip : public Component
{
public:
    KeyboardStrip (NoteGrid& g) : grid (g) {}
    int offsetY = 0;

    void paint (Graphics& g) override
    {
        g.fillAll (shedtheme::roll());
        for (int n = 0; n < 128; ++n)
        {
            const int y = (127 - n) * rowH - offsetY;
            if (y > getHeight() || y + rowH < 0) continue;
            const bool black = isBlack (n);
            g.setColour (n == held ? Colour (0xff5aa0ff) : (black ? Colour (0xff222222) : Colour (0xffe8e8e8)));
            g.fillRect (0, y, black ? getWidth() - 18 : getWidth(), rowH - 1);
            g.setFont (10.0f);
            const auto drum = settings.drumNames ? drumName (n) : String();
            if (drum.isNotEmpty())
            {
                g.setColour (black ? Colours::white : Colours::black);
                g.drawText (drum, 4, y, getWidth() - 36, rowH, Justification::centredLeft, true);
            }
            if (n % 12 == 0 || drum.isNotEmpty())
            {
                g.setColour (black && n != held ? Colours::grey : Colours::black);
                g.drawText (MidiMessage::getMidiNoteName (n, true, true, 4), getWidth() - 30, y, 28, rowH, Justification::centredRight);
            }
        }
    }

    void mouseDown (const MouseEvent& e) override
    {
        held = jlimit (0, 127, 127 - (e.y + offsetY) / rowH);
        grid.preview (held, 100, true);
        repaint();
    }
    void mouseUp (const MouseEvent&) override
    {
        if (held >= 0) grid.preview (held, 0, false);
        held = -1;
        repaint();
    }

    NoteGrid& grid;
    int held = -1;
};

//==============================================================================
// Lane under the piano roll: Velocity, Program change, one CC number, Pitch bend or Channel pressure.
//   Velocity: drag on a note's bar to set its velocity (all selected notes move together if it's selected).
//   Events: click to add (snapped to the grid, value from the height), drag to move or change the value,
//   double-click to type an exact number, right-click to delete.
class ControllerLane : public Component
{
public:
    ControllerLane (Engine& e, MidiClip& c, NoteGrid& g) : engine (e), clip (c), grid (g) {}
    ~ControllerLane() override { if (editing) engine.endEdit ("Edit controllers"); }

    enum Kind { Velocity = 0, Program = 1, Controller = 2, PitchBend = 3, Pressure = 4 };
    Kind kind = Program;
    int ccNumber = 1;
    int offsetX = 0;   // horizontal scroll of the note grid

    static int kindForType (int type)
    {
        return type == MidiCtl::ProgramChange ? Program : type == MidiCtl::PitchBend ? PitchBend
             : type == MidiCtl::ChannelPressure ? Pressure : Controller;
    }
    int ctlType() const
    {
        return kind == Program ? MidiCtl::ProgramChange : kind == PitchBend ? MidiCtl::PitchBend
             : kind == Pressure ? MidiCtl::ChannelPressure : MidiCtl::CC;
    }
    int maxV() const { return kind == PitchBend ? 16383 : 127; }

    double xToBeat (int x) const { return (x + offsetX) / grid.ppb; }
    float beatToX (double b) const { return (float) (b * grid.ppb - offsetX); }
    int yToValue (int y) const { return jlimit (0, maxV(), (int) std::round ((1.0 - (y - 4.0) / jmax (1.0, getHeight() - 8.0)) * maxV())); }
    float valueToY (int v) const { return 4.0f + (1.0f - v / (float) maxV()) * (float) (getHeight() - 8); }

    bool matches (const MidiCtl& k) const
    {
        return k.type == ctlType() && (kind != Controller || k.number == ccNumber);
    }

    int hitEvent (int x) const
    {
        for (int i = (int) clip.ctls.size(); --i >= 0;)
            if (matches (clip.ctls[(size_t) i]) && std::abs (beatToX (clip.ctls[(size_t) i].start) - x) <= 5) return i;
        return -1;
    }

    int hitNote (int x) const
    {
        for (int i = (int) clip.notes.size(); --i >= 0;)
            if (std::abs (beatToX (clip.notes[(size_t) i].start) - x) <= 4) return i;
        return -1;
    }

    String valueText (int v) const
    {
        if (kind == Program)   return "PC " + String (v);
        if (kind == PitchBend) return (v >= 8192 ? "+" : "") + String (v - 8192);
        return String (v);
    }

    void paint (Graphics& g) override
    {
        g.fillAll (shedtheme::roll());
        g.setColour (shedtheme::text().withAlpha (0.08f));
        for (double b = std::floor (xToBeat (0)); beatToX (b) < getWidth(); b += 1.0)
            g.drawVerticalLine ((int) beatToX (b), 0.0f, (float) getHeight());
        g.drawHorizontalLine ((int) valueToY (kind == PitchBend ? 8192 : 64), 0.0f, (float) getWidth());
        g.setColour (shedtheme::text().withAlpha (0.25f));
        g.drawVerticalLine ((int) beatToX (clip.length), 0.0f, (float) getHeight());

        g.setFont (10.5f);
        if (kind == Velocity)
        {
            for (auto& n : clip.notes)
            {
                const float x = beatToX (n.start), y = valueToY (n.velocity);
                g.setColour (n.sel ? shedtheme::accent() : Colour (0xff3a7bd5).interpolatedWith (Colour (0xffff5a36), n.velocity / 127.0f));
                g.fillRect (x, y, 3.0f, (float) getHeight() - 4.0f - y);
                g.fillEllipse (x - 2.0f, y - 2.5f, 7.0f, 5.0f);
            }
            return;
        }

        // events of this lane, drawn as steps (the value holds until the next one)
        const bool steps = kind != Program;
        const float baseY = kind == PitchBend ? valueToY (8192) : (float) getHeight() - 4.0f;
        float prevX = -1.0f, prevY = 0.0f;
        const bool dense = kind == PitchBend || kind == Pressure;
        for (int i = 0; i < (int) clip.ctls.size(); ++i)
        {
            auto& k = clip.ctls[(size_t) i];
            if (! matches (k)) continue;
            const float x = beatToX (k.start), y = valueToY (k.value);
            if (prevX >= 0.0f && steps)
            {
                g.setColour (shedtheme::accent().withAlpha (0.5f));
                g.drawLine (prevX, prevY, x, prevY, 1.5f);
                g.drawLine (x, prevY, x, y, 1.0f);
            }
            g.setColour (i == selectedEvent ? shedtheme::text() : shedtheme::accent());
            g.fillRect (x - 1.0f, jmin (y, baseY), 3.0f, std::abs (baseY - y));
            g.fillEllipse (x - 3.5f, y - 3.5f, 7.0f, 7.0f);
            if (! dense || i == selectedEvent)
            {
                g.setColour (shedtheme::text());
                g.drawText (valueText (k.value), (int) x + 6, (int) jlimit (0.0f, (float) getHeight() - 14.0f, y - 7.0f),
                            60, 14, Justification::left);
            }
            prevX = x; prevY = y;
        }
        if (prevX >= 0.0f && steps)
        {
            g.setColour (shedtheme::accent().withAlpha (0.5f));
            g.drawLine (prevX, prevY, beatToX (clip.length), prevY, 1.5f);
        }
    }

    void startEdit()  { if (! editing) { engine.beginEdit(); editing = true; } }
    void finishEdit() { if (editing) { editing = false; engine.endEdit (kind == Velocity ? "Velocity" : "Edit controllers"); } }

    void mouseDown (const MouseEvent& e) override
    {
        dragEvent = dragNote = -1;
        if (kind == Velocity)
        {
            dragNote = hitNote (e.x);
            if (dragNote >= 0)
            {
                startEdit();
                origVel.clear();
                for (auto& n : clip.notes) origVel.push_back (n.velocity);
                setVelocity (e.y);
            }
            return;
        }
        const int hit = hitEvent (e.x);
        if (e.mods.isPopupMenu())
        {
            if (hit >= 0) deleteEvent (hit);
            return;
        }
        startEdit();
        const ScopedLock sl (engine.getLock());
        if (hit >= 0) dragEvent = hit;
        else
        {
            MidiCtl k;
            k.type = ctlType();
            k.number = kind == Controller ? ccNumber : 0;
            k.value = kind == Program ? lastProgram : yToValue (e.y);
            k.start = jlimit (0.0, clip.length, snap (xToBeat (e.x), e.mods.isShiftDown()));
            clip.ctls.push_back (k);
            sortCtls();
            dragEvent = indexOf (k);
        }
        selectedEvent = dragEvent;
        dragStartValue = dragEvent >= 0 ? clip.ctls[(size_t) dragEvent].value : 0;
        changed();
    }

    void mouseDrag (const MouseEvent& e) override
    {
        if (kind == Velocity) { if (dragNote >= 0) setVelocity (e.y); return; }
        if (dragEvent < 0 || dragEvent >= (int) clip.ctls.size()) return;
        const ScopedLock sl (engine.getLock());
        auto& k = clip.ctls[(size_t) dragEvent];
        k.start = jlimit (0.0, clip.length, snap (xToBeat (e.x), e.mods.isShiftDown()));
        if (kind == Program)   // programs change by dragging up/down, one step per 4 px
            k.value = jlimit (0, 127, dragStartValue - e.getDistanceFromDragStartY() / 4);
        else
            k.value = yToValue (e.y);
        if (kind == Program) lastProgram = k.value;
        auto copy = k;
        sortCtls();
        dragEvent = selectedEvent = indexOf (copy);
        changed();
    }

    void mouseUp (const MouseEvent&) override
    {
        dragEvent = dragNote = -1;
        finishEdit();
        engine.sendChangeMessage();
    }

    void mouseDoubleClick (const MouseEvent& e) override
    {
        if (kind == Velocity) return;
        const int hit = hitEvent (e.x);
        if (hit < 0) return;
        const String title = kind == Program ? "Program change" : kind == PitchBend ? "Pitch bend"
                           : kind == Pressure ? "Channel pressure" : "CC " + String (ccNumber);
        const String prompt = kind == Program ? "Program number (0-127, as your device shows it)"
                            : kind == PitchBend ? "Bend (-8192 to 8191, 0 = centre)" : "Value (0-127)";
        const int shown = kind == PitchBend ? clip.ctls[(size_t) hit].value - 8192 : clip.ctls[(size_t) hit].value;
        auto* w = new AlertWindow (title, {}, MessageBoxIconType::NoIcon);
        w->addTextEditor ("v", String (shown), prompt);
        w->addButton ("OK", 1, KeyPress (KeyPress::returnKey));
        w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
        w->enterModalState (true, ModalCallbackFunction::create ([safe = SafePointer<ControllerLane> (this), w, hit] (int r)
        {
            if (r == 1 && safe != nullptr && hit < (int) safe->clip.ctls.size())
            {
                Engine::ScopedEdit undo (safe->engine, "Edit controller");
                const ScopedLock sl (safe->engine.getLock());
                int v = w->getTextEditorContents ("v").getIntValue();
                if (safe->kind == PitchBend) v += 8192;
                safe->clip.ctls[(size_t) hit].value = jlimit (0, safe->maxV(), v);
                if (safe->kind == Program) safe->lastProgram = safe->clip.ctls[(size_t) hit].value;
                safe->changed();
            }
            delete w;
        }), false);
    }

    bool keyPressed (const KeyPress& k) override
    {
        if ((k.isKeyCode (KeyPress::deleteKey) || k.isKeyCode (KeyPress::backspaceKey)) && selectedEvent >= 0)
        {
            deleteEvent (selectedEvent);
            return true;
        }
        return grid.keyPressed (k);   // everything else (undo, copy, transport...) works here too
    }

    std::function<void()> onChanged;

private:
    double snap (double b, bool free) const { return free ? b : grid.snapNear (b); }
    void sortCtls() { std::stable_sort (clip.ctls.begin(), clip.ctls.end(), [] (auto& a, auto& b) { return a.start < b.start; }); }
    int indexOf (const MidiCtl& k) const
    {
        for (int i = 0; i < (int) clip.ctls.size(); ++i)
            if (sameCtl (clip.ctls[(size_t) i], k)) return i;
        return -1;
    }
    void setVelocity (int y)
    {
        if (dragNote < 0 || dragNote >= (int) clip.notes.size() || origVel.size() != clip.notes.size()) return;
        const ScopedLock sl (engine.getLock());
        const int v = jlimit (1, 127, yToValue (y));
        if (clip.notes[(size_t) dragNote].sel)
        {
            // dragging a selected note moves the velocity of the whole selection by the same amount
            const int dv = v - origVel[(size_t) dragNote];
            for (size_t i = 0; i < clip.notes.size(); ++i)
                if (clip.notes[i].sel) clip.notes[i].velocity = jlimit (1, 127, origVel[i] + dv);
        }
        else
            clip.notes[(size_t) dragNote].velocity = v;
        changed();
    }
    void deleteEvent (int i)
    {
        {
            Engine::ScopedEdit undo (engine, "Delete controller");
            const ScopedLock sl (engine.getLock());
            if (i < (int) clip.ctls.size()) clip.ctls.erase (clip.ctls.begin() + i);
        }
        selectedEvent = -1;
        changed();
    }
    void changed()
    {
        repaint();
        grid.repaint();
        if (onChanged) onChanged();
    }

    Engine& engine;
    MidiClip& clip;
    NoteGrid& grid;
    std::vector<int> origVel;
    int dragEvent = -1, dragNote = -1, selectedEvent = -1, dragStartValue = 0, lastProgram = 0;
    bool editing = false;
};

//==============================================================================
class PianoRollEditor : public Component, private Timer
{
public:
    PianoRollEditor (Engine& e, MidiClip& c) : engine (e), clip (c), grid (e, c), keys (grid), lane (e, c, grid)
    {
        laneKind.addItemList ({ "Velocity", "Program change", "CC", "Pitch bend", "Channel pressure" }, 1);
        int firstKind = ControllerLane::Program;
        if (! c.ctls.empty())
        {
            firstKind = ControllerLane::kindForType (c.ctls.front().type);
            if (c.ctls.front().type == MidiCtl::CC) lane.ccNumber = c.ctls.front().number;
        }
        laneKind.setSelectedId (firstKind + 1, dontSendNotification);
        ccNum.setSliderStyle (Slider::IncDecButtons);
        ccNum.setTextBoxStyle (Slider::TextBoxLeft, false, 40, 22);
        ccNum.setRange (0, 127, 1);
        ccNum.setValue (lane.ccNumber, dontSendNotification);
        auto applyLane = [this]
        {
            lane.kind = (ControllerLane::Kind) (laneKind.getSelectedId() - 1);
            lane.ccNumber = (int) ccNum.getValue();
            ccNum.setVisible (lane.kind == ControllerLane::Controller);
            resized();
            laneHelp.setText (lane.kind == ControllerLane::Velocity
                                  ? "Drag a note's bar up/down to set its velocity (selected notes move together)."
                                  : "Click: add  |  Drag: move" + String (lane.kind == ControllerLane::Program ? " / up-down changes program" : " / value")
                                        + "  |  Double-click: type a number  |  Right-click: delete", dontSendNotification);
            lane.repaint();
        };
        laneKind.onChange = applyLane;
        ccNum.onValueChange = applyLane;
        laneHelp.setFont (FontOptions (11.0f));
        laneHelp.setColour (Label::textColourId, shedtheme::dim());
        addAndMakeVisible (laneKind);
        addChildComponent (ccNum);
        addAndMakeVisible (laneHelp);
        addAndMakeVisible (lane);
        applyLane();

        gridBox.addItemList ({ "Grid 1/4", "Grid 1/8", "Grid 1/16", "Grid 1/32", "Grid 1/8T", "Grid 1/16T" }, 1);
        gridBox.setSelectedId (3, dontSendNotification);
        gridBox.onChange = [this]
        {
            const double vals[] = { 1.0, 0.5, 0.25, 0.125, 1.0 / 3.0, 1.0 / 6.0 };
            grid.grid = vals[jlimit (0, 5, gridBox.getSelectedId() - 1)];
            grid.lastLength = grid.grid;
            grid.repaint();
        };
        addAndMakeVisible (gridBox);

        quantize.setButtonText ("Quantize");
        quantize.setTooltip ("Quantize the selected notes (or all) with the current settings  (Q). Settings are in the Edit menu.");
        quantize.onClick = [this] { grid.quantize (settings.qStrength, settings.qSwing, settings.qEnds); };
        addAndMakeVisible (quantize);

        editMenu.setButtonText ("Edit");
        editMenu.onClick = [this] { showMenu (&editMenu); };
        addAndMakeVisible (editMenu);
        viewMenu.setButtonText ("View");
        viewMenu.onClick = [this] { showViewMenu(); };
        addAndMakeVisible (viewMenu);

        lengthLabel.setText ("Clip bars:", dontSendNotification);
        lengthLabel.setJustificationType (Justification::centredRight);
        addAndMakeVisible (lengthLabel);
        bars.setSliderStyle (Slider::IncDecButtons);
        bars.setTextBoxStyle (Slider::TextBoxLeft, false, 44, 22);
        bars.setRange (1, 512, 1);
        bars.setValue (std::ceil (clip.length / 4.0), dontSendNotification);
        bars.onValueChange = [this]
        {
            {
                Engine::ScopedEdit undo (engine, "Clip length");
                const ScopedLock sl (engine.getLock());
                clip.length = bars.getValue() * 4.0;
            }
            grid.updateSize();
            grid.changed();
        };
        addAndMakeVisible (bars);

        zoomOut.setButtonText ("-");
        zoomIn.setButtonText ("+");
        zoomOut.onClick = [this] { setZoom (grid.ppb / 1.4); };
        zoomIn.onClick = [this] { setZoom (grid.ppb * 1.4); };
        addAndMakeVisible (zoomOut);
        addAndMakeVisible (zoomIn);

        info.setColour (Label::textColourId, shedtheme::text());
        addAndMakeVisible (info);

       #if JUCE_MAC
        help.setText ("Click: add  |  Drag: move/resize  |  Right-drag: box select  |  Cmd-click: toggle  |  "
                      "Opt-drag: velocity  |  Right-click: delete / menu  |  Cmd+C/X/V/D, Q, Cmd+Z",
                      dontSendNotification);
       #else
        help.setText ("Click: add  |  Drag: move/resize  |  Ctrl-drag or right-drag: box select  |  Ctrl-click: toggle  |  "
                      "Alt-drag: velocity  |  Right-click: delete / menu  |  Ctrl+C/X/V/D, Q, Ctrl+Z",
                      dontSendNotification);
       #endif
        help.setFont (FontOptions (11.0f));
        help.setColour (Label::textColourId, shedtheme::dim());
        help.setMinimumHorizontalScale (0.6f);
        addAndMakeVisible (help);

        grid.onSelectionChanged = [this] { syncFromClip(); lane.repaint(); };
        grid.onShowMenu = [this] (int) { showMenu (nullptr); };
        lane.onChanged = [this] { updateInfo(); };
        viewport.setViewedComponent (&grid, false);
        viewport.setScrollBarsShown (true, true);
        viewport.onScroll = [this] { keys.offsetY = viewport.getViewPositionY(); keys.repaint(); lane.offsetX = viewport.getViewPositionX(); lane.repaint(); };
        addAndMakeVisible (viewport);
        addAndMakeVisible (keys);

        // centre view on existing notes (or around C4)
        int centre = 60;
        if (! clip.notes.empty())
        {
            int sum = 0;
            for (auto& n : clip.notes) sum += n.note;
            centre = sum / (int) clip.notes.size();
        }
        setSize (1040, 720);
        viewport.setViewPosition (0, jmax (0, (127 - centre) * rowH - 220));
        seenGeneration = engine.getEditGeneration();
        updateInfo();
        startTimerHz (30);
    }

    NoteGrid& getGrid() { return grid; }

    void setZoom (double ppb)
    {
        grid.ppb = jlimit (10.0, 600.0, ppb);
        grid.updateSize();
        grid.repaint();
        lane.repaint();
    }

    // after any edit: keep the bar count and sizes in step with the clip, and tell the arrange view
    void syncFromClip()
    {
        const double b = std::ceil (clip.length / 4.0 - 1.0e-9);
        if ((int) bars.getValue() != (int) b) bars.setValue (b, dontSendNotification);
        if (grid.getWidth() != (int) ((clip.length + 16.0) * grid.ppb)) grid.updateSize();
        updateInfo();
        engine.sendChangeMessage();
    }

    void updateInfo()
    {
        const int sel = grid.numSelected();
        if (sel == 1)
        {
            auto& n = clip.notes[(size_t) grid.firstSelected()];
            info.setText (MidiMessage::getMidiNoteName (n.note, true, true, 4) + "  vel " + String (n.velocity), dontSendNotification);
        }
        else if (sel > 1)
            info.setText (String (sel) + " of " + String ((int) clip.notes.size()) + " selected", dontSendNotification);
        else
            info.setText (String ((int) clip.notes.size()) + " notes, " + String ((int) clip.ctls.size()) + " events", dontSendNotification);
    }

    void timerCallback() override
    {
        if (engine.getEditGeneration() != seenGeneration)
        {
            // undo / redo changed the clip under us
            seenGeneration = engine.getEditGeneration();
            grid.updateSize();
            syncFromClip();
            grid.repaint();
            lane.repaint();
        }
        if (engine.isPlaying()) grid.repaint();
    }

    //--------------------------------------------------------------------------
    void showMenu (Component* target)
    {
        const bool sel = grid.numSelected() > 0;
        const String scope = sel ? "selected" : "all";
        PopupMenu m;
        m.addItem (1, "Undo " + engine.getUndoName() + "\tCtrl+Z", engine.canUndo());
        m.addItem (2, "Redo " + engine.getRedoName() + "\tCtrl+Shift+Z", engine.canRedo());
        m.addSeparator();
        m.addItem (10, "Cut\tCtrl+X", sel);
        m.addItem (11, "Copy\tCtrl+C", sel);
        m.addItem (12, "Paste\tCtrl+V", ! clipboard.empty());
        m.addItem (13, "Duplicate\tCtrl+D", sel);
        m.addItem (14, "Delete\tDel", sel);
        m.addSeparator();
        m.addItem (20, "Select all\tCtrl+A");
        m.addItem (21, "Select none\tEsc", sel);
        m.addItem (22, "Invert selection\tCtrl+I");
        m.addItem (23, "Select all notes of the same pitch", sel);
        m.addSeparator();
        m.addItem (30, "Quantize " + scope + "\tQ");
        m.addItem (31, "Quantize settings...");
        m.addItem (32, "Transpose " + scope + "...");
        m.addItem (33, "Velocity " + scope + "...");
        m.addItem (34, "Humanize " + scope + "...");
        m.addItem (35, "Legato " + scope);
        m.addSeparator();
        m.addItem (40, "Export clip as MIDI file...");

        auto opts = PopupMenu::Options();
        if (target != nullptr) opts = opts.withTargetComponent (target);
        m.showMenuAsync (opts, [safe = SafePointer<PianoRollEditor> (this)] (int r)
        {
            if (safe != nullptr && r != 0) safe->menuChosen (r);
        });
    }

    void showViewMenu()
    {
        PopupMenu m, sc, root;
        m.addItem (1, "Ghost notes (the track's other clips)", true, settings.ghosts);
        m.addItem (2, "Drum note names (General MIDI)", true, settings.drumNames);
        for (int i = 0; i < numScales; ++i) sc.addItem (100 + i, scales[i].name, true, settings.scale == i);
        for (int i = 0; i < 12; ++i) root.addItem (200 + i, rootNames[i], true, settings.scaleRoot == i);
        m.addSubMenu ("Scale highlight", sc);
        m.addSubMenu ("Scale key", root, settings.scale > 0);
        m.showMenuAsync (PopupMenu::Options().withTargetComponent (&viewMenu), [safe = SafePointer<PianoRollEditor> (this)] (int r)
        {
            if (safe == nullptr || r == 0) return;
            if (r == 1) settings.ghosts = ! settings.ghosts;
            if (r == 2) settings.drumNames = ! settings.drumNames;
            if (r >= 100 && r < 100 + numScales) settings.scale = r - 100;
            if (r >= 200 && r < 212) settings.scaleRoot = r - 200;
            safe->resized();
            safe->repaint();
            safe->grid.repaint();
            safe->keys.repaint();
            safe->grid.grabKeyboardFocus();
        });
    }

    void menuChosen (int r)
    {
        switch (r)
        {
            case 1:  if (grid.onUndoRedo) grid.onUndoRedo (false); break;
            case 2:  if (grid.onUndoRedo) grid.onUndoRedo (true); break;
            case 10: grid.copySelected (true); break;
            case 11: grid.copySelected (false); break;
            case 12: grid.paste(); break;
            case 13: grid.duplicateSelected(); break;
            case 14: grid.deleteSelected(); break;
            case 20: grid.selectAll (true); break;
            case 21: grid.selectAll (false); break;
            case 22: grid.invertSelection(); break;
            case 23: grid.selectSamePitch(); break;
            case 30: grid.quantize (settings.qStrength, settings.qSwing, settings.qEnds); break;
            case 31: quantizeDialog(); break;
            case 32: numberDialog ("Transpose", { { "Semitones (+/-)", &settings.transpose } },
                                   [this] { grid.transpose ((int) settings.transpose); }); break;
            case 33: numberDialog ("Velocity", { { "Scale %", &settings.velScale }, { "Add (+/-)", &settings.velOffset },
                                                 { "Randomize +/-", &settings.velRandom } },
                                   [this] { grid.velocity (settings.velScale, settings.velOffset, settings.velRandom); }); break;
            case 34: numberDialog ("Humanize", { { "Timing +/- (% of grid)", &settings.humTiming }, { "Velocity +/-", &settings.humVel } },
                                   [this] { grid.humanize (settings.humTiming, settings.humVel); }); break;
            case 35: grid.legato(); break;
            case 40: exportClip(); break;
            default: break;
        }
        grid.grabKeyboardFocus();
    }

    // A small dialog of numeric fields; the values are written back to the settings, then apply runs.
    void numberDialog (const String& title, std::vector<std::pair<String, double*>> fields, std::function<void()> apply)
    {
        auto* w = new AlertWindow (title, {}, MessageBoxIconType::NoIcon);
        for (size_t i = 0; i < fields.size(); ++i)
            w->addTextEditor ("f" + String ((int) i), String (*fields[i].second), fields[i].first);
        w->addButton ("Apply", 1, KeyPress (KeyPress::returnKey));
        w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
        w->enterModalState (true, ModalCallbackFunction::create ([safe = SafePointer<PianoRollEditor> (this), w, fields, apply] (int r)
        {
            if (r == 1 && safe != nullptr)
            {
                for (size_t i = 0; i < fields.size(); ++i)
                    *fields[i].second = w->getTextEditorContents ("f" + String ((int) i)).getDoubleValue();
                apply();
            }
            delete w;
        }), false);
    }

    void quantizeDialog()
    {
        auto* w = new AlertWindow ("Quantize", "Uses the grid shown in the toolbar.", MessageBoxIconType::NoIcon);
        w->addTextEditor ("s", String (settings.qStrength * 100.0), "Strength % (100 = exactly on the grid)");
        w->addTextEditor ("w", String (settings.qSwing * 100.0), "Swing % (0 = straight, ~66 = triplet feel)");
        w->addComboBox ("e", { "Move notes, keep their lengths", "Also quantize note ends" }, "Note ends");
        w->getComboBoxComponent ("e")->setSelectedItemIndex (settings.qEnds ? 1 : 0);
        w->addButton ("Quantize", 1, KeyPress (KeyPress::returnKey));
        w->addButton ("Save settings", 2);
        w->addButton ("Cancel", 0, KeyPress (KeyPress::escapeKey));
        w->enterModalState (true, ModalCallbackFunction::create ([safe = SafePointer<PianoRollEditor> (this), w] (int r)
        {
            if (r != 0 && safe != nullptr)
            {
                settings.qStrength = jlimit (0.0, 100.0, w->getTextEditorContents ("s").getDoubleValue()) / 100.0;
                settings.qSwing = jlimit (0.0, 100.0, w->getTextEditorContents ("w").getDoubleValue()) / 100.0;
                settings.qEnds = w->getComboBoxComponent ("e")->getSelectedItemIndex() == 1;
                if (r == 1) safe->grid.quantize (settings.qStrength, settings.qSwing, settings.qEnds);
            }
            delete w;
        }), false);
    }

    void exportClip()
    {
        chooser = std::make_unique<FileChooser> ("Export clip as MIDI file",
                                                 File::getSpecialLocation (File::userMusicDirectory)
                                                     .getChildFile (File::createLegalFileName (clip.name) + ".mid"), "*.mid");
        chooser->launchAsync (FileBrowserComponent::saveMode | FileBrowserComponent::warnAboutOverwriting,
                              [safe = SafePointer<PianoRollEditor> (this)] (const FileChooser& fc)
        {
            auto f = fc.getResult();
            if (safe == nullptr || f == File()) return;
            String err;
            if (! midiio::writeFile (f.withFileExtension (".mid"), { &safe->clip }, safe->clip.start,
                                     safe->engine.getBpm(), safe->clip.name, err))
                AlertWindow::showMessageBoxAsync (MessageBoxIconType::WarningIcon, "Export MIDI", err);
        });
    }

    void resized() override
    {
        auto r = getLocalBounds();
        auto bar = r.removeFromTop (34).reduced (6, 5);
        gridBox.setBounds (bar.removeFromLeft (110));
        bar.removeFromLeft (6);
        quantize.setBounds (bar.removeFromLeft (80));
        bar.removeFromLeft (4);
        editMenu.setBounds (bar.removeFromLeft (56));
        bar.removeFromLeft (4);
        viewMenu.setBounds (bar.removeFromLeft (56));
        bar.removeFromLeft (6);
        lengthLabel.setBounds (bar.removeFromLeft (70));
        bars.setBounds (bar.removeFromLeft (110));
        bar.removeFromLeft (10);
        zoomOut.setBounds (bar.removeFromLeft (26));
        zoomIn.setBounds (bar.removeFromLeft (26));
        bar.removeFromLeft (10);
        info.setBounds (bar.removeFromLeft (140));
        help.setBounds (bar);
        auto laneArea = r.removeFromBottom (150);
        auto laneBar = laneArea.removeFromTop (26).reduced (6, 2);
        laneKind.setBounds (laneBar.removeFromLeft (150));
        laneBar.removeFromLeft (6);
        if (ccNum.isVisible()) { ccNum.setBounds (laneBar.removeFromLeft (100)); laneBar.removeFromLeft (6); }
        laneHelp.setBounds (laneBar);
        const int kw = settings.drumNames ? drumKeysW : keysW;
        laneArea.removeFromLeft (kw);
        lane.setBounds (laneArea.withTrimmedRight (viewport.getScrollBarThickness()));
        keys.setBounds (r.removeFromLeft (kw).withTrimmedBottom (viewport.getScrollBarThickness()));
        viewport.setBounds (r);
    }

    void paint (Graphics& g) override { g.fillAll (shedtheme::rollWindow()); }

    Engine& engine;
    MidiClip& clip;
    NoteGrid grid;
    KeyboardStrip keys;
    ControllerLane lane;
    ComboBox laneKind;
    Slider ccNum;
    Label laneHelp;
    SyncViewport viewport;
    ComboBox gridBox;
    TextButton quantize, editMenu, viewMenu, zoomIn, zoomOut;
    Label lengthLabel, info, help;
    Slider bars;
    std::unique_ptr<FileChooser> chooser;
    int seenGeneration = 0;
};

//==============================================================================
PianoRollWindow::PianoRollWindow (Engine& e, MidiClip& c, std::function<void (PianoRollWindow*)> onClose,
                                  std::function<void (bool)> onUndoRedo)
    : DocumentWindow ("Piano Roll - " + c.name, shedtheme::rollWindow(), DocumentWindow::closeButton),
      clip (&c), closeCallback (std::move (onClose))
{
    setUsingNativeTitleBar (true);
    auto* ed = new PianoRollEditor (e, c);
    // run undo/redo after this key/menu callback returns: it may close this very window
    ed->getGrid().onUndoRedo = [cb = std::move (onUndoRedo)] (bool redo)
    {
        if (cb) MessageManager::callAsync ([cb, redo] { cb (redo); });
    };
    setContentOwned (ed, true);
    setResizable (true, true);
    setResizeLimits (500, 300, 4000, 3000);
    centreWithSize (getWidth(), getHeight());
    setVisible (true);
}

PianoRollWindow::~PianoRollWindow() = default;

void PianoRollWindow::closeButtonPressed()
{
    if (closeCallback) closeCallback (this);
}
