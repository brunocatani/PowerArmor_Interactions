#pragma once

#include <algorithm>
#include <cmath>
#include <limits>

namespace rock_pa_interactions::mechanism
{
    inline constexpr double kMathEpsilon = 1.0e-9;

    struct Vec3
    {
        double x{};
        double y{};
        double z{};
    };

    [[nodiscard]] constexpr Vec3 operator+(const Vec3& left, const Vec3& right) noexcept
    {
        return { left.x + right.x, left.y + right.y, left.z + right.z };
    }

    [[nodiscard]] constexpr Vec3 operator-(const Vec3& left, const Vec3& right) noexcept
    {
        return { left.x - right.x, left.y - right.y, left.z - right.z };
    }

    [[nodiscard]] constexpr Vec3 operator-(const Vec3& value) noexcept
    {
        return { -value.x, -value.y, -value.z };
    }

    [[nodiscard]] constexpr Vec3 operator*(const Vec3& value, const double scalar) noexcept
    {
        return { value.x * scalar, value.y * scalar, value.z * scalar };
    }

    [[nodiscard]] constexpr Vec3 operator*(const double scalar, const Vec3& value) noexcept
    {
        return value * scalar;
    }

    [[nodiscard]] constexpr Vec3 operator/(const Vec3& value, const double scalar) noexcept
    {
        return { value.x / scalar, value.y / scalar, value.z / scalar };
    }

    [[nodiscard]] constexpr double dot(const Vec3& left, const Vec3& right) noexcept
    {
        return left.x * right.x + left.y * right.y + left.z * right.z;
    }

    [[nodiscard]] constexpr Vec3 cross(const Vec3& left, const Vec3& right) noexcept
    {
        return {
            left.y * right.z - left.z * right.y,
            left.z * right.x - left.x * right.z,
            left.x * right.y - left.y * right.x
        };
    }

    [[nodiscard]] constexpr double lengthSquared(const Vec3& value) noexcept
    {
        return dot(value, value);
    }

    [[nodiscard]] inline double length(const Vec3& value) noexcept
    {
        return std::sqrt(lengthSquared(value));
    }

    [[nodiscard]] inline bool isFinite(const Vec3& value) noexcept
    {
        return std::isfinite(value.x) && std::isfinite(value.y) && std::isfinite(value.z);
    }

    [[nodiscard]] inline bool tryNormalize(const Vec3& value, Vec3& normalized) noexcept
    {
        const double magnitude = length(value);
        if (!std::isfinite(magnitude) || magnitude <= kMathEpsilon) {
            return false;
        }
        normalized = value / magnitude;
        return true;
    }

    struct Quat
    {
        double w{ 1.0 };
        double x{};
        double y{};
        double z{};
    };

    [[nodiscard]] constexpr Quat operator*(const Quat& value, const double scalar) noexcept
    {
        return {
            value.w * scalar,
            value.x * scalar,
            value.y * scalar,
            value.z * scalar
        };
    }

    [[nodiscard]] constexpr double dot(const Quat& left, const Quat& right) noexcept
    {
        return left.w * right.w + left.x * right.x +
               left.y * right.y + left.z * right.z;
    }

    [[nodiscard]] inline bool isFinite(const Quat& value) noexcept
    {
        return std::isfinite(value.w) && std::isfinite(value.x) &&
               std::isfinite(value.y) && std::isfinite(value.z);
    }

    [[nodiscard]] inline bool tryNormalize(const Quat& value, Quat& normalized) noexcept
    {
        const double magnitudeSquared = dot(value, value);
        if (!std::isfinite(magnitudeSquared) ||
            magnitudeSquared <= kMathEpsilon * kMathEpsilon) {
            return false;
        }
        const double inverseMagnitude = 1.0 / std::sqrt(magnitudeSquared);
        normalized = value * inverseMagnitude;
        return true;
    }

    [[nodiscard]] constexpr Quat conjugate(const Quat& value) noexcept
    {
        return { value.w, -value.x, -value.y, -value.z };
    }

    [[nodiscard]] constexpr Quat multiply(const Quat& left, const Quat& right) noexcept
    {
        return {
            left.w * right.w - left.x * right.x -
                left.y * right.y - left.z * right.z,
            left.w * right.x + left.x * right.w +
                left.y * right.z - left.z * right.y,
            left.w * right.y - left.x * right.z +
                left.y * right.w + left.z * right.x,
            left.w * right.z + left.x * right.y -
                left.y * right.x + left.z * right.w
        };
    }

    [[nodiscard]] inline Vec3 rotateVector(
        const Quat& rotationValue,
        const Vec3& vector) noexcept
    {
        Quat rotation{};
        if (!tryNormalize(rotationValue, rotation)) {
            return {};
        }
        const Quat vectorQuaternion{ 0.0, vector.x, vector.y, vector.z };
        const Quat rotated = multiply(
            multiply(rotation, vectorQuaternion),
            conjugate(rotation));
        return { rotated.x, rotated.y, rotated.z };
    }

    // The caller supplies a normalized axis.
    [[nodiscard]] inline Quat fromUnitAxisAngle(
        const Vec3& unitAxis,
        const double angleRadians) noexcept
    {
        const double halfAngle = angleRadians * 0.5;
        const double scale = std::sin(halfAngle);
        return {
            std::cos(halfAngle),
            unitAxis.x * scale,
            unitAxis.y * scale,
            unitAxis.z * scale
        };
    }

    [[nodiscard]] inline double angularDistance(
        const Quat& leftValue,
        const Quat& rightValue) noexcept
    {
        Quat left{};
        Quat right{};
        if (!tryNormalize(leftValue, left) || !tryNormalize(rightValue, right)) {
            return std::numeric_limits<double>::infinity();
        }
        const double cosine = std::clamp(std::abs(dot(left, right)), 0.0, 1.0);
        return 2.0 * std::acos(cosine);
    }
}
