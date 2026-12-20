// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "room_materials.h"
#include <algorithm>
#include <cmath>

// Specular field shared by the binaural impulse response and the cutaway.
namespace acoustics {
inline constexpr int maxOrder = 6;
inline constexpr double earHeight = 1.2;
inline constexpr double minDirectDistance = .5;
inline double directGain(double distance)
{
    return 3.5 / (std::max)(minDirectDistance, distance);
}
inline double soundSpeed(const LyraRoom& room)
{
    return 331.3 * std::sqrt(1 + room.temperature_c / 273.15);
}
inline double pathGain(int order, double distance)
{
    return 1.0 / ((1 << order) * (std::max)(0.05, distance));
}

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
