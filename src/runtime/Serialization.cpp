#include "runtime/Serialization.h"

#include "runtime/PowerArmorRuntime.h"
#include "support/Logger.h"

namespace rock_pa_interactions::serialization
{
    namespace
    {
        // Distinct from ROCK Interactive Objects ('RIOB'): the two plugins own
        // separate co-save blocks even though both write a PAOP record.
        constexpr std::uint32_t kSerializationUniqueId = 'R' | ('P' << 8) | ('A' << 16) | ('I' << 24);

        [[nodiscard]] bool discardBytes(const F4SE::SerializationInterface* serialization, std::uint32_t byteCount) noexcept
        {
            std::array<std::uint8_t, 256> scratch{};
            while (byteCount != 0) {
                const auto chunk = (std::min)(byteCount, static_cast<std::uint32_t>(scratch.size()));
                if (serialization->ReadRecordData(scratch.data(), chunk) != chunk) {
                    return false;
                }
                byteCount -= chunk;
            }
            return true;
        }

        void F4SEAPI saveCallback(const F4SE::SerializationInterface* serialization) noexcept
        {
            PowerArmorRuntime::get().save(serialization);
        }

        void F4SEAPI loadCallback(const F4SE::SerializationInterface* serialization) noexcept
        {
            PowerArmorRuntime::get().revert();
            if (!serialization) {
                return;
            }
            std::uint32_t type = 0;
            std::uint32_t version = 0;
            std::uint32_t length = 0;
            while (serialization->GetNextRecordInfo(type, version, length)) {
                if (PowerArmorRuntime::get().loadRecord(serialization, type, version, length)) {
                    continue;
                }
                if (!discardBytes(serialization, length)) {
                    logger::error("Skipping serialization record {:08X} failed.", type);
                    return;
                }
            }
        }

        void F4SEAPI revertCallback(const F4SE::SerializationInterface*) noexcept
        {
            PowerArmorRuntime::get().revert();
        }
    }

    bool install() noexcept
    {
        const auto* serialization = F4SE::GetSerializationInterface();
        if (!serialization || serialization->Version() < F4SE::SerializationInterface::kVersion) {
            logger::critical("F4SE serialization interface V1 is unavailable.");
            return false;
        }
        serialization->SetUniqueID(kSerializationUniqueId);
        serialization->SetSaveCallback(&saveCallback);
        serialization->SetLoadCallback(&loadCallback);
        serialization->SetRevertCallback(&revertCallback);
        logger::info("Open power armor frame serialization registered.");
        return true;
    }
}
