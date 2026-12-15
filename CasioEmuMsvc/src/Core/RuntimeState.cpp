#include "Core/DebugEvents.hpp"
#include "Core/RuntimeState.hpp"

// These remain process-scoped for the existing plugin ABI and worker isolation.
char* n_ram_buffer = nullptr;
casioemu::MMU* me_mmu = nullptr;
bool low_perf_ext = false;
float screen_fading_blending_coefficient = 0.0f;
float screen_flashing_brightness_coeff = 1.5f;
bool screen_residual_enabled = true;
float screen_residual_alpha_scale = 1.0f;
int screen_buffer_select = 0;
bool audio_enable = false;

std::function<void(casioemu::CPU&, InstructionEventArgs&)> on_instruction;

std::function<void(casioemu::CPU&, const FunctionEventArgs&)> on_call_function;
std::function<void(casioemu::CPU&, const FunctionEventArgs&)> on_function_return;

std::function<void(casioemu::MMU&, MemoryEventArgs&)> on_memory_read;
std::function<void(casioemu::MMU&, MemoryEventArgs&)> on_memory_write;

std::function<void(casioemu::Chipset&, InterruptEventArgs&)> on_brk;
std::function<void(casioemu::Chipset&, InterruptEventArgs&)> on_interrupt;

std::function<void(casioemu::Chipset&)> on_reset;

std::function<void(InstructionEventArgs&)> on_eps_instruction;
std::function<void(const EpsFunctionEventArgs&)> on_eps_call_function;
std::function<void(const EpsFunctionEventArgs&)> on_eps_function_return;
std::function<void(MemoryEventArgs&)> on_eps_memory_read;
std::function<void(MemoryEventArgs&)> on_eps_memory_write;
std::function<void(casioemu::Chipset&, InterruptEventArgs&)> on_eps_interrupt;

std::function<void(const StandaloneFunctionEventArgs&)> on_t4x_call_function;
std::function<void(const StandaloneFunctionEventArgs&)> on_t4x_function_return;
