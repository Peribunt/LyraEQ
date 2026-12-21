// SPDX-License-Identifier: GPL-2.0-or-later
#include "releases.h"
#include "file_hash.h"
#include <winhttp.h>
#include <shlobj.h>
#undef GetObject
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <array>
#include <optional>
#include <thread>

namespace releases {
namespace fs = std::filesystem;
namespace {
using Version = std::array<unsigned,3>;
std::optional<Version> stable(std::wstring_view tag)
{
    if (tag.starts_with(L'v') || tag.starts_with(L'V')) tag.remove_prefix(1);
    Version result{};
    for (unsigned i=0;i<result.size();++i) {
        if (i && !tag.starts_with(L'.')) return {};
        if (i) tag.remove_prefix(1);
        unsigned digits = 0;
        while (!tag.empty() && tag.front()>=L'0' && tag.front()<=L'9') {
            if (++digits>9) return {};
            result[i] = result[i]*10 + (tag.front()-L'0');
            tag.remove_prefix(1);
        }
        if (!digits) return {};
    }
    if (!tag.empty()) return {};
    return result;
}

struct Internet {
    HINTERNET h;
    ~Internet() { if (h) WinHttpCloseHandle(h); }
};

template<class Sink> unsigned receive(const wchar_t* host,const wchar_t* path,unsigned limit,Sink sink)
{
    Internet session{WinHttpOpen(L"LyraEQ-Desk",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,nullptr,nullptr,0)};
    if (!session.h || !WinHttpSetTimeouts(session.h,5000,5000,10000,15000)) throw std::runtime_error("Network unavailable");
    Internet connection{WinHttpConnect(session.h,host,INTERNET_DEFAULT_HTTPS_PORT,0)};
    if (!connection.h) throw std::runtime_error("Cannot connect to GitHub");
    // WinHTTP's default redirect policy allows GitHub's HTTPS asset CDN but not HTTP downgrades.
    Internet request{WinHttpOpenRequest(connection.h,L"GET",path,nullptr,nullptr,nullptr,WINHTTP_FLAG_SECURE)};
    DWORD status = 0, length = sizeof status;
    if (!request.h || !WinHttpSendRequest(request.h,nullptr,0,nullptr,0,0,0) || !WinHttpReceiveResponse(request.h,nullptr) ||
        !WinHttpQueryHeaders(request.h,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&length,nullptr) || status!=200)
        throw std::runtime_error("GitHub request failed");
    char block[65536];
    unsigned total = 0;
    for (;;) {
        DWORD n = 0;
        if (!WinHttpReadData(request.h,block,sizeof block,&n) || n>limit-total) throw std::runtime_error("Invalid download");
        if (!n) return total;
        sink(block,n);
        total += n;
    }
}

// The app can close while a request is pending. The job owns its inputs and
// never holds a Desk reference or waits on the UI thread.
template<class F> std::future<Result> worker(F run,const wchar_t* error)
{
    std::packaged_task<Result()> job([run=std::move(run),error]() -> Result {
        try {
            winrt::init_apartment(winrt::apartment_type::multi_threaded);
            struct Apartment { ~Apartment(){ winrt::uninit_apartment(); } } apartment;
            return run();
        } catch (const winrt::hresult_error&) { return {{},error}; }
          catch (const std::runtime_error&) { return {{},error}; }
    });
    auto result = job.get_future();
    std::thread(std::move(job)).detach();
    return result;
}
}

Release parse(std::wstring_view metadata,std::wstring_view current)
{
    using namespace winrt::Windows::Data::Json;
    const auto root = JsonObject::Parse(metadata);
    if (root.GetNamedBoolean(L"draft") || root.GetNamedBoolean(L"prerelease") ||
        root.GetNamedString(L"target_commitish")!=L"main") return {};
    const std::wstring tag{root.GetNamedString(L"tag_name")};
    const auto next = stable(tag), local = stable(current);
    if (!next || !local || *next<=*local) return {};
    for (const auto& item : root.GetNamedArray(L"assets")) {
        const auto asset = item.GetObject();
        if (asset.GetNamedString(L"name")!=L"LyraEQ-Setup.exe" || asset.GetNamedString(L"state")!=L"uploaded") continue;
        const auto bytes = asset.GetNamedNumber(L"size");
        const auto digest = winrt::to_string(asset.GetNamedString(L"digest"));
        if (bytes>=1000000 && bytes<=256*1024*1024 && bytes==unsigned(bytes) && digest.size()==71 &&
            digest.starts_with("sha256:") && digest.find_first_not_of("0123456789abcdef",7)==digest.npos)
            return {tag,digest.substr(7),unsigned(bytes)};
    }
    throw std::runtime_error("No verifiable Windows installer");
}

std::future<Result> check()
{
    return worker([] {
        std::string json;
        receive(L"api.github.com",L"/repos/Peribunt/LyraEQ/releases/latest",1024*1024,
                [&](const char* block,DWORD n) { json.append(block,n); });
        auto release = parse(winrt::to_hstring(json),version);
        auto text = release.tag.empty() ? L"No newer stable release." : L"Version "+release.tag+L" is available.";
        return Result{std::move(release),std::move(text)};
    },L"Could not check GitHub releases. Try again later.");
}

bool verified(const fs::path& file,const Release& release)
{
    std::error_code ec;
    std::string hex;
    return fs::file_size(file,ec)==release.bytes && !ec && lyra::sha256(file,hex) && hex==release.digest;
}

std::future<Result> install(Release release,bool installed)
{
    return worker([release=std::move(release),installed]() -> Result {
        PWSTR local = nullptr;
        winrt::check_hresult(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&local));
        const auto folder = fs::path(local)/L"Lyra EQ"/L"updates";
        CoTaskMemFree(local);
        fs::create_directories(folder);
        const auto path = folder/(L"LyraEQ-Setup-"+release.tag+L".exe");
        const auto remote = L"/Peribunt/LyraEQ/releases/download/"+release.tag+L"/LyraEQ-Setup.exe";
        struct Partial {
            fs::path path;
            ~Partial(){ DeleteFileW(path.c_str()); }
        } partial{path.native()+L"."+std::to_wstring(GetCurrentProcessId())+L".part"};
        std::ofstream file(partial.path,std::ios::binary);
        file.exceptions(std::ios::badbit|std::ios::failbit);
        receive(L"github.com",remote.c_str(),release.bytes,[&](const char* data,DWORD n){ file.write(data,n); });
        file.close();
        fs::rename(partial.path,path);
        // Keep the verified image locked against replacement through launch.
        winrt::handle lock{CreateFileW(path.c_str(),GENERIC_READ,FILE_SHARE_READ,nullptr,OPEN_EXISTING,0,nullptr)};
        if (lock.get()==INVALID_HANDLE_VALUE || !lock || !verified(path,release)) {
            lock.close();
            DeleteFileW(path.c_str());
            return {{},L"Installer verification failed. Nothing was run."};
        }
        std::wstring command = L"\""+path.native()+L"\"";
        if (installed) command += L" --silent-update --relaunch";
        STARTUPINFOW startup{sizeof startup};
        PROCESS_INFORMATION child{};
        if (!CreateProcessW(path.c_str(),command.data(),nullptr,nullptr,FALSE,0,nullptr,folder.c_str(),&startup,&child))
            return {{},L"Could not open Setup. Try again from Preferences."};
        CloseHandle(child.hThread);
        CloseHandle(child.hProcess);
        return {{},L"Setup started."};
    },L"Could not download the update. Try again later.");
}
}
