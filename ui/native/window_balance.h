#pragma once

#include <windows.h>
#include <mmdeviceapi.h>

namespace WindowBalance {

constexpr UINT_PTR MoveTimer = 3;

bool Start(HWND owner);
void Stop();
void Refresh(IMMDevice* device);
void UpdatePositions();
void DisplayChanged();

}
