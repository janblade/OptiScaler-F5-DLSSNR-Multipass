#pragma once

#include <misc/ThreadTls.h>

namespace native
{
// The backend supplies its limits while it has its private context and selected quality mode.
class ScaledCreation
{
    static inline thread_local ScaledCreation* current = nullptr;
    ScaledCreation* previous = current;

  public:
    unsigned minWidth = 1, minHeight = 1;
    unsigned maxWidth, maxHeight;
    unsigned descriptors = 0;

    ScaledCreation(unsigned width, unsigned height) : maxWidth(width), maxHeight(height) { current = this; }
    ~ScaledCreation() { current = previous; }
    ScaledCreation(const ScaledCreation&) = delete;
    ScaledCreation& operator=(const ScaledCreation&) = delete;
    static ScaledCreation* Current() { return ThreadHasNoTls() ? nullptr : current; }
    static bool Active() { return Current() != nullptr; }
};
} // namespace native
