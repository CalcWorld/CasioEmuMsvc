#pragma once
#include <cstdint>

namespace casioemu {
	// TI input SWI: the CPU yields, while input and debugger commands still run.
	class TiKeyWait {
		uint64_t deadline = 0;
	public:
		void begin(uint64_t now) { deadline = now + 500; }
		void cancel() { deadline = 0; }
		bool pending() const { return deadline != 0; }
		bool ready(int key, uint64_t now) const { return key != 0 || now >= deadline; }
	};
}
