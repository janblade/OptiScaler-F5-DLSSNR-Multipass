#pragma once

#include "CompactView.h"
#include "FullMenu.h"
#include "FullRules.h"

#include <imgui/imgui.h>
#include <imgui/imgui_internal.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>

// The checkbox, sliders and buttons of a page in the theme's shapes (the full menu, Story 3 of the themed full menu).
// Each one is ImGui's own control with the same arguments and the same result: ids, the mouse, the keyboard, the
// gamepad and Ctrl+click typing are ImGui's. Only what it draws is the theme's: ImGui's own boxes and fills are made
// clear and the theme's shape is put over the same rectangle, from a stamp (CompactView::DrawControl). With the frame
// off, or when a stamp cannot be made, the call IS the ImGui call. The text of a control is always ImGui's.
namespace Ui
{
// False: every control here is plain ImGui (theme_preview's --controls plain)
inline bool themed = true;

inline bool Active() { return themed && FullMenu::Themed(); }

// Where the last themed slider put its track and its handle, for tools/theme_preview's checks
struct SliderSeen
{
    ImRect track, grab;
    float fillEnd = 0.0f; // where the filled part of the track ends
};

inline SliderSeen seen;

namespace detail
{
using FullRules::Control;
using FullRules::ControlStates;

// Pushes colours that make ImGui's own drawing of a control clear
class Clear
{
  public:
    explicit Clear(std::initializer_list<ImGuiCol> slots) : _count(static_cast<int>(slots.size()))
    {
        for (const ImGuiCol slot : slots)
            ImGui::PushStyleColor(slot, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
    }

    ~Clear() { ImGui::PopStyleColor(_count); }

    Clear(const Clear&) = delete;
    Clear& operator=(const Clear&) = delete;

  private:
    int _count;
};

// True when ImGui would skip the item at the cursor anyway (scrolled out of its window): nothing is made for it
inline bool Clipped(ImVec2 size)
{
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    return window->SkipItems || !ImRect(window->DC.CursorPos, window->DC.CursorPos + size).Overlaps(window->ClipRect);
}

inline ImVec2 Snap(ImVec2 at) { return { std::floor(at.x + 0.5f), std::floor(at.y + 0.5f) }; }

// True when the page pushed a text colour of its own (a warning): it is not the one the window started with
inline bool PageText(const ImVec4& now) { return std::memcmp(&now, &FullMenu::state.text, sizeof(ImVec4)) != 0; }

// The plain look for a stamp that could not be made after the control was already made invisible
inline void PlainFrame(ImDrawList* list, ImVec2 min, ImVec2 max, ImU32 fill)
{
    list->AddRectFilled(min, max, fill, ImGui::GetStyle().FrameRounding);
}

// ImGui's SliderScalar with the theme's track, filled part and handle. The mouse maps to the track only (the handle
// is under it), the number stands to the right of the track when the frame is wide enough.
inline bool Slider(const char* label, ImGuiDataType type, void* value, const void* lo, const void* hi,
                   const char* format, ImGuiSliderFlags flags)
{
    ImGuiWindow* window = ImGui::GetCurrentWindow();

    if (window->SkipItems)
        return false;

    ImGuiContext& g = *GImGui;
    const ImGuiStyle& style = g.Style;
    const ImGuiID id = window->GetID(label);
    const float width = ImGui::CalcItemWidth();
    const ImVec2 labelSize = ImGui::CalcTextSize(label, nullptr, true);
    const ImRect frame(window->DC.CursorPos,
                       window->DC.CursorPos + ImVec2(width, labelSize.y + style.FramePadding.y * 2.0f));
    const ImRect total(frame.Min,
                       frame.Max + ImVec2(labelSize.x > 0.0f ? style.ItemInnerSpacing.x + labelSize.x : 0.0f, 0.0f));
    const float scale = std::max(FullMenu::state.scale, 0.25f);

    if (format == nullptr)
        format = ImGui::DataTypeGetInfo(type)->PrintFmt;

    // How wide the number is at both ends and now, to give it room that does not change while the value does
    char text[64];
    const auto textWidth = [&](const void* data)
    {
        ImGui::DataTypeFormatString(text, IM_ARRAYSIZE(text), type, data, format);
        return ImGui::CalcTextSize(text).x;
    };
    const float room = FullRules::ValueRoom(width, textWidth(lo), textWidth(hi), textWidth(value), scale);
    const float trackWidth = FullRules::Quantize(FullRules::TrackWidth(width, room, scale));

    CompactView::ControlShape shape;

    if (!CompactView::ControlShapeOf(Control::Track, { trackWidth, 0.0f }, shape))
        return ImGui::SliderScalar(label, type, value, lo, hi, format, flags);

    // From here on it is ImGui::SliderScalar, step by step
    const bool inputAllowed = (flags & ImGuiSliderFlags_NoInput) == 0;
    ImGui::ItemSize(total, style.FramePadding.y);

    if (!ImGui::ItemAdd(total, id, &frame, inputAllowed ? ImGuiItemFlags_Inputable : 0))
        return false;

    const bool hovered = ImGui::ItemHoverable(frame, id, g.LastItemData.ItemFlags);
    bool typing = inputAllowed && ImGui::TempInputIsActive(id);

    if (!typing)
    {
        // A plain click on the number (right of the track) does nothing: ImGui would map it past the end to the
        // maximum. Ctrl+click typing works over the whole frame
        const float reach = std::floor(frame.Min.x + 0.5f) + trackWidth + FullRules::kGrabPadding;
        const bool onTrack = g.IO.MousePos.x <= reach;
        const bool clicked = hovered && (onTrack || g.IO.KeyCtrl) && ImGui::IsMouseClicked(0, ImGuiInputFlags_None, id);
        const bool makeActive = clicked || g.NavActivateId == id;

        if (makeActive && clicked)
            ImGui::SetKeyOwner(ImGuiKey_MouseLeft, id);

        if (makeActive && inputAllowed)
            if ((clicked && g.IO.KeyCtrl) ||
                (g.NavActivateId == id && (g.NavActivateFlags & ImGuiActivateFlags_PreferInput)))
                typing = true;

        if (makeActive)
            std::memcpy(&g.ActiveIdValueOnActivation, value, ImGui::DataTypeGetInfo(type)->Size);

        if (makeActive && !typing)
        {
            ImGui::SetActiveID(id, window);
            ImGui::SetFocusID(id, window);
            ImGui::FocusWindow(window);
            g.ActiveIdUsingNavDirMask |= (1 << ImGuiDir_Left) | (1 << ImGuiDir_Right);
        }
    }

    if (typing)
    {
        const bool clamp = (flags & ImGuiSliderFlags_ClampOnInput) != 0;
        return ImGui::TempInputScalar(frame, id, label, type, value, format, clamp ? lo : nullptr,
                                      clamp ? hi : nullptr);
    }

    // The track, left-aligned in the frame, and ImGui's own mapping of the mouse over it
    const ImVec2 trackMin = Snap(frame.Min);
    const ImRect behaviour({ trackMin.x - FullRules::kGrabPadding, frame.Min.y },
                           { trackMin.x + trackWidth + FullRules::kGrabPadding, frame.Max.y });
    ImGui::PushStyleVar(ImGuiStyleVar_GrabMinSize, std::max(shape.barWidth, 1.0f));
    ImRect grab;
    const bool changed = ImGui::SliderBehavior(behaviour, id, type, value, lo, hi, format, flags, &grab);
    ImGui::PopStyleVar();

    if (changed)
        ImGui::MarkItemEdited(id);

    seen.track = ImRect({ trackMin.x, frame.Min.y }, { trackMin.x + trackWidth, frame.Max.y });
    seen.grab = grab;

    const bool dragging = g.ActiveId == id;
    ControlStates states;
    states.hover = hovered || dragging;
    states.active = dragging;

    const ImVec2 want { trackWidth, 0.0f };
    const float top = std::floor(frame.Min.y + (frame.Max.y - frame.Min.y - shape.size.y) * 0.5f + 0.5f);
    ImDrawList* list = window->DrawList;
    const float trackMax = trackMin.x + trackWidth;
    const float handle = std::floor((grab.Min.x + grab.Max.x) * 0.5f - shape.barWidth * 0.5f + 0.5f);
    bool stamped = CompactView::DrawControl(Control::Track, states, want, { trackMin.x, top });

    if (stamped)
    {
        // Whole numbers: the fill goes by the value (empty at the smallest, full at the largest); ImGui's handle of a
        // short range is wide and would leave a gap. The handle still follows the mouse.
        float fillEnd = FullRules::ProgressClip(handle, trackMin.x, trackMax);

        if (type == ImGuiDataType_S32)
        {
            const int low = *static_cast<const int*>(lo), high = *static_cast<const int*>(hi);
            const double span = static_cast<double>(high) - static_cast<double>(low);

            if (span > 0.0)
            {
                const double t =
                    std::clamp((static_cast<double>(*static_cast<const int*>(value)) - low) / span, 0.0, 1.0);
                fillEnd = trackMin.x + static_cast<float>(t) * trackWidth;
            }
        }

        seen.fillEnd = fillEnd;
        list->PushClipRect({ trackMin.x, frame.Min.y - 1024.0f }, { fillEnd, frame.Max.y + 1024.0f }, true);
        stamped = CompactView::DrawControl(Control::Progress, states, want, { trackMin.x, top });
        list->PopClipRect();
    }

    if (stamped)
        stamped = CompactView::DrawControl(Control::Bar, states, want, { handle - shape.barLeft, top });

    if (!stamped)
    {
        // The stamp of this state could not be made: ImGui's own look, in the colours it would have used
        list->AddRectFilled(frame.Min, { trackMax, frame.Max.y },
                            ImGui::GetColorU32(dragging  ? ImGuiCol_FrameBgActive
                                               : hovered ? ImGuiCol_FrameBgHovered
                                                         : ImGuiCol_FrameBg),
                            style.FrameRounding);

        if (grab.Max.x > grab.Min.x)
            list->AddRectFilled(grab.Min, grab.Max,
                                ImGui::GetColorU32(dragging ? ImGuiCol_SliderGrabActive : ImGuiCol_SliderGrab),
                                style.GrabRounding);
    }

    // The number
    const char* end = text + ImGui::DataTypeFormatString(text, IM_ARRAYSIZE(text), type, value, format);

    if (room > 0.0f)
    {
        // Left-aligned, right after the gap: the number does not run into the label
        ImGui::RenderTextClipped({ trackMax + FullRules::kValueGapDp * scale, frame.Min.y }, frame.Max, text, end,
                                 nullptr, ImVec2(0.0f, 0.5f));
    }
    else
    {
        // Over the track, drawn last; where the handle would hide it a plate of the frame colour goes behind it
        const ImVec2 size = ImGui::CalcTextSize(text, end);
        const ImVec2 at { std::floor((frame.Min.x + trackMax - size.x) * 0.5f + 0.5f),
                          std::floor((frame.Min.y + frame.Max.y - size.y) * 0.5f + 0.5f) };

        if (at.x < handle + shape.barWidth && at.x + size.x > handle)
        {
            ImVec4 plate = style.Colors[ImGuiCol_FrameBg];
            plate.w = std::max(plate.w, 0.85f);
            list->AddRectFilled({ at.x - 2.0f * scale, at.y - 1.0f },
                                { at.x + size.x + 2.0f * scale, at.y + size.y + 1.0f }, ImGui::GetColorU32(plate),
                                style.FrameRounding);
        }

        ImGui::RenderTextClipped(frame.Min, { trackMax, frame.Max.y }, text, end, &size, ImVec2(0.5f, 0.5f));
    }

    ImGui::RenderNavCursor(frame, id);

    if (labelSize.x > 0.0f)
        ImGui::RenderText({ frame.Max.x + style.ItemInnerSpacing.x, frame.Min.y + style.FramePadding.y }, label);

    IMGUI_TEST_ENGINE_ITEM_INFO(id, label,
                                g.LastItemData.StatusFlags | (inputAllowed ? ImGuiItemStatusFlags_Inputable : 0));
    return changed;
}

// Button and SmallButton: ImGui's call with its fill and text clear, the theme's shape over the item, the label drawn
// again in the theme's colour for the state
inline bool ThemedButton(const char* label, ImVec2 sizeArg, bool isSmall, bool chosen)
{
    const ImGuiStyle& style = ImGui::GetStyle();
    const ImVec2 labelSize = ImGui::CalcTextSize(label, nullptr, true);
    // The theme's shapes (cut corners, frames) need a little more room at the sides than ImGui's plain button
    const float scale = std::max(FullMenu::state.scale, 0.25f);
    // ...only when the width is the label's: a width the page chose stays as it is
    const ImVec2 pad { style.FramePadding.x + (sizeArg.x == 0.0f ? 3.0f * scale : 0.0f),
                       isSmall ? 0.0f : style.FramePadding.y };
    const ImVec2 size = ImGui::CalcItemSize(sizeArg, labelSize.x + pad.x * 2.0f, labelSize.y + pad.y * 2.0f);
    CompactView::ControlShape shape;

    if (ImGui::GetCurrentWindow()->SkipItems || !CompactView::ControlShapeOf(Control::Button, size, shape))
        return isSmall ? ImGui::SmallButton(label) : ImGui::Button(label, sizeArg);

    const ImU32 fills[3] = { ImGui::GetColorU32(ImGuiCol_Button), ImGui::GetColorU32(ImGuiCol_ButtonHovered),
                             ImGui::GetColorU32(ImGuiCol_ButtonActive) };
    // The text colour as the page set it, not yet multiplied by the style's alpha (drawing multiplies it once). The
    // theme's colour wins unless the page pushed a text colour of its own (greyed, a warning)
    const ImVec4 pushed = ImGui::GetStyleColorVec4(ImGuiCol_Text);
    const bool pageColour = PageText(pushed);
    bool pressed;

    {
        const Clear clear(
            { ImGuiCol_Button, ImGuiCol_ButtonHovered, ImGuiCol_ButtonActive, ImGuiCol_Text, ImGuiCol_Border });
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, { pad.x, style.FramePadding.y });
        pressed = isSmall ? ImGui::SmallButton(label) : ImGui::Button(label, sizeArg);
        ImGui::PopStyleVar();
    }

