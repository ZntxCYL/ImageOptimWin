#include "optimizer.h"
#include "settings.h"
#include "update.h"
#include "ui_paint.h"
#include "update_dialog.h"
#pragma comment(linker,"/manifestdependency:\"type='win32' name='Microsoft.Windows.Common-Controls' version='6.0.0.0' processorArchitecture='*' publicKeyToken='6595b64144ccf1df' language='*'\"")
#include <dwmapi.h>
#include <uxtheme.h>
#include <windows.h>
#include <windowsx.h>
#include <objbase.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <algorithm>
#include <atomic>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <memory>
#include <sstream>
#include <string>
#include <thread>
#include <vector>
namespace fs=std::filesystem;
using nativeopt::Options;
using nativeopt::Result;
namespace {
constexpr UINT Add=100, Clear=101, Stop=102, Again=103, Restore=104, Lossy=105, More=106, About=107, Preferences=108, CheckUpdate=109, ShowFolder=110, Remove=111, SelectedAgain=112;
constexpr UINT ResultMessage=WM_APP+1, BatchDone=WM_APP+2, JobStarted=WM_APP+3, UpdateChecked=WM_APP+4;
constexpr UINT Close=120,Minimize=121,Maximize=122,Jobs=123;
HWND list{},add{},clear{},stopBtn{},again{},prefs{},check{},closeBtn{},minBtn{},maxBtn{};
std::wstring summary;
int sortColumn=-1;bool ascending=true;
const nativeui::Palette& palette(bool isDark){return isDark?nativeui::Dark:nativeui::Light;}
std::atomic_bool stopping{false};
std::thread worker,updateWorker;
std::atomic_bool updateCancel{false};
bool updating=false,updateSilent=false;
std::optional<nativeupdate::Release> offered;
bool blocking_update(){return updating&&!updateSilent;}
struct UpdateNotice{std::optional<nativeupdate::Release> release;std::wstring error;};
HBRUSH themeBrush=nullptr;
bool dark=false;
bool running=false,closePending=false;
Options options;
struct Entry{fs::path path;Result result;std::wstring status=L"等待处理";};
std::vector<Entry> entries;
struct Notice{size_t index;Result result;};
constexpr wchar_t Title[]=L"ImageOptimWin - v" NATIVE_VERSION_W;
std::wstring size_text(std::uintmax_t bytes){
    std::wostringstream s;
    if(bytes>=1048576)s<<std::fixed<<std::setprecision(2)<<bytes/1048576.0<<L" MB";
    else if(bytes>=1024)s<<std::fixed<<std::setprecision(1)<<bytes/1024.0<<L" KB";
    else s<<bytes<<L" B";return s.str();
}
std::wstring percent(const Result& r){
    if(!r.success||!r.before)return L"—";
    std::wostringstream s;s<<std::fixed<<std::setprecision(1)<<100.0*(1.0-double(r.after)/double(r.before))<<L"%";return s.str();
}
void cell(size_t i,int column,const std::wstring& value){
    auto v=value;ListView_SetItemText(list,static_cast<int>(i),column,v.data());
}
void redraw(size_t i){
    auto& entry=entries[i];auto& r=entry.result;
    cell(i,0,entry.status);cell(i,1,entry.path.filename().wstring());
    cell(i,2,r.before?size_text(r.after):L"—");cell(i,3,percent(r));
}
void footer(){
    std::uintmax_t saved=0,original=0;size_t finished=0,failed=0;double totalPercent=0,highest=0;
    for(auto& e:entries){
        auto& r=e.result;
        if(r.success){++finished;original+=r.before;auto delta=r.before>=r.after?r.before-r.after:0;saved+=delta;
            double p=r.before?100.0*double(delta)/double(r.before):0.0;totalPercent+=p;highest=std::max(highest,p);}
        else if(!r.cancelled&&e.status.starts_with(L"失败"))++failed;
    }
    if(entries.empty())summary=L"拖放图像文件到上方区域";
    else if(running)summary=(stopping.load()?L"正在停止… ":L"正在压缩… ")+std::to_wstring(finished)+L"/"+std::to_wstring(entries.size())+L" 项完成";
    else if(!finished)summary=failed?std::to_wstring(failed)+L" 项失败，悬停红色 ! 查看原因":L"暂无压缩结果";
    else{std::wostringstream s;s<<L"共节省 "<<size_text(saved)<<L" / "<<size_text(original)<<L" · 平均 "<<std::fixed<<std::setprecision(1)<<totalPercent/double(finished)<<L"% · 最高 "<<highest<<L"%";if(failed)s<<L" · "<<failed<<L" 项失败";summary=s.str();}
    if(blocking_update())summary=L"正在检查或下载更新…";
    ShowWindow(list,entries.empty()?SW_HIDE:SW_SHOW);
    ShowWindow(clear,!running&&!blocking_update()&&!entries.empty()?SW_SHOW:SW_HIDE);
    ShowWindow(again,!running&&!blocking_update()&&!entries.empty()?SW_SHOW:SW_HIDE);
    ShowWindow(stopBtn,running?SW_SHOW:SW_HIDE);
    EnableWindow(add,!running&&!blocking_update());EnableWindow(prefs,!running&&!blocking_update());EnableWindow(check,!running&&!blocking_update());EnableWindow(stopBtn,!stopping.load());
    InvalidateRect(GetParent(list),nullptr,FALSE);
}
void layout(HWND w){
    if(!list)return;
    RECT r{};GetClientRect(w,&r);int width=r.right,height=r.bottom;
    auto p=[&](int n){return nativeui::px(w,n);};
    MoveWindow(list,p(1),p(58),std::max(1,width-p(2)),std::max(1,height-p(98)),TRUE);
    RECT client{};GetClientRect(list,&client);int listWidth=client.right;
    ListView_SetColumnWidth(list,0,p(38));
    ListView_SetColumnWidth(list,1,std::max(p(80),listWidth-p(38)-p(126)-p(90)));
    ListView_SetColumnWidth(list,2,p(126));ListView_SetColumnWidth(list,3,p(90));
    MoveWindow(closeBtn,width-p(47),p(1),p(46),p(30),TRUE);
    MoveWindow(maxBtn,width-p(93),p(1),p(46),p(30),TRUE);
    MoveWindow(minBtn,width-p(139),p(1),p(46),p(30),TRUE);
    MoveWindow(prefs,width-p(177),p(3),p(32),p(26),TRUE);
    MoveWindow(check,width-p(209),p(3),p(32),p(26),TRUE);
    MoveWindow(add,p(10),height-p(33),p(27),p(26),TRUE);
    MoveWindow(again,width-p(94),height-p(33),p(84),p(26),TRUE);MoveWindow(clear,width-p(152),height-p(33),p(52),p(26),TRUE);
    MoveWindow(stopBtn,width-p(43),height-p(33),p(27),p(26),TRUE);
    InvalidateRect(w,nullptr,FALSE);
}
void paint_window(HWND w,HDC dc){
    RECT r{};GetClientRect(w,&r);nativeui::Canvas c(w,dc,r);if(!c)return;
    const auto& p=palette(dark);float width=c.width,height=c.height;
    c.fill(0,0,width,height,p.window);
    c.fill(1,1,width-1,32,p.title);c.line(1,31.5f,width-1,31.5f,p.border);
    c.text(L"ImageOptim",12,1,width-220,31,12,p.text,DWRITE_TEXT_ALIGNMENT_LEADING,true);
    c.line(width-142,8,width-142,24,p.border);
    c.fill(1,32,width-1,58,p.header);
    float x=1;
    for(int i=0;i<4;++i){
        float cw=nativeui::dip(w,ListView_GetColumnWidth(list,i));
        if(i==1)c.text(L"文件",x+8,32,x+cw-8,58,12,p.text);
        else if(i==2||i==3)c.text(i==2?L"大小":L"已节省",x,32,x+cw-12,58,12,p.text,DWRITE_TEXT_ALIGNMENT_TRAILING);
        if(sortColumn==i)c.text(ascending?L"▲":L"▼",x+cw-10,32,x+cw-1,58,8,p.muted,DWRITE_TEXT_ALIGNMENT_CENTER);
        x+=cw;c.line(x-.5f,32,x-.5f,58,p.border);
    }
    c.line(1,57.5f,width-1,57.5f,p.border);
    if(entries.empty()){
        float mid=(58+height-40)/2;
        c.text(L"↓",1,mid-57,width-1,mid+5,50,p.muted,DWRITE_TEXT_ALIGNMENT_CENTER);
        c.text(L"拖放图像文件到此处",1,mid+9,width-1,mid+31,15,p.secondary,DWRITE_TEXT_ALIGNMENT_CENTER);
        c.text(L"PNG · JPEG · GIF · SVG",1,mid+37,width-1,mid+52,11,p.muted,DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    c.fill(1,height-40,width-1,height-1,p.footer);c.line(1,height-39.5f,width-1,height-39.5f,p.border);
    c.text(summary,48,height-39,width-(running?54:entries.empty()?10:163),height-1,11,p.secondary);
    c.line(.5f,.5f,width-.5f,.5f,p.border);c.line(.5f,.5f,.5f,height-.5f,p.border);
    c.line(width-.5f,.5f,width-.5f,height-.5f,p.border);c.line(.5f,height-.5f,width-.5f,height-.5f,p.border);
}
bool hovered(HWND w){POINT at{};RECT r{};GetCursorPos(&at);GetWindowRect(w,&r);return PtInRect(&r,at)!=FALSE;}
LRESULT CALLBACK HoverProc(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR){
    if(msg==WM_MOUSEMOVE){TRACKMOUSEEVENT t{sizeof(t),TME_LEAVE,w,0};TrackMouseEvent(&t);InvalidateRect(w,nullptr,FALSE);}
    else if(msg==WM_MOUSELEAVE||msg==WM_ENABLE)InvalidateRect(w,nullptr,FALSE);
    else if(msg==WM_NCDESTROY)RemoveWindowSubclass(w,HoverProc,id);
    return DefSubclassProc(w,msg,wp,lp);
}
void paint_button(const DRAWITEMSTRUCT& d){
    nativeui::Canvas c(d.hwndItem,d.hDC,d.rcItem);if(!c)return;
    const auto& p=palette(dark);auto w=c.width,h=c.height;bool hover=hovered(d.hwndItem)&&!(d.itemState&ODS_DISABLED);
    auto id=d.CtlID;bool top=id==Close||id==Minimize||id==Maximize||id==Preferences||id==CheckUpdate;
    c.fill(0,0,w,h,top?p.title:p.footer);
    if(id==Close||id==Minimize||id==Maximize){
        auto pressed=(d.itemState&ODS_SELECTED)!=0;
        if(hover||pressed)c.fill(0,0,w,h,id==Close?0xe81123:p.hover);
        unsigned ink=id==Close&&(hover||pressed)?0xffffff:p.text;
        float x=w/2,y=h/2;
        if(id==Minimize)c.line(x-5,y+3,x+5,y+3,ink);
        else if(id==Close){c.line(x-4.5f,y-4.5f,x+4.5f,y+4.5f,ink);c.line(x+4.5f,y-4.5f,x-4.5f,y+4.5f,ink);}
        else if(IsZoomed(GetParent(d.hwndItem))){
            c.line(x-2,y-5,x+5,y-5,ink);c.line(x+5,y-5,x+5,y+2,ink);
            c.line(x-5,y-2,x+2,y-2,ink);c.line(x+2,y-2,x+2,y+5,ink);
            c.line(x+2,y+5,x-5,y+5,ink);c.line(x-5,y+5,x-5,y-2,ink);
        }else{
            c.line(x-4.5f,y-4.5f,x+4.5f,y-4.5f,ink);c.line(x+4.5f,y-4.5f,x+4.5f,y+4.5f,ink);
            c.line(x+4.5f,y+4.5f,x-4.5f,y+4.5f,ink);c.line(x-4.5f,y+4.5f,x-4.5f,y-4.5f,ink);
        }
        return;
    }
    if(!top||hover)c.rounded(.5f,.5f,w-.5f,h-.5f,5,hover?p.hover:p.button,p.border,!top);
    wchar_t label[64]{};GetWindowTextW(d.hwndItem,label,64);
    c.text(label,0,0,w,h,id==Add?18.0f:(id==Preferences||id==CheckUpdate)?18.0f:12.0f,
        d.itemState&ODS_DISABLED?p.muted:p.text,DWRITE_TEXT_ALIGNMENT_CENTER);
}
void paint_row(const DRAWITEMSTRUCT& d){
    auto i=static_cast<size_t>(d.itemID);if(i>=entries.size())return;
    nativeui::Canvas c(d.hwndItem,d.hDC,d.rcItem);if(!c)return;
    const auto& p=palette(dark);auto& e=entries[i];auto& r=e.result;
    bool selected=(d.itemState&ODS_SELECTED)!=0;
    c.fill(0,0,c.width,c.height,selected?p.selected:i%2?p.stripe:p.window);
    bool processing=e.status==L"正在压缩",queued=e.status==L"等待处理";
    int icon=processing?302:queued||r.cancelled?301:r.success?(r.changed?303:304):e.status==L"已恢复"?304:305;
    c.icon(icon,9,(c.height-20)/2);
    float first=38,second=first+nativeui::dip(d.hwndItem,ListView_GetColumnWidth(list,1)),third=second+126;
    c.text(e.path.filename().wstring(),first+4,3,second-5,22,12,p.text,DWRITE_TEXT_ALIGNMENT_LEADING,true);
    std::wstring label=queued?L"等待压缩":r.cancelled?L"已取消":e.status;
    if(!queued&&!processing&&r.success)label=r.changed?L"完成 · "+r.message:L"完成 · 无需优化";
    c.text(label,first+4,22,second-5,37,10,selected?p.text:p.secondary);
    if(processing)c.rounded(first+4,37,second-5,40,2,p.track,p.track,false);
    c.text(r.before?size_text(r.after):L"—",second,0,third-12,c.height,12,p.text,DWRITE_TEXT_ALIGNMENT_TRAILING);
    c.text(queued||processing?L"—":percent(r),third,0,c.width-12,c.height,12,p.text,DWRITE_TEXT_ALIGNMENT_TRAILING);
}
void append(const fs::path& file){
    try{
        if(!nativeopt::supported(file))return;
        auto absolute=fs::absolute(file).lexically_normal();
        if(!fs::is_regular_file(absolute))return;
        for(auto& e:entries)if(CompareStringOrdinal(e.path.c_str(),-1,absolute.c_str(),-1,TRUE)==CSTR_EQUAL)return;
        Entry entry;entry.path=absolute;
        std::error_code ec;auto n=fs::file_size(absolute,ec);if(!ec)entry.result.before=entry.result.after=n;
        entries.push_back(std::move(entry));
        wchar_t blank[]=L"等待处理";LVITEMW item{};item.mask=LVIF_TEXT;item.iItem=static_cast<int>(entries.size()-1);item.pszText=blank;
        if(ListView_InsertItem(list,&item)<0){entries.pop_back();return;}redraw(entries.size()-1);
    }catch(...){}
}
void append_path(const fs::path& file){
    std::error_code ec;
    auto attr=GetFileAttributesW(file.c_str());
    if(attr==INVALID_FILE_ATTRIBUTES||(attr&FILE_ATTRIBUTE_REPARSE_POINT))return;
    if(!(attr&FILE_ATTRIBUTE_DIRECTORY)){append(file);return;}
    fs::recursive_directory_iterator it(file,fs::directory_options::skip_permission_denied,ec),end;
    size_t visited=0;
    while(!ec&&it!=end&&visited++<100000&&entries.size()<10000){
        auto a=GetFileAttributesW(it->path().c_str());
        if(a==INVALID_FILE_ATTRIBUTES||(a&FILE_ATTRIBUTE_REPARSE_POINT))it.disable_recursion_pending();
        else if(!(a&FILE_ATTRIBUTE_DIRECTORY))append(it->path());
        it.increment(ec);
    }
}
void start(HWND w,std::vector<size_t> indices){
    if(running||blocking_update()||indices.empty())return;
    if(worker.joinable())worker.join();
    struct Task{size_t index;fs::path path,backup;};
    std::vector<Task> tasks;
    for(auto i:indices){
        if(i>=entries.size())continue;
        entries[i].status=L"等待处理";redraw(i);
        tasks.push_back({i,entries[i].path,entries[i].result.backup});
    }
    if(tasks.empty())return;
    running=true;stopping=false;footer();
    auto opts=options;
    try{
        worker=std::thread([w,tasks=std::move(tasks),opts]{
            for(auto& task:tasks){
                auto notice=std::make_unique<Notice>();notice->index=task.index;
                if(stopping.load()){
                    notice->result.cancelled=true;notice->result.message=L"已停止";notice->result.backup=task.backup;
                }else{
                    PostMessageW(w,JobStarted,static_cast<WPARAM>(task.index),0);
                    notice->result=nativeopt::optimize(task.path,opts,stopping,true,task.backup);
                }
                if(PostMessageW(w,ResultMessage,0,reinterpret_cast<LPARAM>(notice.get())))notice.release();
            }
            PostMessageW(w,BatchDone,0,0);
        });
    }catch(...){running=false;footer();MessageBoxW(w,L"无法启动后台任务",Title,MB_OK|MB_ICONERROR);}
}
void start_new(HWND w,size_t first){
    std::vector<size_t> indices;for(size_t i=first;i<entries.size();++i)indices.push_back(i);
    start(w,std::move(indices));footer();
}
void choose(HWND w){
    std::vector<wchar_t> buf(65536);
    OPENFILENAMEW of{};of.lStructSize=sizeof(of);of.hwndOwner=w;of.lpstrFilter=L"支持的图片\0*.png;*.jpg;*.jpeg;*.gif;*.svg\0\0";
    of.lpstrFile=buf.data();of.nMaxFile=static_cast<DWORD>(buf.size());of.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR|OFN_EXPLORER|OFN_ALLOWMULTISELECT;
    if(!GetOpenFileNameW(&of))return;
    auto first=entries.size();fs::path root(buf.data());auto p=buf.data()+wcslen(buf.data())+1;
    if(!*p)append(root);
    else while(*p){append(root/p);p+=wcslen(p)+1;}
    start_new(w,first);
}
void clear_records(HWND w){
    // Session backups are cleaned when the application exits normally.
    if(std::any_of(entries.begin(),entries.end(),[](auto& e){return !e.result.backup.empty();})&&
       MessageBoxW(w,L"清除列表后将无法通过列表恢复这些原图，继续？",Title,MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
    entries.clear();ListView_DeleteAllItems(list);footer();
}
std::vector<size_t> selected_or_all(){
    std::vector<size_t> indices;for(int i=-1;(i=ListView_GetNextItem(list,i,LVNI_SELECTED))>=0;)indices.push_back(static_cast<size_t>(i));
    if(indices.empty())for(size_t i=0;i<entries.size();++i)indices.push_back(i);
    return indices;
}
void revert(HWND w){
    auto indices=selected_or_all();
    if(std::none_of(indices.begin(),indices.end(),[](size_t i){return !entries[i].result.backup.empty();}))return;
    if(MessageBoxW(w,L"恢复所选图片的备份？当前图片会被替换。",Title,MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
    for(auto i:indices){
        auto& e=entries[i];if(e.result.backup.empty())continue;
        std::wstring error;
        if(nativeopt::restore(e.path,e.result.backup,error)){
            e.result={};std::error_code ec;auto bytes=fs::file_size(e.path,ec);if(!ec)e.result.before=e.result.after=bytes;
            e.status=L"已恢复";redraw(i);
        }else MessageBoxW(w,(e.path.filename().wstring()+L"\n"+error).c_str(),Title,MB_OK|MB_ICONERROR);
    }footer();
}
void apply_theme(HWND w){
    dark=nativeopt::dark_theme(options);
    if(themeBrush)DeleteObject(themeBrush);
    const auto& p=palette(dark);themeBrush=CreateSolidBrush(nativeui::rgb(p.window));
    BOOL useDark=dark;DwmSetWindowAttribute(w,20,&useDark,sizeof(useDark));
    DWMNCRENDERINGPOLICY policy=DWMNCRP_DISABLED;
    DwmSetWindowAttribute(w,DWMWA_NCRENDERING_POLICY,&policy,sizeof(policy));
    DWORD noBorder=0xfffffffe;DwmSetWindowAttribute(w,34,&noBorder,sizeof(noBorder));
    DWORD corner=2;DwmSetWindowAttribute(w,33,&corner,sizeof(corner));
    auto bg=nativeui::rgb(p.window);
    ListView_SetBkColor(list,bg);ListView_SetTextBkColor(list,bg);ListView_SetTextColor(list,nativeui::rgb(p.text));
    SetWindowTheme(list,dark?L"DarkMode_Explorer":L"Explorer",nullptr);
    RedrawWindow(w,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
}
void check_updates(HWND w,bool silent){
    if(running)return;
    if(updating){if(!silent&&updateSilent){updateSilent=false;footer();}return;}
    if(updateWorker.joinable())updateWorker.join();
    updating=true;updateSilent=silent;updateCancel=false;footer();
    updateWorker=std::thread([w]{
        auto n=std::make_unique<UpdateNotice>();
        try{n->release=nativeupdate::check(updateCancel);}catch(...){n->error=L"暂时无法检查 GitHub / CNB 更新。";}
        if(PostMessageW(w,UpdateChecked,0,reinterpret_cast<LPARAM>(n.get())))n.release();
    });
}
void prompt_update(HWND w){
    if(!offered||running||updating||closePending)return;
    auto release=std::move(*offered);offered.reset();updating=true;updateSilent=false;updateCancel=false;footer();
    bool installed=nativeui::show_update_dialog(w,release,dark,updateCancel);
    updating=false;footer();if(installed||closePending)DestroyWindow(w);
}
void show_folder(HWND w){
    int row=ListView_GetNextItem(list,-1,LVNI_SELECTED);if(row<0||static_cast<size_t>(row)>=entries.size())return;
    auto args=std::wstring(L"/select,\"")+entries[static_cast<size_t>(row)].path.wstring()+L"\"";
    ShellExecuteW(w,L"open",L"explorer.exe",args.c_str(),nullptr,SW_SHOWNORMAL);
}
void list_menu(HWND w,POINT at){
    if(running||blocking_update()||entries.empty())return;
    POINT hit=at;ScreenToClient(list,&hit);LVHITTESTINFO info{};info.pt=hit;int row=ListView_HitTest(list,&info);
    if(row>=0&&!(ListView_GetItemState(list,row,LVIS_SELECTED)&LVIS_SELECTED)){
        ListView_SetItemState(list,-1,0,LVIS_SELECTED);ListView_SetItemState(list,row,LVIS_SELECTED|LVIS_FOCUSED,LVIS_SELECTED|LVIS_FOCUSED);
    }
    auto indices=selected_or_all();bool backup=std::any_of(indices.begin(),indices.end(),[](size_t i){return !entries[i].result.backup.empty();});
    auto m=CreatePopupMenu();
    AppendMenuW(m,MF_STRING,ShowFolder,L"在资源管理器中显示");
    AppendMenuW(m,MF_STRING,SelectedAgain,L"重新优化所选图片");
    AppendMenuW(m,MF_STRING|(backup?MF_ENABLED:MF_GRAYED),Restore,L"恢复原图（限本次运行）");
    AppendMenuW(m,MF_SEPARATOR,0,nullptr);AppendMenuW(m,MF_STRING,Remove,L"从列表移除");
    auto cmd=TrackPopupMenu(m,TPM_RETURNCMD,at.x,at.y,0,w,nullptr);DestroyMenu(m);
    if(cmd==ShowFolder)show_folder(w);
    else if(cmd==SelectedAgain)start(w,std::move(indices));
    else if(cmd==Restore)revert(w);
    else if(cmd==Remove){
        if(backup&&MessageBoxW(w,L"移除记录后将无法通过列表恢复这些原图，继续？",Title,MB_YESNO)!=IDYES)return;
        for(auto i=indices.rbegin();i!=indices.rend();++i){entries.erase(entries.begin()+static_cast<std::ptrdiff_t>(*i));ListView_DeleteItem(list,static_cast<int>(*i));}
        layout(w);footer();
    }
}
void sort_entries(HWND w,int column){
    if(running||blocking_update()||entries.empty()||column<1||column>3)return;
    if(sortColumn==column)ascending=!ascending;else{sortColumn=column;ascending=true;}
    std::vector<fs::path> selected;
    for(int i=-1;(i=ListView_GetNextItem(list,i,LVNI_SELECTED))>=0;)selected.push_back(entries[static_cast<size_t>(i)].path);
    auto savings=[](const Result& r){return r.success&&r.before?1.0-double(r.after)/double(r.before):0.0;};
    std::stable_sort(entries.begin(),entries.end(),[&](const Entry& a,const Entry& b){
        int order=0;
        if(column==1){auto af=a.path.filename().wstring(),bf=b.path.filename().wstring();order=CompareStringOrdinal(af.c_str(),-1,bf.c_str(),-1,TRUE)-CSTR_EQUAL;}
        else if(column==2)order=a.result.after<b.result.after?-1:a.result.after>b.result.after?1:0;
        else{auto av=savings(a.result),bv=savings(b.result);order=av<bv?-1:av>bv?1:0;}
        return ascending?order<0:order>0;
    });
    SendMessageW(list,WM_SETREDRAW,FALSE,0);
    for(size_t i=0;i<entries.size();++i){
        redraw(i);ListView_SetItemState(list,static_cast<int>(i),std::find(selected.begin(),selected.end(),entries[i].path)!=selected.end()?LVIS_SELECTED:0,LVIS_SELECTED|LVIS_FOCUSED);
    }
    SendMessageW(list,WM_SETREDRAW,TRUE,0);RedrawWindow(list,nullptr,nullptr,RDW_INVALIDATE);InvalidateRect(w,nullptr,FALSE);
}
LRESULT CALLBACK JobsProc(HWND w,UINT msg,WPARAM wp,LPARAM lp,UINT_PTR id,DWORD_PTR){
    if(msg==WM_KEYDOWN&&wp=='A'&&(GetKeyState(VK_CONTROL)&0x8000)){ListView_SetItemState(w,-1,LVIS_SELECTED,LVIS_SELECTED);return 0;}
    if(msg==WM_NCDESTROY)RemoveWindowSubclass(w,JobsProc,id);
    return DefSubclassProc(w,msg,wp,lp);
}
LRESULT CALLBACK WindowProc(HWND w,UINT msg,WPARAM wp,LPARAM lp){
    switch(msg){
    case WM_CREATE:{
        list=CreateWindowExW(0,WC_LISTVIEWW,L"",WS_CHILD|WS_TABSTOP|LVS_REPORT|LVS_SHOWSELALWAYS|LVS_OWNERDRAWFIXED|LVS_NOCOLUMNHEADER,0,0,0,0,w,reinterpret_cast<HMENU>(static_cast<INT_PTR>(Jobs)),nullptr,nullptr);
        ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER|LVS_EX_INFOTIP);
        SetWindowSubclass(list,JobsProc,1,0);
        const wchar_t* names[]={L"",L"文件",L"大小",L"已节省"};
        for(int i=0;i<4;++i){
            std::wstring name=names[i];LVCOLUMNW col{};col.mask=LVCF_TEXT|LVCF_WIDTH|LVCF_FMT;col.cx=150;col.pszText=name.data();col.fmt=i>=2?LVCFMT_RIGHT:LVCFMT_LEFT;ListView_InsertColumn(list,i,&col);
        }
        auto button=[&](UINT id,const wchar_t* title){auto b=CreateWindowW(L"BUTTON",title,WS_CHILD|WS_TABSTOP|BS_OWNERDRAW,0,0,0,0,w,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),nullptr,nullptr);SetWindowSubclass(b,HoverProc,1,0);return b;};
        add=button(Add,L"+");clear=button(Clear,L"清除");stopBtn=button(Stop,L"■");again=button(Again,L"↻  再优化");
        prefs=button(Preferences,L"⚙");check=button(CheckUpdate,L"↻");closeBtn=button(Close,L"关闭");minBtn=button(Minimize,L"最小化");maxBtn=button(Maximize,L"最大化");
        for(auto c:{add,prefs,check,closeBtn,minBtn,maxBtn})ShowWindow(c,SW_SHOW);
        HWND tips=CreateWindowExW(WS_EX_TOPMOST,TOOLTIPS_CLASSW,nullptr,WS_POPUP|TTS_ALWAYSTIP|TTS_NOPREFIX,
            CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,CW_USEDEFAULT,w,nullptr,GetModuleHandleW(nullptr),nullptr);
        if(tips){
            auto tip=[&](HWND control,const wchar_t* label){TOOLINFOW info{};info.cbSize=sizeof(info);
                info.uFlags=TTF_IDISHWND|TTF_SUBCLASS;info.hwnd=w;info.uId=reinterpret_cast<UINT_PTR>(control);
                info.lpszText=const_cast<wchar_t*>(label);SendMessageW(tips,TTM_ADDTOOLW,0,reinterpret_cast<LPARAM>(&info));};
            tip(check,L"检查更新");tip(prefs,L"偏好设置");tip(minBtn,L"最小化");tip(maxBtn,L"最大化 / 还原");tip(closeBtn,L"关闭");
        }
        DragAcceptFiles(w,TRUE);layout(w);apply_theme(w);footer();return 0;
    }
    case WM_NCCALCSIZE:return 0;
    case WM_NCPAINT:return 0;
    case WM_NCACTIVATE:{
        auto result=DefWindowProcW(w,msg,wp,-1);
        RedrawWindow(w,nullptr,nullptr,RDW_INVALIDATE|RDW_ALLCHILDREN);
        return result;
    }
    case WM_DWMCOMPOSITIONCHANGED:apply_theme(w);return 0;
    case WM_NCHITTEST:{
        POINT pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};ScreenToClient(w,&pt);RECT r{};GetClientRect(w,&r);
        int border=nativeui::px(w,6);
        if(!IsZoomed(w)){
            bool left=pt.x<border,right=pt.x>=r.right-border,top=pt.y<border,bottom=pt.y>=r.bottom-border;
            if(top&&left)return HTTOPLEFT;if(top&&right)return HTTOPRIGHT;if(bottom&&left)return HTBOTTOMLEFT;if(bottom&&right)return HTBOTTOMRIGHT;
            if(top)return HTTOP;if(bottom)return HTBOTTOM;if(left)return HTLEFT;if(right)return HTRIGHT;
        }
        if(pt.y<nativeui::px(w,32)&&ChildWindowFromPointEx(w,pt,CWP_SKIPINVISIBLE|CWP_SKIPDISABLED)==w)return HTCAPTION;
        return HTCLIENT;
    }
    case WM_GETMINMAXINFO:{auto p=reinterpret_cast<MINMAXINFO*>(lp);p->ptMinTrackSize={nativeui::px(w,550),nativeui::px(w,320)};
        MONITORINFO mi{sizeof(mi)};if(GetMonitorInfoW(MonitorFromWindow(w,MONITOR_DEFAULTTONEAREST),&mi)){
            p->ptMaxPosition={mi.rcWork.left-mi.rcMonitor.left,mi.rcWork.top-mi.rcMonitor.top};
            p->ptMaxSize={mi.rcWork.right-mi.rcWork.left,mi.rcWork.bottom-mi.rcWork.top};
        }return 0;}
    case WM_DPICHANGED:{auto r=reinterpret_cast<RECT*>(lp);SetWindowPos(w,nullptr,r->left,r->top,r->right-r->left,r->bottom-r->top,SWP_NOZORDER|SWP_NOACTIVATE);layout(w);return 0;}
    case WM_SIZE:layout(w);if(maxBtn)InvalidateRect(maxBtn,nullptr,FALSE);return 0;
    case WM_MEASUREITEM:{auto d=reinterpret_cast<MEASUREITEMSTRUCT*>(lp);if(d->CtlID==Jobs){d->itemHeight=static_cast<UINT>(nativeui::px(w,43));return TRUE;}break;}
    case WM_DRAWITEM:{auto d=reinterpret_cast<DRAWITEMSTRUCT*>(lp);if(d->CtlType==ODT_BUTTON){paint_button(*d);return TRUE;}if(d->CtlID==Jobs){paint_row(*d);return TRUE;}break;}
    case WM_PAINT:{PAINTSTRUCT ps{};auto dc=BeginPaint(w,&ps);paint_window(w,dc);EndPaint(w,&ps);return 0;}
    case WM_COMMAND:
        if(LOWORD(wp)==Close){SendMessageW(w,WM_CLOSE,0,0);return 0;}
        if(LOWORD(wp)==Minimize){ShowWindow(w,SW_MINIMIZE);return 0;}
        if(LOWORD(wp)==Maximize){ShowWindow(w,IsZoomed(w)?SW_RESTORE:SW_MAXIMIZE);return 0;}
        if(LOWORD(wp)==Stop&&running){stopping=true;footer();return 0;}
        if(running||blocking_update())return 0;
        switch(LOWORD(wp)){
            case Add:choose(w);return 0;
            case Clear:clear_records(w);return 0;
            case Again:start(w,selected_or_all());return 0;
            case Restore:revert(w);return 0;
            case Preferences:if(nativeopt::edit_settings(w,options))apply_theme(w);return 0;
            case CheckUpdate:check_updates(w,false);return 0;
        }break;
    case WM_DROPFILES:{
        auto drop=reinterpret_cast<HDROP>(wp);auto first=entries.size();
        if(!running&&!blocking_update()){UINT count=DragQueryFileW(drop,0xffffffff,nullptr,0);for(UINT i=0;i<count;++i){UINT len=DragQueryFileW(drop,i,nullptr,0);std::vector<wchar_t> file(len+1);if(DragQueryFileW(drop,i,file.data(),len+1))append_path(fs::path(file.data()));}}
        DragFinish(drop);if(!running&&!blocking_update())start_new(w,first);return 0;
    }
    case WM_LBUTTONUP:{
        POINT at{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};
        if(at.y>=nativeui::px(w,32)&&at.y<nativeui::px(w,58)){
            int x=nativeui::px(w,1);for(int i=0;i<4;++i){x+=ListView_GetColumnWidth(list,i);if(at.x<x){sort_entries(w,i);break;}}return 0;
        }break;
    }
    case WM_NOTIFY:{
        auto h=reinterpret_cast<NMHDR*>(lp);if(h->hwndFrom!=list)break;
        if(h->code==NM_DBLCLK){show_folder(w);return 0;}
        if(h->code==LVN_GETINFOTIPW){
            auto tip=reinterpret_cast<NMLVGETINFOTIPW*>(lp);if(tip->iItem>=0&&static_cast<size_t>(tip->iItem)<entries.size()){
                auto& e=entries[static_cast<size_t>(tip->iItem)];auto value=e.path.wstring()+L"\n"+e.status;
                if(tip->cchTextMax>0)wcsncpy_s(tip->pszText,static_cast<size_t>(tip->cchTextMax),value.c_str(),_TRUNCATE);
            }return 0;
        }break;
    }
    case WM_SETTINGCHANGE:if(options.theme==0)apply_theme(w);return 0;
    case WM_ERASEBKGND:return 1;
    case WM_PRINTCLIENT:paint_window(w,reinterpret_cast<HDC>(wp));return 0;
    case WM_CONTEXTMENU:if(reinterpret_cast<HWND>(wp)==list){POINT pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};if(pt.x==-1&&pt.y==-1)GetCursorPos(&pt);list_menu(w,pt);return 0;}break;
    case UpdateChecked:{
        std::unique_ptr<UpdateNotice> n(reinterpret_cast<UpdateNotice*>(lp));if(updateWorker.joinable())updateWorker.join();updating=false;footer();
        if(closePending){if(!running)DestroyWindow(w);return 0;}
        if(!n->error.empty()){if(!updateSilent)MessageBoxW(w,n->error.c_str(),Title,MB_OK|MB_ICONWARNING);return 0;}
        if(!n->release){if(!updateSilent)MessageBoxW(w,L"当前已是可用的最新版本。",Title,MB_OK);return 0;}
        offered=n->release;prompt_update(w);
        return 0;
    }
    case JobStarted:if(static_cast<size_t>(wp)<entries.size()){entries[wp].status=L"正在压缩";redraw(wp);}return 0;
    case ResultMessage:{
        std::unique_ptr<Notice> n(reinterpret_cast<Notice*>(lp));if(n&&n->index<entries.size()){
            auto& e=entries[n->index];
            auto r=std::move(n->result);
            if(!r.before){r.before=e.result.before;r.after=e.result.after;}
            // Retain cumulative savings across repeated optimization passes.
            if(r.success&&e.result.before>=r.before)r.before=e.result.before;
            e.status=r.message;e.result=std::move(r);redraw(n->index);footer();
        }return 0;
    }
    case BatchDone:if(worker.joinable())worker.join();running=false;stopping=false;footer();if(closePending){if(!updating)DestroyWindow(w);}else prompt_update(w);return 0;
    case WM_CLOSE:if(running||updating){closePending=true;stopping=true;updateCancel=true;footer();return 0;}DestroyWindow(w);return 0;
    case WM_DESTROY:stopping=true;updateCancel=true;if(worker.joinable())worker.join();if(updateWorker.joinable())updateWorker.join();if(themeBrush){DeleteObject(themeBrush);themeBrush=nullptr;}PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(w,msg,wp,lp);
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show){
    int argc=0;auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    if(argv&&argc==2&&std::wstring(argv[1])==L"--settings-roundtrip-test"){
        LocalFree(argv);auto a=nativeopt::load_settings();return nativeopt::save_settings(a)?0:2;
    }
    if(argv&&argc==4&&std::wstring(argv[1])==L"--commit-only-test"){
        fs::path input=argv[2],backupDir=argv[3];LocalFree(argv);std::atomic_bool cancel=false;Options o;
        auto r=nativeopt::optimize(input,o,cancel,true,{},backupDir);
        return r.success&&r.changed&&!r.backup.empty()&&r.backup.parent_path()==backupDir?0:3;
    }
    if(argv&&argc==4&&std::wstring(argv[1])==L"--restore-test"){
        fs::path input=argv[2],backup=argv[3];LocalFree(argv);std::wstring error;
        return nativeopt::restore(input,backup,error)?0:4;
    }
    if(argv&&argc==3){
        std::wstring mode=argv[1];fs::path input=argv[2];
        if(mode==L"--self-test"||mode==L"--commit-test"||mode==L"--lossy-test"||mode==L"--session-backup-test"||mode==L"--cancel-test"){
            LocalFree(argv);std::atomic_bool cancel=mode==L"--cancel-test";Options o;o.lossy=mode==L"--lossy-test";
            auto r=nativeopt::optimize(input,o,cancel,mode==L"--commit-test"||mode==L"--session-backup-test"||mode==L"--cancel-test");
            if(mode==L"--cancel-test")return r.cancelled&&!r.changed?0:5;
            if(!r.success)return 2;
            if(mode==L"--session-backup-test")return r.changed&&!r.backup.empty()&&r.backup.parent_path().parent_path().filename()==L"ImageOptimWin"?0:3;
            if(mode==L"--commit-test"){
                if(!r.changed||r.backup.empty())return 3;
                std::wstring error;if(!nativeopt::restore(input,r.backup,error))return 4;
            }
            return 0;
        }
    }
    std::wstring healthToken,preview;std::vector<fs::path> imports;
    if(argv&&argc==3&&std::wstring(argv[1])==L"--update-health-token")healthToken=argv[2];
    else if(argv&&argc==3&&std::wstring(argv[1])==L"--ui-preview-test")preview=argv[2];
    else if(argv)for(int i=1;i<argc;++i)if(argv[i][0]!=L'-')imports.emplace_back(argv[i]);
    if(argv)LocalFree(argv);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    if(!nativeui::initialize()){CoUninitialize();return 1;}
    options=nativeopt::load_settings();
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_LISTVIEW_CLASSES|ICC_BAR_CLASSES|ICC_STANDARD_CLASSES};InitCommonControlsEx(&controls);
    WNDCLASSW cls{};cls.style=CS_DBLCLKS;cls.lpfnWndProc=WindowProc;cls.hInstance=instance;cls.lpszClassName=L"ImageOptimNativeProbe";
    cls.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(1));cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);cls.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);
    if(!RegisterClassW(&cls))return 1;
    RECT work{};SystemParametersInfoW(SPI_GETWORKAREA,0,&work,0);
    int width=MulDiv(680,static_cast<int>(GetDpiForSystem()),96),height=MulDiv(450,static_cast<int>(GetDpiForSystem()),96);
    auto w=CreateWindowW(cls.lpszClassName,Title,WS_POPUP|WS_THICKFRAME|WS_SYSMENU|WS_MINIMIZEBOX|WS_MAXIMIZEBOX|WS_CLIPCHILDREN,work.left+(work.right-work.left-width)/2,work.top+(work.bottom-work.top-height)/2,width,height,nullptr,nullptr,instance,nullptr);
    if(!w)return 1;ShowWindow(w,show);UpdateWindow(w);
    if(!healthToken.empty()&&!nativeupdate::health_marker(healthToken)){DestroyWindow(w);return 1;}
    if(preview.empty()){
        for(auto& path:imports)append_path(path);
        if(!entries.empty())start_new(w,0);
        check_updates(w,true);
    }else if(preview==L"rows"){
        for(int i=0;i<4;++i){
            Entry e;e.path=fs::path(L"示例图片-"+std::to_wstring(i+1)+(i==1?L".jpeg":i==2?L".gif":i==3?L".svg":L".png"));
            e.result.before=102400*(i+1);e.result.after=e.result.before*(70+i*10)/100;e.result.success=i<3;e.result.changed=i<3;e.result.message=L"OxiPNG";
            e.status=i<3?L"OxiPNG":L"失败：示例";entries.push_back(std::move(e));
            wchar_t blank[]=L"";LVITEMW item{};item.mask=LVIF_TEXT;item.iItem=i;item.pszText=blank;ListView_InsertItem(list,&item);redraw(static_cast<size_t>(i));
        }
        ListView_SetItemState(list,1,LVIS_SELECTED,LVIS_SELECTED);layout(w);footer();
    }else if(preview==L"preferences")PostMessageW(w,WM_COMMAND,Preferences,0);
    else if(preview==L"update"){
        nativeupdate::Release sample;sample.version="1.0.2";std::atomic_bool cancel{false};
        nativeui::show_update_dialog(w,sample,dark,cancel);
    }
    MSG msg{};while(GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}nativeui::shutdown();CoUninitialize();return static_cast<int>(msg.wParam);
}
