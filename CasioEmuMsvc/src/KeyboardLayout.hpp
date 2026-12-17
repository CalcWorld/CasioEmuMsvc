#pragma once

#include "ModelInfo.h"
#include <cstdint>

namespace casioemu {
	inline constexpr int EPS_KBD_ROW_COUNT = 16;
	inline constexpr int EPS_KBD_COL_COUNT = 8;
	inline constexpr int EPS_MATRIX_SLOT_COUNT = EPS_KBD_ROW_COUNT * EPS_KBD_COL_COUNT;
	inline constexpr int BUTTON_SLOT_COUNT = EPS_MATRIX_SLOT_COUNT + 2;

	inline int EpsMatrixIndexForButtonCode(std::uint8_t code) {
		const int ko = (code >> 4) & 0x0f;
		const int ki = code & 0x0f;
		return ki < EPS_KBD_COL_COUNT ? ko * EPS_KBD_COL_COUNT + ki : -1;
	}

	inline int ButtonSlotForCode(std::uint8_t code, unsigned short hardware_id) {
		if (code == BUTTON_KIKO_POWER)
			return EPS_MATRIX_SLOT_COUNT;
		if (code == BUTTON_KIKO_RESET)
			return EPS_MATRIX_SLOT_COUNT + 1;
		if (hardware_id == HW_TI_MATH_PRINT || hardware_id == HW_TI_MULTI_VIEW)
			return code;
		if (IsEpsFamily(hardware_id))
			return EpsMatrixIndexForButtonCode(code);
		return ((code >> 1) & 0x38) | (code & 0x07);
	}
}
