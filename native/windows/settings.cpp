#include "settings.h"
#include "ui_paint.h"
#include "version.h"
#include <dwmapi.h>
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
constexpr int Engine=200,Lossy=206,StripPng=207,StripJpeg=208,Preserve=209,PngQ=210,JpegQ=211,Level=212,Theme=213,Tools=214,Browse=215,Tab=220;
struct PreferencesState {
    Options& draft;int page=0;bool ready=false,dark=false;
    HFONT font=nullptr;HBRUSH background=nullptr,input=nullptr;
    ~PreferencesState(){if(font)DeleteObject(font);if(background)DeleteObject(background);if(input)DeleteObject(input);}
    const nativeui::Palette& colors()const{return dark?nativeui::Dark:nativeui::Light;}
    unsigned dialog()const{return dark?0x2c2c2e:0xf7f7f8;}
    unsigned inputColor()const{return dark?0x303032:0xffffff;}
};
bool checked(HWND w,int id){return IsDlgButtonChecked(w,id)==BST_CHECKED;}
void position_preferences(HWND w,PreferencesState& state){
    if(!state.ready)return;
    RECT r{};GetClientRect(w,&r);int width=static_cast<int>(nativeui::dip(w,r.right)),height=static_cast<int>(nativeui::dip(w,r.bottom));
    auto p=[&](int n){return nativeui::px(w,n);};
    auto move=[&](int id,int x,int y,int cw,int ch){MoveWindow(GetDlgItem(w,id),p(x),p(y),p(cw),p(ch),TRUE);};
    auto show=[&](int id,int page){ShowWindow(GetDlgItem(w,id),state.page==page?SW_SHOW:SW_HIDE);};
    int x=249, right=width-28, gap=std::max(0,std::min(10,(height-474)/3));
    int meta=150+gap,files=meta+103+gap,tools=files+76+gap;
    const int tw[]={57,57,81,57};int tx=16;for(int i=0;i<4;++i){move(Tab+i,tx,16,tw[i],32);tx+=tw[i]+3;}
    for(int i=0;i<6;++i){move(Engine+i,39,87+i*30,175,24);show(Engine+i,0);}
    move(Theme,x+10,99,170,150);show(Theme,0);
    move(StripPng,x+10,meta+22,right-x-20,22);show(StripPng,0);
    move(StripJpeg,x+10,meta+47,right-x-20,22);show(StripJpeg,0);
    move(Preserve,x+10,files+22,right-x-20,22);show(Preserve,0);
    move(Tools,x+10,tools+47,right-x-99,26);show(Tools,0);
    move(Browse,right-82,tools+47,72,26);show(Browse,0);
    move(Lossy,45,77,width-90,24);show(Lossy,1);
    move(JpegQ,45,174,width-145,30);show(JpegQ,1);
    move(PngQ,45,249,width-145,30);show(PngQ,1);
    move(Level,45,168,width-90,34);show(Level,2);
    move(IDCANCEL,width-205,height-45,90,29);move(IDOK,width-106,height-45,90,29);
    InvalidateRect(w,nullptr,FALSE);
}
void draw_preferences(HWND w,HDC dc,PreferencesState& state){
    RECT r{};GetClientRect(w,&r);nativeui::Canvas c(w,dc,r);if(!c)return;
    const auto& p=state.colors();float width=c.width,height=c.height;
    c.fill(0,0,width,height,state.dialog());c.fill(16,48,width-16,height-58,p.window);
    if(state.page==0){
        float x=249,right=width-28,gap=std::max(0.0f,std::min(10.0f,(height-474)/3));
        float meta=150+gap,files=meta+103+gap,tools=files+76+gap;
        auto group=[&](float left,float top,float rgt,float bottom,std::wstring_view label){
            c.line(left,top+7,rgt,top+7,p.border);c.line(left,top+7,left,bottom,p.border);
            c.line(rgt,top+7,rgt,bottom,p.border);c.line(left,bottom,rgt,bottom,p.border);
            float labelW=std::min(rgt-left-8,static_cast<float>(label.size())*12+8);
            c.fill(left+7,top,left+7+labelW,top+16,p.window);c.text(label,left+9,top,left+7+labelW,top+16,12,p.text);
        };
        group(28,66,237,height-70,L"启用压缩引擎");
        group(x,66,right,150,L"界面外观");
        c.text(L"颜色主题",x+10,82,right-10,99,12,p.text);
        c.text(L"跟随系统时，Windows 更换应用颜色后会自动同步，无需重启。",x+10,126,right-10,148,11,p.muted);
        group(x,meta,right,meta+103,L"元数据与颜色配置");
        c.text(L"注意：清理元数据可能移除版权信息和颜色资料。",x+32,meta+73,right-10,meta+99,11,p.muted);
        group(x,files,right,files+76,L"文件处理");
        c.text(L"仅在结果更小时替换源文件。恢复原图仅在本次运行期间有效。",x+32,files+45,right-10,files+72,11,p.muted);
        group(x,tools,right,std::max(tools+80,height-70),L"Windows 压缩工具位置（高级）");
        c.text(L"发布版已内置压缩器。一般无需手动指定，仅供高级用户覆盖目录。",x+10,tools+19,right-10,tools+44,11,p.secondary);
    }else if(state.page==1){
        c.text(L"有损 JPEG / PNG 会改变像素。关闭时仅使用无损压缩引擎。",67,105,width-45,126,12,p.secondary);
        c.text(L"JPEG 画质",45,148,width-45,168,12,p.text,DWRITE_TEXT_ALIGNMENT_LEADING,true);
        c.text(L"PNG 画质",45,223,width-45,243,12,p.text,DWRITE_TEXT_ALIGNMENT_LEADING,true);
        auto jpeg=std::to_wstring(SendDlgItemMessageW(w,JpegQ,TBM_GETPOS,0,0))+L"%";
        auto png=std::to_wstring(SendDlgItemMessageW(w,PngQ,TBM_GETPOS,0,0))+L"%";
        c.text(jpeg,width-99,174,width-45,204,12,p.text,DWRITE_TEXT_ALIGNMENT_TRAILING);
        c.text(png,width-99,249,width-45,279,12,p.text,DWRITE_TEXT_ALIGNMENT_TRAILING);
        c.text(L"当前版本暂不提供 GIF 有损压缩。",45,294,width-45,317,11,p.muted);
    }else if(state.page==2){
        c.text(L"选择图片压缩时的优化强度",45,79,width-45,100,12,p.text,DWRITE_TEXT_ALIGNMENT_LEADING,true);
        c.text(L"OxiPNG 等级越高耗时通常越长；其他引擎使用各自的优化模式。",45,110,width-45,137,12,p.secondary);
        c.text(L"快速",45,212,width-45,234,12,p.text);c.text(L"均衡",45,212,width-45,234,12,p.text,DWRITE_TEXT_ALIGNMENT_CENTER);c.text(L"充分",45,212,width-45,234,12,p.text,DWRITE_TEXT_ALIGNMENT_TRAILING);
    }else{
        c.text(L"ImageOptimWin",45,77,width-45,103,19,p.text,DWRITE_TEXT_ALIGNMENT_LEADING,true);
        c.text(L"当前版本：v" NATIVE_VERSION_W,45,115,width-45,135,13,p.text);
        c.text(L"Windows x64 · C++ / Win32",45,143,width-45,162,12,p.secondary);
        c.text(L"非官方 Windows 图片优化工具。更新由 GitHub Releases 提供，安装前验证数字签名和文件校验值。",45,182,width-45,225,12,p.secondary);
        c.text(L"项目地址：github.com/ZntxCYL/ImageOptimWin",45,239,width-45,260,12,p.secondary);
    }
}
INT_PTR CALLBACK preferences(HWND w,UINT msg,WPARAM wp,LPARAM lp){
    auto s=reinterpret_cast<PreferencesState*>(GetWindowLongPtrW(w,DWLP_USER));
    if(msg==WM_INITDIALOG){
        s=reinterpret_cast<PreferencesState*>(lp);SetWindowLongPtrW(w,DWLP_USER,reinterpret_cast<LONG_PTR>(s));auto& o=s->draft;
        s->dark=dark_theme(o);const auto& p=s->colors();s->background=CreateSolidBrush(nativeui::rgb(p.window));s->input=CreateSolidBrush(nativeui::rgb(s->inputColor()));
        s->font=CreateFontW(-nativeui::px(w,12),0,0,0,FW_NORMAL,FALSE,FALSE,FALSE,DEFAULT_CHARSET,OUT_DEFAULT_PRECIS,CLIP_DEFAULT_PRECIS,CLEARTYPE_QUALITY,DEFAULT_PITCH,L"Segoe UI");
        BOOL useDark=s->dark;DwmSetWindowAttribute(w,20,&useDark,sizeof(useDark));
        auto icon=LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1));SendMessageW(w,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(icon));
        auto control=[&](const wchar_t* cls,const wchar_t* label,int id,DWORD style,DWORD ex=0){
            auto h=CreateWindowExW(ex,cls,label,WS_CHILD|WS_TABSTOP|style,0,0,0,0,w,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
            SendMessageW(h,WM_SETFONT,reinterpret_cast<WPARAM>(s->font),FALSE);return h;
        };
        const wchar_t* tabs[]={L"通用",L"画质",L"优化等级",L"关于"};
        for(int i=0;i<4;++i)control(L"BUTTON",tabs[i],Tab+i,BS_OWNERDRAW);
        const wchar_t* engines[]={L"OxiPNG",L"pngquant（有损）",L"JPEGOptim",L"Jpegtran",L"Gifsicle",L"SVGM"};
        bool vals[]={o.oxipng,o.pngquant,o.jpegoptim,o.jpegtran,o.gifsicle,o.svgm};
        auto checkbox=[&](const wchar_t* label,int id,bool value){control(L"BUTTON",label,id,BS_AUTOCHECKBOX);CheckDlgButton(w,id,value?BST_CHECKED:BST_UNCHECKED);};
        for(int i=0;i<6;++i)checkbox(engines[i],Engine+i,vals[i]);
        checkbox(L"启用有损压缩",Lossy,o.lossy);checkbox(L"清除 PNG 可安全移除的元数据",StripPng,o.stripPng);
        checkbox(L"清除 JPEG 元数据（EXIF、GPS、色彩配置等）",StripJpeg,o.stripJpeg);checkbox(L"保留文件创建与修改时间",Preserve,o.preserve);
        control(L"COMBOBOX",L"",Theme,CBS_DROPDOWNLIST|WS_VSCROLL);
        for(auto label:{L"跟随 Windows 系统",L"浅色模式",L"深色模式"})SendDlgItemMessageW(w,Theme,CB_ADDSTRING,0,reinterpret_cast<LPARAM>(label));
        SendDlgItemMessageW(w,Theme,CB_SETCURSEL,o.theme,0);
        control(L"EDIT",o.tools.c_str(),Tools,ES_AUTOHSCROLL,WS_EX_CLIENTEDGE);control(L"BUTTON",L"浏览…",Browse,BS_OWNERDRAW);
        auto slider=[&](int id,int min,int max,int value,DWORD style){
            control(TRACKBAR_CLASSW,L"",id,style);SendDlgItemMessageW(w,id,TBM_SETRANGE,TRUE,MAKELONG(min,max));SendDlgItemMessageW(w,id,TBM_SETPOS,TRUE,value);
            SendDlgItemMessageW(w,id,TBM_SETLINESIZE,0,1);
        };
        slider(PngQ,40,100,o.pngQuality,TBS_NOTICKS);slider(JpegQ,40,100,o.jpegQuality,TBS_NOTICKS);slider(Level,1,3,o.level,TBS_AUTOTICKS|TBS_BOTTOM);
        control(L"BUTTON",L"取消",IDCANCEL,BS_OWNERDRAW);control(L"BUTTON",L"保存",IDOK,BS_OWNERDRAW);
        RECT owner{};GetWindowRect(GetParent(w),&owner);int width=nativeui::px(w,705),height=nativeui::px(w,580);
        SetWindowPos(w,nullptr,owner.left+(owner.right-owner.left-width)/2,owner.top+(owner.bottom-owner.top-height)/2,width,height,SWP_NOZORDER);
        s->ready=true;position_preferences(w,*s);
        for(int id:{Tab,Tab+1,Tab+2,Tab+3,IDCANCEL,IDOK})ShowWindow(GetDlgItem(w,id),SW_SHOW);
        return TRUE;
    }
    if(!s)return FALSE;
    if(msg==WM_SIZE){position_preferences(w,*s);return TRUE;}
    if(msg==WM_GETMINMAXINFO){auto info=reinterpret_cast<MINMAXINFO*>(lp);info->ptMinTrackSize={nativeui::px(w,650),nativeui::px(w,520)};return TRUE;}
    if(msg==WM_HSCROLL){InvalidateRect(w,nullptr,FALSE);return TRUE;}
    if(msg==WM_ERASEBKGND)return TRUE;
    if(msg==WM_PAINT){PAINTSTRUCT ps{};auto dc=BeginPaint(w,&ps);draw_preferences(w,dc,*s);EndPaint(w,&ps);return TRUE;}
    if(msg==WM_PRINTCLIENT){draw_preferences(w,reinterpret_cast<HDC>(wp),*s);return TRUE;}
    if(msg==WM_CTLCOLORSTATIC||msg==WM_CTLCOLORBTN||msg==WM_CTLCOLOREDIT||msg==WM_CTLCOLORLISTBOX){
        auto dc=reinterpret_cast<HDC>(wp);SetTextColor(dc,nativeui::rgb(s->colors().text));SetBkColor(dc,nativeui::rgb(msg==WM_CTLCOLOREDIT||msg==WM_CTLCOLORLISTBOX?s->inputColor():s->colors().window));
        return reinterpret_cast<INT_PTR>(msg==WM_CTLCOLOREDIT||msg==WM_CTLCOLORLISTBOX?s->input:s->background);
    }
    if(msg==WM_DRAWITEM){
        const auto& d=*reinterpret_cast<DRAWITEMSTRUCT*>(lp);nativeui::Canvas c(d.hwndItem,d.hDC,d.rcItem);if(!c)return TRUE;
        const auto& p=s->colors();bool tab=d.CtlID>=Tab&&d.CtlID<Tab+4;
        c.fill(0,0,c.width,c.height,tab||d.CtlID==IDOK||d.CtlID==IDCANCEL?s->dialog():p.window);
        auto color=tab?(static_cast<int>(d.CtlID)-Tab==s->page?p.window:p.footer):p.button;
        if(d.itemState&ODS_SELECTED)color=p.hover;
        c.rounded(.5f,.5f,c.width-.5f,c.height-.5f,5,color,p.border,true);
        wchar_t label[32]{};GetWindowTextW(d.hwndItem,label,32);
        c.text(label,0,0,c.width,c.height,12,p.text,DWRITE_TEXT_ALIGNMENT_CENTER);return TRUE;
    }
    if(msg==WM_CLOSE){EndDialog(w,IDCANCEL);return TRUE;}
    if(msg==WM_COMMAND){
        auto& o=s->draft;int id=LOWORD(wp);
        if(id>=Tab&&id<Tab+4){s->page=id-Tab;position_preferences(w,*s);RedrawWindow(w,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);return TRUE;}
        switch(id){
        case Browse:{
            BROWSEINFOW b{};b.hwndOwner=w;b.lpszTitle=L"选择可信的压缩工具目录";b.ulFlags=BIF_RETURNONLYFSDIRS|BIF_NEWDIALOGSTYLE;
            auto pidl=SHBrowseForFolderW(&b);if(pidl){wchar_t path[MAX_PATH]{};if(SHGetPathFromIDListW(pidl,path))SetDlgItemTextW(w,Tools,path);CoTaskMemFree(pidl);}return TRUE;
        }
        case IDCANCEL:EndDialog(w,IDCANCEL);return TRUE;
        case IDOK:{
            wchar_t path[32768]{};GetDlgItemTextW(w,Tools,path,32768);
            std::filesystem::path tools(path);std::error_code ec;
            if(!tools.empty()&&(!tools.is_absolute()||!std::filesystem::is_directory(tools,ec))){MessageBoxW(w,L"工具目录必须是有效的绝对路径。",L"偏好设置",MB_OK|MB_ICONWARNING);return TRUE;}
            if(tools!=o.tools&&!tools.empty()&&MessageBoxW(w,L"自定义目录中的程序将被直接运行。请仅使用你信任的工具。",L"偏好设置",MB_YESNO|MB_ICONWARNING)!=IDYES)return TRUE;
            o.oxipng=checked(w,Engine);o.pngquant=checked(w,Engine+1);o.jpegoptim=checked(w,Engine+2);o.jpegtran=checked(w,Engine+3);o.gifsicle=checked(w,Engine+4);o.svgm=checked(w,Engine+5);
            o.lossy=checked(w,Lossy);o.stripPng=checked(w,StripPng);o.stripJpeg=checked(w,StripJpeg);o.preserve=checked(w,Preserve);
            o.pngQuality=static_cast<int>(SendDlgItemMessageW(w,PngQ,TBM_GETPOS,0,0));o.jpegQuality=static_cast<int>(SendDlgItemMessageW(w,JpegQ,TBM_GETPOS,0,0));o.level=static_cast<int>(SendDlgItemMessageW(w,Level,TBM_GETPOS,0,0));
            o.theme=std::clamp(int(SendDlgItemMessageW(w,Theme,CB_GETCURSEL,0,0)),0,2);o.tools=tools;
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
    auto draft=o;PreferencesState state{draft};if(DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(2),owner,preferences,reinterpret_cast<LPARAM>(&state))!=IDOK)return false;
    if(!save_settings(draft)){MessageBoxW(owner,L"无法保存偏好设置。",L"ImageOptimWin",MB_OK|MB_ICONERROR);return false;}
    o=std::move(draft);return true;
}
bool dark_theme(const Options& o){
    if(o.theme)return o.theme==2;
    DWORD value=1,n=sizeof(value);RegGetValueW(HKEY_CURRENT_USER,L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",L"AppsUseLightTheme",RRF_RT_REG_DWORD,nullptr,&value,&n);return value==0;
}
}
