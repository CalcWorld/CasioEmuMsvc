#pragma once

// Legacy process-wide bindings shared with desktop and plugin adapters.
namespace casioemu { class MMU; }
extern char* n_ram_buffer;
extern casioemu::MMU* me_mmu;
extern float screen_fading_blending_coefficient;
extern float screen_flashing_brightness_coeff;
extern bool screen_residual_enabled;
extern float screen_residual_alpha_scale;
extern int screen_buffer_select;
extern bool audio_enable;
