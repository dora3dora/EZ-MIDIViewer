// The handful of services that genuinely want the desktop: a folder chosen by the user, a
// colour picked from a panel, a file shown in the file manager, the state of the keyboard
// while a drag runs, and the path of the image this code lives in.
//
// These are the places where "the same call on both systems" would be a lie: a shell
// folder browser and NSOpenPanel are different animals. So the gui calls these names, and
// src/port/os_win.cpp / src/port/apple/os_cocoa.mm answer them their own way. Paths keep
// the project's own spelling (`\` as the separator) on the way in and out.
#pragma once

#include <cstdint>
#include <string>

namespace tmv {
namespace os {

// ---- identity ------------------------------------------------------------
// The file this code was loaded from: the .clap (or the .exe of a test host). Empty when
// the system will not say.
std::wstring selfImagePath();

// ---- dialogs -------------------------------------------------------------
// Ask the user for a folder. `title` is the question, `start` where to open. Empty result
// means the user said no. `parent` is our own window (a host window handle is fine too).
std::wstring pickFolder(void *parent, const std::wstring &title, const std::wstring &start);

// Ask for one colour. `rgb` is 0xRRGGBB in and out, and `custom` is the set of slots the
// panel keeps between openings (0xRRGGBB each). False = nothing chosen.
bool pickColour(void *parent, uint32_t *rgb, uint32_t *custom, int custom_count);

// ---- the file manager ----------------------------------------------------
// Show that file (or folder) where it lives. `error` gets a sentence when it cannot.
bool revealPath(const std::wstring &path, std::wstring *error);
// Hand the file to whatever is registered for it (a DAW, an editor, ...).
bool openPath(const std::wstring &path, std::wstring *error);

// ---- the pointer and the keyboard ---------------------------------------
// Where the pointer stands on the desktop right now, in physical pixels.
bool cursorOnScreen(int *x, int *y);
// The modifier keys held right now, in the MK_* bit pattern the window code reads.
unsigned int heldModifiers();
// How far the pointer has to travel before a press becomes a drag, in pixels.
int  dragThresholdPx();
// How far apart two presses may be to mean a double click, in milliseconds.
unsigned int doubleClickMs();

} // namespace os
} // namespace tmv
