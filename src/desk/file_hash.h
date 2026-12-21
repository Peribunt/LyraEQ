// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <windows.h>
#include <bcrypt.h>
#include <filesystem>
#include <fstream>
#include <string>

namespace lyra {
inline bool sha256(const std::filesystem::path& file, std::string& hex)
{
    std::ifstream input(file,std::ios::binary);
    if (!input) return false;
    BCRYPT_HASH_HANDLE handle = nullptr;
    if (BCryptCreateHash(BCRYPT_SHA256_ALG_HANDLE,&handle,nullptr,0,nullptr,0,0)<0) return false;
    struct Close { BCRYPT_HASH_HANDLE h; ~Close(){ BCryptDestroyHash(h); } } close{handle};
    unsigned char buffer[65536], digest[32];
    while (input) {
        input.read(reinterpret_cast<char*>(buffer),sizeof buffer);
        const auto count = input.gcount();
        if (count && BCryptHashData(handle,buffer,ULONG(count),0)<0) return false;
    }
    if (!input.eof() || input.bad() || BCryptFinishHash(handle,digest,sizeof digest,0)<0) return false;
    constexpr char digits[] = "0123456789abcdef";
    hex.resize(sizeof digest*2);
    for (size_t i=0;i<sizeof digest;++i) {
        hex[2*i] = digits[digest[i]>>4];
        hex[2*i+1] = digits[digest[i]&15];
    }
    return true;
}
}
