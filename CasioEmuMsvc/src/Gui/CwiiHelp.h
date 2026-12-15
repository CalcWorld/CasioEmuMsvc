#pragma once
#include "Gui/Ui.hpp"
#include "Core/VariableFormat.hpp"

namespace casioemu {
	inline std::string BCD2Str(const char* p) {
		return BCD2Str(p, m_emu->hardware_id);
	}
}
