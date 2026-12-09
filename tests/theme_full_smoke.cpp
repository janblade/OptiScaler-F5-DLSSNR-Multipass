// The pure rules of the themed full menu (menu/rml/FullRules.h): when the frame fits, the text escaping, the stamp cache
// and the pane colours. No GPU. Run from the repo root (tools/run_host_tests.ps1 does).
#include "menu/rml/FullRules.h"

#include <cmath>
#include <cstdio>
#include <string>

using namespace FullRules;

static int failures = 0;

static void expect(bool ok, const std::string& what)
{
    if (!ok)
    {
        std::printf("FAIL: %s\n", what.c_str());
        failures++;
    }
}

int main()
{
    // The frame fits while the insets leave 60 % of the window
    expect(FrameFits(960, 680, { 18, 18, 46, 18 }), "tech insets fit 960x680");
    expect(FrameFits(640, 420, { 18, 18, 46, 18 }), "tech insets fit 640x420");
    expect(!FrameFits(640, 420, { 200, 200, 46, 18 }), "huge side insets do not fit");
    expect(!FrameFits(640, 420, { 18, 18, 200, 100 }), "huge top insets do not fit");
    expect(!FrameFits(5000, 680, {}), "over 4096 px does not fit");
    expect(!FrameFits(960, 4097, {}), "over 4096 px high does not fit");
    expect(FrameFits(4096, 4096, {}), "4096 itself fits");
    expect(!FrameFits(0, 0, {}), "empty window does not fit");
    expect(!FrameFits(960, 680, { -1, 0, 0, 0 }), "negative inset does not fit");
    expect(!FrameFits(960, 680, { 0, 0, std::nanf(""), 0 }), "NaN inset does not fit");

    // 60 % exactly is allowed, a hair more is not
    expect(FrameFits(1000, 1000, { 200, 200, 200, 200 }), "60 percent exactly");
    expect(!FrameFits(1000, 1000, { 201, 200, 0, 0 }), "just under 60 percent");

    // Padding: the larger side, bottom, top
    const Padding pad = PaddingOf({ 10, 30, 46, 12 });
    expect(pad.side == 30 && pad.bottom == 12 && pad.top == 46, "padding takes the larger side");

    // Text escaping
    expect(EscapeRml("Game & <Co> \"x\" 'y'") == "Game &amp; &lt;Co&gt; &quot;x&quot; &#39;y&#39;", "markup escaped");
    expect(EscapeRml("a\nb\tc") == "a b c", "controls become spaces");
    expect(EscapeRml("caf\xc3\xa9") == "caf\xc3\xa9", "utf-8 kept");
    expect(EscapeRml("bad\xff" "x") == "bad?x", "stray byte becomes ?");
    expect(EscapeRml("cut\xc3") == "cut?", "half a character becomes ?");
    expect(EscapeRml("\xc3\xa9\xc3\xa9\xc3\xa9", 5) == "\xc3\xa9\xc3\xa9", "cut not inside a character");
    expect(EscapeRml(std::string(1000, 'a')).size() == 256, "default cut at 256");
    expect(EscapeRml("&&&&", 7) == "&amp;", "cut leaves no half entity");

    // Labels
    expect(VisibleLabel("Detail##a") == "Detail", "id suffix hidden");
    expect(VisibleLabel("A###b") == "A", "triple hash hidden");
    expect(VisibleLabel(nullptr).empty(), "null label");

    // Stamp keys
    States a, b;
    b.hover = true;
    expect(StampKey(Part::NavRow, a, 0, "x") != StampKey(Part::NavRow, b, 0, "x"), "state in key");
    expect(StampKey(Part::NavRow, a, 0, "x") != StampKey(Part::NavRow, a, 1, "x"), "colour mode in key");
    expect(StampKey(Part::NavRow, a, 0, "x") != StampKey(Part::Head, a, 0, "x"), "part in key");
    expect(StampKey(Part::NavRow, a, 0, "x") != StampKey(Part::NavRow, a, 0, "y"), "label in key");
    expect(StampKey(Part::NavRow, a, 0, "x", 100, 20) != StampKey(Part::NavRow, a, 0, "x", 120, 20) &&
               StampKey(Part::NavRow, a, 0, "x", 100, 20) != StampKey(Part::NavRow, a, 0, "x", 100, 22) &&
               StampKey(Part::NavRow, a, 0, "x", 100, 20) == StampKey(Part::NavRow, a, 0, "x", 100, 20),
           "size in key");
    States f1, f2;
    f1.fold = 1;
    f2.fold = 2;
    expect(StampKey(Part::Head, f1, 0, "x") != StampKey(Part::Head, f2, 0, "x"), "fold in key");

    // Cache: size and generation checks, eviction of the least recently used
    StampCache<int> cache(3);
    cache.Put("a", 1, 10, 10, 1, 1);
    cache.Put("b", 2, 10, 10, 1, 2);
    cache.Put("c", 3, 10, 10, 1, 3);
    expect(cache.Find("a", 10, 10, 1, 4) != nullptr, "found");
    cache.Put("d", 4, 10, 10, 1, 5); // b is the oldest now
    expect(cache.Size() == 3, "cap kept");
    expect(cache.Find("b", 10, 10, 1, 6) == nullptr, "least recently used went");
    expect(cache.Find("a", 10, 10, 1, 6) != nullptr, "recently used stayed");
    expect(cache.Find("a", 11, 10, 1, 7) == nullptr, "other width is a miss");
    expect(cache.Find("a", 10, 10, 1, 8) == nullptr, "a miss drops the entry");
    expect(cache.Find("c", 10, 10, 2, 9) == nullptr, "other generation is a miss");
    cache.Clear();
    expect(cache.Size() == 0, "cleared");

    StampCache<int> tiny(0);
    tiny.Put("a", 1, 1, 1, 1, 1);
    tiny.Put("b", 2, 1, 1, 1, 2);
    expect(tiny.Size() == 1, "cap of zero still keeps one");

    // Panes: clear background while the frame draws them, as before otherwise
    const Colour4 bg { 0.1f, 0.2f, 0.3f, 0.9f };
    expect(PaneColour(true, bg).w == 0.0f && PaneColour(true, bg).x == 0.1f, "framed pane is clear");
    expect(PaneColour(false, bg).w == 0.9f, "unframed pane keeps its colour");

    expect(kNavRowDp == 21.0f && kHeadDp == 22.0f, "row heights");

    // Control stamps: the size is part of the name
    ControlStates none, hot;
    hot.hover = true;
    expect(ControlKey(Control::Box, none, 0, 17, 17) == ControlKey(Control::Box, none, 0, 17, 17), "same control, same key");
    expect(ControlKey(Control::Track, none, 0, 100, 22) != ControlKey(Control::Track, none, 0, 140, 22), "width in key");
    expect(ControlKey(Control::Track, none, 0, 100, 22) != ControlKey(Control::Track, none, 0, 100, 26), "height in key");
    expect(ControlKey(Control::Track, none, 0, 100, 22) != ControlKey(Control::Bar, none, 0, 100, 22), "control in key");
    expect(ControlKey(Control::Button, none, 0, 80, 22) != ControlKey(Control::Button, hot, 0, 80, 22), "state in key");
    expect(ControlKey(Control::Button, none, 0, 80, 22) != ControlKey(Control::Button, none, 1, 80, 22), "colour mode in key");
    expect(ControlKey(Control::Button, none, 0, 80.01f, 22) == ControlKey(Control::Button, none, 0, 80.0f, 22),
           "a hair of width is the same stamp");

    // Two widths of one control live side by side in the cache: neither makes the other again
    StampCache<int> controls(16);
    const std::string narrow = ControlKey(Control::Track, none, 0, 100, 22), wide = ControlKey(Control::Track, none, 0, 140, 22);
    controls.Put(narrow, 1, 100, 22, 1, 1);
    controls.Put(wide, 2, 140, 22, 1, 1);
    expect(controls.Find(narrow, 100, 22, 1, 2) != nullptr && controls.Find(wide, 140, 22, 1, 2) != nullptr,
           "two widths both found");
    expect(controls.Size() == 2, "two widths, two stamps");

    // The number beside a slider: room, and the track that is left
    expect(ValueRoom(71, 30, 30, 30, 1.0f) == 0.0f, "under 72 dp the number goes over the track");
    expect(ValueRoom(72, 30, 30, 30, 1.0f) == 28.0f, "72 dp: the number, at most half less the gap");
    expect(ValueRoom(100, 30, 30, 30, 1.0f) == 30.0f, "72 to 120 dp: the measured number, no 44 dp floor");
    expect(ValueRoom(100, 30, 56, 30, 1.0f) == 42.0f, "...but at most half the frame less the gap");
    expect(ValueRoom(119, 20, 20, 20, 1.0f) == 20.0f, "119 dp has no floor");
    expect(ValueRoom(120, 20, 20, 20, 1.0f) == 44.0f, "120 dp has the 44 dp floor");
    expect(ValueRoom(100, 0.0f, 0.0f, 0.0f, 1.0f) == 0.0f, "no number, no room");
    expect(TrackWidth(100, 0.0f, 1.0f) == 100.0f, "no room: the track is the frame");
    expect(ValueRoom(130, 20, 20, 20, 1.0f) == 44.0f, "at least 44 dp");
    expect(ValueRoom(160, 20, 20, 20, 1.0f) == 48.0f, "160 dp: 30 % of the frame");
    expect(ValueRoom(260, 20, 20, 20, 1.0f) == 78.0f, "wide: 30 % of the frame, so a column of sliders ends together");
    expect(ValueRoom(600, 20, 20, 20, 1.0f) == 80.0f, "page-wide: the floor stops at 80 dp");
    expect(ValueRoom(260, 20, 90, 20, 1.0f) == 90.0f, "wide but a longer number still has its room");
    expect(ValueRoom(130, 20, 60, 30, 1.0f) == 57.0f, "the widest of min, max and now, at most half less the gap");
    expect(ValueRoom(260, 20, 20, 90, 1.0f) == 90.0f, "the present value can be the widest");
    expect(ValueRoom(130, 20, 90, 20, 1.0f) == 130.0f * 0.5f - 8.0f, "at most half the frame, less the gap");
    expect(ValueRoom(240, 20, 20, 20, 2.0f) == 88.0f, "120 dp exactly is wide enough (88 px at 2x)");
    expect(ValueRoom(239, 20, 20, 20, 2.0f) == 20.0f, "119.5 dp has no floor");
    expect(ValueRoom(143, 20, 20, 20, 2.0f) == 0.0f, "71.5 dp goes over the track");
    expect(ValueRoom(260, std::nanf(""), 20, 20, 1.0f) == 78.0f, "a NaN width counts as nothing");

    // Quick-lookup slots: good only for the same generation and while nothing was freed
    StampCache<int> slots(2);
    slots.Put("a", 1, 10, 10, 1, 1);
    const unsigned slotErased = slots.Erasures();
    expect(HotSlotValid(1, slotErased, 1, slots.Erasures()), "slot valid when nothing changed");
    expect(!HotSlotValid(1, slotErased, 2, slots.Erasures()), "scale / accent change = new generation: slot stale");
    slots.Put("b", 2, 10, 10, 1, 2);
    expect(HotSlotValid(1, slotErased, 1, slots.Erasures()), "adding frees nothing");
    expect(slots.Find("a", 10, 10, 2, 3) == nullptr, "an entry of an old generation is dropped");
    expect(!HotSlotValid(1, slotErased, 1, slots.Erasures()), "a dropped entry makes the slots stale");
    const unsigned afterDrop = slots.Erasures();
    slots.Put("c", 3, 10, 10, 2, 4);
    slots.Put("d", 4, 10, 10, 2, 5); // over the cap of 2: prunes the oldest
    expect(!HotSlotValid(1, afterDrop, 1, slots.Erasures()), "pruning makes the slots stale");
    const unsigned beforeClear = slots.Erasures();
    slots.Clear();
    expect(slots.Erasures() != beforeClear, "clearing counts");
    expect(TrackWidth(260, 44.0f, 1.0f) == 260.0f - 44.0f - 8.0f, "track = frame - room - gap");
    expect(TrackWidth(260, 78.0f, 1.0f) == TrackWidth(260, ValueRoom(260, 30, 40, 50, 1.0f), 1.0f), "same room, same track");
    expect(TrackWidth(260, ValueRoom(260, 20, 20, 20, 1.0f), 1.0f) > 130.0f, "the track keeps over half");

    // The filled part ends at the handle, inside the track
    expect(ProgressClip(150, 100, 300) == 150.0f, "clip at the handle");
    expect(ProgressClip(50, 100, 300) == 100.0f, "handle before the track: nothing");
    expect(ProgressClip(500, 100, 300) == 300.0f, "handle past the track: all of it");
    expect(ProgressClip(std::nanf(""), 100, 300) == 100.0f, "NaN: nothing");

    if (failures == 0)
        std::printf("theme_full_smoke: all passed\n");

    return failures == 0 ? 0 : 1;
}
