#pragma once
#include "optimizer.h"
#include <windows.h>
#include <filesystem>
namespace nativeopt {
std::filesystem::path app_data();
Options load_settings();
bool save_settings(const Options&);
bool edit_settings(HWND owner,Options&);
bool dark_theme(const Options&);
}
