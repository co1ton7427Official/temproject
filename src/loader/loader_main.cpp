// TEM_Project.asi — runtime version dispatcher.
//
// This translation unit is the ONLY source compiled into TEM_Project.asi. It reads
// version.ini, picks the core DLL built for that SA-MP version, and loads it.
// The cores (TEM_Project_core_<version>.dll) contain the actual plugin.
//
// Because SAMP-API encodes memory offsets as compile-time constants, a single
// binary cannot serve several SA-MP versions; splitting into per-version cores
// behind a stable loader is what makes version.ini switchable at runtime.

#include <windows.h>

#include "loader.h"

BOOL APIENTRY DllMain(HMODULE hModule, DWORD dwReason, LPVOID lpReserved) {
    switch (dwReason) {
        case DLL_PROCESS_ATTACH:
            DisableThreadLibraryCalls(hModule);
            tld_loader::LoadAndStartCore(hModule);
            break;

        case DLL_PROCESS_DETACH:
            tld_loader::StopAndUnloadCore();
            break;

        default:
            break;
    }
    return TRUE;
}
