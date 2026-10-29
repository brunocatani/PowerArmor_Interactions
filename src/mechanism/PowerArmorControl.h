#pragma once
#include "Frame.h"

namespace rock_pa_interactions::power_armor {
using geo::Frame; using geo::Vec3;
struct Bone {
    std::string_view name, parent;
    Frame closed;
    std::span<const Frame> opening;
};
struct CollisionBinding { std::string_view node; Frame closedInRoot; };
struct Profile {
    std::string_view model, clipHash;
    std::span<const Bone> bones;
    std::span<const Frame> fingers;
    double travel{}, openingSeconds{}, rimRadius{}, rimDepth{};
    std::span<const CollisionBinding> collisionBindings;
};
enum class Phase { Turning, Opening, Open, Closing, Closed };
class Wheel final {
public:
    bool grab(int hand, Vec3 input) noexcept;
    void release(int hand) noexcept;
    bool held(int hand) const noexcept;
    // Inputs are in the CLOSED wheel frame, never in its rotating frame.
    // Both hands contribute to one average, not two accumulated increments.
    bool move(const std::array<Vec3,2>& input, double travel) noexcept;
    void tick(double seconds, double duration) noexcept;
    void restoreOpen(double travel) noexcept;
    bool close() noexcept;
    [[nodiscard]] double angle() const noexcept { return angle_; }
    [[nodiscard]] double opening() const noexcept { return opening_; }
    [[nodiscard]] Phase phase() const noexcept { return phase_; }
private:
    std::array<bool,2> held_{};
    std::array<Vec3,2> last_{};
    double angle_{},opening_{};
    Phase phase_{};
};
[[nodiscard]] std::optional<Vec3> rim(const Profile&, Vec3 input) noexcept;
[[nodiscard]] Frame wheelLocal(const Bone&,double angle) noexcept;
[[nodiscard]] Frame hand(const Profile&,const Frame& liveWheel,Vec3 contact,bool left,double handScale) noexcept;
[[nodiscard]] geo::Grip grip(const Profile&,bool left) noexcept;
[[nodiscard]] Frame collisionChild(const Frame& bodyWorld,const Frame& rootWorld,const Frame& closedBoneInRoot,
    const Frame& liveBoneWorld,const Frame& originalChildInBody) noexcept;
}
