#pragma once

#include "ListVtables.h"
#include <d3d12.h>
#include <detours/detours.h>
#include <misc/ThreadTls.h>

namespace ListHooks
{
using List = ID3D12GraphicsCommandList;
inline constinit native::ListVtables<struct CommandList> tables;
inline thread_local bool forwarding;

template <int Slot, typename Signature> struct Method;

template <int Slot, class Result, class This, class... Args>
struct Method<Slot, Result (STDMETHODCALLTYPE This::*)(Args...)>
{
    static constexpr int kSlot = Slot;
    using Fn = Result(STDMETHODCALLTYPE*)(This*, Args...);
    static inline Fn original;
    static inline void (*depth)(This*, Args...);
    static inline Result (*spatial)(Fn, This*, Args...);
    static inline void (*internal)(This*, Args...);
    static inline void (*noTls)(This*);

    static Result STDMETHODCALLTYPE Call(Fn next, This* list, Args... args)
    {
        if (ThreadHasNoTls())
        {
            if constexpr (Slot == 10)
            {
                auto result = next(list, args...);
                if (SUCCEEDED(result) && noTls)
                    noTls(list);
                return result;
            }
            if (noTls)
                noTls(list);
            return next(list, args...);
        }
        // A private entry may call through to our detour for the same method.
        if (forwarding)
        {
            if (internal)
                internal(list, args...);
            return next(list, args...);
        }
        forwarding = true;
        struct Guard
        {
            ~Guard() { forwarding = false; }
        } guard;
        tables.Examine(list);
        if (depth)
            depth(list, args...);
        if (spatial)
            return spatial(next, list, args...);
        return next(list, args...);
    }

    static LONG Attach(void** table)
    {
        using Hook = native::ListVtableHook<tables, kSlot, &original, Call>;
        original = reinterpret_cast<Fn>(table[kSlot]);
        tables.Hook(kSlot, reinterpret_cast<void*>(Hook::Table));
        return DetourAttach(&(PVOID&) original, Hook::Detour);
    }
};

using Close = Method<9, decltype(&List::Close)>;
using Draw = Method<12, decltype(&List::DrawInstanced)>;
using DrawIndexed = Method<13, decltype(&List::DrawIndexedInstanced)>;
using Dispatch = Method<14, decltype(&List::Dispatch)>;
using Viewports = Method<21, decltype(&List::RSSetViewports)>;
using Bundle = Method<27, decltype(&List::ExecuteBundle)>;
using Targets = Method<46, decltype(&List::OMSetRenderTargets)>;
using ClearDepth = Method<47, decltype(&List::ClearDepthStencilView)>;
using Indirect = Method<59, decltype(&List::ExecuteIndirect)>;

template <typename... Hooks> LONG Attach(void** table)
{
    LONG status = NO_ERROR;
    ((status == NO_ERROR && (Hooks::depth || Hooks::spatial) ? status = Hooks::Attach(table) : status), ...);
    return status;
}

inline LONG AttachShared(void** table)
{
    return Attach<Close, Draw, DrawIndexed, Dispatch, Viewports, Bundle, Targets, ClearDepth, Indirect>(table);
}
} // namespace ListHooks
