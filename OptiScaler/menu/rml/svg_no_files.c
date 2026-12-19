// Stands in for plutovg_surface_load_from_image_file in lunasvg (see rmlui_static.vcxproj): an <image> link inside a
// theme's SVG must not open files or network paths on the player's PC. Images embedded in the SVG still work.
#include <plutovg.h>

plutovg_surface_t* optiscaler_svg_no_files(const char* filename)
{
    (void) filename;
    return 0;
}

// The picture decoder (stb_image, inside plutovg) allocates through these (see rmlui_static.vcxproj): a request over
// the limit fails, so that a small PNG that claims to hold gigabytes cannot take the memory. The Compact view sets the
// limit from the picture's size before every load.
#include <stdlib.h>

size_t optiscaler_stb_limit = 64u << 20;

void* optiscaler_stb_malloc(size_t size) { return size > optiscaler_stb_limit ? 0 : malloc(size); }

void* optiscaler_stb_realloc(void* old, size_t size) { return size > optiscaler_stb_limit ? 0 : realloc(old, size); }
