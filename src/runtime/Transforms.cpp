#include "runtime/Transforms.h"

#include <cmath>

namespace rock_pa_interactions::transforms
{
    namespace
    {
        // Builds a Frame and rejects it unless the rotation and every value are valid.
        [[nodiscard]] std::optional<Frame> makeFrame(
            const geo::StoredRotation& rotation, const geo::Vec3& position, double scale) noexcept
        {
            const auto quaternion = geo::fromNiRotation(rotation);
            if (!quaternion) {
                return std::nullopt;
            }
            const Frame frame{ position, *quaternion, scale };
            if (!geo::valid(frame)) {
                return std::nullopt;
            }
            return frame;
        }

        // Havok stores the transform as four float[4] rows: three rotation rows, then the
        // translation. The fourth float of each row is not part of the transform.
        [[nodiscard]] std::array<float, 16> floatsOf(const RE::hkTransformf& transform) noexcept
        {
            return std::bit_cast<std::array<float, 16>>(transform);
        }
    }

    std::optional<Frame> read(const RE::NiTransform& transform) noexcept
    {
        geo::StoredRotation rotation{};
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 3; ++column) {
                rotation[row * 3 + column] = transform.rotate.entry[row][column];
            }
        }
        const geo::Vec3 position{ transform.translate.x, transform.translate.y, transform.translate.z };
        return makeFrame(rotation, position, transform.scale);
    }

    std::optional<Frame> read(const rock::api::Transform& transform) noexcept
    {
        geo::StoredRotation rotation{};
        std::copy(std::begin(transform.rotate), std::end(transform.rotate), rotation.begin());
        const geo::Vec3 position{ transform.translate[0], transform.translate[1], transform.translate[2] };
        return makeFrame(rotation, position, transform.scale);
    }

    std::optional<Frame> read(const RE::hkTransformf& transform, double havokToGame) noexcept
    {
        const auto values = floatsOf(transform);
        geo::StoredRotation rotation{};
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 3; ++column) {
                rotation[row * 3 + column] = values[row * 4 + column];
            }
        }
        const geo::Vec3 position{
            static_cast<float>(values[12] * havokToGame),
            static_cast<float>(values[13] * havokToGame),
            static_cast<float>(values[14] * havokToGame)
        };
        return makeFrame(rotation, position, 1.0);
    }

    void write(const Frame& frame, RE::NiTransform& transform) noexcept
    {
        const auto rotation = geo::toNiRotation(frame.rotation);
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 3; ++column) {
                transform.rotate.entry[row][column] = static_cast<float>(rotation[row * 3 + column]);
            }
        }
        transform.translate = {
            static_cast<float>(frame.position.x),
            static_cast<float>(frame.position.y),
            static_cast<float>(frame.position.z)
        };
        transform.scale = static_cast<float>(frame.scale);
    }

    rock::api::Transform toRock(const Frame& frame) noexcept
    {
        rock::api::Transform transform;
        const auto rotation = geo::toNiRotation(frame.rotation);
        for (int i = 0; i < 9; ++i) {
            transform.rotate[i] = static_cast<float>(rotation[i]);
        }
        transform.translate[0] = static_cast<float>(frame.position.x);
        transform.translate[1] = static_cast<float>(frame.position.y);
        transform.translate[2] = static_cast<float>(frame.position.z);
        transform.scale = static_cast<float>(frame.scale);
        return transform;
    }

    RE::hkTransformf toHavok(const Frame& frame, double gameToHavok) noexcept
    {
        std::array<float, 16> values{};
        const auto rotation = geo::toNiRotation(frame.rotation);
        for (int row = 0; row < 3; ++row) {
            for (int column = 0; column < 3; ++column) {
                values[row * 4 + column] = static_cast<float>(rotation[row * 3 + column]);
            }
        }
        values[12] = static_cast<float>(frame.position.x * gameToHavok);
        values[13] = static_cast<float>(frame.position.y * gameToHavok);
        values[14] = static_cast<float>(frame.position.z * gameToHavok);
        return std::bit_cast<RE::hkTransformf>(values);
    }

    bool nearlyEqual(const RE::hkTransformf& a, const RE::hkTransformf& b, float tolerance) noexcept
    {
        const auto left = floatsOf(a);
        const auto right = floatsOf(b);
        for (std::size_t i = 0; i < left.size(); ++i) {
            if (std::abs(left[i] - right[i]) > tolerance) {
                return false;
            }
        }
        return true;
    }
}
