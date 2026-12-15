#pragma once
#include "Ui.hpp"
#include "../Peripheral/ScreenGate.hpp"
#include "Core/RuntimeState.hpp"
class HwController : public UIWindow {
public:
	HwController() : UIWindow("Hardware") {}
	void RenderCore() override;
};
