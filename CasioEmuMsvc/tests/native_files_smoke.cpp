#include "WebView/NativeFiles.hpp"
#include <cassert>
#include <iostream>

using namespace casioemu::desktop;
namespace fs=std::filesystem;

static std::string word(uint64_t size) {
    std::string bytes(8,'\0');
    for(unsigned i=0;i<8;++i)bytes[i]=char(size>>(8*i));
    return bytes;
}
static std::string vector(size_t size){return word(size)+std::string(size,'x');}
static std::string package(unsigned mode) {
    auto bytes=vector(10)+vector(0)+vector(2)+char(mode);
    if(mode==2)bytes+=vector(16)+vector(12)+vector(32);
    bytes+=std::string(5,'\1');
    return bytes;
}
int main() {
    for(auto mode:{0u,1u,2u,3u,255u}){
        auto bytes=package(mode);
        assert(packagePasswordHint(bytes)==(mode==1||mode==2));
        assert(!packagePasswordHint(std::string_view(bytes).substr(0,bytes.size()-1)));
    }
    assert(!packagePasswordHint(word(uint64_t(1)<<32)));
    assert(packageStem("a🐱名字.PACKAGE")=="a____");
    assert(packageStem(".package")=="model");
    assert(packageStem(std::string(90,'a')+".package")==std::string(80,'a'));
    assert(suggestedFileName("../name.package")==".._name.package");
    auto root=fs::temp_directory_path()/("casioemu-native-files-"+std::to_string(std::random_device{}()));
    assert(fs::create_directory(root));
    struct Cleanup{fs::path path;~Cleanup(){std::error_code error;fs::remove_all(path,error);}} cleanup{root};
    std::atomic<bool> cancelled{false};
    const auto path=root/fs::path(u8"fixture-🐱.package");
    auto output=nativePathFile(path,true);
    std::string original(200000,'\xaa');
    output->write(original,cancelled);
    auto input=nativePathFile(path,false);
    assert(input->name=="fixture-🐱.package");
    assert(input->read(original.size(),cancelled)==original);
    try{input->read(original.size()-1,cancelled);assert(false);}catch(const FileTooLarge&){}
    cancelled=true;
    try{output->write("cancelled",cancelled);assert(false);}catch(const FileCancelled&){}
    cancelled=false;
    assert(input->read(original.size(),cancelled)==original);
    output->write("short",cancelled);
    assert(input->read(5,cancelled)=="short");
    assert(std::distance(fs::directory_iterator(root),fs::directory_iterator{})==1);
    // A failed replacement leaves the chosen directory and no sibling staging files.
    auto directory=root/"directory";assert(fs::create_directory(directory));
    try{nativePathFile(directory,true)->write(original,cancelled);assert(false);}
    catch(const fs::filesystem_error&){}
    assert(fs::is_directory(directory));
    assert(std::distance(fs::directory_iterator(root),fs::directory_iterator{})==2);
    std::cout<<"PASS native file bounds, header hint, naming, cancellation, atomic replacement and cleanup\n";
}
