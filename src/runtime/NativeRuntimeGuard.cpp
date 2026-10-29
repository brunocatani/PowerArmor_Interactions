#include "runtime/NativeRuntimeGuard.h"

#include <cstring>
#include <limits>

#include <windows.h>

namespace rock_pa_interactions::native_runtime
{
    namespace
    {
        constexpr std::uintptr_t kMinimumNativeAddress = 0x10000;

        [[nodiscard]] bool plausibleAddress(
            const std::uintptr_t address) noexcept
        {
            return address > kMinimumNativeAddress;
        }

        int captureException(
            EXCEPTION_POINTERS* exception,
            GuardedOperationResult* result) noexcept
        {
            if (result && exception &&
                exception->ExceptionRecord) {
                result->exceptionCode =
                    exception->ExceptionRecord->
                        ExceptionCode;
                result->exceptionAddress =
                    reinterpret_cast<std::uintptr_t>(
                        exception->ExceptionRecord->
                            ExceptionAddress);
            }
            return EXCEPTION_EXECUTE_HANDLER;
        }
    }

    bool guardedCopy(
        const void* source,
        void* target,
        const std::size_t byteCount) noexcept
    {
        if (!source || !target || byteCount == 0) {
            return false;
        }
        __try {
            std::memcpy(target, source, byteCount);
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    }

    GuardedOperationResult guardedInvoke(
        const GuardedOperation operation,
        void* context) noexcept
    {
        GuardedOperationResult result{};
        if (!operation) {
            return result;
        }
        __try {
            operation(context);
            result.completed = true;
        } __except (captureException(
            GetExceptionInformation(),
            &result)) {
        }
        return result;
    }

    std::uintptr_t readVirtualSlot(std::uintptr_t object,std::size_t slot) noexcept
    {
        std::uintptr_t table{}, function{};
        if (!plausibleAddress(object) || slot > 0x100 ||
            !guardedCopy(reinterpret_cast<const void*>(object), &table, sizeof(table)) ||
            !plausibleAddress(table) || table > (std::numeric_limits<std::uintptr_t>::max)() - slot * sizeof(void*) ||
            !guardedCopy(reinterpret_cast<const void*>(table + slot * sizeof(void*)), &function, sizeof(function))) return 0;
        return function;
    }
}
