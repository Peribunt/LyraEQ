// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include "LyraEQBackend.h"
#include <filesystem>
#include <memory>
#include <string>
#undef GetObject

struct SoundRoom;
namespace studio {
using namespace winrt::Windows::Data::Json;
using Session = std::unique_ptr<LyraStudio,decltype(&lyra_studio_destroy)>;
Session open(const std::filesystem::path& data);
IJsonValue call(LyraStudio* session,const char* method,const std::string& payload={});
std::string roomJson(const SoundRoom& room);
}
