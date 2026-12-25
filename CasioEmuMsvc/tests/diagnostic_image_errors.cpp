// Link with the ordinary native desktop application's objects/dependencies.
// Run in an empty temporary working directory.
#include "Desktop/ScreenRenderSupport.hpp"
#include <SDL_image.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

SDL_Texture* bg_txt=nullptr;
namespace {
void require(bool okay,const char* reason) {
    if (!okay) throw std::runtime_error(reason);
}
void missing(const std::string& path) {
    require(!IMG_Load(path.c_str()),"missing image unexpectedly loaded");
    const auto error=casioemu::ImageFileErrorForLog(path);
    require(error.find("Couldn't open")!=std::string::npos,"missing SDL file-open reason");
    require(error.find("SYNTHETIC_PRIVATE_PARENT")==std::string::npos,"private path reported");
}
}
int main() try {
    require((IMG_Init(IMG_INIT_PNG)&IMG_INIT_PNG)!=0,"PNG support missing");
    missing((std::filesystem::absolute("SYNTHETIC_PRIVATE_PARENT")/"missing.png").string());
    missing(R"(C:\Users\SYNTHETIC_PRIVATE_PARENT\missing.png)");
    {
        std::ofstream file("broken.png",std::ios::binary);
        file<<"not an image";
    }
    require(!IMG_Load("broken.png"),"invalid image unexpectedly loaded");
    const std::string raw=IMG_GetError();
    require(!raw.empty() && casioemu::ImageFileErrorForLog("broken.png")==raw,
            "ordinary SDL_image decode error lost");
    auto* surface=SDL_CreateRGBSurfaceWithFormat(0,4,4,32,SDL_PIXELFORMAT_RGBA32);
    require(surface!=nullptr,"test surface failed");
    const auto invalid=(std::filesystem::absolute("SYNTHETIC_PRIVATE_PARENT")/"out.png").string();
    require(IMG_SavePNG(surface,invalid.c_str())!=0,"unexpected save success");
    const auto failure=casioemu::ImageFileErrorForLog(invalid);
    require(failure.find("Couldn't open")!=std::string::npos,"missing SDL_image save reason");
    require(failure.find("SYNTHETIC_PRIVATE_PARENT")==std::string::npos,"private save path reported");
    require(IMG_SavePNG(surface,"saved.png")==0,"valid output failed");
    SDL_FreeSurface(surface);
    IMG_Quit();
    std::cout<<"PASS real SDL_image missing/corrupt image, path-free save failure and successful save\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
