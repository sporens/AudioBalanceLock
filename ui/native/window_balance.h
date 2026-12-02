#pragma once

#include <windows.h>
#include <mmdeviceapi.h>

namespace WindowBalance {

constexpr UINT_PTR MoveTimer = 3;

using MoveNotice = void (*)(HWND owner, const wchar_t* title, int pan, BOOL succeeded);

bool Start(HWND owner, MoveNotice showMoveNotice);
void Stop();
void Refresh(IMMDevice* device);
void UpdatePositions();
void DisplayChanged();

}
