#pragma once

// Whether the plain swapchain's present runs OptiScaler's frame limiter. Without frame generation chosen it always
// does. With an output chosen, a chain frame generation refused (Streamline busy, its create failed) is still plain and
// keeps the limit, unless the frame generation present hook ran inside this present (Detours hooks the present function,
// which another chain can share): that one limits it already.
constexpr bool LimitsPlainPresent(bool outputIsNoFg, bool chainRefusedFg, bool fgPresentRan)
{
    return outputIsNoFg || (chainRefusedFg && !fgPresentRan);
}
