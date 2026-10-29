#pragma once
#include "mechanism/MathTypes.h"
#include <array>
#include <optional>
#include <span>
#include <string_view>

namespace rock_pa_interactions::geo
{
    using mechanism::Vec3;
    using mechanism::Quat;

    struct Frame { Vec3 position{}; Quat rotation{}; double scale{1}; };
    using StoredRotation = std::array<double, 9>;
    // Right-hand finger locals (5 fingers x 3 joints) authored in Animation Maker.
    struct Grip { std::array<Frame, 15> fingers{}; };

    [[nodiscard]] bool valid(const Frame&) noexcept;
    [[nodiscard]] Frame compose(const Frame&, const Frame&) noexcept;
    [[nodiscard]] Vec3 point(const Frame&, Vec3) noexcept;
    [[nodiscard]] Vec3 localPoint(const Frame&, Vec3) noexcept;
    [[nodiscard]] Frame inverse(const Frame&) noexcept;
    [[nodiscard]] Frame interpolate(const Frame&, const Frame&, double) noexcept;
    // Uniform samples over progress 0..1.
    [[nodiscard]] Frame sample(std::span<const Frame>, double progress) noexcept;
    // Engine/ROCK storage is transposed relative to the active quaternion
    // matrices saved by Animation Maker. Ni vectors use stored.Transpose()*v.
    [[nodiscard]] StoredRotation toNiRotation(Quat) noexcept;
    [[nodiscard]] std::optional<Quat> fromNiRotation(const StoredRotation&) noexcept;
    [[nodiscard]] Grip mirrorGrip(const Grip&) noexcept;
    [[nodiscard]] Vec3 palmPoint(const Grip&) noexcept;
}
