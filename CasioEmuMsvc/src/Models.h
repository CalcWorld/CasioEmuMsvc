#pragma once
#include <cstddef>
#include <cstdint>
#include "ModelInfo.h"
#include <vector>

namespace casioemu {
	inline constexpr size_t GetRamBaseAddr(HardwareId hid) {
		if (IsEpsFamily(hid))
			return 0;
		if (hid == HW_TI_MATH_PRINT)
			return 0xB000;
		if (hid == HW_SOLARII)
			return 0xE000;
		return (hid == HW_FX_5800P || hid == HW_ES_PLUS) ? 0x8000 : hid == HW_CLASSWIZ ? 0xD000
																					   : 0x9000;
	}
	inline constexpr size_t GetRamSize(HardwareId hid) {
		if (IsEpsFamily(hid))
			return 64 * 128;
		if (hid == HW_TI_MATH_PRINT)
			return 0xF000 - 0xB000;
		if (hid == HW_SOLARII)
			return 0x1000;
		return (hid == HW_FX_5800P || hid == HW_ES_PLUS) ? 0x0E00 : hid == HW_CLASSWIZ ? 0x2000
																					   : 0x6000;
	}
	inline constexpr size_t GetRamEditorSize(HardwareId hid) {
		return hid == HW_SOLARII || IsEpsFamily(hid) ? GetRamSize(hid) : 0x10000 - GetRamBaseAddr(hid);
	}
	struct MemoryRegionInfo {
		size_t start, length;
		const char* desc;
		bool operator<(const MemoryRegionInfo& rhs) const { return start < rhs.start; }
	};

