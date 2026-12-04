#include "../windows/update.h"
#include <iostream>
#include <stdexcept>
int wmain(int argc,wchar_t** argv){
    try{
        using namespace nativeupdate;
        if(argc==4&&std::wstring(argv[1])==L"verify"){
            auto r=verify_manifest(read_bytes(argv[2],65536),read_bytes(argv[3],8192));std::cout<<r.version<<"\n";return 0;
        }
        if(argc==6&&std::wstring(argv[1])==L"extract"){
            auto r=verify_manifest(read_bytes(argv[2],65536),read_bytes(argv[3],8192));
            extract_verified(argv[4],r,argv[5]);return 0;
        }
        if(argc==6&&std::wstring(argv[1])==L"install"){
            install(argv[2],argv[3],std::stoul(argv[4]),argv[5]);return 0;
        }
        if(argc==2&&std::wstring(argv[1])==L"updates-path"){std::wcout<<local_updates().wstring();return 0;}
        throw std::runtime_error("Invalid test command");
    }catch(const std::exception& e){std::cerr<<e.what()<<"\n";return 1;}
}
