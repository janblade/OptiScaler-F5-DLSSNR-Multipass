#pragma once

namespace ThemeDecorators
{
// Registers the shapes themes can use next to RmlUi's own decorators (docs/THEMES.md):
//   frame(cut|round TL TR BR BL FILL BORDER WIDTH)   a box with cut or rounded corners
//   glow(cut|round TL TR BR BL COLOUR SIZE)          soft light around that box
//   brackets(tl-br|tr-bl|all CUT LENGTH COLOUR WIDTH) lines around some corners
//   segments(CELL GAP COLOUR)                        a row of blocks, for gauges
//   stripes(WIDTH GAP SLANT COLOUR)                  slanted bars
// Call after Rml::Initialise.
void Register();
} // namespace ThemeDecorators
