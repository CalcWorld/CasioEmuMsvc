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
