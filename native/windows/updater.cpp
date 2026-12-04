#include "update.h"
#include <shellapi.h>
#include <fstream>
#include <map>
#include <stdexcept>
int WINAPI wWinMain(HINSTANCE,HINSTANCE,PWSTR,int){
    int argc=0;auto argv=CommandLineToArgvW(GetCommandLineW(),&argc);
    try{
        if(!argv||argc!=9)throw std::runtime_error("Invalid updater arguments");
        std::map<std::wstring,std::wstring> args;
        for(int i=1;i<argc;i+=2)if(!args.emplace(argv[i],argv[i+1]).second)throw std::runtime_error("Duplicate argument");
        LocalFree(argv);argv=nullptr;
        nativeupdate::install(args.at(L"--install-dir"),args.at(L"--workspace"),std::stoul(args.at(L"--parent-pid")),args.at(L"--health-token"));
        return 0;
    }catch(const std::exception& e){
        if(argv)LocalFree(argv);
        try{std::ofstream out(nativeupdate::local_updates().parent_path()/L"native-updater.log",std::ios::app);out<<e.what()<<'\n';}catch(...){}
        MessageBoxW(nullptr,L"更新安装失败。旧版本及备份已尽可能保留，请查看 native-updater.log。",L"ImageOptimWin",MB_OK|MB_ICONERROR);return 1;
    }
}
