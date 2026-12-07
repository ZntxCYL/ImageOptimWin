#include "update.h"
#include "trust.h"
#include <winhttp.h>
#include <bcrypt.h>
#include <wincrypt.h>
#include <shlobj.h>
#include <objbase.h>
#include <nlohmann/json.hpp>
#include <miniz.h>
#include <algorithm>
#include <array>
#include <chrono>
#include <condition_variable>
#include <fstream>
#include <memory>
#include <mutex>
#include <regex>
#include <set>
#include <stdexcept>
#include <thread>
#include <string_view>
#include <cwctype>
using json=nlohmann::json;
namespace nativeupdate {
namespace {
constexpr std::uint64_t MaxArchive=128ull*1024*1024,MaxExpanded=512ull*1024*1024;
constexpr wchar_t RepoPath[]=L"/ZntxCYL/ImageOptimWin";
constexpr wchar_t Manifest[]=L"native-update-manifest.json",Signature[]=L"native-update-manifest.sig";
void require(bool yes,const char* message){if(!yes)throw std::runtime_error(message);}
struct WinHandle{HANDLE h=nullptr;explicit WinHandle(HANDLE x=nullptr):h(x){}~WinHandle(){if(h&&h!=INVALID_HANDLE_VALUE)CloseHandle(h);}WinHandle(const WinHandle&)=delete;bool valid()const{return h&&h!=INVALID_HANDLE_VALUE;}};
struct Internet{HINTERNET h=nullptr;explicit Internet(HINTERNET x):h(x){}~Internet(){if(h)WinHttpCloseHandle(h);}Internet(const Internet&)=delete;};
struct Key{BCRYPT_KEY_HANDLE h=nullptr;~Key(){if(h)BCryptDestroyKey(h);}};
struct Algorithm{BCRYPT_ALG_HANDLE h=nullptr;~Algorithm(){if(h)BCryptCloseAlgorithmProvider(h,0);}};
struct Hash{BCRYPT_HASH_HANDLE h=nullptr;~Hash(){if(h)BCryptDestroyHash(h);}};
struct LocalMem{void* p=nullptr;~LocalMem(){if(p)LocalFree(p);}};
Bytes digest(const Bytes& data){
    Algorithm a;require(BCryptOpenAlgorithmProvider(&a.h,BCRYPT_SHA256_ALGORITHM,nullptr,0)==0,"SHA256 provider");
    DWORD count=0,n=0;require(BCryptGetProperty(a.h,BCRYPT_OBJECT_LENGTH,reinterpret_cast<PUCHAR>(&n),sizeof(n),&count,0)==0,"SHA256 property");
    Bytes object(n),out(32);Hash hash;require(BCryptCreateHash(a.h,&hash.h,object.data(),n,nullptr,0,0)==0,"SHA256 create");
    require(BCryptHashData(hash.h,const_cast<PUCHAR>(data.data()),static_cast<ULONG>(data.size()),0)==0&&BCryptFinishHash(hash.h,out.data(),static_cast<ULONG>(out.size()),0)==0,"SHA256 digest");return out;
}
void rsa_verify(const Bytes& manifest,const Bytes& sig){
    DWORD size=0;require(CryptStringToBinaryA(PinnedPublicKey,0,CRYPT_STRING_BASE64HEADER,nullptr,&size,nullptr,nullptr)!=FALSE,"Public key PEM");
    Bytes der(size);require(CryptStringToBinaryA(PinnedPublicKey,0,CRYPT_STRING_BASE64HEADER,der.data(),&size,nullptr,nullptr)!=FALSE,"Public key decode");
    CERT_PUBLIC_KEY_INFO* info=nullptr;DWORD count=0;
    require(CryptDecodeObjectEx(X509_ASN_ENCODING,X509_PUBLIC_KEY_INFO,der.data(),size,CRYPT_DECODE_ALLOC_FLAG,nullptr,&info,&count)!=FALSE,"Public key ASN.1");LocalMem mem{info};
    Key key;require(CryptImportPublicKeyInfoEx2(X509_ASN_ENCODING,info,0,nullptr,&key.h)!=FALSE,"Public key import");
    auto hash=digest(manifest);BCRYPT_PKCS1_PADDING_INFO padding{BCRYPT_SHA256_ALGORITHM};
    require(BCryptVerifySignature(key.h,&padding,hash.data(),static_cast<ULONG>(hash.size()),const_cast<PUCHAR>(sig.data()),static_cast<ULONG>(sig.size()),BCRYPT_PAD_PKCS1)==0,"RSA signature mismatch");
}
std::array<int,3> ver(const std::string& s){
    static const std::regex rx(R"(^([0-9]{1,6})\.([0-9]{1,6})\.([0-9]{1,6})$)");std::smatch m;require(std::regex_match(s,m,rx),"Invalid version");return {std::stoi(m[1]),std::stoi(m[2]),std::stoi(m[3])};
}
std::wstring release_url(bool cnb,const std::string& version,const wchar_t* name){return std::wstring(cnb?L"https://cnb.cool":L"https://github.com")+RepoPath+(cnb?L"/-/releases/download/v":L"/releases/download/v")+widen(version)+L"/"+name;}
struct Url{std::wstring host,path;};
Url parse_url(const std::wstring& url){
    URL_COMPONENTS c{};c.dwStructSize=sizeof(c);c.dwSchemeLength=DWORD(-1);c.dwHostNameLength=DWORD(-1);c.dwUrlPathLength=DWORD(-1);c.dwExtraInfoLength=DWORD(-1);c.dwUserNameLength=DWORD(-1);c.dwPasswordLength=DWORD(-1);
    require(WinHttpCrackUrl(url.c_str(),static_cast<DWORD>(url.size()),0,&c)!=FALSE,"Invalid URL");require(c.nScheme==INTERNET_SCHEME_HTTPS&&c.nPort==443&&c.dwUserNameLength==0&&c.dwPasswordLength==0,"HTTPS required");
    Url r{std::wstring(c.lpszHostName,c.dwHostNameLength),std::wstring(c.lpszUrlPath,c.dwUrlPathLength)};if(c.dwExtraInfoLength)r.path.append(c.lpszExtraInfo,c.dwExtraInfoLength);return r;
}
struct Response{Bytes data;std::wstring location;DWORD status=0;};
std::wstring header(HINTERNET request,DWORD query){DWORD n=0;WinHttpQueryHeaders(request,query,WINHTTP_HEADER_NAME_BY_INDEX,nullptr,&n,WINHTTP_NO_HEADER_INDEX);if(GetLastError()!=ERROR_INSUFFICIENT_BUFFER||n>65536)return {};std::wstring v(n/sizeof(wchar_t),L'\0');if(!WinHttpQueryHeaders(request,query,WINHTTP_HEADER_NAME_BY_INDEX,v.data(),&n,WINHTTP_NO_HEADER_INDEX))return {};v.resize(n/sizeof(wchar_t));while(!v.empty()&&v.back()==L'\0')v.pop_back();return v;}
Response request(const std::wstring& url,std::uint64_t max,std::atomic_bool& cancel,bool redirectOnly=false,std::atomic_uint* progress=nullptr){
    require(!cancel.load(),"Cancelled");
    auto u=parse_url(url);Internet session(WinHttpOpen(L"ImageOptimWin-Native/1.0",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0));require(session.h!=nullptr,"WinHTTP open");
    WinHttpSetTimeouts(session.h,3500,3500,5000,5000);Internet connection(WinHttpConnect(session.h,u.host.c_str(),443,0));require(connection.h!=nullptr,"Connection failed");
    Internet req(WinHttpOpenRequest(connection.h,L"GET",u.path.c_str(),nullptr,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE));require(req.h!=nullptr,"Request failed");DWORD policy=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;require(WinHttpSetOption(req.h,WINHTTP_OPTION_REDIRECT_POLICY,&policy,sizeof(policy))!=FALSE,"Redirect policy");
    require(!cancel.load()&&WinHttpSendRequest(req.h,WINHTTP_NO_ADDITIONAL_HEADERS,0,WINHTTP_NO_REQUEST_DATA,0,0,0)&&WinHttpReceiveResponse(req.h,nullptr),"Network failure");Response out;DWORD n=sizeof(out.status);require(WinHttpQueryHeaders(req.h,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,&out.status,&n,WINHTTP_NO_HEADER_INDEX)!=FALSE,"HTTP status");
    if(out.status>=300&&out.status<400){out.location=header(req.h,WINHTTP_QUERY_LOCATION);require(!out.location.empty(),"Redirect missing location");return out;}
    require(out.status==200,"HTTP error");if(redirectOnly)return out;
    const auto deadline=std::chrono::steady_clock::now()+(max>65536?std::chrono::minutes(10):std::chrono::minutes(1));
    std::array<unsigned char,65536> block{};for(;;){require(!cancel.load()&&std::chrono::steady_clock::now()<deadline,"Download cancelled or timed out");DWORD got=0;require(WinHttpReadData(req.h,block.data(),static_cast<DWORD>(block.size()),&got)!=FALSE,"Read failed");if(!got)break;require(out.data.size()+got<=max,"Response too large");out.data.insert(out.data.end(),block.begin(),block.begin()+got);if(progress)progress->store(static_cast<unsigned>(out.data.size()*100ull/max));}return out;
}
std::wstring next_url(const std::wstring& url,const std::wstring& loc){if(loc.starts_with(L"https://"))return loc;auto u=parse_url(url);require(loc.starts_with(L"/")&&!loc.starts_with(L"//"),"Unsafe redirect");return L"https://"+u.host+loc;}
Bytes fetch(std::wstring url,std::uint64_t max,std::atomic_bool& cancel,std::atomic_uint* progress=nullptr){for(int i=0;i<8;++i){auto r=request(url,max,cancel,false,progress);if(r.status==200)return r.data;url=next_url(url,r.location);parse_url(url);}throw std::runtime_error("Too many redirects");}
std::string latest(bool cnb,std::atomic_bool& cancel){
    auto origin=std::wstring(cnb?L"https://cnb.cool":L"https://github.com");auto prefix=origin+RepoPath+(cnb?L"/-/releases/tag/v":L"/releases/tag/v");auto url=origin+RepoPath+(cnb?L"/-/badge/release.link":L"/releases/latest");
    for(int i=0;i<5;++i){if(url.starts_with(prefix)){auto version=narrow(url.substr(prefix.size()));ver(version);return version;}auto r=request(url,65536,cancel,true);require(r.status>=300&&r.status<400,"No release redirect");url=next_url(url,r.location);require(parse_url(url).host==(cnb?L"cnb.cool":L"github.com"),"Untrusted release redirect");}throw std::runtime_error("Release redirect limit");
}
std::optional<Release> source(bool cnb,std::atomic_bool& cancel){auto version=latest(cnb,cancel);if(ver(version)<=ver(CurrentVersion))return {};auto m=fetch(release_url(cnb,version,Manifest),65536,cancel),s=fetch(release_url(cnb,version,Signature),8192,cancel);auto r=verify_manifest(m,s,cnb);require(r.version==version,"Release tag mismatch");return r;}
std::wstring quoted(const std::wstring& s){require(s.find(L'"')==std::wstring::npos,"Invalid argument");std::wstring q=L"\""+s;for(auto i=s.rbegin();i!=s.rend()&&*i==L'\\';++i)q+=L'\\';return q+L"\"";}
bool token_ok(const std::wstring& t){return t.size()==32&&std::all_of(t.begin(),t.end(),[](wchar_t c){return (c>=L'0'&&c<=L'9')||(c>=L'a'&&c<=L'f');});}
fs::path marker(const std::wstring& token){require(token_ok(token),"Invalid health token");return local_updates()/(L"health-"+token+L".ok");}
void launch(const fs::path& exe,const std::wstring& args,PROCESS_INFORMATION& pi){STARTUPINFOW si{};si.cb=sizeof(si);auto cmd=quoted(exe.wstring())+L" "+args;require(CreateProcessW(exe.c_str(),cmd.data(),nullptr,nullptr,FALSE,0,nullptr,exe.parent_path().c_str(),&si,&pi)!=FALSE,"Program launch failed");}
void remove_tree(const fs::path& p){std::error_code ec;fs::remove_all(p,ec);}
}
std::wstring widen(const std::string& s){if(s.empty())return {};int n=MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),nullptr,0);require(n>0,"Invalid UTF-8");std::wstring w(n,L'\0');require(MultiByteToWideChar(CP_UTF8,MB_ERR_INVALID_CHARS,s.data(),static_cast<int>(s.size()),w.data(),n)==n,"Invalid UTF-8");return w;}
std::string narrow(const std::wstring& w){if(w.empty())return {};int n=WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,w.data(),static_cast<int>(w.size()),nullptr,0,nullptr,nullptr);require(n>0,"Invalid wide text");std::string s(n,'\0');require(WideCharToMultiByte(CP_UTF8,WC_ERR_INVALID_CHARS,w.data(),static_cast<int>(w.size()),s.data(),n,nullptr,nullptr)==n,"Invalid wide text");return s;}
fs::path executable_path(){std::vector<wchar_t> b(32768);auto n=GetModuleFileNameW(nullptr,b.data(),static_cast<DWORD>(b.size()));require(n&&n<b.size(),"Executable path");return fs::path(std::wstring(b.data(),n));}
fs::path local_updates(){PWSTR p=nullptr;require(SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&p)),"LOCALAPPDATA unavailable");auto result=fs::path(p)/L"ImageOptimWin"/L"updates";CoTaskMemFree(p);fs::create_directories(result);return result;}
std::wstring random_id(){std::array<unsigned char,16> b{};require(BCryptGenRandom(nullptr,b.data(),static_cast<ULONG>(b.size()),BCRYPT_USE_SYSTEM_PREFERRED_RNG)==0,"Random generator");std::wstring s;for(auto x:b){s+=L"0123456789abcdef"[x>>4];s+=L"0123456789abcdef"[x&15];}return s;}
Bytes read_bytes(const fs::path& p,std::uint64_t max){auto n=fs::file_size(p);require(n>0&&n<=max,"Invalid file size");Bytes b(static_cast<size_t>(n));std::ifstream in(p,std::ios::binary);require(static_cast<bool>(in.read(reinterpret_cast<char*>(b.data()),static_cast<std::streamsize>(n))),"File read failed");return b;}
void write_bytes(const fs::path& p,const Bytes& b){std::ofstream out(p,std::ios::binary|std::ios::trunc);require(static_cast<bool>(out.write(reinterpret_cast<const char*>(b.data()),static_cast<std::streamsize>(b.size()))),"File write failed");out.close();require(static_cast<bool>(out),"File close failed");}
std::string sha256(const Bytes& bytes){auto d=digest(bytes);std::string s;for(auto x:d){s+="0123456789abcdef"[x>>4];s+="0123456789abcdef"[x&15];}return s;}
Release verify_manifest(const Bytes& m,const Bytes& s,bool cnb){require(!m.empty()&&m.size()<=65536&&!s.empty()&&s.size()<=8192,"Invalid manifest size");rsa_verify(m,s);auto j=json::parse(m);require(j.is_object()&&j.at("repository")==UpdateRepository&&j.at("archive")==narrow(NativeArchive),"Wrong update manifest");Release r;r.version=j.at("version").get<std::string>();ver(r.version);require(j.at("tag")=="v"+r.version,"Manifest tag mismatch");r.sha=j.at("sha256").get<std::string>();require(std::regex_match(r.sha,std::regex("^[0-9a-f]{64}$")),"Invalid SHA256");require(j.at("size").is_number_unsigned(),"Invalid archive size");r.size=j.at("size").get<std::uint64_t>();require(r.size>0&&r.size<=MaxArchive,"Archive too large");r.manifest=m;r.signature=s;r.cnb=cnb;return r;}
std::optional<Release> check(std::atomic_bool& cancel){
    struct Slot{bool done=false,ok=false;std::optional<Release> result;};
    struct Shared{std::mutex lock;std::condition_variable ready;std::atomic_bool stop=false;Slot slots[2];};
    auto shared=std::make_shared<Shared>();
    for(int i=0;i<2;++i)std::thread([shared,i]{
        Slot r;try{r.result=source(i==1,shared->stop);r.ok=true;}catch(...){}
        r.done=true;{std::lock_guard guard(shared->lock);shared->slots[i]=std::move(r);}shared->ready.notify_all();
    }).detach();
    struct Stop{std::shared_ptr<Shared> s;~Stop(){s->stop=true;}}stop{shared};
    auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(15);
    std::optional<std::chrono::steady_clock::time_point> grace;
    std::unique_lock lock(shared->lock);
    for(;;){
        require(!cancel.load(),"Cancelled");
        auto& a=shared->slots[0];auto& b=shared->slots[1];
        bool valid=a.ok||b.ok;auto now=std::chrono::steady_clock::now();
        if(valid&&!grace)grace=now+std::chrono::milliseconds(350);
        if((a.done&&b.done)||(grace&&now>=*grace)||now>=deadline){
            require(valid,"Both update sources unavailable or invalid");
            if(a.result&&b.result)return ver(a.result->version)>=ver(b.result->version)?a.result:b.result;
            return a.result?a.result:b.result;
        }
        shared->ready.wait_for(lock,std::chrono::milliseconds(40));
    }
}
fs::path download(const Release& release,std::atomic_bool& cancel,std::atomic_uint* progress){
    auto r=verify_manifest(release.manifest,release.signature,release.cnb);
    require(ver(r.version)>ver(CurrentVersion),"Downgrade blocked");Bytes archive;
    bool fetched=false;
    for(bool cnb:{r.cnb,!r.cnb}){
        require(!cancel.load(),"Cancelled");
        if(progress)progress->store(0);
        try{archive=fetch(release_url(cnb,r.version,NativeArchive),r.size,cancel,progress);}catch(...){continue;}
        // A tampered or truncated payload is not treated as a network error.
        require(archive.size()==r.size&&sha256(archive)==r.sha,"Archive hash mismatch");fetched=true;break;
    }
    require(fetched&&!cancel.load(),"Update download failed");
    auto dir=local_updates()/(L"native-"+random_id());require(fs::create_directory(dir),"Update staging failed");
    try{write_bytes(dir/NativeArchive,archive);write_bytes(dir/Manifest,r.manifest);write_bytes(dir/Signature,r.signature);return dir;}
    catch(...){remove_tree(dir);throw;}
}
namespace {
bool plain_dir(const fs::path& p){auto a=GetFileAttributesW(p.c_str());return a!=INVALID_FILE_ATTRIBUTES&&(a&FILE_ATTRIBUTE_DIRECTORY)&&!(a&FILE_ATTRIBUTE_REPARSE_POINT);}
bool plain_file(const fs::path& p){auto a=GetFileAttributesW(p.c_str());return a!=INVALID_FILE_ATTRIBUTES&&!(a&(FILE_ATTRIBUTE_DIRECTORY|FILE_ATTRIBUTE_REPARSE_POINT));}
bool safe_component(const std::wstring& name){
    if(name.empty()||name==L"."||name==L".."||name.back()==L'.'||name.back()==L' '||name.size()>240)return false;
    for(auto c:name)if(c<32||std::wstring_view(L"\\/:*?\"<>|").find(c)!=std::wstring_view::npos)return false;
    auto stem=name.substr(0,name.find(L'.'));std::transform(stem.begin(),stem.end(),stem.begin(),[](wchar_t c){return static_cast<wchar_t>(std::towupper(c));});
    if(stem==L"CON"||stem==L"PRN"||stem==L"AUX"||stem==L"NUL"||stem==L"CONIN$"||stem==L"CONOUT$")return false;
    if(stem.size()==4&&(stem.starts_with(L"COM")||stem.starts_with(L"LPT"))&&((stem[3]>=L'0'&&stem[3]<=L'9')||stem[3]==0x00b9||stem[3]==0x00b2||stem[3]==0x00b3))return false;
    return true;
}
fs::path safe_entry(const std::string& name,bool dir){
    auto w=widen(name);if(dir&&!w.empty()&&w.back()==L'/')w.pop_back();
    require(!w.empty()&&w.size()<1024&&w.front()!=L'/',"Unsafe ZIP path");
    fs::path p;size_t offset=0;
    while(offset<=w.size()){auto end=w.find(L'/',offset);auto part=w.substr(offset,end==std::wstring::npos?std::wstring::npos:end-offset);require(safe_component(part),"Unsafe ZIP path component");p/=part;if(end==std::wstring::npos)break;offset=end+1;}
    return p;
}
struct Zip{mz_zip_archive zip{};bool opened=false;~Zip(){if(opened)mz_zip_reader_end(&zip);}};
void check_layout(const fs::path& dir,const std::string& version,bool allowLegacy=false){
    for(auto name:{L"ImageOptim.Win.exe",L"ImageOptim.Updater.exe",L"native-build.json",L"tools/oxipng.exe",L"tools/pngquant.exe",L"tools/jpegoptim.exe",L"tools/jpegtran.exe",L"tools/gifsicle.exe",L"tools/svgm.exe"})require(plain_file(dir/name),"Missing native component");
    auto j=json::parse(read_bytes(dir/L"native-build.json",8192));
    require(j.at("repository")==UpdateRepository&&j.at("version")==version&&j.at("architecture")=="native-win-x64","Wrong native build marker");
    if(!allowLegacy)require(!fs::exists(dir/L"tools/node.exe")&&!fs::exists(dir/L"tools/svgo"),"Unexpected runtime");
}
void log(const std::string& s){try{std::ofstream out(local_updates().parent_path()/L"native-updater.log",std::ios::app);out<<s<<'\n';}catch(...){}}
}
void extract_verified(const fs::path& archive,const Release& release,const fs::path& stage){
    auto r=verify_manifest(release.manifest,release.signature,release.cnb);
    auto bytes=read_bytes(archive,MaxArchive);require(bytes.size()==r.size&&sha256(bytes)==r.sha,"Archive hash mismatch");
    Zip z;require(mz_zip_reader_init_mem(&z.zip,bytes.data(),bytes.size(),0)!=0,"ZIP invalid");z.opened=true;
    auto count=mz_zip_reader_get_num_files(&z.zip);require(count>1&&count<=10000,"ZIP entry count invalid");
    require(fs::create_directory(stage),"Stage already exists");
    try{
        std::uint64_t expanded=0;std::set<std::wstring> seen;
        for(mz_uint i=0;i<count;++i){
            mz_zip_archive_file_stat s{};require(mz_zip_reader_file_stat(&z.zip,i,&s)!=0,"ZIP entry invalid");
            require(!s.m_is_encrypted&&s.m_is_supported,"Unsupported ZIP entry");
            auto nameLen=mz_zip_reader_get_filename(&z.zip,i,nullptr,0);require(nameLen>1&&nameLen<=1024,"ZIP filename invalid");
            std::string name(nameLen,'\0');require(mz_zip_reader_get_filename(&z.zip,i,name.data(),nameLen)==nameLen,"ZIP name read failed");name.resize(nameLen-1);
            require(name.find('\0')==std::string::npos,"NUL in ZIP filename");
            // Reject Unix symlinks and other special file types as well as Windows reparse points.
            auto mode=(s.m_external_attr>>16)&0170000;require(mode==0||mode==0100000||mode==0040000,"Special ZIP entry");require(!(s.m_external_attr&FILE_ATTRIBUTE_REPARSE_POINT),"ZIP reparse point");
            bool dir=mz_zip_reader_is_file_a_directory(&z.zip,i)!=0;auto rel=safe_entry(name,dir);
            auto key=rel.generic_wstring();std::transform(key.begin(),key.end(),key.begin(),[](wchar_t c){return static_cast<wchar_t>(std::towlower(c));});require(seen.insert(key).second,"Duplicate ZIP entry");
            auto target=stage/rel;
            if(dir){require(s.m_uncomp_size==0,"Directory with data");fs::create_directories(target);continue;}
            require(s.m_uncomp_size<=MaxExpanded-expanded,"ZIP expanded size exceeds limit");expanded+=s.m_uncomp_size;
            fs::create_directories(target.parent_path());require(!fs::exists(target),"Duplicate ZIP output");
            Bytes data(static_cast<size_t>(s.m_uncomp_size));unsigned char empty=0;
            require(mz_zip_reader_extract_to_mem(&z.zip,i,data.empty()?&empty:data.data(),data.size(),0)!=0,"ZIP decompression/CRC failed");
            write_bytes(target,data);
        }
        check_layout(stage,r.version);
    }catch(...){remove_tree(stage);throw;}
}
bool health_marker(const std::wstring& token){
    try{check_layout(executable_path().parent_path(),CurrentVersion,true);write_bytes(marker(token),Bytes{'o','k'});return true;}catch(...){return false;}
}
void launch_updater(const Release& release,const fs::path& workspace){
    auto r=verify_manifest(release.manifest,release.signature,release.cnb);require(ver(r.version)>ver(CurrentVersion),"Downgrade blocked");
    auto dir=executable_path().parent_path();check_layout(dir,CurrentVersion,true);
    auto updater=workspace/L"ImageOptim.Updater.exe";fs::copy_file(dir/L"ImageOptim.Updater.exe",updater);
    auto token=random_id();PROCESS_INFORMATION pi{};
    launch(updater,L"--install-dir "+quoted(dir.wstring())+L" --workspace "+quoted(workspace.wstring())+L" --parent-pid "+std::to_wstring(GetCurrentProcessId())+L" --health-token "+token,pi);CloseHandle(pi.hThread);CloseHandle(pi.hProcess);
}
void install(const fs::path& directory,const fs::path& workspace,DWORD parent,const std::wstring& token){
    auto dir=fs::absolute(directory).lexically_normal();auto work=fs::absolute(workspace).lexically_normal();
    require(token_ok(token)&&parent!=0&&parent!=GetCurrentProcessId(),"Invalid updater arguments");
    require(dir.has_parent_path()&&dir!=dir.root_path()&&plain_dir(dir)&&plain_dir(dir.parent_path()),"Unsafe install directory");
    require(work.parent_path()==local_updates()&&work.filename().wstring().starts_with(L"native-")&&plain_dir(work),"Invalid update workspace");
    require(executable_path().parent_path()==work,"Updater must run detached from installation");
    check_layout(dir,CurrentVersion,true);
    auto mutexName=L"Local\\ImageOptimWin.Native.Update."+widen(sha256(Bytes(reinterpret_cast<const unsigned char*>(dir.c_str()),reinterpret_cast<const unsigned char*>(dir.c_str())+dir.native().size()*sizeof(wchar_t))));
    WinHandle mutex(CreateMutexW(nullptr,TRUE,mutexName.c_str()));require(mutex.valid()&&GetLastError()!=ERROR_ALREADY_EXISTS,"Another update is running");
    // Only a dedicated portable installation folder may be replaced. Refuse unrelated files.
    for(auto& item:fs::directory_iterator(dir)){
        auto n=item.path().filename().wstring();
        require(n==L"ImageOptim.Win.exe"||n==L"ImageOptim.Updater.exe"||n==L"native-build.json"||n==L"tools"||n==L"README.md"||n==L"LICENSE"||n==L"update-config.json"||n==L"THIRD_PARTY.md","Installation folder contains unrelated files; use manual upgrade");
        require(!(GetFileAttributesW(item.path().c_str())&FILE_ATTRIBUTE_REPARSE_POINT),"Installation contains reparse point");
    }
    require(plain_file(work/Manifest)&&plain_file(work/Signature)&&plain_file(work/NativeArchive),"Unsafe update workspace files");
    auto release=verify_manifest(read_bytes(work/Manifest,65536),read_bytes(work/Signature,8192));
    require(ver(release.version)>ver(CurrentVersion),"Downgrade blocked");
    auto id=random_id();auto stage=dir.parent_path()/(L".imageoptim-stage-"+id),backup=dir.parent_path()/(dir.filename().wstring()+L".backup-"+id),failed=dir.parent_path()/(L".imageoptim-failed-"+id);
    WinHandle old(OpenProcess(SYNCHRONIZE|PROCESS_QUERY_LIMITED_INFORMATION,FALSE,parent));
    if(old.valid()){
        wchar_t path[32768]{};DWORD n=32768;
        require(QueryFullProcessImageNameW(old.h,0,path,&n)!=FALSE&&_wcsicmp(path,(dir/L"ImageOptim.Win.exe").c_str())==0,"Parent is not installed application");
    }else require(GetLastError()==ERROR_INVALID_PARAMETER,"Cannot wait for application");
    extract_verified(work/NativeArchive,release,stage);
    bool moved=false,replaced=false;PROCESS_INFORMATION pi{};std::error_code ec;
    try{
        if(old.valid())require(WaitForSingleObject(old.h,120000)==WAIT_OBJECT_0,"Application did not exit");
        fs::rename(dir,backup);moved=true;fs::rename(stage,dir);replaced=true;
        auto mark=marker(token);fs::remove(mark,ec);launch(dir/L"ImageOptim.Win.exe",L"--update-health-token "+token,pi);
        CloseHandle(pi.hThread);pi.hThread=nullptr;
        bool healthy=false;
        for(int i=0;i<100;++i){if(plain_file(mark)){healthy=true;break;}if(WaitForSingleObject(pi.hProcess,500)==WAIT_OBJECT_0)break;}
        require(healthy,"New application did not confirm startup");CloseHandle(pi.hProcess);pi.hProcess=nullptr;fs::remove(mark,ec);
        log("Update success; backup retained: "+narrow(backup.wstring()));
    }catch(...){
        if(pi.hProcess){TerminateProcess(pi.hProcess,1);WaitForSingleObject(pi.hProcess,5000);CloseHandle(pi.hProcess);}
        if(pi.hThread)CloseHandle(pi.hThread);
        try{
            if(replaced)fs::rename(dir,failed);
            if(moved){fs::rename(backup,dir);PROCESS_INFORMATION oldpi{};launch(dir/L"ImageOptim.Win.exe",L"",oldpi);CloseHandle(oldpi.hThread);CloseHandle(oldpi.hProcess);}
        }catch(...){log("Rollback failed; backup retained: "+narrow(backup.wstring()));}
        remove_tree(stage);throw;
    }
}
}
