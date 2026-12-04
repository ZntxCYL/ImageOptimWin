#include "optimizer.h"
#include <windows.h>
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
constexpr UINT Add=100, Clear=101, Stop=102, Again=103, Restore=104, Lossy=105, More=106, About=107;
constexpr UINT ResultMessage=WM_APP+1, BatchDone=WM_APP+2, JobStarted=WM_APP+3;
HWND list{}, add{}, clear{}, stopBtn{}, again{}, restoreBtn{}, more{}, status{};
std::atomic_bool stopping{false};
std::thread worker;
bool running=false,closePending=false;
Options options;
struct Entry{fs::path path;Result result;std::wstring status=L"等待处理";};
std::vector<Entry> entries;
struct Notice{size_t index;Result result;};
constexpr wchar_t Title[]=L"ImageOptimWin - v1.0.0 原生实验版";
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
    if(running)text=stopping.load()?L"正在停止…":L"正在优化 · "+text;
    SetWindowTextW(status,text.c_str());
    ShowWindow(clear,!running&&!entries.empty()?SW_SHOW:SW_HIDE);
    ShowWindow(again,!running&&!entries.empty()?SW_SHOW:SW_HIDE);
    ShowWindow(stopBtn,running?SW_SHOW:SW_HIDE);
    ShowWindow(restoreBtn,!running&&backup?SW_SHOW:SW_HIDE);
    EnableWindow(add,!running);EnableWindow(more,!running);EnableWindow(stopBtn,!stopping.load());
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
void start(HWND w,std::vector<size_t> indices){
    if(running||indices.empty())return;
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
void menu(HWND w){
    auto m=CreatePopupMenu();
    AppendMenuW(m,MF_STRING|(options.lossy?MF_CHECKED:0),Lossy,L"允许有损压缩（质量 80）");
    AppendMenuW(m,MF_SEPARATOR,0,nullptr);AppendMenuW(m,MF_STRING,About,L"关于 · v1.0.0 实验版");
    RECT r{};GetWindowRect(more,&r);auto cmd=TrackPopupMenu(m,TPM_RETURNCMD|TPM_RIGHTALIGN,r.right,r.top,0,w,nullptr);DestroyMenu(m);
    if(cmd==Lossy){
        if(options.lossy)options.lossy=false;
        else if(MessageBoxW(w,L"有损压缩可能降低画质。是否开启？",Title,MB_YESNO|MB_ICONWARNING)==IDYES)options.lossy=true;
    }else if(cmd==About)MessageBoxW(w,L"ImageOptimWin v1.0.0 原生实验版\nC++ / Win32 · 无 .NET / Node.js\n此版本不包含自动更新。",Title,MB_OK);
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
        ShowWindow(add,SW_SHOW);ShowWindow(more,SW_SHOW);DragAcceptFiles(w,TRUE);layout(w);footer();return 0;
    }
    case WM_GETMINMAXINFO:{auto p=reinterpret_cast<MINMAXINFO*>(lp);p->ptMinTrackSize={600,300};return 0;}
    case WM_SIZE:layout(w);return 0;
    case WM_COMMAND:
        if(LOWORD(wp)==Stop&&running){stopping=true;footer();return 0;}
        if(running)return 0;
        switch(LOWORD(wp)){
            case Add:choose(w);return 0;
            case Clear:clear_records(w);return 0;
            case Again:{std::vector<size_t> idx;for(size_t i=0;i<entries.size();++i)idx.push_back(i);start(w,std::move(idx));return 0;}
            case Restore:revert(w);return 0;
            case More:menu(w);return 0;
        }break;
    case WM_DROPFILES:{
        auto drop=reinterpret_cast<HDROP>(wp);auto first=entries.size();
        if(!running){UINT count=DragQueryFileW(drop,0xffffffff,nullptr,0);for(UINT i=0;i<count;++i){UINT len=DragQueryFileW(drop,i,nullptr,0);std::vector<wchar_t> file(len+1);if(DragQueryFileW(drop,i,file.data(),len+1))append(fs::path(file.data()));}}
        DragFinish(drop);if(!running)start_new(w,first);return 0;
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
    case BatchDone:if(worker.joinable())worker.join();running=false;stopping=false;footer();if(closePending)DestroyWindow(w);return 0;
    case WM_CLOSE:if(running){closePending=true;stopping=true;footer();return 0;}DestroyWindow(w);return 0;
    case WM_DESTROY:stopping=true;if(worker.joinable())worker.join();PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(w,msg,wp,lp);
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show){
    int argc=0;auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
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
    if(argv)LocalFree(argv);
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_LISTVIEW_CLASSES};InitCommonControlsEx(&controls);
    WNDCLASSW cls{};cls.lpfnWndProc=WindowProc;cls.hInstance=instance;cls.lpszClassName=L"ImageOptimNativeProbe";
    cls.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(1));cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);cls.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);
    if(!RegisterClassW(&cls))return 1;
    auto w=CreateWindowW(cls.lpszClassName,Title,WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,760,500,nullptr,nullptr,instance,nullptr);
    if(!w)return 1;ShowWindow(w,show);UpdateWindow(w);
    MSG msg{};while(GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}return static_cast<int>(msg.wParam);
}
