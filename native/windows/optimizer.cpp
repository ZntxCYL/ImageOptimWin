#include "optimizer.h"
#include <windows.h>
#include <objbase.h>
#include <xmllite.h>
#include <shlwapi.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <algorithm>
#include <chrono>
#include <cwctype>
#include <fstream>
#include <vector>
#include <stdexcept>
#include <system_error>
#include <string_view>
#include <utility>

namespace nativeopt {
using Microsoft::WRL::ComPtr;
namespace {
struct Handle {
    HANDLE h=INVALID_HANDLE_VALUE;
    explicit Handle(HANDLE v=INVALID_HANDLE_VALUE):h(v){}
    ~Handle(){if(h!=INVALID_HANDLE_VALUE&&h)CloseHandle(h);}
    Handle(const Handle&)=delete;Handle& operator=(const Handle&)=delete;
    bool valid()const{return h!=INVALID_HANDLE_VALUE&&h;}
};
struct CoScope {
    HRESULT hr=CoInitializeEx(nullptr,COINIT_MULTITHREADED);
    ~CoScope(){if(SUCCEEDED(hr))CoUninitialize();}
};
std::wstring guid(){
    GUID g{};wchar_t s[40]{};
    if(FAILED(CoCreateGuid(&g))||!StringFromGUID2(g,s,40))throw std::runtime_error("GUID failed");
    return s;
}
std::wstring ext(const fs::path& p){
    auto s=p.extension().wstring();
    std::transform(s.begin(),s.end(),s.begin(),[](wchar_t c){return static_cast<wchar_t>(std::towlower(c));});
    return s;
}
struct TempDir {
    fs::path p;
    TempDir(){p=fs::temp_directory_path()/L"ImageOptimWinNative"/guid(); if(!fs::create_directories(p))throw std::runtime_error("Temp directory failed");}
    ~TempDir(){std::error_code ec;fs::remove_all(p,ec);}
};
// Unique process-owned session directory. An abnormal exit leaves recovery copies.
struct SessionBackups {
    fs::path p;
    const fs::path& directory(){
        if(p.empty()){
            auto candidate=fs::temp_directory_path()/L"ImageOptimWin"/guid();
            if(!fs::create_directories(candidate))throw std::runtime_error("Session backup directory failed");
            p=std::move(candidate);
        }
        return p;
    }
    ~SessionBackups(){if(!p.empty()){std::error_code ec;fs::remove_all(p,ec);}}
};
SessionBackups sessionBackups;
struct Stage {
    fs::path p;
    explicit Stage(const fs::path& f):p(f.parent_path()/(L".imageoptim-stage-"+guid()+f.extension().wstring())){}
    ~Stage(){std::error_code ec;fs::remove(p,ec);}
};
struct Snapshot {
    BY_HANDLE_FILE_INFORMATION info{};
    explicit Snapshot(const fs::path& path){
        Handle f(CreateFileW(path.c_str(),FILE_READ_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,FILE_FLAG_OPEN_REPARSE_POINT,nullptr));
        if(!f.valid()||!GetFileInformationByHandle(f.h,&info))throw std::runtime_error("Cannot inspect input");
        if(info.dwFileAttributes&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT|FILE_ATTRIBUTE_READONLY))throw std::runtime_error("Read-only or reparse point");
    }
    std::uintmax_t bytes() const{return (static_cast<std::uint64_t>(info.nFileSizeHigh)<<32)|info.nFileSizeLow;}
    bool same(const Snapshot& b) const{
        const auto& x=info;const auto& y=b.info;
        return x.dwVolumeSerialNumber==y.dwVolumeSerialNumber&&x.nFileIndexHigh==y.nFileIndexHigh&&x.nFileIndexLow==y.nFileIndexLow&&
            x.nFileSizeHigh==y.nFileSizeHigh&&x.nFileSizeLow==y.nFileSizeLow&&CompareFileTime(&x.ftLastWriteTime,&y.ftLastWriteTime)==0;
    }
};
bool svg_ok(const fs::path& file){
    ComPtr<IStream> stream;ComPtr<IXmlReader> reader;
    if(FAILED(SHCreateStreamOnFileEx(file.c_str(),STGM_READ|STGM_SHARE_DENY_WRITE,0,FALSE,nullptr,&stream))||
       FAILED(CreateXmlReader(__uuidof(IXmlReader),reinterpret_cast<void**>(reader.GetAddressOf()),nullptr)))return false;
    if(FAILED(reader->SetProperty(XmlReaderProperty_DtdProcessing,DtdProcessing_Prohibit))||
       FAILED(reader->SetInput(stream.Get())))return false;
    XmlNodeType type{};bool root=false;HRESULT hr;
    while((hr=reader->Read(&type))==S_OK){
        if(type==XmlNodeType_Element&&!root){
            const wchar_t* name=nullptr,*ns=nullptr;UINT n=0;
            if(FAILED(reader->GetLocalName(&name,&n))||std::wstring_view(name,n)!=L"svg")return false;
            if(FAILED(reader->GetNamespaceUri(&ns,&n))||std::wstring_view(ns,n)!=L"http://www.w3.org/2000/svg")return false;
            root=true;
        }
    }
    return hr==S_FALSE&&root;
}
struct Shape {GUID format{};std::vector<std::pair<UINT,UINT>> frames;};
bool raster_shape(const fs::path& file,const std::wstring& e,Shape& shape){
    ComPtr<IWICImagingFactory> factory;ComPtr<IWICBitmapDecoder> decoder;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)))||
       FAILED(factory->CreateDecoderFromFilename(file.c_str(),nullptr,GENERIC_READ,WICDecodeMetadataCacheOnLoad,&decoder))||
       FAILED(decoder->GetContainerFormat(&shape.format)))return false;
    const GUID& expected=e==L".png"?GUID_ContainerFormatPng:e==L".gif"?GUID_ContainerFormatGif:GUID_ContainerFormatJpeg;
    if(!IsEqualGUID(shape.format,expected))return false;
    UINT count=0;if(FAILED(decoder->GetFrameCount(&count))||!count||count>10000)return false;
    for(UINT i=0;i<count;++i){
        ComPtr<IWICBitmapFrameDecode> frame;UINT w=0,h=0;
        if(FAILED(decoder->GetFrame(i,&frame))||FAILED(frame->GetSize(&w,&h))||!w||!h)return false;
        shape.frames.emplace_back(w,h);
    }
    return true;
}
bool valid(const fs::path& p,const std::wstring& e,const Shape& source){
    if(e==L".svg")return svg_ok(p);
    Shape other;
    if(!raster_shape(p,e,other)||source.frames.size()!=other.frames.size())return false;
    // GIF optimisers may crop individual frame rectangles while preserving animation.
    return e==L".gif"||source.frames==other.frames;
}
std::wstring quote(const std::wstring& s){
    std::wstring q=L"\"";size_t slashes=0;
    for(wchar_t c:s){
        if(c==L'\\'){++slashes;continue;}
        if(c==L'"'){q.append(slashes*2+1,L'\\');q+=c;}
        else{q.append(slashes,L'\\');q+=c;}slashes=0;
    }q.append(slashes*2,L'\\');q+=L'"';return q;
}
struct Invocation {std::wstring name,exe;fs::path output;std::vector<std::wstring> args;};
std::vector<Invocation> runs(const fs::path& in,const fs::path& dir,const Options& o){
    auto e=ext(in);std::vector<Invocation> r;
    const auto level=o.level==1?L"2":o.level==3?L"6":L"4";
    if(e==L".png"){
        auto out=dir/L"oxipng.png";std::vector<std::wstring> a{L"-o",level};
        if(o.stripPng){a.push_back(L"--strip");a.push_back(L"safe");}
        a.insert(a.end(),{L"--out",out.wstring(),in.wstring()});
        if(o.oxipng)r.push_back({L"OxiPNG",L"oxipng.exe",out,a});
        if(o.lossy&&o.pngquant){
            out=dir/L"pngquant.png";
            r.push_back({L"pngquant",L"pngquant.exe",out,{L"--force",L"--quality",std::to_wstring(std::max(0,o.pngQuality-20))+L"-"+std::to_wstring(o.pngQuality),L"--output",out.wstring(),in.wstring()}});
        }
    }else if(e==L".jpg"||e==L".jpeg"){
        auto out=dir/L"jpegtran.jpg";
        std::vector<std::wstring> a{L"-copy",o.stripJpeg?L"none":L"all",L"-optimize"};
        if(o.level==3)a.push_back(L"-progressive");
        a.insert(a.end(),{L"-outfile",out.wstring(),in.wstring()});
        if(!o.lossy&&o.jpegtran)r.push_back({L"MozJPEG",L"jpegtran.exe",out,a});
        auto dest=dir/L"jpegoptim";fs::create_directory(dest);
        a={L"--dest="+dest.wstring()};if(o.stripJpeg)a.push_back(L"--strip-all");if(o.lossy)a.push_back(L"--max="+std::to_wstring(o.jpegQuality));
        a.push_back(in.wstring());if(o.jpegoptim)r.push_back({L"JPEGOptim",L"jpegoptim.exe",dest/in.filename(),a});
    }else if(e==L".gif"&&o.gifsicle){
        auto out=dir/L"gifsicle.gif";r.push_back({L"Gifsicle",L"gifsicle.exe",out,{L"-O3",in.wstring(),L"-o",out.wstring()}});
    }else if(e==L".svg"&&o.svgm){
        auto out=dir/L"svgm.svg";r.push_back({L"SVGM",L"svgm.exe",out,{in.wstring(),L"--preset",L"safe",L"--no-config",L"-o",out.wstring()}});
    }
    return r;
}
int execute(const Invocation& invocation,std::atomic_bool& stop,const fs::path& cwd,const Options& options){
    auto exe=(options.tools.empty()?tools_directory():options.tools)/invocation.exe;
    if(!fs::is_regular_file(exe))return -1;
    auto command=quote(exe.wstring());for(auto& arg:invocation.args)command+=L" "+quote(arg);
    STARTUPINFOW si{};si.cb=sizeof(si);PROCESS_INFORMATION pi{};
    Handle job(CreateJobObjectW(nullptr,nullptr));if(!job.valid())return -1;
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};limits.BasicLimitInformation.LimitFlags=JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if(!SetInformationJobObject(job.h,JobObjectExtendedLimitInformation,&limits,sizeof(limits)))return -1;
    if(!CreateProcessW(exe.c_str(),command.data(),nullptr,nullptr,FALSE,CREATE_NO_WINDOW|CREATE_SUSPENDED,nullptr,cwd.c_str(),&si,&pi))return -1;
    Handle proc(pi.hProcess),thread(pi.hThread);
    if(!AssignProcessToJobObject(job.h,proc.h)){TerminateProcess(proc.h,1);WaitForSingleObject(proc.h,5000);return -1;}
    if(ResumeThread(thread.h)==DWORD(-1)){TerminateJobObject(job.h,1);WaitForSingleObject(proc.h,5000);return -1;}
    const auto end=std::chrono::steady_clock::now()+std::chrono::minutes(5);
    while(true){
        DWORD wait=WaitForSingleObject(proc.h,50);
        if(wait==WAIT_OBJECT_0){DWORD code=1;GetExitCodeProcess(proc.h,&code);return code==0?0:1;}
        if(wait!=WAIT_TIMEOUT||stop.load()||std::chrono::steady_clock::now()>=end){
            TerminateJobObject(job.h,1);WaitForSingleObject(proc.h,5000);return -1;
        }
    }
}
void timestamps(const fs::path& file,const Snapshot& snap){
    Handle h(CreateFileW(file.c_str(),FILE_WRITE_ATTRIBUTES,FILE_SHARE_READ|FILE_SHARE_WRITE|FILE_SHARE_DELETE,nullptr,OPEN_EXISTING,0,nullptr));
    if(h.valid())SetFileTime(h.h,&snap.info.ftCreationTime,nullptr,&snap.info.ftLastWriteTime);
}
}
fs::path tools_directory(){
    std::vector<wchar_t> s(32768);auto n=GetModuleFileNameW(nullptr,s.data(),static_cast<DWORD>(s.size()));
    if(!n||n>=s.size())throw std::runtime_error("Executable path unavailable");
    return fs::path(std::wstring(s.data(),n)).parent_path()/L"tools";
}
bool supported(const fs::path& p){auto e=ext(p);auto name=p.filename().wstring();if(name.starts_with(L".imageoptim-backup-")||name.starts_with(L".imageoptim-stage-"))return false;return e==L".png"||e==L".jpg"||e==L".jpeg"||e==L".gif"||e==L".svg";}
Result optimize(const fs::path& source,const Options& options,std::atomic_bool& stop,bool commit,const fs::path& priorBackup,const fs::path& backupDirectory){
    Result r;r.backup=priorBackup;
    try{
        CoScope co;
        if(FAILED(co.hr)&&co.hr!=RPC_E_CHANGED_MODE)throw std::runtime_error("COM failed");
        auto src=fs::absolute(source);auto e=ext(src);
        if(!supported(src))throw std::runtime_error("Unsupported format");
        Snapshot original(src);r.before=r.after=original.bytes();
        if(!r.before||r.before>512ull*1024*1024)throw std::runtime_error("File size outside preview limit");
        if(stop.load()){r.cancelled=true;r.message=L"已停止";return r;}
        Shape shape;
        if(e==L".svg"? !svg_ok(src):!raster_shape(src,e,shape))throw std::runtime_error("Invalid input");
        TempDir work;
        // Engines only see a private copy of the source, never its original path.
        auto input=work.p/(L"input"+e);fs::copy_file(src,input);
        if(!original.same(Snapshot(src)))throw std::runtime_error("Input changed while copying");
        fs::path best;std::wstring engine;auto size=r.before;bool ok=false;
        auto invocations=runs(input,work.p,options);
        if(invocations.empty()){r.success=true;r.message=L"未启用相应引擎";return r;}
        for(auto& run:invocations){
            if(stop.load())break;
            if(execute(run,stop,work.p,options)!=0)continue;
            std::error_code ec;
            auto n=fs::file_size(run.output,ec);
            if(ec){
                // Some engines return success without writing a candidate when already optimal.
                if(ec==std::errc::no_such_file_or_directory)ok=true;
                continue;
            }
            if(!n||!valid(run.output,e,shape))continue;
            ok=true;if(n<size){size=n;best=run.output;engine=run.name;}
        }
        if(stop.load()){r.cancelled=true;r.message=L"已停止";return r;}
        if(!ok)throw std::runtime_error("No valid engine output");
        if(best.empty()){r.success=true;r.message=L"无进一步缩减";return r;}
        r.message=engine;r.after=size;
        if(!commit){r.success=true;return r;}
        // Only replace after making a recoverable backup and rechecking file identity.
        if(!original.same(Snapshot(src)))throw std::runtime_error("Input changed");
        Stage stage(src);fs::copy_file(best,stage.p);
        if(stop.load()){r.cancelled=true;r.after=r.before;r.message=L"已停止";return r;}
        auto dir=backupDirectory.empty()?sessionBackups.directory():backupDirectory;
        if(!fs::is_directory(dir))throw std::runtime_error("Invalid session backup directory");
        auto destination=dir/(guid()+src.extension().wstring());
        // ReplaceFileW needs a same-volume rollback file. Retain it on failure.
        auto fresh=src.parent_path()/(L".imageoptim-backup-"+guid()+src.extension().wstring());
        if(!original.same(Snapshot(src)))throw std::runtime_error("Input changed before replacement");
        if(stop.load()){r.cancelled=true;r.after=r.before;r.message=L"已停止";return r;}
        if(!ReplaceFileW(src.c_str(),stage.p.c_str(),fresh.c_str(),0,nullptr,nullptr)){
            std::error_code ec;
            if(fs::exists(fresh,ec)&&priorBackup.empty())r.backup=fresh;
            throw std::runtime_error("ReplaceFile failed; emergency backup retained if created");
        }
        std::error_code ec;
        if(!priorBackup.empty()&&fs::is_regular_file(priorBackup,ec)){
            ec.clear();fs::remove(fresh,ec);
            if(ec)r.message+=L"（额外应急备份保留）";
        }else{
            ec.clear();
            // Copy the exact displaced original; works across volumes.
            if(fs::copy_file(fresh,destination,ec)&&!ec){
                r.backup=destination;
                ec.clear();fs::remove(fresh,ec);
                if(ec)r.message+=L"（额外应急备份保留）";
            }else{
                r.backup=fresh;
                r.message+=L"（临时目录写入失败，应急备份保留）";
            }
        }
        if(options.preserve)timestamps(src,original);
        r.changed=true;r.success=true;return r;
    }catch(const std::exception& ex){
        r.after=r.before;r.message=L"失败：";
        std::string s=ex.what();r.message.append(s.begin(),s.end());
        return r;
    }
}
bool restore(const fs::path& source,const fs::path& backup,std::wstring& error){
    try{
        if(backup.empty()||!fs::exists(backup))throw std::runtime_error("No backup");
        Snapshot current(source);Stage stage(source);fs::copy_file(backup,stage.p);
        auto attr=GetFileAttributesW(stage.p.c_str());if(attr!=INVALID_FILE_ATTRIBUTES)SetFileAttributesW(stage.p.c_str(),(attr&~FILE_ATTRIBUTE_HIDDEN)| (attr==FILE_ATTRIBUTE_HIDDEN?FILE_ATTRIBUTE_NORMAL:0));
        if(!current.same(Snapshot(source)))throw std::runtime_error("Input changed");
        if(!ReplaceFileW(source.c_str(),stage.p.c_str(),nullptr,0,nullptr,nullptr))throw std::runtime_error("Restore failed");
        std::error_code ec;fs::remove(backup,ec);return true;
    }catch(...){error=L"恢复失败，备份仍保留";return false;}
}
}
