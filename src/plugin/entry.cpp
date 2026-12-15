// CLAP entry point + plug-in factory.
#include <atomic>
#include <cstring>
#include <string>

#include "port/port.h"
#include "port/os.h"

#include <clap/entry.h>
#include <clap/ext/audio-ports.h>
#include <clap/ext/gui.h>
#include <clap/ext/note-ports.h>
#include <clap/ext/params.h>
#include <clap/ext/state.h>
#include <clap/ext/timer-support.h>
#include <clap/factory/plugin-factory.h>
#include <clap/plugin-features.h>

#include "plugin/plugin.h"
#include "core/naming.h" // kVersionUtf8: the version the descriptor and the window share

namespace tmv {
namespace {

std::wstring g_plugin_dir;

std::wstring dirOf(const std::wstring &path) {
   const size_t sep = path.find_last_of(L"\\/");
   if (sep == std::wstring::npos)
      return std::wstring();
   return path.substr(0, sep);
}

void rememberPluginPath(const char *utf8_path) {
   if (utf8_path && *utf8_path) {
      // A Mac (and a host that spells its paths the POSIX way) hands `/` between the parts;
      // the program keeps `\`, so the folder is taken in its own spelling.
      g_plugin_dir = ezPathFromDesktop(dirOf(wideFromUtf8(utf8_path)));
      return;
   }
#if defined(_WIN32)
   wchar_t file[MAX_PATH * 8] = {0};
   HMODULE mod               = nullptr;
   if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                          reinterpret_cast<LPCWSTR>(&g_plugin_dir), &mod) &&
       GetModuleFileNameW(mod, file, MAX_PATH * 8) > 0)
      g_plugin_dir = dirOf(file);
#else
   // A shared object knows where it lives: the host that did not hand the path to init()
   // still gets the folder the .clap stands in.
   const std::wstring self = os::selfImagePath();
   if (!self.empty())
      g_plugin_dir = ezPathFromDesktop(dirOf(self));
#endif
}

const char *const kFeatures[] = {
   CLAP_PLUGIN_FEATURE_INSTRUMENT, // it renders the preview as an instrument
   CLAP_PLUGIN_FEATURE_DRUM,
   CLAP_PLUGIN_FEATURE_NOTE_EFFECT, // and generates notes towards the host
   "dora3dora:midi-viewer",
   "dora3dora:drum-library",
   nullptr,
};

const clap_plugin_descriptor_t kDescriptor = {
   CLAP_VERSION_INIT,
   // The name, the vendor and the id of the plug-in all come from core/naming.h, so the
   // descriptor, the window and the files it writes cannot drift apart. A DAW keeps the id
   // in its project to find the plug-in again.
   kPluginIdUtf8,
   kToolNameUtf8,
   kVendorUtf8,
   "https://github.com/dora3dora/EZ-MIDIViewer.git",
   nullptr,
   nullptr,
   kVersionUtf8,
   "Browse a Toontrack style MIDI drum library, preview it, arrange the clips, map the "
   "notes and hand the merged clips to the DAW by drag, clipboard or export. Plays "
   "along with the host transport.",
   kFeatures,
};

uint32_t CLAP_ABI factoryCount(const clap_plugin_factory_t *) { return 1; }

const clap_plugin_descriptor_t *CLAP_ABI factoryDescriptor(const clap_plugin_factory_t *, uint32_t index) {
   return index == 0 ? &kDescriptor : nullptr;
}

const clap_plugin_t *CLAP_ABI factoryCreate(const clap_plugin_factory_t *, const clap_host_t *host,
                                            const char *plugin_id) {
   if (!host || !plugin_id)
      return nullptr;
   if (std::strcmp(plugin_id, kDescriptor.id) != 0)
      return nullptr;

   Plugin *plugin = new (std::nothrow) Plugin(host);
   if (!plugin)
      return nullptr;
   return plugin->clap();
}

const clap_plugin_factory_t kFactory = {
   &factoryCount,
   &factoryDescriptor,
   &factoryCreate,
};

std::atomic<int> g_entry_calls{0};

bool CLAP_ABI entryInit(const char *plugin_path) {
   if (g_entry_calls.fetch_add(1) == 0)
      rememberPluginPath(plugin_path);
   return true;
}

void CLAP_ABI entryDeinit() {
   if (g_entry_calls.load() > 0)
      g_entry_calls.fetch_sub(1);
}

const void *CLAP_ABI entryGetFactory(const char *factory_id) {
   if (factory_id && std::strcmp(factory_id, CLAP_PLUGIN_FACTORY_ID) == 0)
      return &kFactory;
   return nullptr;
}

} // namespace

const std::wstring &pluginDirectory() { return g_plugin_dir; }
const clap_plugin_descriptor_t *pluginDescriptor() { return &kDescriptor; }

} // namespace tmv

// The entry symbol has to be defined at global scope: a namespace scope `const`
// object has internal linkage, and __declspec(dllexport) on such an object
// exports nothing at all (the host then finds no "clap_entry").
extern "C" {

CLAP_EXPORT const clap_plugin_entry_t clap_entry = {
   CLAP_VERSION_INIT,
   &tmv::entryInit,
   &tmv::entryDeinit,
   &tmv::entryGetFactory,
};

} // extern "C"

#if defined(_WIN32)
BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved) {
   (void)reserved;
   if (reason == DLL_PROCESS_ATTACH) {
      DisableThreadLibraryCalls(instance);
      tmv::rememberPluginPath(nullptr);
   }
   return TRUE;
}
#endif
