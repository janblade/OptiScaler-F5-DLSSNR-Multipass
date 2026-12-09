# Themes for the Compact view and the full menu

A theme changes how OptiScaler's small panel (the Compact view) and, when "Use theme in full menu" is on, the full menu
look. It never changes what the controls do. A theme is a folder in `themes/` (or in `Optiscaler/themes/` next to the
game):

```
my-theme/
  theme.ini     name, author, version, licence, api = 1
  theme.rcss    colours and shapes
  images/       pictures the shapes use (PNG, SVG)
  fonts/        fonts, each with its licence text
```

Tech is loaded under every theme. Leave out what should stay as Tech has it. Only the look is yours: sizes of rows and
the layout come from OptiScaler. In the source repository (`tools/theme`), `python tools/theme/theme.py check my-theme` finds mistakes and
`tools/theme/GUIDE.md` is the step by step guide; neither is in the package.

A button, checkbox, slider or list (`.btn`, `.check`, `select`, `input.range` and their parts) cannot draw an SVG: the
theme is refused with a message. Use drawn shapes (frame, glow) or a PNG there. Other elements may use SVG.

## 1. Colours

Eleven colours in `body { --name: #rrggbb; }`: `bg`, `text`, `dim`, `accent`, `accent-text`, `track`, `line`, `edge`,
`ok`, `warn`, `error`. `text`, `dim`, `ok`, `warn` and `error` must read on `bg` (4.5 to 1), `accent-text` on `accent`.
The full menu also puts text on a card (a little lighter than `bg`) and on `track` (buttons and fields): keep `text` clear
of `track` too. `check` says which one is too close.

## 2. The Compact view: shapes

Style these and the panel is done. The names are the panel's own:

| What | Selector |
|---|---|
| a button; the chosen one of a row | `.btn`, `.btn.on` (also `:hover`, `:focus-visible`) |
| a checkbox: the box, the tick, on | `.check .box`, `.check .tick`, `.check.on` |
| a slider: track, filled part, handle | `input.range slidertrack`, `sliderprogress`, `sliderbar` |
| a list: the closed box, its arrow, the open list | `select`, `select selectarrow`, `select selectbox`, `select selectbox option` |
| a group's header | `.head`, with `.mark`, `.name`, `.rule`, `.fold` inside |
| the window | `body`, `#title`, `#title-text`, `#title-mark`, `#deco-1` to `#deco-4` |

## 3. The full menu takes these for free

The full menu draws its own checkboxes, sliders, buttons, chosen buttons, lists and text fields from the classes above.
Nothing more is needed:

- checkbox: `.check`, `.check .box`, `.check .tick`, `.check.on`
- slider: `input.range slidertrack`, `sliderprogress`, `sliderbar`
- button: `.btn`; the picked one of a row of choices: `.btn.on`
- list: `select` and `select selectarrow`; text field: the same `select` box without the arrow
- group headers: `.head`; the page list: `.nav-row` (defaults from Tech in your colours)

A control that cannot be made in your shape (too big, too small) is drawn plain, and `check` says so.

## 4. What a theme may add for the full menu

A theme with no full menu rules gets Tech's frame in its own colours. To change it, add rules that start with:

- `body.full`: the window (its frame, padding, the title: `#title`, `#title-text`, `#title-info`, `#title-mark`)
- `#full-content`: how much room the frame takes; `.pane`: the page list, the page, the bottom bar
- `.nav-row` and `.nav-row.on`, `.hover`, `.active`, `.indent`: a page in the list
- `body.parts .btn` (and `body.parts .check`, `body.parts select`): the shape of a control only where the full menu
  stamps it. Use it when a control needs another look in the wide window than in the panel (Grimoire gives page buttons
  a frame this way).

The samples the full menu stamps from are in `parts.rml`: `p-nav`, `p-head`, `p-check`, `p-range`, `p-btn`, `p-select`.
Do not rely on anything else in that file.

## 5. What stays plain

ImGui's own look, in your colours, for: radio buttons, colour pickers, drag fields, number fields with + and - buttons,
tree arrows, selectable rows, tabs, tables, tooltips, progress bars, scroll bars. The colour swatch buttons (accent and
background presets) keep their own colours.

## 6. Checklist

1. `theme.py check my-theme` says ok, with no `warning:` lines.
2. `theme.py shot my-theme out --full` and look at `out/my-theme-all.png`: the full menu, the side page and the panel.
3. Every word is readable on the window, on a card and in a field.
4. A checkbox is clearly on or off, the picked button is clear without colour.
5. The longest page name, "Compare & Debug", fits the list.
6. Pictures, logos or characters from a game make the theme personal: say so in `theme.ini` and keep it out of git.
