#include "PCH.h"

#include "runtime/PowerArmorRuntime.h"
#include "runtime/Serialization.h"

namespace
{
    using rock_pa_interactions::PowerArmorRuntime;
    namespace logger = rock_pa_interactions::logger;

    // ROCK Interactive Objects ships the same power armor runtime. Two owners
    // would pose the same frame bones and swap the same native collision
    // compound, so this plugin stands down when that one is loaded.
    bool standDown = false;

    void F4SEAPI onMessage(F4SE::MessagingInterface::Message* message) noexcept
    {
        if (!message) {
            return;
        }
        try {
            auto& runtime = PowerArmorRuntime::get();
            switch (message->type) {
            case F4SE::MessagingInterface::kPostLoad:
                if (GetModuleHandleW(L"ROCK_Interactive_objects.dll")) {
                    standDown = true;
                    logger::critical(
                        "ROCK_Interactive_objects.dll is loaded and already provides power armor "
                        "interactions; this plugin stays inactive.");
                }
                break;
            case F4SE::MessagingInterface::kGameLoaded:
                if (!standDown) {
                    runtime.connect();
                }
                break;
            case F4SE::MessagingInterface::kGameDataReady:
                if (!standDown) {
                    runtime.dataReady();
                }
                break;
            case F4SE::MessagingInterface::kPreLoadGame:
            case F4SE::MessagingInterface::kPostLoadGame:
                runtime.invalidate();
                break;
            case F4SE::MessagingInterface::kNewGame:
                runtime.revert();
                break;
            default:
                break;
            }
        } catch (const std::exception& error) {
            logger::error("Message handling failed: {}", error.what());
        } catch (...) {
            logger::error("Message handling failed: unknown exception");
        }
    }
}

// Query rejects the editor and anything but Fallout4VR.exe 1.2.72.0 (the module version, never
// QueryInterface::RuntimeVersion(), which reports F4SEVR's flat-compatibility value).
extern "C" __declspec(dllexport) bool F4SEAPI F4SEPlugin_Query(
    const F4SE::QueryInterface* query, F4SE::PluginInfo* info) noexcept
{
    try {
        if (!query || !info) {
            return false;
        }
        logger::init();
        info->infoVersion = F4SE::PluginInfo::kVersion;
        info->name = "ROCK_PowerArmor_Interactions";
        info->version = 1;
        if (query->IsEditor() || !REL::Module::IsVR() ||
            REL::Module::get().version() != F4SE::RUNTIME_VR_1_2_72) {
            logger::critical("Fallout4VR.exe 1.2.72.0 is required");
            return false;
        }
        logger::info("Query complete");
        return true;
    } catch (...) {
        return false;
    }
}

extern "C" __declspec(dllexport) bool F4SEAPI F4SEPlugin_Load(const F4SE::LoadInterface* load) noexcept
{
    try {
        if (!load) {
            return false;
        }
        F4SE::Init(load, false);
        const auto* messaging = F4SE::GetMessagingInterface();
        if (!messaging || !messaging->RegisterListener(onMessage)) {
            logger::critical("F4SE message registration failed");
            return false;
        }
        if (!rock_pa_interactions::serialization::install()) {
            return false;
        }
        logger::info("Load complete; waiting for ROCK and a live game session");
        return true;
    } catch (...) {
        return false;
    }
}
