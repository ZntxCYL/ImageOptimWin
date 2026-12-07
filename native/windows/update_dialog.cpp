#include "update_dialog.h"
#include "ui_paint.h"
#include <dwmapi.h>
#include <thread>
#include <string>
namespace nativeui {
namespace {
struct State {
    const nativeupdate::Release& release;bool dark;std::atomic_bool& cancel;
    std::atomic_uint percent{0};std::atomic_bool done{false};
    std::thread worker;nativeupdate::fs::path workspace;bool failed=false,busy=false,showProgress=false,closing=false;
    std::wstring status=L"下载后校验数字签名和 SHA-256。";
    ~State(){if(worker.joinable()){cancel=true;worker.join();}}
    const Palette& colors()const{return dark?Dark:Light;}
};
void paint(HWND w,HDC dc,State& s){
    RECT r{};GetClientRect(w,&r);Canvas c(w,dc,r);if(!c)return;const auto& p=s.colors();
    float width=c.width,height=c.height;
    c.fill(0,0,width,height,p.window);
    c.text(L"发现新版本",22,16,width-22,42,18,p.text,DWRITE_TEXT_ALIGNMENT_LEADING,true);
    auto version=L"当前版本 " NATIVE_VERSION_W L" → 最新版本 "+nativeupdate::widen(s.release.version);
    c.text(version,22,49,width-22,68,13,p.secondary);
    c.text(s.release.cnb?L"来源：腾讯 CNB":L"来源：GitHub Releases",22,68,width-22,85,13,p.secondary);
    c.text(s.status,22,95,width-22,115,13,p.text);
    if(s.showProgress){c.rounded(22,120,width-22,129,2,p.track,p.track,false);
        auto fill=(width-44)*static_cast<float>(std::min(100u,s.percent.load()))/100;
        if(fill>0)c.rounded(22,120,22+fill,129,2,p.fill,p.fill,false);}
}
void buttons(HWND w,State& s){
    EnableWindow(GetDlgItem(w,IDOK),!s.busy);
    EnableWindow(GetDlgItem(w,IDCANCEL),!s.busy||!s.cancel.load());
    SetDlgItemTextW(w,IDCANCEL,s.busy?L"取消下载":L"以后再说");
    RedrawWindow(w,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}
INT_PTR CALLBACK dialog(HWND w,UINT msg,WPARAM wp,LPARAM lp){
    auto s=reinterpret_cast<State*>(GetWindowLongPtrW(w,DWLP_USER));
    if(msg==WM_INITDIALOG){
        s=reinterpret_cast<State*>(lp);SetWindowLongPtrW(w,DWLP_USER,reinterpret_cast<LONG_PTR>(s));
        BOOL useDark=s->dark;DwmSetWindowAttribute(w,20,&useDark,sizeof(useDark));
        SendMessageW(w,WM_SETICON,ICON_SMALL,reinterpret_cast<LPARAM>(LoadIconW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(1))));
        RECT owner{};GetWindowRect(GetParent(w),&owner);int width=px(w,440),height=px(w,236);
        SetWindowPos(w,nullptr,owner.left+(owner.right-owner.left-width)/2,owner.top+(owner.bottom-owner.top-height)/2,width,height,SWP_NOZORDER);
        RECT r{};GetClientRect(w,&r);
        auto button=[&](int id,const wchar_t* label,int x,int cw){
            return CreateWindowW(L"BUTTON",label,WS_CHILD|WS_VISIBLE|WS_TABSTOP|BS_OWNERDRAW,x,r.bottom-px(w,52),px(w,cw),px(w,30),w,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),GetModuleHandleW(nullptr),nullptr);
        };
        button(IDCANCEL,L"以后再说",r.right-px(w,230),88);
        button(IDOK,L"下载并安装",r.right-px(w,134),112);
        return TRUE;
    }
    if(!s)return FALSE;
    if(msg==WM_ERASEBKGND)return TRUE;
    if(msg==WM_PAINT){PAINTSTRUCT ps{};auto dc=BeginPaint(w,&ps);paint(w,dc,*s);EndPaint(w,&ps);return TRUE;}
    if(msg==WM_PRINTCLIENT){paint(w,reinterpret_cast<HDC>(wp),*s);return TRUE;}
    if(msg==WM_DRAWITEM){
        const auto& d=*reinterpret_cast<DRAWITEMSTRUCT*>(lp);Canvas c(d.hwndItem,d.hDC,d.rcItem);if(!c)return TRUE;
        const auto& p=s->colors();c.fill(0,0,c.width,c.height,p.window);
        c.rounded(.5f,.5f,c.width-.5f,c.height-.5f,2,(d.itemState&ODS_SELECTED)?p.hover:p.button,p.border,true);
        wchar_t label[32]{};GetWindowTextW(d.hwndItem,label,32);
        c.text(label,0,0,c.width,c.height,13,(d.itemState&ODS_DISABLED)?p.muted:p.text,DWRITE_TEXT_ALIGNMENT_CENTER);return TRUE;
    }
    if(msg==WM_CLOSE||(msg==WM_COMMAND&&LOWORD(wp)==IDCANCEL)){
        if(s->busy){s->closing=msg==WM_CLOSE;s->cancel=true;s->status=L"正在取消下载…";buttons(w,*s);}
        else EndDialog(w,IDCANCEL);return TRUE;
    }
    if(msg==WM_COMMAND&&LOWORD(wp)==IDOK&&!s->busy){
        s->cancel=false;s->done=false;s->percent=0;s->failed=false;s->workspace.clear();s->busy=true;s->showProgress=true;s->status=L"正在下载更新包…";
        try{s->worker=std::thread([s]{
            try{s->workspace=nativeupdate::download(s->release,s->cancel,&s->percent);}
            catch(...){s->failed=true;}
            s->done.store(true,std::memory_order_release);
        });}
        catch(...){s->busy=false;s->status=L"无法启动下载，请重试。";buttons(w,*s);return TRUE;}
        SetTimer(w,1,100,nullptr);buttons(w,*s);return TRUE;
    }
    if(msg==WM_TIMER&&wp==1&&s->busy){
        if(!s->done.load(std::memory_order_acquire)){
            if(!s->cancel.load()){auto p=s->percent.load();s->status=p>=100?L"正在校验签名及文件完整性…":L"正在下载："+std::to_wstring(p)+L"%";}
            InvalidateRect(w,nullptr,FALSE);return TRUE;
        }
        KillTimer(w,1);if(s->worker.joinable())s->worker.join();s->busy=false;
        if(s->cancel.load()){
            s->status=L"已取消下载。";if(s->closing){EndDialog(w,IDCANCEL);return TRUE;}
        }else if(s->failed){s->status=L"更新失败，请检查网络或发布包。";}
        else{
            s->status=L"签名和 SHA-256 校验通过。正在启动更新器…";InvalidateRect(w,nullptr,FALSE);UpdateWindow(w);
            try{nativeupdate::launch_updater(s->release,s->workspace);EndDialog(w,IDOK);return TRUE;}
            catch(...){s->status=L"启动更新器失败，未修改安装目录。";}
        }
        buttons(w,*s);return TRUE;
    }
    return FALSE;
}
}
bool show_update_dialog(HWND owner,const nativeupdate::Release& release,bool dark,std::atomic_bool& cancel){
    State state{release,dark,cancel};
    return DialogBoxParamW(GetModuleHandleW(nullptr),MAKEINTRESOURCEW(3),owner,dialog,reinterpret_cast<LPARAM>(&state))==IDOK;
}
}
