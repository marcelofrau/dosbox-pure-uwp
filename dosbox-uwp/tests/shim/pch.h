#pragma once
// Host-test shim for pch.h (allows compiling SettingsManager.cpp without WinRT/D3D11).
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include "LogHelper.h"
