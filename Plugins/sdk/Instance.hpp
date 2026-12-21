#pragma once
#include "Plugin.hpp"
#include <vector>

namespace plugin {
struct Register {
    std::string name;
    uint32_t value, mask;
};
struct CpuState {
    std::string architecture;
    bool paused;
    std::vector<Register> registers;
};

// A borrowed view, valid only inside invoke().
struct Instance {
    Host host;

    CpuState cpu() const {
        auto state=host.request("cpu");
        CpuState result{state.at("architecture"),state.at("paused"),{}};
        for (auto& row:state.at("registers"))
            result.registers.push_back({row.at(0),row.at(1),row.at(2)});
        return result;
    }
    void pause(bool value) const { host.request("pause",value); }
    uint8_t read(uint32_t address) const { return host.request("memory",{{"address",address}}); }
    void write(uint32_t address,uint8_t value) const {
        host.request("memory",{{"address",address},{"value",value}});
    }
    void key(uint8_t code,bool down) const { host.request("key",{{"code",code},{"down",down}}); }
    void release() const { host.request("release"); }
    void interrupt(uint8_t index) const { host.request("irq",index); }
    void schedule(uint32_t milliseconds) const { host.request("tick",milliseconds); }
    Json card() const { return host.request("card"); }
};
}