    if (ImGui::GetCurrentWindow()->SkipItems || !(ImGui::GetItemRectMax().x > ImGui::GetItemRectMin().x))
        return pressed;

    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();
    const ImGuiID id = ImGui::GetItemID();
    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive() && hovered;
    ControlStates states;
    states.on = chosen;
    states.hover = hovered;
    states.active = held;
    ImDrawList* list = ImGui::GetWindowDrawList();
    CompactView::ControlShape drawn;
    ImVec4 colour = pushed;

    if (CompactView::DrawControl(Control::Button, states, { max.x - min.x, max.y - min.y }, min, &drawn))
    {
        if (!pageColour && (drawn.text & IM_COL32_A_MASK) != 0)
            colour = ImGui::ColorConvertU32ToFloat4(drawn.text);
    }
    else
        PlainFrame(list, min, max, fills[held ? 2 : (hovered || chosen) ? 1 : 0]);

    // The label, as ImGui's button places it, in the colour of the theme's state
    {
        const ImRect whole(min, max);
        ImGui::PushStyleColor(ImGuiCol_Text, colour);
        ImGui::RenderTextClipped({ min.x + pad.x, min.y + pad.y }, { max.x - pad.x, max.y - pad.y }, label, nullptr,
                                 &labelSize, style.ButtonTextAlign, &whole);
        ImGui::PopStyleColor();
    }

