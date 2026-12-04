#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <objbase.h>
#include <filesystem>
#include <string>
#include <vector>
#include <algorithm>
#include <cwctype>
#include <system_error>
namespace fs = std::filesystem;
namespace {
constexpr UINT Add=100, Clear=101;
HWND list{}, add{}, clear{}, status{};
constexpr wchar_t Title[]=L"ImageOptimWin - 原生 SVG 技术验证";
std::wstring quote(const std::wstring& s) {
    // Windows filenames cannot contain literal double quotes.
    std::wstring q=L"\""+s;
    for (auto i=s.rbegin();i!=s.rend()&&*i==L'\\';++i) q+=L'\\';
    return q+L"\"";
}
fs::path tool() {
    std::vector<wchar_t> path(32768);
    auto n=GetModuleFileNameW(nullptr,path.data(),static_cast<DWORD>(path.size()));
    if(!n||n>=path.size()) return {};
    return fs::path(std::wstring(path.data(),n)).parent_path()/L"tools"/L"svgm.exe";
}
struct TempDir {
    fs::path path;
    ~TempDir(){if(!path.empty()){std::error_code ec;fs::remove_all(path,ec);}}
};
std::wstring probe(const fs::path& source) {
    std::error_code ec;
    auto ext=source.extension().wstring();
    std::transform(ext.begin(),ext.end(),ext.begin(),[](wchar_t c){return static_cast<wchar_t>(std::towlower(c));});
    if(ext!=L".svg"||!fs::is_regular_file(source,ec)) return L"不是 SVG 文件";
    auto size=fs::file_size(source,ec);
    if(ec||size==0||size>32*1024*1024) return L"文件为空、不可读或超过 32 MiB";
    auto executable=tool();
    if(!fs::is_regular_file(executable,ec)) return L"缺少 tools/svgm.exe";
    GUID id{};wchar_t name[40]{};
    if(FAILED(CoCreateGuid(&id))||!StringFromGUID2(id,name,40)) return L"临时目录创建失败";
    auto temp=fs::temp_directory_path(ec)/name;
    if(ec||!fs::create_directory(temp,ec)||ec) return L"临时目录创建失败";
    TempDir workspace{temp};
    const auto output=workspace.path/L"candidate.svg";
    // Never pass an input path as output; a fresh temp directory is used per run.
    auto cmd=quote(executable.wstring())+L" "+quote(fs::absolute(source).wstring())+L" --preset safe --no-config -o "+quote(output.wstring());
    STARTUPINFOW si{};si.cb=sizeof(si);
    PROCESS_INFORMATION pi{};
    if(!CreateProcessW(executable.c_str(),cmd.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW,nullptr,nullptr,&si,&pi))
        return L"引擎启动失败";
    CloseHandle(pi.hThread);
    DWORD waited=WaitForSingleObject(pi.hProcess,15000);
    if(waited!=WAIT_OBJECT_0) {
        TerminateProcess(pi.hProcess,1); WaitForSingleObject(pi.hProcess,5000);
        CloseHandle(pi.hProcess); return L"引擎超时";
    }
    DWORD code=1;GetExitCodeProcess(pi.hProcess,&code);CloseHandle(pi.hProcess);
    if(code) return L"引擎返回错误";
    auto result=fs::file_size(output,ec);
    if(ec||!result) return L"候选文件为空或无法读取";
    if(result>=size) return std::to_wstring(size)+L" B → 无缩减";
    return std::to_wstring(size)+L" B → "+std::to_wstring(result)+L" B";
}
void append(const fs::path& file) {
    auto name=file.filename().wstring();
    LVITEMW item{};item.mask=LVIF_TEXT;item.iItem=ListView_GetItemCount(list);item.pszText=name.data();
    int index=ListView_InsertItem(list,&item);
    if(index<0)return;
    auto result=probe(file);
    ListView_SetItemText(list,index,1,result.data());
}
void layout(HWND w) {
    RECT r{};GetClientRect(w,&r);
    int width=std::max(1L,r.right),height=std::max(1L,r.bottom);
    MoveWindow(list,8,8,std::max(1,width-16),std::max(1,height-52),TRUE);
    MoveWindow(add,8,height-36,100,28,TRUE);
    MoveWindow(clear,116,height-36,70,28,TRUE);
    MoveWindow(status,196,height-32,std::max(1,width-204),24,TRUE);
    ListView_SetColumnWidth(list,0,std::max(100,(width-24)/2));
    ListView_SetColumnWidth(list,1,std::max(160,(width-24)/2));
}
LRESULT CALLBACK WindowProc(HWND w,UINT msg,WPARAM wp,LPARAM lp) {
    switch(msg) {
    case WM_CREATE:{
        list=CreateWindowExW(WS_EX_CLIENTEDGE,WC_LISTVIEWW,L"",WS_CHILD|WS_VISIBLE|LVS_REPORT|LVS_SHOWSELALWAYS,
            0,0,0,0,w,nullptr,nullptr,nullptr);
        ListView_SetExtendedListViewStyle(list,LVS_EX_FULLROWSELECT|LVS_EX_DOUBLEBUFFER);
        LVCOLUMNW col{};col.mask=LVCF_TEXT|LVCF_WIDTH;col.cx=200;
        wchar_t names[][16]={L"文件名",L"原始 / 候选体积"};
        for(int i=0;i<2;++i){col.pszText=names[i];ListView_InsertColumn(list,i,&col);}
        add=CreateWindowW(L"BUTTON",L"选择 SVG",WS_CHILD|WS_VISIBLE,0,0,0,0,w,reinterpret_cast<HMENU>(static_cast<INT_PTR>(Add)),nullptr,nullptr);
        clear=CreateWindowW(L"BUTTON",L"清除",WS_CHILD|WS_VISIBLE,0,0,0,0,w,reinterpret_cast<HMENU>(static_cast<INT_PTR>(Clear)),nullptr,nullptr);
        status=CreateWindowW(L"STATIC",L"仅验证候选体积，不修改原图",WS_CHILD|WS_VISIBLE,0,0,0,0,w,nullptr,nullptr,nullptr);
        for(auto c:{list,add,clear,status}) SendMessageW(c,WM_SETFONT,reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)),TRUE);
        DragAcceptFiles(w,TRUE);layout(w);return 0;
    }
    case WM_SIZE:layout(w);return 0;
    case WM_COMMAND:
        if(LOWORD(wp)==Clear){ListView_DeleteAllItems(list);return 0;}
        if(LOWORD(wp)==Add){
            std::vector<wchar_t> buf(32768);
            OPENFILENAMEW of{};of.lStructSize=sizeof(of);of.hwndOwner=w;
            // Literal embedded NULs, not backslash sequences.
            of.lpstrFilter=L"SVG 文件\0*.svg\0\0";
            of.lpstrFile=buf.data();of.nMaxFile=static_cast<DWORD>(buf.size());of.Flags=OFN_FILEMUSTEXIST|OFN_PATHMUSTEXIST|OFN_NOCHANGEDIR;
            if(GetOpenFileNameW(&of))append(fs::path(buf.data()));
            return 0;
        }break;
    case WM_DROPFILES:{
        auto drop=reinterpret_cast<HDROP>(wp);
        UINT count=DragQueryFileW(drop,0xffffffff,nullptr,0);
        for(UINT i=0;i<count;++i){UINT len=DragQueryFileW(drop,i,nullptr,0);std::vector<wchar_t> file(len+1);if(DragQueryFileW(drop,i,file.data(),len+1))append(fs::path(file.data()));}
        DragFinish(drop);return 0;
    }
    case WM_DESTROY:PostQuitMessage(0);return 0;
    }
    return DefWindowProcW(w,msg,wp,lp);
}
}
int WINAPI wWinMain(HINSTANCE instance,HINSTANCE,PWSTR,int show) {
    // CI can exercise the same native process-launch path without displaying UI.
    int argc=0;auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    if(argv&&argc==3&&std::wstring(argv[1])==L"--self-test"){
        auto result=probe(fs::path(argv[2]));LocalFree(argv);
        return result.find(L" B → ")!=std::wstring::npos?0:2;
    }
    if(argv)LocalFree(argv);
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    INITCOMMONCONTROLSEX controls{sizeof(controls),ICC_LISTVIEW_CLASSES};InitCommonControlsEx(&controls);
    WNDCLASSW cls{};cls.lpfnWndProc=WindowProc;cls.hInstance=instance;cls.lpszClassName=L"ImageOptimNativeProbe";
    cls.hIcon=LoadIconW(instance,MAKEINTRESOURCEW(1));cls.hCursor=LoadCursorW(nullptr,IDC_ARROW);
    cls.hbrBackground=reinterpret_cast<HBRUSH>(COLOR_WINDOW+1);
    if(!RegisterClassW(&cls))return 1;
    auto w=CreateWindowW(cls.lpszClassName,Title,WS_OVERLAPPEDWINDOW,CW_USEDEFAULT,CW_USEDEFAULT,700,440,nullptr,nullptr,instance,nullptr);
    if(!w)return 1;
    ShowWindow(w,show);UpdateWindow(w);
    MSG msg{};while(GetMessageW(&msg,nullptr,0,0)>0){TranslateMessage(&msg);DispatchMessageW(&msg);}
    return static_cast<int>(msg.wParam);
}
