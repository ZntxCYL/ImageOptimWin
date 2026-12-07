#pragma once
#include <windows.h>
#include "version.h"
#include <filesystem>
#include <vector>
#include <string>
#include <optional>
#include <atomic>
#include <cstdint>
namespace nativeupdate {
namespace fs=std::filesystem;
using Bytes=std::vector<unsigned char>;
inline constexpr char CurrentVersion[]=NATIVE_VERSION_A;
inline constexpr wchar_t NativeArchive[]=L"ImageOptimWin-native-win-x64.zip";
struct Release {
    std::string version,sha;
    std::uint64_t size=0;
    Bytes manifest,signature;
    bool cnb=false;
};
fs::path local_updates();
std::wstring widen(const std::string&);
std::string narrow(const std::wstring&);
fs::path executable_path();
std::wstring random_id();
Bytes read_bytes(const fs::path&,std::uint64_t max);
void write_bytes(const fs::path&,const Bytes&);
std::string sha256(const Bytes&);
Release verify_manifest(const Bytes&,const Bytes&,bool cnb=false);
std::optional<Release> check(std::atomic_bool& cancel);
fs::path download(const Release&,std::atomic_bool& cancel,std::atomic_uint* progress=nullptr);
void extract_verified(const fs::path& zip,const Release&,const fs::path& stage);
void launch_updater(const Release&,const fs::path& workspace);
bool health_marker(const std::wstring& token);
void install(const fs::path& install,const fs::path& workspace,DWORD parent,const std::wstring& token);
}
