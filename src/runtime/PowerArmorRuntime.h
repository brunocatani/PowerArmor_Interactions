#pragma once
#include "mechanism/PowerArmorControl.h"
#include "PowerArmorCollision.h"
#include <ROCK/Client.h>
#include <ROCK/Hands.h>
#include <ROCK/Input.h>
#include <ROCK/Grab.h>
#include <ROCK/Animation.h>
#include <ROCK/Touch.h>
#include <ROCK/Collision.h>
#include <atomic>

namespace F4SE { class SerializationInterface; }
namespace rock_pa_interactions {
class PowerArmorRuntime final {
public:
    static PowerArmorRuntime& get() noexcept;
    void connect() noexcept;
    void dataReady() noexcept;
    void invalidate() noexcept;
    void revert() noexcept;
    void save(const F4SE::SerializationInterface*) noexcept;
    // Called by the existing co-save record dispatcher. Consumes only PAOP.
    bool loadRecord(const F4SE::SerializationInterface*,std::uint32_t type,std::uint32_t version,std::uint32_t length) noexcept;
private:
    using Context=rock::api::animation::AnimationPhaseContext;
    struct Target {
        std::uint32_t ref{};
        std::uint32_t classifiedBase{};
        std::uintptr_t root{};
        power_armor::Wheel wheel;
        bool manual{}, admitted{};
        double poseMicros{},peakPoseMicros{};
        std::uint32_t poseSamples{};
        std::unique_ptr<PowerArmorCollision> collision;
    };
    struct Hand {
        int target{-1};
        bool down{true},authored{},visual{},suppressed{};
        geo::Frame raw{};
        geo::Vec3 contact{}; // In the moving wheel, fixed for this grip.
    };
    struct Scene;
    static void ROCK_CALL callback(const Context*,void*) noexcept;
    static void resolve(void*) noexcept;
    static void write(void*) noexcept;
    void phase(const Context&);
    void clearHand(int) noexcept;
    void clear(bool restorePartial) noexcept;
    void consider(std::uint32_t);
    void scan();
    bool allowed(Target&,const Context&);
    bool publish(int,const Target&,geo::Vec3,bool,const Context&,bool reserve=true);
    bool present(int,const Scene&,const Context&);
    bool remembered(std::uint32_t) const noexcept;
    bool remember(std::uint32_t) noexcept;
    void forget(std::uint32_t) noexcept;
    rock::api::Client client_;
    const rock::api::hands::Api* hands_{};
    const rock::api::input::Api* input_{};
    const rock::api::grab::Api* grab_{};
    const rock::api::animation::Api* animation_{};
    const rock::api::collision::Api* collisionApi_{};
    const rock::api::touch::Api* touch_{};
    std::uint64_t callbackToken_{},seenEpoch_{},lastFrame_{},failureFrame_{};
    std::uint32_t diagnosticCountdown_{};
    std::atomic_bool ready_{};
    std::atomic<std::uint64_t> epoch_{1};
    std::array<std::uint32_t,3> generations_{};
    std::array<Target,16> targets_{};
    std::array<Hand,2> control_{};
    // Value-only co-save bridge. Animation callbacks own scene/drive state;
    // serialization may read/reset IDs without exposing transient pointers.
    std::array<std::atomic<std::uint32_t>,256> opened_{};
    std::uint32_t cell_{};
    std::size_t scanCursor_{},restoreCursor_{};
    double scanDelay_{};
};
}
