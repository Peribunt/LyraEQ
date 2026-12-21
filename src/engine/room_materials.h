// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "lyra_engine.h"
#include <array>
#include <iterator>

namespace acoustics {
// Power absorption, indexed by saved material ID. Octaves from 125 Hz to 8 kHz.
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
    {0.14, 0.35, 0.55, 0.72, 0.70, 0.65, 0.65}, // Heavy gathered curtain
    {0.01, 0.02, 0.03, 0.035,0.04, 0.05, 0.06}, // Split slate
    {0.10, 0.08, 0.07, 0.055,0.05, 0.05, 0.06}, // Bonded parquet
    {0.05, 0.11, 0.30, 0.48, 0.61, 0.68, 0.69}, // Wool rug
    {0.06, 0.18, 0.38, 0.62, 0.79, 0.86, 0.87}, // Felt tiles
    {0.09, 0.29, 0.67, 0.91, 0.96, 0.98, 0.97}, // Wedge foam
    {0.16, 0.36, 0.42, 0.34, 0.26, 0.21, 0.18}, // Slatted timber over felt
    {0.11, 0.16, 0.22, 0.26, 0.30, 0.32, 0.32}, // Uneven bookshelves
    {0, 0, 0, 0, 0, 0, 0},                    // Ideal rigid diffuser
    {0.13, 0.09, 0.08, 0.06, 0.05, 0.05, 0.05}, // Bamboo
    {0.04, 0.06, 0.12, 0.22, 0.32, 0.38, 0.40}, // Light linen
    {0.01, 0.01, 0.015,0.02, 0.025,0.03, 0.04}, // Polished terrazzo
    {0.12, 0.07, 0.04, 0.03, 0.03, 0.04, 0.05}  // Round corrugated steel sheet
};
static_assert(std::size(absorption) == LYRA_MATERIAL_COUNT);

// Broadband reflected power, including the part that scatters. Use the
// same low/mid/high balance for the material readout and main wavefronts.
constexpr double reflectivity(int material)
{
    const auto& a = absorption[material];
    return 1-.15*a[0]-.45*(a[1]+a[2]+a[3])/3-.40*(a[4]+a[5]+a[6])/3;
}

// Broadband fraction of *reflected* power dispersed rather than returned in the mirror direction.
constexpr double scattering(int material)
{
    switch (material) {
    case LYRA_SLATE: return .18;
    case LYRA_SLATS: return .40;
    case LYRA_BOOKSHELF: return .60;
    case LYRA_DIFFUSER: return .80;
    case LYRA_METAL_ROOF: return .35;
    default: return 0;
    }
}

constexpr double specularPower(int material)
{
    return (1-absorption[material][3])*(1-scattering(material));
}

// The Studio publisher supplies the original nine curves. Zero means use its live value.
using SurfaceOverrides = std::array<int, LYRA_SURFACES>;
}
