// SPDX-License-Identifier: GPL-2.0-or-later
#include "hearing_profile.h"
#include "endpoints.h"
#include "live_config.h"
#include "managed_impulses.h"
#include <algorithm>
#include <fstream>
#include <locale>
#include <sstream>
#include <stdexcept>

namespace hearing {
namespace fs = std::filesystem;

bool supported(const Endpoint& output)
{
    return output.physical() && output.channels==2 && output.frontLR && output.rate>=22050 &&
           desk_ir::guid(std::wstring_view(output.guid));
}

static fs::path file(const fs::path& data,const Endpoint& output)
{
    if (!desk_ir::guid(std::wstring_view(output.guid))) throw std::invalid_argument("Invalid playback device");
    return data/(L"hearing-"+output.guid+L".state");
}

std::optional<Profile> load(const fs::path& data,const Endpoint& output)
{
    std::ifstream in(file(data,output));
    in.imbue(std::locale::classic());
    Profile profile;
    int version;
    if (!(in>>version>>profile.enabled) || version!=1) return {};
    for (auto& ear : profile.thresholds) for (auto& db : ear) {
        if (!(in>>db) || (db!=missing && (db<floorDb || db>0))) return {};
    }
    if (!(in>>std::ws).eof()) return {};
    return profile;
}

void save(const fs::path& data,const Endpoint& output,const std::optional<Profile>& profile)
{
    const auto path = file(data,output);
    if (!profile) { fs::remove(path); return; }
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "1 " << profile->enabled;
    for (const auto& ear : profile->thresholds) {
        out << '\n';
        for (int db : ear) out << db << ' ';
    }
    fs::create_directories(data);
    live::writeAtomic(path,out.str());
}

std::string filters(const Gains& gains)
{
    // Interpolate between measured bands instead of stacking overlapping peaks.
    // A single trim for both ears preserves their relative balance.
    if (gains==Gains{}) return {};
    std::ostringstream out;
    out.imbue(std::locale::classic());
    out << "# Personal hearing correction\r\nChannel: all\r\n";
    if (const float trim = headroom(gains); trim>0) out << "Preamp: -" << trim << " dB\r\n";
    for (int ear=0;ear<2;++ear) {
        const auto& row = gains[ear];
        if (std::all_of(row.begin(),row.end(),[](float db){ return db==0; })) continue;
        out << (ear ? "Channel: R" : "Channel: L") << "\r\nGraphicEQ: 62 0";
        for (size_t i=0;i<row.size();++i) out << "; " << frequencies[i] << ' ' << row[i];
        out << "; 16000 0\r\n";
    }
    out << "Channel: all\r\n";
    return out.str();
}
}
