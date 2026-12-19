// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "lyra_engine.h"
#include <algorithm>
#include <array>
#include <cmath>

// Specular field shared by the binaural impulse response and the cutaway.
namespace acoustics {
inline constexpr int maxOrder = 6;
inline constexpr double earHeight = 1.2;
inline double soundSpeed(const LyraRoom& room)
{
    return 331.3 * std::sqrt(1 + room.temperature_c / 273.15);
}
inline double pathGain(int order, double distance)
{
    return 1.0 / ((1 << order) * (std::max)(0.05, distance));
}

// Power absorption, indexed by the public material IDs. Octaves from 125 Hz to 8 kHz.
using Bands = std::array<double, 7>;
inline constexpr Bands absorption[] = {
    {0.29, 0.10, 0.05, 0.04, 0.07, 0.09, 0.09}, // Drywall
    {0.02, 0.02, 0.03, 0.04, 0.05, 0.06, 0.07}, // Plaster
    {0.28, 0.22, 0.17, 0.09, 0.10, 0.11, 0.10}, // Wood
    {0.35, 0.25, 0.18, 0.12, 0.07, 0.04, 0.03}, // Glass
    {0.01, 0.01, 0.02, 0.02, 0.02, 0.03, 0.03}, // Concrete
    {0.08, 0.24, 0.57, 0.69, 0.71, 0.73, 0.73}, // Carpet
    {0.15, 0.11, 0.10, 0.07, 0.06, 0.07, 0.07}, // Hardwood
    {0.01, 0.01, 0.01, 0.01, 0.02, 0.02, 0.02}, // Tile
    {0.20, 0.55, 0.85, 0.95, 0.97, 0.95, 0.90}, // Acoustic panel
    {0.03, 0.03, 0.03, 0.04, 0.05, 0.07, 0.07}, // Unpainted brick
    {0.05, 0.10, 0.20, 0.30, 0.40, 0.45, 0.45}, // Porous cork
    {0.14, 0.35, 0.55, 0.72, 0.70, 0.65, 0.65}  // Heavy gathered curtain
};
static_assert(std::size(absorption) == LYRA_MATERIAL_COUNT);

// The axis mirrors with each image. Evaluate pressure in the outgoing
// direction, before the room surfaces absorb it.
struct Beam {
    double x, y, z, exponent;
    Beam(const LyraAim3D& aim, int speaker)
    {
        constexpr double radians = .017453292519943295;
        const double angle = aim.degrees[speaker]*radians;
        const double width = aim.width_deg[speaker];
        const double pitch = aim.pitch_deg[speaker]*radians;
        x = std::sin(angle)*std::cos(pitch);
        y = -std::cos(angle)*std::cos(pitch);
        z = std::sin(pitch);
        // 1/8 + 7/8 * (3/7) = 1/2 at the edge of the specified beam.
        exponent = width ? std::log(3./7)/std::log(.5+.5*std::cos(width*radians*.5)) : 0;
    }
    double pressure(double cosine) const
    {
        return exponent ? .125+.875*std::pow(std::clamp(.5+.5*cosine,0.,1.),exponent) : 1;
    }
    double gain(double dx, double dy, double dz, double distance) const
    {
        return distance>0 ? pressure((x*dx+y*dy+z*dz)/distance) : 1;
    }
};

struct Image {
    int index;
    double position;
    int lowHits() const { return (std::abs(index)+(index<0))/2; }
    int highHits() const { return (std::abs(index)+(index>0))/2; }
};

// The signed cell determines parity and which surface was hit an extra time.
// On a boundary two adjacent cells coincide; keep only the lower order image.
struct ImageAxis {
    Image cells[2 * maxOrder + 1];
    int count = 0;
    ImageAxis(double source, double length, int order)
    {
        auto position = [=](int i) {
            return i % 2 == 0 ? i * length + source : (i + 1) * length - source;
        };
        for (int i = -order; i <= order; ++i) {
            const double p = position(i);
            if (i && p == position(i + (i < 0 ? 1 : -1))) continue;
            cells[count++] = {i, p};
        }
    }
    const Image* begin() const { return cells; }
    const Image* end() const { return cells + count; }
};
}
