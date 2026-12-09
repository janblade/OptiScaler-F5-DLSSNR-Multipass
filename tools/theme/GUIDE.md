# Making a Compact view theme with an AI

Written for the AI that makes the theme. The person says what they want ("a theme like game X"), looks at pictures and
says yes or no. `theme.py` next to this file does the mechanical work; `python tools/theme/theme.py -h` lists its commands.

A theme is a folder: `theme.ini` (name, author, licence), `theme.rcss` (colours and shapes), `images/`, `fonts/`.
It changes the look only. The controls come from `OptiScaler/menu/rml/panel.rml`, their layout from `base.rcss` there, and
the Tech theme is loaded under every theme, so leave out what should stay as in Tech.

## 1. Ask, at most three things

Skip what the request already answers.

- Which game or look, and which version of it (the 1997 menu or the remake's)?
- Anything that must be in it (a logo, a character, a colour)?
- For sharing, or only for the person? **A logo, a game's name, a character or game artwork makes it personal:** write
  "(personal)" in the name in `theme.ini` and keep the folder out of git. For both, make the shared theme first, then
  copy it with `new --from` and add the logo to the copy.

## 2. Look before drawing

Never draw a game's look from memory: the first version made that way was thrown away.

- `refs OUT --steam APPID`, then look at `sheet.png`. Store pictures often show no menus. Then search the web for menu
  screenshots, or ask the person for one from their own game and use `refs OUT --files`. If a site refuses a download,
  use another source.
- `zoom` into one menu picture: the window frame, a selected row, a slider or gauge, the numbers.

Write down, from the pictures: background, frame, how the picked item is marked, gauges, letters, numbers, main colours,
and the one thing everybody remembers. That one thing gets the most care; everything else stays quiet.

## 3. Letters

`fonts OUT "Name" "Name" ...` compares fonts from Google Fonts on one sheet. Pick at most two: one for text, one for
numbers. `add-font THEME "Name"` puts the font and its licence in the theme. Pixel fonts are sharp only at whole steps of
their grid (8, 16, 24dp for an 8 pixel font).

## 4. Build

`new FOLDER "Name" --from themes/<the nearest one>`:

| Theme | Start here for |
|---|---|
| tech | cut corners, block gauges |
| white-armour | light panel, emblem |
| street | one loud flat colour, black print |
| deep-space | console frame, glowing keys |
| grimoire | picture background, frame from an image, narrow letters |

Set the colours first, then the shapes. Draw the images with a small Python script (Pillow), 2 pixels per dp.
`art IMAGE OUT --height 110` trims and shrinks a logo; `--lift` makes dark grey letters readable on a dark panel.

Things that cost time before:

- A button, checkbox, slider or list (`.btn`, `.check`, `select`, `input.range` and their parts) cannot draw an SVG: the
  theme is refused with a message. Use drawn shapes (frame, glow) or a PNG there. Other elements may use SVG.
- SVG paths are `svg("/theme/images/x.svg")`; PNG and font paths start at the theme folder: `image("images/x.png" fill)`.
- The first decorator in a list is drawn on top. `border-box`, `padding-box` after a decorator choose its area.
- `#deco-1` to `#deco-4` are free boxes. They are drawn over the text unless they get `z-index: -1`.
- A picture at its own size: `image(sprite scale-none left center)` with a sprite from a `@spritesheet`.
- A frame that must not stretch: `ninepatch(frame, frame-inner)`. `image-color` tints it, so one white image does all.
- A diamond is `frame(cut ...)` with corners slightly under half the box (4.4dp for 9dp). Exactly half leaves cracks.
- `.side` is the page that opens beside the panel. It shares `#title` and `#title-mark`: check it after changing them.
- A drawing must not look like a live value. A dial that never moves was taken out again.
- Red means error. Do not use it for "on" where green or the accent colour would do, unless the shape says "on" too.

## 5. Check and look

- `check THEME` until it says ok (`--public` for a theme to share). It also loads the full menu and prints `warning:` lines for a colour that does not read or a control that could not be made.
- `shot THEME OUT --beside REFERENCE`, then look at all the pictures yourself, 1x too. Ask of each:
  - Would a player of that game name it without being told?
  - Is every word readable, also over pictures? Does anything touch or overlap?
  - Is the picked item clear without colour? Is a switch clearly on?
  - Is there room for three-digit real FPS and four-digit shown FPS?
  - Is the panel still small? Over 650dp high is too much.
- Fix, and look again. Two or three rounds are normal. Show the person a picture only when you have no complaint left.
- `theme_preview.exe THEME` opens a window that follows every saved file: use it to try the mouse, the switches off and
  the open list. Pictures show only one state, so say so if you did not try the others.

## 6. Hand over

Send the 2x picture with a few lines: what was taken from the game, what is personal and why, what was not tried.
A theme for this repository goes under `themes/` with every font's licence; its art is your own or has a free licence.

## What the full menu takes from a theme

What a Compact theme styles (a checkbox, a slider, a button, the chosen button of a row, a list; a text field is the list's box) is drawn
in the full menu from the same Compact classes: `.check .box`, `.check .tick`, `.check.on`, `input.range slidertrack`,
`sliderprogress`, `sliderbar`, `.btn`, `.btn.on`, `select`, `select selectarrow`. A theme made for the panel alone
needs nothing more. `docs/THEMES.md` has the table.

A theme may add rules only for the wide window: `body.full`, `.pane`, `.nav-row`, and `body.parts .btn` (also `.check`,
`select`) for a control that must look different there than in the panel. Grimoire does this: its page buttons get a
frame in the full menu that the panel's buttons do not have. Put these rules in a section "3. The full menu", after the
Compact rules; a theme without that section is fine (it gets Tech's frame in its colours).

Stays plain (ImGui's own look in the theme's colours): radio buttons, colour pickers, drag fields, number fields with
+ and -, tree arrows, selectable rows, tabs, tables, progress bars, scroll bars. Do not try to style them.

The samples the full menu stamps from are `p-nav`, `p-head`, `p-check`, `p-range`, `p-btn`, `p-select` (`parts.rml`).

Checklist before handing over:

- `check THEME` says ok and prints no `warning: full menu:` lines (a warning names the colour and its ratio, or the
  control that could not be made).
- `shot THEME OUT --full`: look at `THEME-all.png`. Boxes, sliders, buttons, the chosen button, a list and a text field
  all in the theme's shapes, text readable on the window, a card and a field.
- Without any `body.full` rule the window still looks right (Tech's frame in your colours).
- A theme with a game's logo or art is personal; say so in `theme.ini`.

## The wide window (the full menu)

With "Use theme in full menu" on, the full menu wears the theme too: the same `theme.rcss` is read for a 960x680dp window
(any size from 640x420). Without rules of its own a theme gets Tech's frame in its own colours; add a section "3. The full
menu" only to change the shapes.

- `body.full` is the window: `decorator`, `border`, `padding` as for `body`. `#title` (with `#title-text`, `#title-info`
  for the game's name, which is shown as written, and `#title-mark`), `#deco-1` .. `#deco-4` start empty and are yours to
  place: put art for the wide window (`left`/`right`/`margin: 0 auto`), never stretch a small picture.
- `#full-content` is the box the menu's items live in: its `left`, `right`, `top` and `bottom` are the room your frame
  takes. If they leave less than 60 % of the window, the theme's frame is not used.
- `.pane` are the page list (`#full-nav`), the page (`#full-page`), the bottom bar (`#full-foot`) and the line of
  messages above them (`#full-notice`, off unless a rule gives it a look). `padding` on a pane makes it reach out past
  its items (room for a bevel or the scrollbar).
- `.nav-row` is a page in the list, `.on` the picked one, `.hover`, `.active`, `.indent` for the pages in a group. Keep
  the text where it is in every state (change colours, not `border-left` width or `padding`). Rows are 21dp high; the
  longest name, "Compare & Debug", must fit.
- `.head` (the cards' headers) is the same as in the panel; `.fold` inside it is the open / closed arrow, drawn by
  `decorator: fold(down|right colour width)`.
- The text is always the theme's own fonts (`ui`, `mono`, yours); the pixel font of a theme stays at multiples of its
  grid. Pictures with a game's logo or character belong in a personal copy.
- Check it: `theme_preview --full THEME --shot out.png 1` (and `2`, `--size 640x420`), `--full --test-input` (drag,
  resize, click and keyboard), `--fail frame` (the menu falls back to the plain window).
