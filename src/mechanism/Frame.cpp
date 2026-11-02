#include "mechanism/Frame.h"

#include <algorithm>
#include <cmath>

namespace rock_pa_interactions::geo
{
    using namespace mechanism;

    bool valid(const Frame& frame) noexcept
    {
        return isFinite(frame.position) && isFinite(frame.rotation) &&
               std::abs(dot(frame.rotation, frame.rotation) - 1) < 0.005 &&
               std::isfinite(frame.scale) && frame.scale > 0.001 && frame.scale < 100;
    }

    Vec3 point(const Frame& frame, Vec3 local) noexcept
    {
        return frame.position + rotateVector(frame.rotation, local * frame.scale);
    }

    Vec3 localPoint(const Frame& frame, Vec3 world) noexcept
    {
        return rotateVector(conjugate(frame.rotation), world - frame.position) / frame.scale;
    }

    Frame compose(const Frame& parent, const Frame& child) noexcept
    {
        return { point(parent, child.position), multiply(parent.rotation, child.rotation), parent.scale * child.scale };
    }

    Frame inverse(const Frame& frame) noexcept
    {
        const auto rotation = conjugate(frame.rotation);
        return { rotateVector(rotation, frame.position * -1) / frame.scale, rotation, 1 / frame.scale };
    }

    Frame interpolate(const Frame& from, const Frame& to, double t) noexcept
    {
        // Take the short way round.
        Quat end = to.rotation;
        if (dot(from.rotation, end) < 0) {
            end = { -end.w, -end.x, -end.y, -end.z };
        }
        const Quat blended{
            from.rotation.w + (end.w - from.rotation.w) * t,
            from.rotation.x + (end.x - from.rotation.x) * t,
            from.rotation.y + (end.y - from.rotation.y) * t,
            from.rotation.z + (end.z - from.rotation.z) * t
        };
        Quat rotation;
        if (!tryNormalize(blended, rotation)) {
            rotation = from.rotation;
        }
        return { from.position + (to.position - from.position) * t, rotation, from.scale + (to.scale - from.scale) * t };
    }

    Frame sample(std::span<const Frame> frames, double progress) noexcept
    {
        if (frames.empty()) {
            return {};
        }
        const double position = std::clamp(progress, 0.0, 1.0) * static_cast<double>(frames.size() - 1);
        const auto index = static_cast<std::size_t>(position);
        const auto next = (std::min)(index + 1, frames.size() - 1);
        return interpolate(frames[index], frames[next], position - static_cast<double>(index));
    }

    StoredRotation toNiRotation(Quat rotation) noexcept
    {
        const auto x = rotateVector(rotation, { 1, 0, 0 });
        const auto y = rotateVector(rotation, { 0, 1, 0 });
        const auto z = rotateVector(rotation, { 0, 0, 1 });
        return { x.x, x.y, x.z, y.x, y.y, y.z, z.x, z.y, z.z };
    }

    std::optional<Quat> fromNiRotation(const StoredRotation& m) noexcept
    {
        for (const double value : m) {
            if (!std::isfinite(value)) {
                return std::nullopt;
            }
        }
        // Rows must be orthonormal ...
        for (int row = 0; row < 3; ++row) {
            for (int other = 0; other < 3; ++other) {
                double sum = 0;
                for (int k = 0; k < 3; ++k) {
                    sum += m[row * 3 + k] * m[other * 3 + k];
                }
                if (std::abs(sum - (row == other ? 1.0 : 0.0)) > 0.01) {
                    return std::nullopt;
                }
            }
        }
        // ... and right-handed (no mirror).
        if (dot(cross(Vec3{ m[0], m[1], m[2] }, Vec3{ m[3], m[4], m[5] }), Vec3{ m[6], m[7], m[8] }) < 0.99) {
            return std::nullopt;
        }

        // Read the transpose as an ordinary active rotation matrix, then convert.
        const double a = m[0], b = m[3], c = m[6];
        const double d = m[1], e = m[4], f = m[7];
        const double g = m[2], h = m[5], i = m[8];
        Quat q;
        const double trace = a + e + i;
        if (trace > 0) {
            const double s = std::sqrt(trace + 1) * 2;
            q = { s * 0.25, (h - f) / s, (c - g) / s, (d - b) / s };
        } else if (a > e && a > i) {
            const double s = std::sqrt(1 + a - e - i) * 2;
            q = { (h - f) / s, s * 0.25, (b + d) / s, (c + g) / s };
        } else if (e > i) {
            const double s = std::sqrt(1 + e - a - i) * 2;
            q = { (c - g) / s, (b + d) / s, s * 0.25, (f + h) / s };
        } else {
            const double s = std::sqrt(1 + i - a - e) * 2;
            q = { (d - b) / s, (c + g) / s, (f + h) / s, s * 0.25 };
        }
        Quat normalized;
        if (!tryNormalize(q, normalized)) {
            return std::nullopt;
        }
        return normalized;
    }

    Grip mirrorGrip(const Grip& right) noexcept
    {
        Grip left = right;
        for (auto& finger : left.fingers) {
            finger.position.z = -finger.position.z;
            finger.rotation.x = -finger.rotation.x;
            finger.rotation.y = -finger.rotation.y;
        }
        return left;
    }

    Vec3 palmPoint(const Grip& grip) noexcept
    {
        // Average of the five finger bases and the wrist (at the origin), with y set to -0.25.
        Vec3 palm;
        for (std::size_t i = 0; i < grip.fingers.size(); i += 3) {
            palm = palm + grip.fingers[i].position;
        }
        palm = palm / 6.0;
        palm.y = -0.25;
        return palm;
    }
}
