#pragma once

#include <string>

// What a theme may do with fonts, in front of RmlUi's own font engine. A theme's @font-face fonts are read once, kept
// for the rest of the run (RmlUi's font code holds on to the bytes of a variable font), and registered under a name
// made from the family and the content, so a changed file shows at once and two themes never share a family name by
// accident. The text sizes and the font effects a theme asks for are bounded.
namespace ThemeFonts
{
// Makes this the font engine and bounds the font effects (outline, glow, shadow, blur). After Rml::Initialise.
void Install();

// A theme load: its fonts belong to the look being tried until Commit (they become the look shown) or Abandon (the
// look shown is as before).
void BeginTrial();
void Commit();
void Abandon();

// For the tests and the log: the font bytes kept so far
size_t KeptBytes();
} // namespace ThemeFonts
