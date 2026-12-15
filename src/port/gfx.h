// One include for the drawing device of the gui.
//
// Windows draws with Direct2D / DirectWrite. The macOS build draws with CoreGraphics and
// the AppKit font machinery behind the same names (src/port/apple/d2d_canvas.*): the
// painters in gui_panes.cpp keep calling FillRectangle / DrawText / PushAxisAlignedClip
// and never learn that anything changed. Only the handful of calls that really belong to
// the Win32 device (creating an hwnd render target) stays behind #ifdef _WIN32.
#pragma once

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>

#else

#include "port/apple/d2d_canvas.h"

#endif
