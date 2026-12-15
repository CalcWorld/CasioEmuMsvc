// Build with C++20 and -I src only. No SDL or ImGui headers/libraries.
#include "Core/DebugEvents.hpp"
#include "Core/RuntimeState.hpp"
#include "Core/VariableFormat.hpp"
#include "Chipset/TiKeyWait.hpp"
#include "Peripheral/BuzzerState.hpp"
#include "Platform/Clock.hpp"
#include <cassert>
#include <iostream>

int main() {
	using namespace casioemu;
	const auto now = platform::Milliseconds();
	assert(platform::Milliseconds() >= now);

	TiKeyWait wait;
	assert(!wait.pending());
	wait.begin(700);
	assert(!wait.ready(0,1199));
	assert(wait.ready(7,701));
	assert(wait.ready(0,1200));
	wait.cancel();
	assert(!wait.pending());

	BuzzerState buzzer;
	buzzer.setRunning(true,0);
	buzzer.write(2,255,0);
	buzzer.write(3,255,0);
	assert(buzzer.read(2,0)==7 && buzzer.read(3,0)==15);
	buzzer.write(1,2,0);
	buzzer.write(0,1,100);
	assert(buzzer.read(0,412)==1);
	assert(buzzer.read(0,413)==0 && buzzer.read(1,413)==0);
	buzzer.write(0,1,500);
	assert(buzzer.read(0,2000)==1);
	buzzer.write(1,2,2000);
	buzzer.write(0,0,2200);
	buzzer.write(0,1,2300);
	assert(buzzer.read(0,2400)==1 && buzzer.read(0,2613)==0);
	buzzer.write(0,1,3000);
	assert(!buzzer.tone(3072).audible && buzzer.tone(3200).audible);
	buzzer.write(1,1,3200);
	assert(!buzzer.tone(4224).audible && buzzer.tone(5248).audible);
	buzzer.write(1,3,5300);
	const unsigned periods[] = {108,215,323,431,538,646,754,861};
	for (unsigned i=0;i<8;++i) {
		buzzer.write(2,i,5300);
		buzzer.write(3,8,5300);
		auto tone=buzzer.tone(5300);
		assert(tone.audible && tone.period==periods[i] && tone.high==tone.period/2);
	}
	buzzer.setRunning(false,5301);
	assert(!buzzer.tone(5301).audible);

	for (auto hw : {HW_ES_PLUS, HW_CLASSWIZ, HW_CLASSWIZ_II}) {
		const auto labels = GetCommonMemLabels(hw);
		assert(!labels.empty());
		for (auto region : labels) assert(region.desc && region.length);
	}
	char number[8] = {0,0,0,0,0,0x12,0x10,1};
	assert(TiBCD2Str(number)=="12h");
	std::cout << "PASS core headers, TI key wait, buzzer, labels and variable formatting\n";
}
