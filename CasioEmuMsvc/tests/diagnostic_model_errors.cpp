// Link with the ordinary native core and dependencies, as for the application.
// No private or online models: exercise the actual in-memory resource loader.
#include "ModelConfig.h"
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
using Bytes=std::vector<std::uint8_t>;
using Resources=std::map<std::string,Bytes>;
void require(bool okay,const char* reason) {
    if (!okay) throw std::runtime_error(reason);
}
void check(Resources data,const std::string& expected,const std::string& omitted={}) {
    casioemu::MemoryModelResourceStore store(std::move(data));
    casioemu::ModelInfo model{};
    std::string error,diagnostic,legacy;
    require(!casioemu::LoadModelInfoFromResourceStore(store,model,&error,&diagnostic),
            "invalid in-memory configuration unexpectedly succeeded");
    require(!casioemu::LoadModelInfoFromResourceStore(store,model,&legacy),
            "legacy loader unexpectedly succeeded");
    require(!error.empty() && error==legacy,"existing loader error changed");
    require(diagnostic.find(expected)!=std::string::npos,"missing diagnostic error detail");
    if (!omitted.empty()) {
        require(error.find(omitted)!=std::string::npos,"fixture did not reach the intended original error");
        require(diagnostic.find(omitted)==std::string::npos,"private input included in diagnostic");
    }
}
Resources config(const std::string& value) {
    return {{"config.json",Bytes(value.begin(),value.end())}};
}
}

int main() try {
    check({},"config.json was not found.");
    // The parse error's old meaning and source position remain available
    // without recording arbitrary source text in public diagnostic files.
    check(config(R"({"name":SYNTHETIC_PRIVATE_JSON_TOKEN})"),"JSON parse error","last read");
    check(config(R"({
        "model_name":"Synthetic board", "hardware_id":5, "csr_mask":15,
        "real_hardware":true, "pd_value":0, "interface_path":"face.svg",
        "board_path":"C:\\Users\\SYNTHETIC_PRIVATE_PARENT\\missing.svg", "rom_path":"zero.bin", "flash_path":"",
        "ink_color":{"r":0,"g":0,"b":0}, "enable_new_screen":true, "is_sample_rom":false,
        "legacy_ko":false, "u16_mode":true, "large_model":true, "ml620_mirroring":false,
        "screen_width":192, "screen_height":64, "screen_scale_y":1.0,
        "sprites":{"rsd_interface":{"src":{"x":0,"y":0,"w":200,"h":100},
        "dest":{"x":0,"y":0,"w":200,"h":100}},"rsd_s":{"index":0}}
    })"),"The board SVG referenced by config.json was not found: missing.svg","SYNTHETIC_PRIVATE_PARENT");
    std::cout<<"PASS model resource diagnostics preserve original errors and return useful path-free details\n";
    return 0;
} catch (const std::exception& e) {
    std::cerr<<e.what()<<'\n';
    return 1;
}
