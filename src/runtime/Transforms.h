#pragma once

#include "mechanism/Frame.h"

#include <ROCK/Abi.h>

// Conversions between the mod's double-precision geo::Frame and the float transforms used
// by the engine, Havok and ROCK. Every read rejects a non-finite value or a matrix that is
// not a rotation, so a corrupt engine transform never reaches the wheel math.
namespace rock_pa_interactions::transforms
{
    using geo::Frame;

    [[nodiscard]] std::optional<Frame> read(const RE::NiTransform& transform) noexcept;
    [[nodiscard]] std::optional<Frame> read(const rock::api::Transform& transform) noexcept;

    // Havok transforms (bodies and compound-shape children) are in Havok units without scale.
    [[nodiscard]] std::optional<Frame> read(const RE::hkTransformf& transform, double havokToGame) noexcept;

    void write(const Frame& frame, RE::NiTransform& transform) noexcept;
    [[nodiscard]] rock::api::Transform toRock(const Frame& frame) noexcept;
    [[nodiscard]] RE::hkTransformf toHavok(const Frame& frame, double gameToHavok) noexcept;

    // True when every float of the two transforms differs by at most tolerance.
    [[nodiscard]] bool nearlyEqual(const RE::hkTransformf& a, const RE::hkTransformf& b, float tolerance) noexcept;
}
