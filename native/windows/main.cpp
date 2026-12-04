#include "optimizer.h"
#include "settings.h"
#include "update.h"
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
constexpr UINT ResultMessage=WM_APP+1, BatchDone=WM_APP+2, JobStarted=WM_APP+3, UpdateChecked=WM_APP+4, UpdateDownloaded=WM_APP+5;
HWND list{}, add{}, clear{}, stopBtn{}, again{}, restoreBtn{}, more{}, status{};
std::atomic_bool stopping{false};
std::thread worker,updateWorker;
std::atomic_bool updateCancel{false};
bool updating=false,updateSilent=false;
std::optional<nativeupdate::Release> offered;
bool blocking_update(){return updating&&!updateSilent;}
struct UpdateNotice{std::optional<nativeupdate::Release> release;fs::path workspace;std::wstring error;};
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
    std::uintmax_t saved=0;size_t finished=0;bool backup=false;
    for(auto& e:entries){
        if(e.result.success){++finished;if(e.result.before>=e.result.after)saved+=e.result.before-e.result.after;}
        backup|=!e.result.backup.empty();
    }
    auto text=entries.empty()?std::wstring(L"拖放 PNG · JPEG · GIF · SVG 到此处"):
        std::to_wstring(finished)+L" / "+std::to_wstring(entries.size())+L" 张 · 节省 "+size_text(saved);
    if(blocking_update())text=L"正在检查或下载更新…";
    if(running)text=stopping.load()?L"正在停止…":L"正在优化 · "+text;
    SetWindowTextW(status,text.c_str());
    ShowWindow(clear,!running&&!blocking_update()&&!entries.empty()?SW_SHOW:SW_HIDE);
    ShowWindow(again,!running&&!blocking_update()&&!entries.empty()?SW_SHOW:SW_HIDE);
    ShowWindow(stopBtn,running?SW_SHOW:SW_HIDE);
    ShowWindow(restoreBtn,!running&&!blocking_update()&&backup?SW_SHOW:SW_HIDE);
    EnableWindow(add,!running&&!blocking_update());EnableWindow(more,!running&&!blocking_update());EnableWindow(stopBtn,!stopping.load());
}
void layout(HWND w){
    RECT r{};GetClientRect(w,&r);int width=static_cast<int>(r.right),height=static_cast<int>(r.bottom);
    MoveWindow(list,8,8,std::max(1,width-16),std::max(1,height-52),TRUE);
    MoveWindow(add,8,height-36,32,28,TRUE);
    MoveWindow(more,width-46,height-36,38,28,TRUE);
    MoveWindow(again,width-126,height-36,72,28,TRUE);
    MoveWindow(clear,width-190,height-36,56,28,TRUE);
    MoveWindow(restoreBtn,width-274,height-36,76,28,TRUE);
    MoveWindow(stopBtn,width-112,height-36,58,28,TRUE);
    MoveWindow(status,48,height-32,std::max(1,width-332),24,TRUE);
    ListView_SetColumnWidth(list,0,125);
    ListView_SetColumnWidth(list,1,std::max(120,width-125-126-92-32));
    ListView_SetColumnWidth(list,2,126);ListView_SetColumnWidth(list,3,92);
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
    // Experimental backups are deliberately retained on disk when records are removed.
    if(std::any_of(entries.begin(),entries.end(),[](auto& e){return !e.result.backup.empty();})&&
       MessageBoxW(w,L"清除列表记录？本次产生的隐藏原图备份仍保存在图片目录中。",Title,MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
    entries.clear();ListView_DeleteAllItems(list);footer();
}
void revert(HWND w){
    auto i=ListView_GetNextItem(list,-1,LVNI_SELECTED);
    if(i<0||entries[static_cast<size_t>(i)].result.backup.empty()){MessageBoxW(w,L"请先选中有备份的记录。",Title,MB_OK);return;}
    auto& e=entries[static_cast<size_t>(i)];
    if(MessageBoxW(w,L"恢复该图片的备份？当前图片会被替换。",Title,MB_YESNO|MB_ICONQUESTION)!=IDYES)return;
    std::wstring error;
    if(nativeopt::restore(e.path,e.result.backup,error)){
        e.result={};std::error_code ec;auto bytes=fs::file_size(e.path,ec);if(!ec)e.result.before=e.result.after=bytes;
        e.status=L"已恢复";redraw(static_cast<size_t>(i));footer();
    }else MessageBoxW(w,error.c_str(),Title,MB_OK|MB_ICONERROR);
}
void apply_theme(HWND w){
    dark=nativeopt::dark_theme(options);
    if(themeBrush)DeleteObject(themeBrush);
    themeBrush=CreateSolidBrush(dark?RGB(32,33,36):RGB(248,248,248));
    BOOL useDark=dark;
    DwmSetWindowAttribute(w,20,&useDark,sizeof(useDark));
    auto bg=dark?RGB(32,33,36):RGB(255,255,255);
    ListView_SetBkColor(list,bg);ListView_SetTextBkColor(list,bg);ListView_SetTextColor(list,dark?RGB(235,235,235):RGB(25,25,25));
    SetWindowTheme(list,dark?L"DarkMode_Explorer":L"Explorer",nullptr);
    InvalidateRect(w,nullptr,TRUE);InvalidateRect(list,nullptr,TRUE);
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
void begin_download(HWND w){
    if(!offered)return;
    auto release=*offered;offered.reset();updating=true;updateSilent=false;updateCancel=false;footer();
    updateWorker=std::thread([w,release=std::move(release)]{
        auto n=std::make_unique<UpdateNotice>();
        try{n->workspace=nativeupdate::download(release,updateCancel);n->release=release;}
        catch(...){n->error=L"更新下载或签名校验失败，未安装任何文件。";}
        if(PostMessageW(w,UpdateDownloaded,0,reinterpret_cast<LPARAM>(n.get())))n.release();
    });
}
void prompt_update(HWND w){
    if(!offered||running||updating||closePending)return;
    auto msg=L"发现新版本 "+nativeupdate::widen(offered->version)+L"。下载并安装？";
    if(MessageBoxW(w,msg.c_str(),Title,MB_YESNO|MB_ICONQUESTION)==IDYES)begin_download(w);
    else offered.reset();
}
void menu(HWND w){
    auto m=CreatePopupMenu();
    AppendMenuW(m,MF_STRING,Preferences,L"偏好设置…");
    AppendMenuW(m,MF_STRING,CheckUpdate,L"检查更新");
    AppendMenuW(m,MF_SEPARATOR,0,nullptr);AppendMenuW(m,MF_STRING,About,L"关于 ImageOptimWin");
    RECT r{};GetWindowRect(more,&r);auto cmd=TrackPopupMenu(m,TPM_RETURNCMD|TPM_RIGHTALIGN,r.right,r.top,0,w,nullptr);DestroyMenu(m);
    if(cmd==Preferences){if(nativeopt::edit_settings(w,options))apply_theme(w);}
    else if(cmd==CheckUpdate)check_updates(w,false);
    else if(cmd==About)MessageBoxW(w,L"ImageOptimWin " NATIVE_VERSION_W L"\nC++ / Win32 · 无 .NET / Node.js\nGitHub + 腾讯 CNB · RSA / SHA-256",Title,MB_OK);
}
void list_menu(HWND w,POINT at){
    if(running||blocking_update())return;
    int row=ListView_GetNextItem(list,-1,LVNI_SELECTED);if(row<0)return;
    auto& e=entries[static_cast<size_t>(row)];auto m=CreatePopupMenu();
    AppendMenuW(m,MF_STRING,ShowFolder,L"在资源管理器中显示");
    AppendMenuW(m,MF_STRING,SelectedAgain,L"重新优化所选图片");
    AppendMenuW(m,MF_STRING|(e.result.backup.empty()?MF_GRAYED:0),Restore,L"恢复原图");
    AppendMenuW(m,MF_SEPARATOR,0,nullptr);AppendMenuW(m,MF_STRING,Remove,L"从列表移除");
    auto cmd=TrackPopupMenu(m,TPM_RETURNCMD,at.x,at.y,0,w,nullptr);DestroyMenu(m);
    if(cmd==ShowFolder){auto args=std::wstring(L"/select,\"")+e.path.wstring()+L"\"";ShellExecuteW(w,L"open",L"explorer.exe",args.c_str(),nullptr,SW_SHOWNORMAL);}
    else if(cmd==SelectedAgain)start(w,{static_cast<size_t>(row)});
    else if(cmd==Restore)revert(w);
    else if(cmd==Remove){if(!e.result.backup.empty()&&MessageBoxW(w,L"移除记录后隐藏原图备份仍会保留，继续？",Title,MB_YESNO)!=IDYES)return;entries.erase(entries.begin()+row);ListView_DeleteItem(list,row);footer();}
}
LRESULT CALLBACK WindowProc(HWND w,UINT msg,WPARAM wp,LPARAM lp){
    switch(msg){
    case WM_CREATE:{
        list=CreateWindowExW(WS_EX_CLIENTEDGE,WC_LISTVIEWW,L"",WS_CHILD|WS_VISIBLE|LVS_REPORT|LVS_SHOWSELALWAYS|LVS_SINGLESEL,0,0,0,0,w,nullptr,nullptr,nullptr);
        ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER);
        const wchar_t* names[]={L"状态",L"文件",L"大小",L"已节省"};
        for(int i=0;i<4;++i){
            std::wstring name=names[i];LVCOLUMNW col{};col.mask=LVCF_TEXT|LVCF_WIDTH|LVCF_FMT;col.cx=150;col.pszText=name.data();col.fmt=i>=2?LVCFMT_RIGHT:LVCFMT_LEFT;ListView_InsertColumn(list,i,&col);
        }
        auto button=[&](UINT id,const wchar_t* title){return CreateWindowW(L"BUTTON",title,WS_CHILD,0,0,0,0,w,reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),nullptr,nullptr);};
        add=button(Add,L"+");clear=button(Clear,L"清除");stopBtn=button(Stop,L"停止");again=button(Again,L"再优化");restoreBtn=button(Restore,L"恢复原图");more=button(More,L"…");
        status=CreateWindowW(L"STATIC",L"",WS_CHILD|WS_VISIBLE|SS_ENDELLIPSIS,0,0,0,0,w,nullptr,nullptr,nullptr);
        for(auto c:{list,add,clear,stopBtn,again,restoreBtn,more,status})SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        ShowWindow(add,SW_SHOW);ShowWindow(more,SW_SHOW);DragAcceptFiles(w,TRUE);layout(w);apply_theme(w);footer();return 0;
    }
    case WM_GETMINMAXINFO:{auto p=reinterpret_cast<MINMAXINFO*>(lp);p->ptMinTrackSize={600,300};return 0;}
    case WM_SIZE:layout(w);return 0;
    case WM_COMMAND:
        if(LOWORD(wp)==Stop&&running){stopping=true;footer();return 0;}
        if(running||blocking_update())return 0;
        switch(LOWORD(wp)){
            case Add:choose(w);return 0;
            case Clear:clear_records(w);return 0;
            case Again:{std::vector<size_t> idx;for(size_t i=0;i<entries.size();++i)idx.push_back(i);start(w,std::move(idx));return 0;}
            case Restore:revert(w);return 0;
            case More:menu(w);return 0;
        }break;
    case WM_DROPFILES:{
        auto drop=reinterpret_cast<HDROP>(wp);auto first=entries.size();
        if(!running&&!blocking_update()){UINT count=DragQueryFileW(drop,0xffffffff,nullptr,0);for(UINT i=0;i<count;++i){UINT len=DragQueryFileW(drop,i,nullptr,0);std::vector<wchar_t> file(len+1);if(DragQueryFileW(drop,i,file.data(),len+1))append_path(fs::path(file.data()));}}
        DragFinish(drop);if(!running&&!blocking_update())start_new(w,first);return 0;
    }
    case WM_SETTINGCHANGE:if(options.theme==0)apply_theme(w);return 0;
    case WM_ERASEBKGND:{RECT r{};GetClientRect(w,&r);FillRect(reinterpret_cast<HDC>(wp),&r,themeBrush?themeBrush:GetSysColorBrush(COLOR_WINDOW));return 1;}
    case WM_CTLCOLORSTATIC:{auto dc=reinterpret_cast<HDC>(wp);SetTextColor(dc,dark?RGB(235,235,235):RGB(25,25,25));SetBkMode(dc,TRANSPARENT);return reinterpret_cast<LRESULT>(themeBrush?themeBrush:GetSysColorBrush(COLOR_WINDOW));}
    case WM_CONTEXTMENU:if(reinterpret_cast<HWND>(wp)==list){POINT pt{GET_X_LPARAM(lp),GET_Y_LPARAM(lp)};if(pt.x==-1&&pt.y==-1)GetCursorPos(&pt);list_menu(w,pt);return 0;}break;
    case UpdateChecked:{
        std::unique_ptr<UpdateNotice> n(reinterpret_cast<UpdateNotice*>(lp));if(updateWorker.joinable())updateWorker.join();updating=false;footer();
        if(closePending){if(!running)DestroyWindow(w);return 0;}
        if(!n->error.empty()){if(!updateSilent)MessageBoxW(w,n->error.c_str(),Title,MB_OK|MB_ICONWARNING);return 0;}
        if(!n->release){if(!updateSilent)MessageBoxW(w,L"当前已是可用的最新版本。",Title,MB_OK);return 0;}
        offered=n->release;prompt_update(w);
        return 0;
    }
    case UpdateDownloaded:{
        std::unique_ptr<UpdateNotice> n(reinterpret_cast<UpdateNotice*>(lp));if(updateWorker.joinable())updateWorker.join();updating=false;footer();
        if(closePending){if(!running)DestroyWindow(w);return 0;}
        if(!n->error.empty()){MessageBoxW(w,n->error.c_str(),Title,MB_OK|MB_ICONERROR);return 0;}
        if(n->release&&MessageBoxW(w,L"签名及完整性验证成功。现在退出程序并安装？",Title,MB_YESNO|MB_ICONQUESTION)==IDYES){
            try{nativeupdate::launch_updater(*n->release,n->workspace);DestroyWindow(w);}
            catch(...){MessageBoxW(w,L"启动更新器失败，未修改安装目录。",Title,MB_OK|MB_ICONERROR);}
        }return 0;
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
    if(argv&&argc==4&&std::wstring(argv[1])==L"--restore-test"){
        fs::path input=argv[2],backup=argv[3];LocalFree(argv);std::wstring error;
        return nativeopt::restore(input,backup,error)?0:4;
    }
    if(argv&&argc==3){
        std::wstring mode=argv[1];fs::path input=argv[2];
        if(mode==L"--self-test"||mode==L"--commit-test"||mode==L"--lossy-test"||mode==L"--commit-only-test"||mode==L"--cancel-test"){
            LocalFree(argv);std::atomic_bool cancel=mode==L"--cancel-test";Options o;o.lossy=mode==L"--lossy-test";
            auto r=nativeopt::optimize(input,o,cancel,mode==L"--commit-test"||mode==L"--commit-only-test"||mode==L"--cancel-test");
            if(mode==L"--cancel-test")return r.cancelled&&!r.changed?0:5;
            if(!r.success)return 2;
            if(mode==L"--commit-only-test")return r.changed&&!r.backup.empty()?0:3;
            if(mode==L"--commit-test"){
                if(!r.changed||r.backup.empty())return 3;
                std::wstring error;if(!nativeopt::restore(input,r.backup,error))return 4;
            }
            return 0;
        }
    }
    std::wstring healthToken;if(argv&&argc==3&&std::wstring(argv[1])==L"--update-health-token")healthToken=argv[2];
    if(argv)LocalFree(argv);
    CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED);
    options=nativeopt::load_settings();
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_LISTVIEW_CLASSES};InitCommonControlsEx(&controls);
    WNDCLASSW cls{};cls.lpfnWndProc=WindowProc;cls.hInstance=instance;cls.lpszClassName=L"ImageOptimNativeProbe";
    cls.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(1));cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);cls.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);
    if(!RegisterClassW(&cls))return 1;
    auto w=CreateWindowW(cls.lpszClassName,Title,WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,760,500,nullptr,nullptr,instance,nullptr);
    if(!w)return 1;ShowWindow(w,show);UpdateWindow(w);
    if(!healthToken.empty()&&!nativeupdate::health_marker(healthToken)){DestroyWindow(w);return 1;}
    check_updates(w,true);
    MSG msg{};while(GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}CoUninitialize();return static_cast<int>(msg.wParam);
}
