// One include for the operating system services this project leans on: files, folders,
// the environment, the clock and the text conversions.
//
// The tool was written against Win32 - std::wstring paths with `\`, a HANDLE based
// directory scan, %APPDATA%, GetTickCount64. The macOS build keeps that shape: the very
// same names and the very same path spelling, answered from POSIX below
// (src/port/apple/win32_base.cpp). Nothing outside this folder has to know which side it
// stands on, which is what lets the library code and the painters stay single sourced.
//
// Two deliberate limits of the stand-in:
//   - std::wstring is UTF-16 on Windows and UTF-32 on macOS. Everything this tool names
//     (library folders, presets, labels) lives in the BMP, so the two agree; a name with
//     a supplementary character (an emoji in a folder name) is not carried across.
//   - a path keeps `\` as its separator inside the program and is turned into `/` at the
//     last moment, in the stand-in. A file whose *own* name contains a backslash is
//     therefore out of reach on macOS - the price of one path representation.
#pragma once

#include <string>

#if defined(_WIN32)

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <shlobj.h> // SHGetKnownFolderPath, SHCreateDirectoryExW
#include <shellapi.h>

#else

#include "port/apple/win32_base.h"

#endif

// ---------------------------------------------------------------- the wide sprintf
// The whole project writes wide formats the Windows way, where `%s` stands for a wide
// string. On the POSIX libraries of a Mac that same sign means a byte string, and every key
// name, label and status line built with it comes out wrong. ezSwprintf (src/port/
// wformat.cpp) reads the format once, puts the `l` on the string signs that have none, and
// calls vswprintf - which is what the Windows side does anyway. Call it directly: the
// library's own swprintf is a trap on either desk.
int ezSwprintf(wchar_t *dst, size_t count, const wchar_t *fmt, ...);

// ---------------------------------------------------------------- the spelling of a path
// A path that arrives from the desktop (a command line, a panel, a drag, a host) is brought
// into the program's own spelling here: `\` between the parts, which is what every folder
// join, leaf and compare in this project assumes. On Windows this is what a path already
// looks like, so the call answers on both desks and the call sites stay single sourced.
std::wstring ezPathFromDesktop(const std::wstring &path);
