#pragma once

#include <windows.h>
#include <objbase.h>
#include <memory>

struct ReleaseCom {
    void operator()(IUnknown* object) const { object->Release(); }
};

// Takes ownership of one COM reference, typically from a factory or QueryInterface.
template<class T> using ComPtr = std::unique_ptr<T, ReleaseCom>;
using ComString = std::unique_ptr<wchar_t, decltype(&CoTaskMemFree)>;
