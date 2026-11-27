#ifndef TLD_LOADER_H
#define TLD_LOADER_H

#include <windows.h>
#include <string>

// ---------------------------------------------------------------------------
// Runtime SA-MP version loader
//
// TEM_Project.asi is a thin dispatcher: it reads version.ini, resolves the
// requested SA-MP version to a core DLL, and loads that DLL. Each core is built
// against a fixed SAMP-API namespace (0.3.7-R1 / 0.3.7-R3-1 / 0.3.7-R5-1 /
// 0.3.DL-1), because SAMP-API bakes per-version offsets in as compile-time
// constants and struct layouts differ between them.
//
// Switching versions therefore only needs a version.ini edit plus a game
// restart — no rebuild, no swapping files by hand.
// ---------------------------------------------------------------------------

namespace tld_loader {

// Canonical version identifiers accepted in version.ini.
struct VersionEntry {
    const char* id;         // as written in version.ini, e.g. "0.3.7-R1"
    const char* dll_name;   // core DLL for this version
};

// All supported versions.
const VersionEntry* GetVersionTable();
int GetVersionCount();

// Read version.ini next to the plugin (or in the plugin data dir).
// Returns the raw string, or empty when the file is missing/unreadable.
std::string ReadConfiguredVersion(const std::string& plugin_dir);

// Map a version.ini value to its core DLL name; nullptr when unknown.
const char* ResolveCoreDll(const std::string& version_id);

// Full path of the directory holding TEM_Project.asi (the game folder).
std::string GetPluginDirectory();

// Load and start the core matching version.ini.
// Returns true when a core was loaded and initialised.
bool LoadAndStartCore(HMODULE loader_module);

// Stop and unload the active core (called on DLL_PROCESS_DETACH).
void StopAndUnloadCore();

// Currently loaded core description, for logging/UI.
std::string GetActiveCoreDescription();

}  // namespace tld_loader

#endif  // TLD_LOADER_H
