#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <string>

// Rules of the themed full menu with no ImGui, RmlUi or Windows in them (tests/theme_full_smoke.cpp).
namespace FullRules
{
constexpr float kMostWindow = 4096.0f; // px on a side; a bigger window gets no frame
constexpr float kLeastContent = 0.6f;  // of the window, what the frame's insets must leave for the pages

struct Insets
{
    float left = 0.0f, right = 0.0f, top = 0.0f, bottom = 0.0f; // px, from the window's edges to #full-content
};

// Whether a window of this size can wear the theme's frame: it is not huge, the content box is inside it, and the
// insets leave at least 60 % of the window in both directions (a theme must not eat the pages).
inline bool FrameFits(float width, float height, const Insets& in)
{
    if (!(width >= 1.0f && height >= 1.0f) || width > kMostWindow || height > kMostWindow)
        return false;

    if (!(in.left >= 0.0f && in.right >= 0.0f && in.top >= 0.0f && in.bottom >= 0.0f))
        return false;

    const float w = width - in.left - in.right, h = height - in.top - in.bottom;
    return w >= width * kLeastContent && h >= height * kLeastContent;
}

// What goes into ImGui's window padding: one value for both sides (the larger), the bottom inset, and the top inset
// as a start for the cursor
struct Padding
{
    float side = 0.0f, bottom = 0.0f, top = 0.0f;
};

inline Padding PaddingOf(const Insets& in) { return { std::max(in.left, in.right), in.bottom, in.top }; }

// Text for an RML element: the characters RML reads as markup are written out, controls become spaces, bytes that are
// not UTF-8 become '?'. A game's name can be anything. Cut at `most` bytes, not inside a character.
inline std::string EscapeRml(const std::string& text, size_t most = 256)
{
    std::string out;

    for (size_t i = 0; i < text.size() && out.size() < most;)
    {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        size_t length = 1;

        if (c >= 0xc2 && c <= 0xdf)
            length = 2;
        else if (c >= 0xe0 && c <= 0xef)
            length = 3;
        else if (c >= 0xf0 && c <= 0xf4)
            length = 4;
        else if (c >= 0x80)
        {
            out += '?';
            i++;
            continue;
        }

        bool valid = i + length <= text.size();

        for (size_t k = 1; valid && k < length; k++)
            valid = (static_cast<unsigned char>(text[i + k]) & 0xc0) == 0x80;

        if (!valid)
        {
            out += '?';
            i++;
            continue;
        }

        std::string piece;

        if (length > 1)
            piece.assign(text, i, length);
        else if (c < 0x20 || c == 0x7f)
            piece = " ";
        else if (c == '&')
            piece = "&amp;";
        else if (c == '<')
            piece = "&lt;";
        else if (c == '>')
            piece = "&gt;";
        else if (c == '"')
            piece = "&quot;";
        else if (c == '\'')
            piece = "&#39;";
        else
            piece = std::string(1, static_cast<char>(c));

        if (out.size() + piece.size() > most) // never half an entity or half a character
            break;

        out += piece;
        i += length;
    }

    return out;
}

// The label a page gave an item: ImGui's "##id" and "###id" suffixes never show
inline std::string VisibleLabel(const char* label)
{
    std::string text = label != nullptr ? label : "";

    if (const size_t at = text.find("##"); at != std::string::npos)
        text.resize(at);

    return text;
}

enum class Part : unsigned char
{
    NavRow,
    Head
};

struct States
{
    bool on = false; // the picked page; an open card header
    bool hover = false;
    bool active = false; // pressed
    bool indent = false; // a page inside the Neural Rendering group
    int fold = 0;        // 0 none, 1 shut, 2 open: the arrow of a group
};

// One name for one stamp: the part, its look, the colour mode (the HDR mapping bakes into it), the size and the text.
// The size is in the key because the cache gives back nothing for a size it was not made for: two rows of the same
// text at two widths would make each other again every frame.
inline std::string StampKey(Part part, const States& s, int colourMode, const std::string& label, float width = 0.0f,
                            float height = 0.0f)
{
    std::string key;
    key += part == Part::NavRow ? 'n' : 'h';
    key += s.on ? '1' : '0';
    key += s.hover ? '1' : '0';
    key += s.active ? '1' : '0';
    key += s.indent ? '1' : '0';
    key += static_cast<char>('0' + std::clamp(s.fold, 0, 2));
    key += std::to_string(colourMode);
    key += '|';
    key += std::to_string(std::lround(width * 8.0f));
    key += 'x';
    key += std::to_string(std::lround(height * 8.0f));
    key += '|';
    key += label;
    return key;
}

// Stamps by key: one per part + state + text. A stamp made for another size or another generation (a new theme, scale,
// colour mode, a texture that was freed) is not given back, so it is made again in its place; at most `cap` are kept,
// the one used longest ago goes first.
template <class Value> class StampCache
{
  public:
    explicit StampCache(size_t cap = 512) : _cap(cap) {}

    // Null when there is none that fits. `now` is any number that grows with every use (the frame count).
    Value* Find(const std::string& key, float width, float height, unsigned generation, uint64_t now)
    {
        const auto it = _entries.find(key);

        if (it == _entries.end())
            return nullptr;

        Entry& e = it->second;

        if (e.generation != generation || e.width != width || e.height != height)
        {
            _entries.erase(it);
            ++_erased;
            return nullptr;
        }

        e.used = now;
        return &e.value;
    }

    Value& Put(const std::string& key, Value&& value, float width, float height, unsigned generation, uint64_t now)
    {
        if (_entries.erase(key) != 0)
            ++_erased;

        while (_entries.size() >= std::max<size_t>(_cap, 1))
        {
            auto oldest = _entries.begin();

            for (auto it = _entries.begin(); it != _entries.end(); ++it)
                if (it->second.used < oldest->second.used)
                    oldest = it;

            _entries.erase(oldest);
            ++_erased;
        }

        Entry& e = _entries[key];
        e.value = std::move(value);
        e.width = width;
        e.height = height;
        e.generation = generation;
        e.used = now;
        return e.value;
    }

    // Marks a stamp used now without looking at its size (the caller knows it fits)
    void Touch(const std::string& key, uint64_t now)
    {
        if (const auto it = _entries.find(key); it != _entries.end())
            it->second.used = now;
    }

    void Clear()
    {
        if (!_entries.empty())
            ++_erased;
        _entries.clear();
    }
    size_t Size() const { return _entries.size(); }

    // Counts every time an entry was freed (dropped, replaced, pruned, cleared): a pointer given out earlier is good
    // only while this number is the same
    unsigned Erasures() const { return _erased; }

  private:
    struct Entry
    {
        Value value {};
        float width = 0.0f, height = 0.0f;
        unsigned generation = 0;
        uint64_t used = 0;
    };

    std::map<std::string, Entry> _entries;
    size_t _cap;
    unsigned _erased = 0;
};

// A quick-lookup slot (a stamp found a moment ago) may be used again only for the same generation (scale, accent,
// colours, theme) and while the cache has freed nothing since
inline bool HotSlotValid(unsigned slotGeneration, unsigned slotErasures, unsigned generation, unsigned erasures)
{
    return slotGeneration == generation && slotErasures == erasures;
}

// The colour of a pane's own background and border (the page list, the page): clear while the theme draws the pane's
// shape behind it, today's colour otherwise. rgba as the four floats of an ImVec4.
struct Colour4
{
    float x = 0.0f, y = 0.0f, z = 0.0f, w = 0.0f;
};

inline Colour4 PaneColour(bool framed, Colour4 today)
{
    return framed ? Colour4 { today.x, today.y, today.z, 0.0f } : today;
}

// ---- The controls of a page (checkbox, slider, button): shapes only, their text stays ImGui's ----

enum class Control : unsigned char
{
    Box,      // the square of a checkbox, at the theme's own size
    Track,    // a slider's track
    Progress, // its filled part, made for the full track and clipped at the handle
    Bar,      // its handle, made at the start of the track and moved to where the handle is
    Button,   // a button; `on` = the chosen one of a row of choices
    Select,   // the closed box of a list, with its arrow; `hover`, and `active` while its popup is open
    Field     // the same box without the arrow: a text field
};

struct ControlStates
{
    bool on = false; // a checked box
    bool hover = false;
    bool active = false; // pressed, or a slider being dragged
};

// A size as the stamps know it: whole eighths of a pixel, so that the same control always finds its stamp
inline float Quantize(float px) { return std::floor(px * 8.0f + 0.5f) / 8.0f; }

// One name for one control stamp. The SIZE IS IN THE KEY: the cache gives back nothing for a size it was not made for,
// so two widths under one name would make each other again every frame.
inline std::string ControlKey(Control control, const ControlStates& s, int colourMode, float width, float height)
{
    std::string key = "c";
    key += static_cast<char>('0' + static_cast<int>(control));
    key += s.on ? '1' : '0';
    key += s.hover ? '1' : '0';
    key += s.active ? '1' : '0';
    key += std::to_string(colourMode);
    key += '|';
    key += std::to_string(std::lround(Quantize(width) * 8.0f));
    key += 'x';
    key += std::to_string(std::lround(Quantize(height) * 8.0f));
    return key;
}

constexpr float kValueGapDp = 8.0f;       // between a slider's track and its number
constexpr float kLeastValueDp = 44.0f;    // the number's room in a wide slider is never smaller
constexpr float kOverTrackDp = 72.0f;     // under this frame width the number goes over the track
constexpr float kNarrowSliderDp = 120.0f; // under this the room is the measured number, without the 44 dp floor
constexpr float kWideSliderDp = 160.0f;   // from this the floor is 30 % of the frame, so a column's tracks end together
constexpr float kWideRoomShare = 0.30f;
constexpr float kMostFloorDp = 80.0f; // ...but no more than this: a page-wide slider keeps its number near its label
constexpr float kGrabPadding = 2.0f;  // px, ImGui's own padding at both ends of a slider's range

// Room (px) for a slider's number to the right of its track, or 0 for "over the track". `textMin`, `textMax` and
// `textNow` are the widths of the number at the smallest, the largest and the present value: the track does not move
// while the value does. Frames of 160 dp and more: at least 30 % of the frame (so the tracks of a column end at one
// place), 120 dp and more: at least 44 dp; 72 to 120 dp: the widest number only; both at most
// what leaves the track half of the frame. Under 72 dp: over the track.
inline float ValueRoom(float frameWidth, float textMin, float textMax, float textNow, float scale)
{
    if (!(frameWidth >= kOverTrackDp * scale))
        return 0.0f;

    const float gap = kValueGapDp * scale;
    const auto clean = [](float width) { return width > 0.0f ? width : 0.0f; }; // a NaN is nothing
    const float widest = std::max({ clean(textMin), clean(textMax), clean(textNow) });
    float floorRoom = frameWidth >= kNarrowSliderDp * scale ? kLeastValueDp * scale : 0.0f;

    if (frameWidth >= kWideSliderDp * scale)
        floorRoom = std::max(floorRoom, std::min(frameWidth * kWideRoomShare, kMostFloorDp * scale));

    return std::min(std::max(widest, floorRoom), frameWidth * 0.5f - gap);
}

// The track's width: the frame without the number's room and the gap; the whole frame when the number goes over it
inline float TrackWidth(float frameWidth, float room, float scale)
{
    return room > 0.0f ? frameWidth - room - kValueGapDp * scale : frameWidth;
}

// Where the filled part of a slider ends: at the handle's near edge, never outside the track
inline float ProgressClip(float grabMinX, float trackMinX, float trackMaxX)
{
    if (!(grabMinX >= trackMinX))
        return trackMinX; // also a NaN

    return std::min(grabMinX, trackMaxX);
}
// Size of a row of the page list: about 21 dp
constexpr float kNavRowDp = 21.0f;
constexpr float kHeadDp = 22.0f;
} // namespace FullRules
