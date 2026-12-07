#pragma once
#include "update.h"
namespace nativeui {
bool show_update_dialog(HWND owner,const nativeupdate::Release&,bool dark,std::atomic_bool& cancel);
}
