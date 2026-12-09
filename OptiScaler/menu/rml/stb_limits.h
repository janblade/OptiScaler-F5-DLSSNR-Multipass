// Forced into the plutovg sources (rmlui_static.vcxproj) so that the decoder's allocations go through the limit
#pragma once

#include <stddef.h>
#include <stdlib.h>

#ifdef __cplusplus
extern "C"
{
#endif
    void* optiscaler_stb_malloc(size_t size);
    void* optiscaler_stb_realloc(void* old, size_t size);
#ifdef __cplusplus
}
#endif
