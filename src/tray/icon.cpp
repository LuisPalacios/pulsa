// The same mark as linux/pulsa.svg, sampled at the scale of the tray.
#include <algorithm>
#include <array>
#include <cmath>

#include "pulsa/tray.hpp"

namespace pulsa::tray {
namespace {

struct Colour {
    unsigned r, g, b;
};

constexpr double square(double x) { return x * x; }

// Points relative to the centre of the P's loop, in the SVG's 128-unit view box.
bool letter(double x, double y, double radius2) {
    // The stem, the arc from the left tangent to (-17, 35.1), and the rounded ends.
    return (square(x + 39) + square(y - std::clamp(y, 0.0, 44.0)) <= 64) ||
           (radius2 >= square(31) && radius2 <= square(47) && (y <= 0 || 35.1 * x + 17 * y >= 0)) ||
           (square(x + 17) + square(y - 35.1) <= 64);
}

Colour sample(IconState state, double x, double y, double slope) {
    const double radius2 = x * x + y * y;
    if (letter(x, y, radius2)) {
        return {255, 255, 255};
    }
    if (radius2 <= square(20)) {
        switch (state) {
            case IconState::busy:
                if (x <= 0 || std::abs(y) >= x * slope) {
                    return {0x42, 0xf4, 0xd6};
                }
                break;
            case IconState::open:
                return {0x48, 0xe7, 0x78};
            case IconState::closed:
                if (radius2 >= square(9)) {
                    return {0xff, 0x58, 0x62};
                }
                break;
            case IconState::unknown:
                if (std::abs(y) <= 5 && std::abs(x) <= 16) {
                    return {0xad, 0xbc, 0xd6};
                }
                break;
        }
    }

    // Projection onto the diagonal background gradient from (32, 0) to (96, 128).
    const double t = std::clamp((x + 32 + 2 * (y + 61)) / 320, 0.0, 1.0);
    return {static_cast<unsigned>(38.5 - 28 * t), static_cast<unsigned>(57.5 - 38 * t),
            static_cast<unsigned>(97.5 - 54 * t)};
}

}  // namespace

std::vector<std::uint8_t> render_argb(IconState state, int size, unsigned frame) {
    // Only the angle of the right-facing cut changes. The first frame matches the app icon.
    constexpr std::array<double, kIconFrames> slopes{1.0, 0.84, 0.50, 0.19, 0.06, 0.19, 0.50, 0.84};
    const double slope = slopes[frame % kIconFrames];
    constexpr unsigned samples = 4;
    std::vector<std::uint8_t> pixels;
    if (size <= 0) {
        return pixels;
    }
    pixels.reserve(static_cast<std::size_t>(size) * static_cast<std::size_t>(size) * 4);
    for (int py = 0; py < size; ++py) {
        for (int px = 0; px < size; ++px) {
            unsigned count = 0;
            Colour total{};
            for (unsigned sy = 0; sy < samples; ++sy) {
                for (unsigned sx = 0; sx < samples; ++sx) {
                    const double x = (px + (sx + 0.5) / samples) * 128 / size - 64;
                    const double y = (py + (sy + 0.5) / samples) * 128 / size - 64;
                    // A fourth-power curve approximates the rounded corners of the square.
                    if (square(square(x)) + square(square(y)) > square(square(64))) {
                        continue;
                    }
                    const auto colour = sample(state, x, y + 3, slope);
                    total.r += colour.r;
                    total.g += colour.g;
                    total.b += colour.b;
                    ++count;
                }
            }
            pixels.push_back(static_cast<std::uint8_t>(255 * count / (samples * samples)));
            const unsigned divisor = std::max(count, 1u);
            for (const auto channel : {total.r, total.g, total.b}) {
                pixels.push_back(static_cast<std::uint8_t>(channel / divisor));
            }
        }
    }
    return pixels;
}

}  // namespace pulsa::tray
