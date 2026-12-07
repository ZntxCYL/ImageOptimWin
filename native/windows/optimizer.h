#pragma once
#include <filesystem>
#include <string>
#include <atomic>
#include <cstdint>
namespace nativeopt {
namespace fs=std::filesystem;
struct Options {
    bool lossy=false, stripPng=false, stripJpeg=false, preserve=true;
    bool oxipng=true,pngquant=true,jpegoptim=true,jpegtran=true,gifsicle=true,svgm=true;
    int level=2,pngQuality=80,jpegQuality=80,theme=0;
    fs::path tools;
};
struct Result {
    std::uintmax_t before=0,after=0;
    std::wstring message;
    fs::path backup;
    bool success=false, changed=false, cancelled=false;
};
bool supported(const fs::path&);
Result optimize(const fs::path&,const Options&,std::atomic_bool&,bool commit,const fs::path& backup={},const fs::path& backupDirectory={});
bool restore(const fs::path& source,const fs::path& backup,std::wstring& error);
fs::path tools_directory();
}
