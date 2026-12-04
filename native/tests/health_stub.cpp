#include <windows.h>
#include <shlobj.h>
#include <filesystem>
#include <fstream>
#include <string>
int wmain(int argc,wchar_t** argv){
    // Test-only surrogate process. An intentionally unhealthy package carries
    // an unhealthy.flag marker; never run this executable in a real install.
    if(argc==3&&std::wstring(argv[1])==L"--update-health-token"){
        if(std::filesystem::exists(L"unhealthy.flag"))return 3;
        PWSTR path=nullptr;if(FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData,0,nullptr,&path)))return 2;
        auto dir=std::filesystem::path(path)/L"ImageOptimWin"/L"updates";CoTaskMemFree(path);
        std::filesystem::create_directories(dir);
        std::ofstream out(dir/(L"health-"+std::wstring(argv[2])+L".ok"));out<<"ok";out.close();Sleep(1000);return 0;
    }
    Sleep(300);return 0;
}
