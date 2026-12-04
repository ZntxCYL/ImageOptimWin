#include "settings.h"
#include <shlobj.h>
#include <objbase.h>
#include <commctrl.h>
#include <nlohmann/json.hpp>
#include <fstream>
#include <algorithm>
#include <stdexcept>
using json=nlohmann::json;
namespace nativeopt {
namespace {
json read(){
    try{std::ifstream in(app_data()/L"settings.json",std::ios::binary);if(in){json j;in>>j;if(j.is_object())return j;}}catch(...){}
    return json::object();
}
template<class T>T get(const json& j,const char* key,T fallback){try{return j.at(key).get<T>();}catch(...){return fallback;}}
std::wstring wide(const std::string& s){
    if(s.empty())return {};
    int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),nullptr,0);
    if(!n)return {};std::wstring w(n,L'\0');
    MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),w.data(),n);return w;
}
std::string utf8(const std::wstring& w){
    if(w.empty())return {};int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,w.data(),static_cast<int>(w.size()),nullptr,0,nullptr,nullptr);
    if(!n)return {};std::string s(n,'\0');WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,w.data(),static_cast<int>(w.size()),s.data(),n,nullptr,nullptr);return s;
}
constexpr int Engine=200,Lossy=206,StripPng=207,StripJpeg=208,Preserve=209,PngQ=210,JpegQ=211,Level=212,Theme=213,Tools=214,Browse=215;
void check(HWND w,int id,bool b){CheckDlgButton(w,id,b?BST_CHECKED:BST_UNCHECKED);}
bool checked(HWND w,int id){return IsDlgButtonChecked(w,id)==BST_CHECKED;}
INT_PTR CALLBACK preferences(HWND w,UINT msg,WPARAM wp,LPARAM lp){
    auto o=reinterpret_cast<Options*>(GetWindowLongPtrW(w,DWLP_USER));
    if(msg==WM_INITDIALOG){
        o=reinterpret_cast<Options*>(lp);SetWindowLongPtrW(w,DWLP_USER,reinterpret_cast<LONG_PTR>(o));
        bool vals[]={o->oxipng,o->pngquant,o->jpegoptim,o->jpegtran,o->gifsicle,o->svgm};
        for(int i=0;i<6;++i)check(w,Engine+i,vals[i]);
        check(w,Lossy,o->lossy);check(w,StripPng,o->stripPng);check(w,StripJpeg,o->stripJpeg);check(w,Preserve,o->preserve);
        SetDlgItemInt(w,PngQ,o->pngQuality,FALSE);SetDlgItemInt(w,JpegQ,o->jpegQuality,FALSE);
        for(auto s:{L"快速",L"均衡",L"充分"})SendDlgItemMessageW(w,Level,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));
        for(auto s:{L"跟随系统",L"浅色",L"深色"})SendDlgItemMessageW(w,Theme,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(s));
        SendDlgItemMessageW(w,Level,CB_SETCURSEL,o->level-1,0);SendDlgItemMessageW(w,Theme,CB_SETCURSEL,o->theme,0);
        SetDlgItemTextW(w,Tools,o->tools.c_str());return TRUE;
    }
    if(msg==WM_COMMAND&&o){
        switch(LOWORD(wp)){
        case Browse:{
            BROWSEINFOW b{};b.hwndOwner=w;b.lpszTitle=L"选择可信的压缩工具目录";b.ulFlags=BIF_RETURNONLYFSDIRS|BIF_NEWDIALOGSTYLE;
            auto pidl=SHBrowseForFolderW(&b);if(pidl){wchar_t path[MAX_PATH]{};if(SHGetPathFromIDListW(pidl,path))SetDlgItemTextW(w,Tools,path);CoTaskMemFree(pidl);}return TRUE;
        }
        case IDCANCEL:EndDialog(w,IDCANCEL);return TRUE;
        case IDOK:{
            BOOL a=FALSE,b=FALSE;auto png=GetDlgItemInt(w,PngQ,&a,FALSE),jpg=GetDlgItemInt(w,JpegQ,&b,FALSE);
            if(!a||!b||png<40||png>100||jpg<40||jpg>100){MessageBoxW(w,L"画质范围为 40–100。",L"偏好设置",MB_OK|MB_ICONWARNING);return TRUE;}
            wchar_t path[32768]{};GetDlgItemTextW(w,Tools,path,32768);
            std::filesystem::path tools(path);std::error_code ec;
            if(!tools.empty()&&(!tools.is_absolute()||!std::filesystem::is_directory(tools,ec))){MessageBoxW(w,L"工具目录必须是有效的绝对路径。",L"偏好设置",MB_OK|MB_ICONWARNING);return TRUE;}
            if(tools!=o->tools&&!tools.empty()&&MessageBoxW(w,L"自定义目录中的程序将被直接运行。请仅使用你信任的工具。",L"偏好设置",MB_YESNO|MB_ICONWARNING)!=IDYES)return TRUE;
            o->oxipng=checked(w,Engine);o->pngquant=checked(w,Engine+1);o->jpegoptim=checked(w,Engine+2);o->jpegtran=checked(w,Engine+3);o->gifsicle=checked(w,Engine+4);o->svgm=checked(w,Engine+5);
            o->lossy=checked(w,Lossy);o->stripPng=checked(w,StripPng);o->stripJpeg=checked(w,StripJpeg);o->preserve=checked(w,Preserve);
            o->pngQuality=png;o->jpegQuality=jpg;o->level=std::clamp(int(SendDlgItemMessageW(w,Level,CB_GETCURSEL,0,0))+1,1,3);
            o->theme=std::clamp(int(SendDlgItemMessageW(w,Theme,CB_GETCURSEL,0,0)),0,2);o->tools=tools;
            EndDialog(w,IDOK);return TRUE;
        }
        }
    }return FALSE;
}
}
std::filesystem::path app_data(){
    PWSTR p=nullptr;if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&p)))throw std::runtime_error("LOCALAPPDATA unavailable");
    std::filesystem::path result(p);CoTaskMemFree(p);return result/L"ImageOptimWin";
}
Options load_settings(){
    Options o;auto j=read();
    o.lossy=get(j,"EnableLossy",o.lossy);o.stripPng=get(j,"StripPngMetadata",o.stripPng);o.stripJpeg=get(j,"StripJpegMetadata",o.stripJpeg);o.preserve=get(j,"PreserveTimestamps",o.preserve);
    o.oxipng=get(j,"UseOxipng",o.oxipng);o.pngquant=get(j,"UsePngquant",o.pngquant);o.jpegoptim=get(j,"UseJpegoptim",o.jpegoptim);o.jpegtran=get(j,"UseJpegtran",o.jpegtran);o.gifsicle=get(j,"UseGifsicle",o.gifsicle);o.svgm=get(j,"UseSvgo",o.svgm);
    o.level=std::clamp(get(j,"OptimizationLevel",2),1,3);o.pngQuality=std::clamp(get(j,"PngQuality",80),40,100);o.jpegQuality=std::clamp(get(j,"JpegQuality",80),40,100);
    auto theme=get(j,"ThemeMode",std::string("System"));o.theme=theme=="Dark"?2:theme=="Light"?1:0;
    o.tools=wide(get(j,"ToolsDirectory",std::string{}));if(!o.tools.empty()&&!o.tools.is_absolute())o.tools.clear();
    return o;
}
bool save_settings(const Options& o){
    try{
        auto j=read();j["EnableLossy"]=o.lossy;j["StripPngMetadata"]=o.stripPng;j["StripJpegMetadata"]=o.stripJpeg;j["PreserveTimestamps"]=o.preserve;
        j["UseOxipng"]=o.oxipng;j["UsePngquant"]=o.pngquant;j["UseJpegoptim"]=o.jpegoptim;j["UseJpegtran"]=o.jpegtran;j["UseGifsicle"]=o.gifsicle;j["UseSvgo"]=o.svgm;
        j["OptimizationLevel"]=o.level;j["PngQuality"]=o.pngQuality;j["JpegQuality"]=o.jpegQuality;j["ThemeMode"]=o.theme==2?"Dark":o.theme==1?"Light":"System";j["ToolsDirectory"]=utf8(o.tools.wstring());
        auto dir=app_data();std::filesystem::create_directories(dir);auto tmp=dir/L"settings.native.tmp";
        {std::ofstream out(tmp,std::ios::binary|std::ios::trunc);out<<j.dump(2)<<'\n';if(!out)return false;}
        return MoveFileExW(tmp.c_str(),(dir/L"settings.json").c_str(),MOVEFILE_REPLACE_EXISTING|MOVEFILE_WRITE_THROUGH)!=FALSE;
    }catch(...){return false;}
}
bool edit_settings(HWND owner,Options& o){
    auto draft=o;if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(2),owner,preferences,reinterpret_cast<LPARAM>(&draft))!=IDOK)return false;
    if(!save_settings(draft)){MessageBoxW(owner,L"无法保存偏好设置。",L"ImageOptimWin",MB_OK|MB_ICONERROR);return false;}
    o=std::move(draft);return true;
}
bool dark_theme(const Options& o){
    if(o.theme)return o.theme==2;
    DWORD value=1,n=sizeof(value);RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&value,&n);return value==0;
}
}
