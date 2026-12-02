#pragma once

#include <windows.h>
#include <mmdeviceapi.h>

namespace WindowBalance {

constexpr UINT_PTR MoveTimer = 3;

using MoveNotice = void (*)(HWND owner, const wchar_t* title, int pan);

bool Start(HWND owner, int panStrength, MoveNotice showMoveNotice);
void Stop();
void Refresh(IMMDevice* device);
void UpdatePositions();
void DisplayChanged();

}