    ImGui::RenderNavCursor(ImRect(min, max), id);
    return pressed;
}

// ImGui's own height for a popup of `items` rows
inline float PopupHeight(int items)
{
    if (items <= 0)
        return FLT_MAX;

    const ImGuiStyle& style = ImGui::GetStyle();
    return ImGui::GetTextLineHeightWithSpacing() * items - style.ItemSpacing.y + style.WindowPadding.y * 2.0f;
}

// The theme's box for a list or a text field, drawn under what ImGui draws for the item at `bb`. The control behind it
// is ImGui's: its colours are made clear while it draws. False: nothing was drawn (draw ImGui's own).
inline bool PreDraw(Control control, ImRect bb, ImGuiID id, bool open, CompactView::ControlShape& drawn)
{
    ImGuiContext& g = *GImGui;
    ControlStates states;
    // A greyed control does not light up under the mouse
    const bool disabled = (g.CurrentItemFlags & ImGuiItemFlags_Disabled) != 0;
    states.hover = !disabled && ImGui::IsMouseHoveringRect(bb.Min, bb.Max) && ImGui::IsWindowHovered() &&
                   (g.ActiveId == 0 || g.ActiveId == id);
    states.active = !disabled && (open || g.ActiveId == id);
    return CompactView::DrawControl(control, states, { bb.GetWidth(), bb.GetHeight() }, bb.Min, &drawn);
}

// The colour a theme's text has in a box, unless the page pushed a text colour of its own
inline ImVec4 BoxText(const CompactView::ControlShape& drawn)
{
    const ImVec4 pushed = ImGui::GetStyleColorVec4(ImGuiCol_Text);

    if (!PageText(pushed) && (drawn.text & IM_COL32_A_MASK) != 0)
        return ImGui::ColorConvertU32ToFloat4(drawn.text);

    return pushed;
}

// The rectangle ImGui gives an item of the width the page set: the cursor, the item width, one frame tall
inline ImRect FrameAtCursor()
{
    const ImGuiStyle& style = ImGui::GetStyle();
    ImGuiWindow* window = ImGui::GetCurrentWindow();
    return ImRect(window->DC.CursorPos,
                  window->DC.CursorPos +
                      ImVec2(ImGui::CalcItemWidth(), ImGui::GetTextLineHeight() + style.FramePadding.y * 2.0f));
}

// True when the item at the cursor cannot be themed this frame (frame off, scrolled out, no stamp)
inline bool NoBox(ImRect bb)
{
    if (!Active() || ImGui::GetCurrentWindow()->SkipItems || !(bb.GetWidth() >= 2.0f) || Clipped(bb.GetSize()))
        return true;

    CompactView::ControlShape shape;
    return !CompactView::ControlShapeOf(Control::Select, { bb.GetWidth(), bb.GetHeight() }, shape);
}
} // namespace detail

inline bool Checkbox(const char* label, bool* v)
{
    using detail::Control;
    using detail::ControlStates;

    if (!Active() || detail::Clipped({ ImGui::GetFrameHeight(), ImGui::GetFrameHeight() }))
        return ImGui::Checkbox(label, v);

    CompactView::ControlShape shape;

    if (!CompactView::ControlShapeOf(Control::Box, { 0.0f, 0.0f }, shape))
        return ImGui::Checkbox(label, v);

    ImGuiContext& g = *GImGui;
    const ImGuiStyle& style = g.Style;
    const float square = ImGui::GetFrameHeight();
    const bool mixed = (g.CurrentItemFlags & ImGuiItemFlags_MixedValue) != 0;
    const ImU32 fill = ImGui::GetColorU32(ImGuiCol_FrameBg), mark = ImGui::GetColorU32(ImGuiCol_CheckMark);
    bool pressed;

    {
        // A box wider than the square (a switch) takes its extra width out of the gap before the text
        const detail::Clear clear(
            { ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_CheckMark, ImGuiCol_Border });
        ImGui::PushStyleVar(
            ImGuiStyleVar_ItemInnerSpacing,
            { style.ItemInnerSpacing.x + std::max(0.0f, std::ceil(shape.size.x) - square), style.ItemInnerSpacing.y });
        pressed = ImGui::Checkbox(label, v);
        ImGui::PopStyleVar();
    }

    const ImVec2 min = ImGui::GetItemRectMin(), max = ImGui::GetItemRectMax();

    if (!(max.x > min.x))
        return pressed;

    const bool hovered = ImGui::IsItemHovered(), held = ImGui::IsItemActive() && hovered;
    ControlStates states;
    states.on = *v && !mixed;
    states.hover = hovered;
    states.active = held;
    // Centred on the square; a box wider than the square (a switch) starts at the item's left edge instead
    const float left = shape.size.x > square ? 0.0f : (square - shape.size.x) * 0.5f;
    const ImVec2 at = detail::Snap({ min.x + left, min.y + (square - shape.size.y) * 0.5f });
    ImDrawList* list = ImGui::GetWindowDrawList();

    if (!CompactView::DrawControl(Control::Box, states, { 0.0f, 0.0f }, at))
    {
        detail::PlainFrame(list, min, { min.x + square, min.y + square }, fill);

        if (*v && !mixed)
            ImGui::RenderCheckMark(list, { min.x + square * 0.2f, min.y + square * 0.2f }, mark, square * 0.6f);
    }

    // A mixed value keeps ImGui's plain mark, in the checkmark colour
    if (mixed)
    {
        const float pad = std::max(1.0f, std::floor(square / 3.6f));
        list->AddRectFilled({ min.x + pad, min.y + pad }, { min.x + square - pad, min.y + square - pad }, mark,
                            style.FrameRounding);
    }

    ImGui::RenderNavCursor(ImRect(min, max), ImGui::GetItemID());
    return pressed;
}

inline bool SliderFloat(const char* label, float* v, float vMin, float vMax, const char* format = "%.3f",
                        ImGuiSliderFlags flags = 0)
{
    if (!Active() || detail::Clipped({ ImGui::CalcItemWidth(), ImGui::GetFrameHeight() }))
        return ImGui::SliderFloat(label, v, vMin, vMax, format, flags);

    return detail::Slider(label, ImGuiDataType_Float, v, &vMin, &vMax, format, flags);
}

inline bool SliderInt(const char* label, int* v, int vMin, int vMax, const char* format = "%d",
                      ImGuiSliderFlags flags = 0)
{
    if (!Active() || detail::Clipped({ ImGui::CalcItemWidth(), ImGui::GetFrameHeight() }))
        return ImGui::SliderInt(label, v, vMin, vMax, format, flags);

    return detail::Slider(label, ImGuiDataType_S32, v, &vMin, &vMax, format, flags);
}

// `chosen`: the picked one of a row of choices, in the theme's "on" look (the plain look is the page's own colours)
inline bool Button(const char* label, const ImVec2& size = ImVec2(0.0f, 0.0f), bool chosen = false)
{
    if (!Active() || detail::Clipped({ std::max(size.x, 1.0f), std::max(size.y, ImGui::GetFrameHeight()) }))
        return ImGui::Button(label, size);

    return detail::ThemedButton(label, size, false, chosen);
}

inline bool BeginCombo(const char* label, const char* preview, ImGuiComboFlags flags = 0)
{
    using detail::Control;
    constexpr ImGuiComboFlags plain = ImGuiComboFlags_NoArrowButton | ImGuiComboFlags_NoPreview |
                                      ImGuiComboFlags_WidthFitPreview | ImGuiComboFlags_CustomPreview;
    const ImRect bb = detail::FrameAtCursor();

    if ((flags & plain) != 0 || detail::NoBox(bb))
        return ImGui::BeginCombo(label, preview, flags);

    const ImGuiStyle& style = ImGui::GetStyle();
    const ImGuiID id = ImGui::GetCurrentWindow()->GetID(label);
    const bool open = ImGui::IsPopupOpen(ImHashStr("##ComboPopup", 0, id), ImGuiPopupFlags_None);
    CompactView::ControlShape drawn;

    if (!detail::PreDraw(Control::Select, bb, id, open, drawn))
        return ImGui::BeginCombo(label, preview, flags);

    // The preview text, clear of the theme's arrow
    if (preview != nullptr)
    {
        const float scale = std::max(FullMenu::state.scale, 0.25f);
        ImGui::PushStyleColor(ImGuiCol_Text, detail::BoxText(drawn));
        ImGui::RenderTextClipped(
            { bb.Min.x + style.FramePadding.x + 2.0f * scale, bb.Min.y + style.FramePadding.y },
            { bb.Min.x + std::max(drawn.barLeft - 8.0f * scale, style.FramePadding.x * 2.0f), bb.Max.y }, preview,
            nullptr, nullptr);
        ImGui::PopStyleColor();
    }

    // ImGui's own item on top: no arrow, no preview, no fill, no border. The border goes by its size, not its colour:
    // the popup opens inside this call and draws its own border in that colour.
    const detail::Clear clear({ ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive });
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    const bool opened = ImGui::BeginCombo(label, nullptr, flags | ImGuiComboFlags_NoArrowButton);
    ImGui::PopStyleVar();
    return opened;
}

// ImGui's Combo over a getter, with the themed box
inline bool Combo(const char* label, int* current, const char* (*getter)(void*, int), void* user, int count,
                  int maxItems = -1)
{
    ImGuiContext& g = *GImGui;
    const char* preview = (*current >= 0 && *current < count) ? getter(user, *current) : nullptr;

    if (maxItems != -1 && !(g.NextWindowData.HasFlags & ImGuiNextWindowDataFlags_HasSizeConstraint))
        ImGui::SetNextWindowSizeConstraints(ImVec2(0, 0), ImVec2(FLT_MAX, detail::PopupHeight(maxItems)));

    if (!BeginCombo(label, preview, ImGuiComboFlags_None))
        return false;

    bool changed = false;

    for (int i = 0; i < count; i++)
    {
        ImGui::PushID(i);
        const bool selected = i == *current;
        const char* text = getter(user, i);

        // ImGui 1.92: choosing the item that is already chosen is not a change
        if (ImGui::Selectable(text != nullptr ? text : "*Unknown item*", selected) && *current != i)
        {
            changed = true;
            *current = i;
        }

        if (selected)
            ImGui::SetItemDefaultFocus();

        ImGui::PopID();
    }

    ImGui::EndCombo();

    if (changed)
        ImGui::MarkItemEdited(g.LastItemData.ID);

    return changed;
}

inline bool Combo(const char* label, int* current, const char* const items[], int count, int maxItems = -1)
{
    if (!Active())
        return ImGui::Combo(label, current, items, count, maxItems);

    return Combo(
        label, current, [](void* data, int i) { return static_cast<const char* const*>(data)[i]; },
        const_cast<char**>(reinterpret_cast<const char* const*>(items)), count, maxItems);
}

inline bool Combo(const char* label, int* current, const char* itemsSeparatedByZeros, int maxItems = -1)
{
    if (!Active())
        return ImGui::Combo(label, current, itemsSeparatedByZeros, maxItems);

    int count = 0;

    for (const char* p = itemsSeparatedByZeros; *p != 0; p += std::strlen(p) + 1)
        count++;

    return Combo(
        label, current,
        [](void* data, int i)
        {
            const char* p = static_cast<const char*>(data);

            for (; i > 0 && *p != 0; i--)
                p += std::strlen(p) + 1;

            return p;
        },
        const_cast<char*>(itemsSeparatedByZeros), count, maxItems);
}

// The theme's box under a text field of ImGui's own
inline bool InputText(const char* label, char* buf, size_t size, ImGuiInputTextFlags flags = 0,
                      ImGuiInputTextCallback callback = nullptr, void* userData = nullptr)
{
    const ImRect bb = detail::FrameAtCursor();
    CompactView::ControlShape drawn;

    if ((flags & ImGuiInputTextFlags_Multiline) != 0 || detail::NoBox(bb) ||
        !detail::PreDraw(detail::Control::Field, bb, ImGui::GetCurrentWindow()->GetID(label), false, drawn))
        return ImGui::InputText(label, buf, size, flags, callback, userData);

    const detail::Clear clear({ ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_Border });
    return ImGui::InputText(label, buf, size, flags, callback, userData);
}

inline bool InputTextWithHint(const char* label, const char* hint, char* buf, size_t size,
                              ImGuiInputTextFlags flags = 0, ImGuiInputTextCallback callback = nullptr,
                              void* userData = nullptr)
{
    const ImRect bb = detail::FrameAtCursor();
    CompactView::ControlShape drawn;

    if ((flags & ImGuiInputTextFlags_Multiline) != 0 || detail::NoBox(bb) ||
        !detail::PreDraw(detail::Control::Field, bb, ImGui::GetCurrentWindow()->GetID(label), false, drawn))
        return ImGui::InputTextWithHint(label, hint, buf, size, flags, callback, userData);

    const detail::Clear clear({ ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_Border });
    return ImGui::InputTextWithHint(label, hint, buf, size, flags, callback, userData);
}

// With steps the +/- buttons are ImGui's; with step 0 it is a plain text field
inline bool InputInt(const char* label, int* v, int step = 1, int stepFast = 100, ImGuiInputTextFlags flags = 0)
{
    const ImRect bb = detail::FrameAtCursor();
    CompactView::ControlShape drawn;

    if (step > 0 || detail::NoBox(bb) ||
        !detail::PreDraw(detail::Control::Field, bb, ImGui::GetCurrentWindow()->GetID(label), false, drawn))
        return ImGui::InputInt(label, v, step, stepFast, flags);

    const detail::Clear clear({ ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_Border });
    return ImGui::InputInt(label, v, step, stepFast, flags);
}

inline bool InputFloat(const char* label, float* v, float step = 0.0f, float stepFast = 0.0f,
                       const char* format = "%.3f", ImGuiInputTextFlags flags = 0)
{
    const ImRect bb = detail::FrameAtCursor();
    CompactView::ControlShape drawn;

    if (step > 0.0f || detail::NoBox(bb) ||
        !detail::PreDraw(detail::Control::Field, bb, ImGui::GetCurrentWindow()->GetID(label), false, drawn))
        return ImGui::InputFloat(label, v, step, stepFast, format, flags);

    const detail::Clear clear({ ImGuiCol_FrameBg, ImGuiCol_FrameBgHovered, ImGuiCol_FrameBgActive, ImGuiCol_Border });
    return ImGui::InputFloat(label, v, step, stepFast, format, flags);
}

// The width a button with no width of its own gets: ImGui's with the frame off, the theme's with it on. For pages that
// place buttons by their width (right-aligned rows, "does it fit" tests).
inline float ButtonWidth(const char* label)
{
    const float width = ImGui::CalcTextSize(label, nullptr, true).x + ImGui::GetStyle().FramePadding.x * 2.0f;
    return Active() ? width + 6.0f * std::max(FullMenu::state.scale, 0.25f) : width;
}

inline bool SmallButton(const char* label, bool chosen = false)
{
    if (!Active() || detail::Clipped({ 1.0f, ImGui::GetTextLineHeight() }))
        return ImGui::SmallButton(label);

    return detail::ThemedButton(label, ImVec2(0.0f, 0.0f), true, chosen);
}
} // namespace Ui