	inline std::vector<MemoryRegionInfo> GetCommonMemLabels(HardwareId hid) {
		switch (hid) {
		case HardwareId::HW_CLASSWIZ_II: {
			size_t v = 0x9188;
#if LANGUAGE == 2
			return {
				{v, 0x2, "VctA(a*b)"},
				{v += 2, 0x2, "VctB(a*b)"},
				{v += 2, 0x2, "VctC(a*b)"},
				{v += 2, 0x2, "VctD(a*b)"},
				{v += 2, 0x2, "MatAns(a*b)"},
				{v += 2, 0x2, "MatAns虚数部分/FB2A(a*b)"},
				{v += 2, 0x2, "FB2B(a*b)"},
				{v += 2, 0x2, "FB2C(a*b)"},
				{v += 2, 0x2, "FB2D(a*b)"},
				{v += 2, 0x2, "FB2E(a*b)"},
				{v += 2, 0x2, "FB2F(a*b)"},
				{0x919E, 0x2, " 输入的字符(小端) "},
				{0x91EE, 0x2, " 输入的字符(小端)(2) "},
				{0x91F0, 0x1, " 光标字符位置备份 "},
				{0xF800, 0x800, " 屏幕缓冲区 "},
				{0xCA54, 0x1800, " 屏幕缓冲区2 "},
				{0xE254, 0xF000 - 0xE254, " 栈 "},
				{0x91A0, 0x1, " 按键修饰符 "},
				{0x91A1, 0x1, " 模式 "},
				{0x91A2, 0x1, " 子模式 "},
				{0x91A3, 0x1, " 屏幕状态(0:输入公式,1:主屏幕,3:其他菜单) "},
				{0x91A4, 0x1, " 界面?反正和屏幕有关就对了 "},
				{0x91A6, 0x1, " 是否闪烁光标 "},
				{0x91AA, 0x1, " 数字格式设置 "},
				{0x91AB, 0x1, " 数字格式设置2 "},
				{0x91AC, 0x1, " 小数点类型 "},
				{0x91AD, 0x1, " 角度单位设置 "},
				{0x91AE, 0x1, " 数学模式开关 "},
				{0x91AF, 0x1, " 分数类型 "},
				{0x91B0, 0x1, " 复数类型 "},
				{0x91B1, 0x1, " 频数 "},
				{0x91B2, 0x1, " 10的幂的类型 "},
				{0x91B3, 0x1, " 自动化简 "},
				{0x91B4, 0x1, " 小数输出开关 "},
				{0x91B5, 0x1, " 自动关机时长(1=60min) "},
				{0x91B6, 0x1, " 函数表格类型 "},
				{0x91B7, 0x1, " 工程符号 "},
				{0x91B8, 0x1, " 数字分隔符 "},
				{0x91B9, 0x1, " 字体设置(真) "},
				{0x91BA, 0x1, " 解方程复数根 "},
				{0x91BB, 0x1, " 语言设置 "},
				{0x91BC, 0x1, " 自动计算 "},
				{0x91BD, 0x1, " 数据表格显示 "},
				{0x91BE, 0x1, " 二维码类型(3或11) "},
				{0x91BF, 0x1, " 算法背景 "},
				{0x91C0, 0x1, " 算法单位 "},
				{0x91C2, 0x1, " 光标图形 "},
				{0x91C3, 0x1, " 光标大小 "},
				{0x91C4, 0x1, " 表格滚动开始 "},
				{0x91C5, 0x1, " 表格光标行位置 "},
				{0x91C6, 0x1, " 表格光标列位置"},
				{0x91C7, 0x1, " 光标大小(?) "},
				{0x91D0, 0x1, " 滚动Y轴 "},
				{0x91D4, 0x2, " 显示指针 "},
				{0x91E0, 0x2, " 上一次的KI和KO "},
				{0x91E3, 0x1, " 对比度 "},
				{0x91E5, 0x1, " 光标字符位置 "},
				{0x91E8, 0x1, " 光标X轴 "},
				{0x91E9, 0x1, " 光标Y轴 "},
				{0x91EA, 0x1, " 线性滚动开始值（数学模式不使用） "},
				{0x91F1, 0x1, " 菜单图标 "},
				{0x91F8, 0x1, " 光标大小 "},
				{0x91FD, 0x1, " 函数界面 "},
				{0x91FF, 0x1, " 变量设置界面(大于1启用) "},
				{0x9200, 0x1, " 变量设置界面(变量编号) "},
				{0x9201, 0x1, " 验算模式 "},
				{0x9207, 0x1, " 阻止进入自检 "},
				{0x9206, 0x1, " 自检正确次数 "},
				{0x9205, 0x1, " 自检次数 "},
				{0x924C, 0xE, "Ans"},
				{0x925A, 0xE, "Ans i"},
				{0x9268, 200, "输入区"},
				{0x9268 + 200, 200, "缓冲区"},
				{0x9268 + 400, 400, "历史记录"},
				{0x9268 + 800, 200, "结果区/分析区"},
				{0x9650, 0xC, "随机数种子"},
				{0x965C, 0x2, "不稳定字节"},
				{0x965E, 0xE, "Ans"},
				{0x966C, 0xE, "A"},
				{0x967A, 0xE, "B"},
				{0x9688, 0xE, "C"},
				{0x9696, 0xE, "D"},
				{0x96A4, 0xE, "E"},
				{0x96B2, 0xE, "F"},
				{0x96C0, 0xE, "x"},
				{0x96CE, 0xE, "y"},
				{0x96DC, 0xE, "z"},
				{0x96EA, 0xE, "PreAns"},
				{0x965E + 0xE * 11, 0xE, "Ans i"},
				{0x966C + 0xE * 11, 0xE, "A i"},
				{0x967A + 0xE * 11, 0xE, "B i"},
				{0x9688 + 0xE * 11, 0xE, "C i"},
				{0x9696 + 0xE * 11, 0xE, "D i"},
				{0x96A4 + 0xE * 11, 0xE, "E i"},
				{0x96B2 + 0xE * 11, 0xE, "F i"},
				{0x96C0 + 0xE * 11, 0xE, "x i"},
				{0x96CE + 0xE * 11, 0xE, "y i"},
				{0x96DC + 0xE * 11, 0xE, "z i"},
				{0x96EA + 0xE * 11, 0xE, "PreAns i"},
				{0x97A2, 200, "f(x)"},
				{0x986A, 200, "g(x)"},
				{0x9932, 0xE * 80 * 2, "统计数据"},
				{0xA1F2, 0x1, "统计数据模式(非0就是双数据统计)"},
				{0xA1F4, 0x1, "统计数据条数"},
				{0xA1F6, 0xE * 16, "MatA(数据)"},
				{0xA1F6 + 0xE * 16 * 1, 0xE * 16, "MatB(数据)"},
				{0xA1F6 + 0xE * 16 * 2, 0xE * 16, "MatC(数据)"},
				{0xA1F6 + 0xE * 16 * 3, 0xE * 16, "MatD(数据)"},
				{0xA576, 0x2, "MatA(a*b)"},
				{0xA576 + 2, 0x2, "MatB(a*b)"},
				{0xA576 + 2 * 2, 0x2, "MatC(a*b)"},
				{0xA576 + 2 * 3, 0x2, "MatD(a*b)"},
				{0xA57E, 0xE * 3, "VctA(数据)"},
				{0xA57E + 0xE * 3 * 1, 0xE * 3, "VctB(数据)"},
				{0xA57E + 0xE * 3 * 2, 0xE * 3, "VctC(数据)"},
				{0xA57E + 0xE * 3 * 3, 0xE * 3, "VctD(数据)"},
				{0xA626, 0x2, "VctA(a*b)"},
				{0xA626 + 2, 0x2, "VctB(a*b)"},
				{0xA626 + 2 * 2, 0x2, "VctC(a*b)"},
				{0xA626 + 2 * 3, 0x2, "VctD(a*b)"},
				{0xA62E, 0xE * 9, "分布模式变量"},
				{0xB1CE, 900, "算法模式程序"},
				{0xB552, 0xE * 7 + 2 * 6, "绘图模式变量"},
				{0xA6AC, 2380, "数据表格数据"},
				{0xA6AC + 2380, 2 * 45 * 5, "数据表格数据(标记，第一个字节是尾随字符串长度，第二个字节:D0==公式 80==数值 00==不存在)"},
				{0xB1BA, 2, "数据表格数值大小"},
				{0xB1BA + 2, 2, "数据表格公式大小"},
				{0xB1BA + 4, 2, "数据表格总大小"},
				{0xB1C2, 1, "数据表格存在"},
				{0xB1C3, 1, "数据表格类型(1==纯数值 2==有公式)"},
				{0xBDEC, 0xE, "Theta变量"},
				{0xBA68, 3000, "激活的应用数据"},
				{0x9186, 0x1, "激活的应用条目数量(统计/函数表格)"},
				{0xC620, 0x10, "内存完整性检查(魔法字符串/Magic string)"},
				{0xC860, 0x1F4, "寄存器备份(只在数学输入中使用)"},
			};
#else
			return {
				{v, 0x2, "Vct/MatA(ab)"},
				{v += 2, 0x2, "Vct/MatB(a*b)"},
				{v += 2, 0x2, "Vct/MatC(a*b)"},
				{v += 2, 0x2, "Vct/MatD(a*b)"},
				{v += 2, 0x2, "MatAns(a*b)"},
				{v += 2, 0x2, "MatAns Imaginary Part/FB1A(a*b)"},
				{v += 2, 0x2, "FB1B(a*b)"},
				{v += 2, 0x2, "FB1C(a*b)"},
				{v += 2, 0x2, "FB1D(a*b)"},
				{v += 2, 0x2, "FB1E(a*b)"},
				{v += 2, 0x2, "FB1F(a*b)"},
				{0x919E, 0x2, " Input characters (little-endian) "},
				{0x91EE, 0x2, " Input characters (little-endian)(2) "},
				{0x91F0, 0x1, " Cursor character position backup "},
				{0xF800, 0x800, " Screen buffer "},
				{0xCA54, 0x1800, " Screen buffer2 "},
				{0xE254, 0xF000 - 0xE254, " Stack "},
				{0x91A0, 0x1, " Key modifiers "},
				{0x91A1, 0x1, " Mode "},
				{0x91A2, 0x1, " Submode "},
				{0x91A3, 0x1, " Screen state (0:input formula, 1:main screen, 3:other menus) "},
				{0x91A4, 0x1, " Interface? Anyway it's related to screen"},
				{0x91A6, 0x1, " Whether to blink the cursor "},
				{0x91AA, 0x1, " Numeric format settings "},
				{0x91AB, 0x1, " Numeric format settings 2 "},
				{0x91AC, 0x1, " Decimal type "},
				{0x91AD, 0x1, " Angle unit setting "},
				{0x91AE, 0x1, " Math mode switch "},
				{0x91AF, 0x1, " Fraction type "},
				{0x91B0, 0x1, " Complex number type "},
				{0x91B1, 0x1, " Frequency "},
				{0x91B2, 0x1, " Type of 10's exponent "},
				{0x91B3, 0x1, " Automatic simplification "},
				{0x91B4, 0x1, " Decimal output switch "},
				{0x91B5, 0x1, " Automatic power-off duration (1=60min) "},
				{0x91B6, 0x1, " Function table type "},
				{0x91B7, 0x1, " Engineering symbols "},
				{0x91B8, 0x1, " Numeric separator "},
				{0x91B9, 0x1, " Font setting (true) "},
				{0x91BA, 0x1, " Solve equation complex roots "},
				{0x91BB, 0x1, " Language setting"},
				{0x91BC, 0x1, " Automatic calculation "},
				{0x91BD, 0x1, " Data table display "},
				{0x91BE, 0x1, " Two-dimensional code type (3 or 11) "},
				{0x91BF, 0x1, " Algorithm background "},
				{0x91C0, 0x1, " Algorithm unit"},
				{0x91C2, 0x1, " Cursor shape "},
				{0x91C3, 0x1, " Cursor size "},
				{0x91C4, 0x1, " Table scrolling start "},
				{0x91C5, 0x1, " Table cursor row position "},
				{0x91C6, 0x1, " Table cursor column position"},
				{0x91C7, 0x1, " Cursor size(?) "},
				{0x91D0, 0x1, " Scroll Y-axis "},
				{0x91D4, 0x2, " Viewport Pointer "},
				{0x91E0, 0x2, " Previous KI and KO "},
				{0x91E3, 0x1, " Contrast "},
				{0x91E5, 0x1, " Cursor character position "},
				{0x91E8, 0x1, " Cursor X-axis "},
				{0x91E9, 0x1, " Cursor Y-axis "},
				{0x91EA, 0x1, " Linear scroll start value (not used in math mode) "},
				{0x91F1, 0x1, " Menu icon "},
				{0x91F8, 0x1, " Cursor size "},
				{0x91FD, 0x1, " Function interface "},
				{0x91FF, 0x1, " Variable settings interface (enable if > 1) "},
				{0x9200, 0x1, " Variable settings interface (variable number) "},
				{0x9201, 0x1, " Verification mode "},
				{0x9207, 0x1, " Prevent entering self-test "},
				{0x9206, 0x1, " Self-test correct count "},
				{0x9205, 0x1, " Self-test count "},
				{0x924C, 0xE, "Ans"},
				{0x925A, 0xE, "Ans Imaginary Part/2nd Result"},
				{0x9268, 200, "Input area"},
				{0x9268 + 200, 200, "Buffer area"},
				{0x9268 + 400, 400, "History area"},
				{0x9268 + 800, 200, "Result area/Analysis area"},
				{0x9650, 0xC, "Random number seed"},
				{0x965C, 0x2, "Unstable bytes"},
				{0x965E, 0xE, "Ans"},
				{0x966C, 0xE, "A"},
				{0x967A, 0xE, "B"},
				{0x9688, 0xE, "C"},
				{0x9696, 0xE, "D"},
				{0x96A4, 0xE, "E"},
				{0x96B2, 0xE, "F"},
				{0x96C0, 0xE, "x"},
				{0x96CE, 0xE, "y"},
				{0x96DC, 0xE, "z"},
				{0x96EA, 0xE, "PreAns"},
				{0x965E + 0xE * 11, 0xE, "Ans Imaginary Part"},
				{0x966C + 0xE * 11, 0xE, "A Imaginary Part"},
				{0x967A + 0xE * 11, 0xE, "B Imaginary Part"},
				{0x9688 + 0xE * 11, 0xE, "C Imaginary Part"},
				{0x9696 + 0xE * 11, 0xE, "D Imaginary Part"},
				{0x96A4 + 0xE * 11, 0xE, "E Imaginary Part"},
				{0x96B2 + 0xE * 11, 0xE, "F Imaginary Part"},
				{0x96C0 + 0xE * 11, 0xE, "x Imaginary Part"},
				{0x96CE + 0xE * 11, 0xE, "y Imaginary Part"},
				{0x96DC + 0xE * 11, 0xE, "z Imaginary Part"},
				{0x96EA + 0xE * 11, 0xE, "PreAns Imaginary Part"},
				{0x97A2, 200, "f(x)"},
				{0x986A, 200, "g(x)"},
				{0x9932, 0xE * 80 * 2, "Statistics mode data"},
				{0xA1F2, 0x1, "Statistics mode data mode (non-0 is 2-var stat)"},
				{0xA1F4, 0x1, "Statistics mode data count"},
				{0xA1F6, 0xE * 16, "MatA(data)"},
				{0xA1F6 + 0xE * 16 * 1, 0xE * 16, "MatB(data)"},
				{0xA1F6 + 0xE * 16 * 2, 0xE * 16, "MatC(data)"},
				{0xA1F6 + 0xE * 16 * 3, 0xE * 16, "MatD(data)"},
				{0xA576, 0x2, "MatA(a*b)"},
				{0xA576 + 2, 0x2, "MatB(a*b)"},
				{0xA576 + 2 * 2, 0x2, "MatC(a*b)"},
				{0xA576 + 2 * 3, 0x2, "MatD(a*b)"},
				{0xA57E, 0xE * 3, "VctA(data)"},
				{0xA57E + 0xE * 3 * 1, 0xE * 3, "VctB(data)"},
				{0xA57E + 0xE * 3 * 2, 0xE * 3, "VctC(data)"},
				{0xA57E + 0xE * 3 * 3, 0xE * 3, "VctD(data)"},
				{0xA626, 0x2, "VctA(a*b)"},
				{0xA626 + 2, 0x2, "VctB(a*b)"},
				{0xA626 + 2 * 2, 0x2, "VctC(a*b)"},
				{0xA626 + 2 * 3, 0x2, "VctD(a*b)"},
				{0xA62E, 0xE * 9, "Distribution mode variable"},
				{0xB1CE, 900, "Algorithm mode program"},
				{0xB552, 0xE * 7 + 2 * 6, "Plotting mode variable"},
				{0xA6AC, 2380, "Data table data"},
				{0xA6AC + 2380, 2 * 45 * 5, "Data table data (markers, first byte is tail string length, second byte: D0=formula 80=value 00=nonexistent)"},
				{0xB1BA, 2, "Data table value size"},
				{0xB1BA + 2, 2, "Data table formula size"},
				{0xB1BA + 4, 2, "Data table total size"},
				{0xB1C2, 1, "Data table existence"},
				{0xB1C3, 1, "Data table type (1==value only 2==with formula)"},
				{0xBDEC, 0xE, "Theta variable"},
				{0xBA68, 3000, "Activated application data"},
				{0x9186, 0x1, "Activated application entry count (statistics/function table)"},
				{0xC620, 0x10, "Memory integrity check (magic string)"},
				{0xC860, 0x1F4, "Registers backup(used in math input)"},
			};
#endif
		}
		case HardwareId::HW_CLASSWIZ: {
#if LANGUAGE == 2
			return {
				{0xD16C, 0xA, "Ans"},
				{0xD176, 0xA, "Ans i"},
				{0xD180, 200, " 输入区 "},
				{0xD180 + 200, 200, "缓冲区"},
				{0xD310, 0x8, "随机数种子"},
				{0xD318, 0x2, "不稳定字节"},
				{0xD324 + 0xA * -1, 0xA, "M"},
				{0xD324 + 0xA * 0, 0xA, "Ans"},
				{0xD324 + 0xA * 1, 0xA, "A"},
				{0xD324 + 0xA * 2, 0xA, "B"},
				{0xD324 + 0xA * 3, 0xA, "C"},
				{0xD324 + 0xA * 4, 0xA, "D"},
				{0xD324 + 0xA * 5, 0xA, "E"},
				{0xD324 + 0xA * 6, 0xA, "F"},
				{0xD324 + 0xA * 7, 0xA, "x"},
				{0xD324 + 0xA * 8, 0xA, "y"},
				{0xD324 + 0xA * 9, 0xA, "PreAns"},
				{0xD324 + 0xA * 10, 0xA, "z"},
				{0xD392, 400, "历史记录"},
				{0xD522, 200, "结果区/分析区"},
				{0xD61C + 0xA * -1, 0xA, "M 虚数部分"},
				{0xD61C + 0xA * 0, 0xA, "Ans 虚数部分"},
				{0xD61C + 0xA * 1, 0xA, "A 虚数部分"},
				{0xD61C + 0xA * 2, 0xA, "B 虚数部分"},
				{0xD61C + 0xA * 3, 0xA, "C 虚数部分"},
				{0xD61C + 0xA * 4, 0xA, "D 虚数部分"},
				{0xD61C + 0xA * 5, 0xA, "E 虚数部分"},
				{0xD61C + 0xA * 6, 0xA, "F 虚数部分"},
				{0xD61C + 0xA * 7, 0xA, "x 虚数部分"},
				{0xD61C + 0xA * 8, 0xA, "y 虚数部分"},
				{0xD61C + 0xA * 9, 0xA, "PreAns 虚数部分"},
				{0xD61C + 0xA * 10, 0xA, "z 虚数部分"},
				{0xD784, 200, "f(x)"},
				{0xD84C, 200, "g(x)"},
				{0xDBD0, 0x10, " 内存完整性(Magic string) "},
				{0xDBE0, 0xDDD3 - 0xDBE0, " MathI 垃圾 "},
				{0xDDD3, 0x800, " 屏幕缓冲区2 "},
				{0xE5D3, 0xF000 - 0xE5D3, " 栈 "},
				{0xF800, 0x800, " 屏幕缓冲区 "},
			};
#else
			return {
				{0xD16C, 0xA, "Ans 1st result"},
				{0xD176, 0xA, "Ans 2nd result"},
				{0xD180, 200, " Input area "},
				{0xD180 + 200, 200, "Buffer area"},
				{0xD310, 0x8, "Random seed"},
				{0xD318, 0x2, "Unstable bytes"},
				{0xD324 + 0xA * -1, 0xA, "M"},
				{0xD324 + 0xA * 0, 0xA, "Ans"},
				{0xD324 + 0xA * 1, 0xA, "A"},
				{0xD324 + 0xA * 2, 0xA, "B"},
				{0xD324 + 0xA * 3, 0xA, "C"},
				{0xD324 + 0xA * 4, 0xA, "D"},
				{0xD324 + 0xA * 5, 0xA, "E"},
				{0xD324 + 0xA * 6, 0xA, "F"},
				{0xD324 + 0xA * 7, 0xA, "x"},
				{0xD324 + 0xA * 8, 0xA, "y"},
				{0xD324 + 0xA * 9, 0xA, "PreAns"},
				{0xD324 + 0xA * 10, 0xA, "z"},
				{0xD392, 400, "History"},
				{0xD522, 200, "Result area/Analysis area"},
				{0xD61C + 0xA * -1, 0xA, "M Imaginary part"},
				{0xD61C + 0xA * 0, 0xA, "Ans Imaginary part"},
				{0xD61C + 0xA * 1, 0xA, "A Imaginary part"},
				{0xD61C + 0xA * 2, 0xA, "B Imaginary part"},
				{0xD61C + 0xA * 3, 0xA, "C Imaginary part"},
				{0xD61C + 0xA * 4, 0xA, "D Imaginary part"},
				{0xD61C + 0xA * 5, 0xA, "E Imaginary part"},
				{0xD61C + 0xA * 6, 0xA, "F Imaginary part"},
				{0xD61C + 0xA * 7, 0xA, "x Imaginary part"},
				{0xD61C + 0xA * 8, 0xA, "y Imaginary part"},
				{0xD61C + 0xA * 9, 0xA, "PreAns Imaginary part"},
				{0xD61C + 0xA * 10, 0xA, "z Imaginary part"},
				{0xD784, 200, "f(x)"},
				{0xD84C, 200, "g(x)"},
				{0xDBD0, 0x10, " Memory Integrity (Magic string) "},
				{0xDBE0, 0xDDD3 - 0xDBE0, " MathI Garbage "},
				{0xDDD3, 0x800, " Screen Buffer 2 "},
				{0xE5D3, 0xF000 - 0xE5D3, " Stack "},
				{0xF800, 0x800, " Screen Buffer "},
			};
#endif
		}
		case HardwareId::HW_ES_PLUS: {
			size_t v = 0x80E0;
#if LANGUAGE == 2
			return {
				{v, 0x2, "Mat/VctA(a*b)"},
				{v += 2, 0x2, "Mat/VctB(a*b)"},
				{v += 2, 0x2, "Mat/VctC(a*b)"},
				{v += 2, 0x2, "Mat/VctAns(a*b)"},
				{v += 2, 0x2, "Mat/VctAns 虚数部分?(a*b)"},
				{0xF800, 0x800, " 屏幕缓冲区 "},
				{0x8A18, 0x8E00 - 0x8A18, " 栈 "},
				{0x860E, 0x10, " 内存完整性(Magic string) "},
				{0x80F2, 0x2, " 上一次的KI和KO "},
				{0x80F8, 0x1, " 按键修饰符 "},
				{0x80F9, 0x1, " 模式 "},
				{0x80FA, 0x1, " 子模式 "},
				{0x80FB, 0x1, " 屏幕状态(0:输入公式,1:主屏幕,3:其他菜单) "},
				{0x80FC, 0x1, " 界面?反正和屏幕有关就对了 "},
				{0x80FE, 0x1, " 是否闪烁光标 "},
				{0x8102, 0x1, " 数字格式设置 "},
				{0x8103, 0x1, " 数字格式设置2 "},
				{0x8104, 0x1, " 小数点类型 "},
				{0x8105, 0x1, " 角度单位设置 "},
				{0x8106, 0x1, " 数学模式开关 "},
				{0x8107, 0x1, " 分数类型 "},
				{0x8108, 0x1, " 复数类型 "},
				{0x8109, 0x1, " 频数 "},
				{0x810A, 0x1, " 循环小数 "},
				{0x810B, 0x1, " 自动化简 "},
				{0x810C, 0x1, " 小数输出开关 "},
				{0x810E, 0x1, " 对比度 "},
				{0x8117, 0x1, " 字体大小 "},
				{0x8118, 0x1, " 表格滚动开始 "},
				{0x8119, 0x1, " 表格光标行位置 "},
				{0x811A, 0x1, " 表格光标列位置"},
				{0x811B, 0x1, " 光标大小 "},
				{0x8110, 0x1, " 光标字符位置 "},
				{0x8114, 0x1, " 光标X轴 "},
				{0x8115, 0x1, " 光标Y轴 "},
				{0x8116, 0x1, " 光标图形 "},
				{0x811D, 0x1, " 是否可以接受输入 "},
				{0x8140, 0xA, "Ans1"},
				{0x8140 + 10, 0xA, "Ans2"},
				{0x8154, 100, " 输入区 "},
				{0x81B8, 100, " 缓冲区 "},
				{0x821C, 8, " 随机数种子 "},
				{0x8224, 2, " 不稳定字符 "},
				{0x8226, 10, " M "},
				{0x8226 + 10, 10, " Ans "},
				{0x8226 + 10 * 2, 10, " A "},
				{0x8226 + 10 * 3, 10, " B "},
				{0x8226 + 10 * 4, 10, " C "},
				{0x8226 + 10 * 5, 10, " D "},
				{0x8226 + 10 * 6, 10, " E "},
				{0x8226 + 10 * 7, 10, " F "},
				{0x8226 + 10 * 8, 10, " X "},
				{0x8226 + 10 * 9, 10, " Y "},
				{0x829E, 250, " 历史记录 "},
				{0x8398, 100, " 重做缓冲区/结果区 "},
				{0x8408, 10, " M 虚数部分 "},
				{0x8408 + 10, 10, " Ans 虚数部分 "},
				{0x8408 + 10 * 2, 10, " A 虚数部分 "},
				{0x8408 + 10 * 3, 10, " B 虚数部分 "},
				{0x8408 + 10 * 4, 10, " C 虚数部分 "},
				{0x8408 + 10 * 5, 10, " D 虚数部分 "},
				{0x8408 + 10 * 6, 10, " E 虚数部分 "},
				{0x8408 + 10 * 7, 10, " F 虚数部分 "},
				{0x8408 + 10 * 8, 10, " X 虚数部分 "},
				{0x8408 + 10 * 9, 10, " Y 虚数部分 "},
				{0x8546, 100, "f(x)"},

			};
#else
			return {
				{v, 0x2, "Mat/VctA(a*b)"},
				{v += 2, 0x2, "Mat/VctB(a*b)"},
				{v += 2, 0x2, "Mat/VctC(a*b)"},
				{v += 2, 0x2, "Mat/VctAns(a*b)"},
				{v += 2, 0x2, "Mat/VctAns imaginary part?(a*b)"},
				{0xF800, 0x800, "Screen Buffer"},
				{0x8A18, 0x8E00 - 0x8A18, "Stack"},
				{0x860E, 0x10, "Memory Integrity (Magic String)"},
				{0x80F2, 0x2, "Last KI and KO"},
				{0x80F8, 0x1, "Key Modifier"},
				{0x80F9, 0x1, "Mode"},
				{0x80FA, 0x1, "Submode"},
				{0x80FB, 0x1, "Screen Status (0: Input Formula, 1: Main Screen, 3: Other Menus) "},
				{0x80FC, 0x1, "User Interface? Related to screen anyways"},
				{0x80FE, 0x1, "Blink Cursor?"},
				{0x8102, 0x1, "Digit Format Setting"},
				{0x8103, 0x1, "Digit Format Setting 2"},
				{0x8104, 0x1, "Decimal Point Type"},
				{0x8105, 0x1, "Angle Unit Setting"},
				{0x8106, 0x1, "Math Mode Switch"},
				{0x8107, 0x1, "Fraction Type"},
				{0x8108, 0x1, "Complex Number Type"},
				{0x8109, 0x1, "Frequency"},
				{0x810A, 0x1, "Recur decimal"},
				{0x810B, 0x1, "Automatic Simplification"},
				{0x810C, 0x1, "Decimal Output Switch"},
				{0x810E, 0x1, "Contrast"},
				{0x8117, 0x1, "Font Size"},
				{0x8118, 0x1, "Table Scroll Start"},
				{0x8119, 0x1, "Table Cursor Row Position"},
				{0x811A, 0x1, "Table Cursor Column Position"},
				{0x811B, 0x1, "Cursor Size"},
				{0x8110, 0x1, "Cursor Character Position"},
				{0x8114, 0x1, "Cursor X Axis"},
				{0x8115, 0x1, "Cursor Y Axis"},
				{0x8116, 0x1, "Cursor Graphics"},
				{0x811D, 0x1, "Can Accept Input?"},
				{0x8140, 0xA, "Ans1"},
				{0x8140 + 10, 0xA, "Ans2"},
				{0x8154, 100, "Input Region"},
				{0x81B8, 100, "Buffer"},
				{0x821C, 8, "Random Number Seed"},
				{0x8224, 2, "Unstable Characters"},
				{0x8226, 10, "M"},
				{0x8226 + 10, 10, "Ans"},
				{0x8226 + 10 * 2, 10, "A"},
				{0x8226 + 10 * 3, 10, "B"},
				{0x8226 + 10 * 4, 10, "C"},
				{0x8226 + 10 * 5, 10, "D"},
				{0x8226 + 10 * 6, 10, "E"},
				{0x8226 + 10 * 7, 10, "F"},
				{0x8226 + 10 * 8, 10, "X"},
				{0x8226 + 10 * 9, 10, "Y"},
				{0x829E, 250, "History Records"},
				{0x8398, 100, "Redo Buffer/Result Area"},
				{0x8408, 10, "M Imaginary Part"},
				{0x8408 + 10, 10, "Ans Imaginary Part"},
				{0x8408 + 10 * 2, 10, "A Imaginary Part"},
				{0x8408 + 10 * 3, 10, "B Imaginary Part"},
				{0x8408 + 10 * 4, 10, "C Imaginary Part"},
				{0x8408 + 10 * 5, 10, "D Imaginary Part"},
				{0x8408 + 10 * 6, 10, "E Imaginary Part"},
				{0x8408 + 10 * 7, 10, "F Imaginary Part"},
				{0x8408 + 10 * 8, 10, "X Imaginary Part"},
				{0x8408 + 10 * 9, 10, "Y Imaginary Part"},
				{0x8546, 100, "f(x)"},
			};
#endif
		}
		case HardwareId::HW_TI_MATH_PRINT: {
			return {
				{0xC33C, 300, "Input Area"},
			};
		}
		default:
			return {};
		}
	}
	inline constexpr size_t GetInputAreaOffset(HardwareId hid) {
		if (hid == HW_TI_MATH_PRINT)
			return 0xC33C;
		return hid == HW_ES_PLUS ? 0x8154 : hid == HW_CLASSWIZ ? 0xD180
															   : 0x9268;
	}
	inline constexpr bool HasInputArea(HardwareId hid) {
		if (IsEpsSegmentLcd(hid))
			return false;
		return hid != HW_SOLARII;
	}
	inline constexpr size_t GetInputAreaSize(HardwareId hid) {
		return hid == HW_ES_PLUS ? 100 : 200;
	}
	inline constexpr size_t GetBufferAreaOffset(HardwareId hid) {
		return GetInputAreaOffset(hid) + GetInputAreaOffset(hid);
	}
	inline constexpr size_t GetModeOffset(HardwareId hid) {
		if (hid == HW_TI_MATH_PRINT)
			return 0xB000;
		if (IsEpsFamily(hid))
			return 0;
		return hid == HW_ES_PLUS ? 0x80F9 : hid == HW_CLASSWIZ ? 0xD111
															   : 0x91A1;
	}
	inline constexpr size_t GetHistoryOffset(HardwareId hid) {
		return hid == HW_ES_PLUS ? 0x829E : hid == HW_CLASSWIZ ? 0xD392
															   : 0x9268 + 400;
	}
	inline constexpr size_t GetAppOffset(HardwareId hid) {
		return hid == HW_ES_PLUS ? 0x829E : hid == HW_CLASSWIZ ? 0xD392
															   : 0xBA68;
	}
	inline constexpr size_t GetCursorOffset(HardwareId hid) {
		if (hid == HW_TI_MATH_PRINT)
			return 0xf000;
		return hid == HW_ES_PLUS ? 0x8110 : hid == HW_CLASSWIZ ? 0xD155
															   : 0x91E5;
	}
	inline constexpr size_t GetScreenBufferOffset(HardwareId hid, int index) {
		if (hid == HW_FX_5800P)
			return 0x80e0;
		if (hid == HW_ES_PLUS)
			return 0x87d0;
		if (index == 1) {
			return hid == HW_CLASSWIZ ? 0xDDD4
									  : 0xCA54;
		}
		else {
			return hid == HW_CLASSWIZ ? 0xE3D4
									  : 0xD654;
		}
	}
	class Variable {
	public:
		size_t RealPartOffset;
		const char* Name;
	};
	inline size_t GetVariableSize(HardwareId hid) {
		return hid == HW_CLASSWIZ_II ? 0xE : 0xA;
	}
	inline size_t GetReImOffset(HardwareId hid) {
		if (hid == HW_FX_5800P) {
			return {};
		}
		if (IsEpsFamily(hid)) {
			return {};
		}
		if (hid == HW_TI_MATH_PRINT) {
			return 0x8;
		}
		if (hid == HW_ES_PLUS) {
			return static_cast<size_t>(0x8408) - 0x8226;
		}
		else if (hid == HW_CLASSWIZ) {
			return static_cast<size_t>(0xD61C) - 0xD324;
		}
		else if (hid == HW_CLASSWIZ_II) {
			return static_cast<size_t>(0xE) * 11;
		}
		else {
			PANIC("Unknown hardware id %d", hid);
		}
		return {};
	}
	inline std::vector<Variable> GetVariableOffsets(HardwareId hid) {
		if (hid == HW_FX_5800P) {
			return {};
		}
		if (hid == HW_ES_PLUS) {
			return std::initializer_list<Variable>{
				{0x8226, "M"},
				{0x8226 + 10, "Ans"},
				{0x8226 + 10 * 2, "A"},
				{0x8226 + 10 * 3, "B"},
				{0x8226 + 10 * 4, "C"},
				{0x8226 + 10 * 5, "D"},
				{0x8226 + 10 * 6, "E"},
				{0x8226 + 10 * 7, "F"},
				{0x8226 + 10 * 8, "X"},
				{0x8226 + 10 * 9, "Y"},
			};
		}
		else if (hid == HW_CLASSWIZ) {
			return std::initializer_list<Variable>{
				{0xD324 + 0xA * -1, "M"},
				{0xD324 + 0xA * 0, "Ans"},
				{0xD324 + 0xA * 1, "A"},
				{0xD324 + 0xA * 2, "B"},
				{0xD324 + 0xA * 3, "C"},
				{0xD324 + 0xA * 4, "D"},
				{0xD324 + 0xA * 5, "E"},
				{0xD324 + 0xA * 6, "F"},
				{0xD324 + 0xA * 7, "x"},
				{0xD324 + 0xA * 8, "y"},
				{0xD324 + 0xA * 9, "PreAns"},
				{0xD324 + 0xA * 10, "z"},

			};
		}
		else if (hid == HW_CLASSWIZ_II) {
			return std::initializer_list<Variable>{
				{0x965E, "Ans"},
				{0x966C, "A"},
				{0x967A, "B"},
				{0x9688, "C"},
				{0x9696, "D"},
				{0x96A4, "E"},
				{0x96B2, "F"},
				{0x96C0, "x"},
				{0x96CE, "y"},
				{0x96DC, "z"},
				{0x96EA, "PreAns"}};
		}
		else if (hid == HW_TI_MATH_PRINT) {
			// size_t i = 0;
			// return {
			//	{0xE490 + 16 * i++, "x"},
			//	{0xE490 + 16 * i++, "y"},
			//	{0xE490 + 16 * i++, "z"},
			//	{0xE490 + 16 * i++, "t"},
			//	{0xE490 + 16 * i++, "a"},
			//	{0xE490 + 16 * i++, "b"},
			//	{0xE490 + 16 * i++, "c"},
			//	{0xE490 + 16 * i++, "d"},
			//	{0xE490 + 16 * i++, "ans"},
			// }; // Invalid
		}
		else if (IsEpsFamily(hid))
			;
		else {
			PANIC("HardwareId");
		}
		return {};
	}
} // namespace casioemu
