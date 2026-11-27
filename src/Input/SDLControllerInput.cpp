#include "Common.hpp"
#include "Features.hpp"

safetyhook::InlineHook XInputGetStateHook;
safetyhook::InlineHook XInputSetStateHook;

static DWORD WINAPI XInputGetState_Hook(DWORD dwUserIndex, XINPUT_STATE* pState)
{
	static bool s_inHook = false;
	if (s_inHook)
	{
		return XInputGetStateHook.stdcall<DWORD>(dwUserIndex, pState);
	}

	if (dwUserIndex != 0) return ERROR_DEVICE_NOT_CONNECTED;

	s_inHook = true;
	DWORD result = ControllerHelper::PollController(pState, InvertABXYButtons, InvertShoulderTriggers);
	s_inHook = false;

	g_State.padConnected = (result == ERROR_SUCCESS);
	if (g_State.padConnected && pState) g_State.padState = pState->Gamepad;

	if (AchievementSupport && pState)
	{
		AchievementOverlay::FeedControllerState(*pState, result == ERROR_SUCCESS);

		if (AchievementOverlay::WantCaptureController())
		{
			ZeroMemory(&pState->Gamepad, sizeof(XINPUT_GAMEPAD)); // hide input from the game
		}
	}

	AliceMod::FilterPad(pState, result == ERROR_SUCCESS);

	return result;
}

static DWORD WINAPI XInputSetState_Hook(DWORD dwUserIndex, XINPUT_VIBRATION* pVibration)
{
	static bool s_inHook = false;
	if (s_inHook)
	{
		return XInputSetStateHook.stdcall<DWORD>(dwUserIndex, pVibration);
	}

	if (dwUserIndex != 0) return ERROR_DEVICE_NOT_CONNECTED;
	if (AliceMod::BlockGameRumble()) return ERROR_SUCCESS; // the unlock pattern is playing

	s_inHook = true;
	DWORD result = ControllerHelper::SetVibration(pVibration);
	s_inHook = false;
	return result;
}

void ApplyUseSDLControllerInput()
{
	if (!UseSDLControllerInput) return;

	ControllerHelper::InitializeSDLGamepad();
	{
		// AliceMod: open the pad now. Before, it opened on the game's first poll, which comes only once the engine
		// loop runs (behind the EA logo), so a press in the first second of the intros was never seen.
		XINPUT_STATE st{};
		ControllerHelper::PollController(&st, InvertABXYButtons, InvertShoulderTriggers);
	}
	XInputGetStateHook = HookHelper::CreateHookAPI(L"XINPUT1_3.dll", "XInputGetState", &XInputGetState_Hook);
	XInputSetStateHook = HookHelper::CreateHookAPI(L"XINPUT1_3.dll", "XInputSetState", &XInputSetState_Hook);
}
