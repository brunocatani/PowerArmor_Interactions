#pragma once

#include <cstddef>
#include <cstdint>

namespace rock_pa_interactions::native_runtime
{
    using GuardedOperation = void (*)(void*) noexcept;

    struct GuardedOperationResult
    {
        bool completed{ false };
        std::uint32_t exceptionCode{ 0 };
        std::uintptr_t exceptionAddress{ 0 };
    };

    /*
     * Engine pointers observed during a ROCK owner frame are transient
     * witnesses. These helpers make raw reads and the remaining typed
     * scene-graph operation fail closed across Windows hardware exceptions.
     */
    [[nodiscard]] bool guardedCopy(
        const void* source,
        void* target,
        std::size_t byteCount) noexcept;

    [[nodiscard]] GuardedOperationResult guardedInvoke(
        GuardedOperation operation,
        void* context) noexcept;

    // Read only. This does NOT authorize calling an arbitrary result. Hot-path
    // callers must compare it with an already qualified native entry address.
    [[nodiscard]] std::uintptr_t readVirtualSlot(
        std::uintptr_t object, std::size_t slotIndex) noexcept;
}
