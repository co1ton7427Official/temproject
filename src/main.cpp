// Core entry points.
//
// A core DLL is loaded by TEM_Project.asi (the version dispatcher) instead of
// being injected directly. DllMain therefore must NOT initialise the plugin:
// the loader calls TLD_CoreInit() explicitly once the core is in memory, and
// TLD_CoreShutdown() before unloading.

#include <windows.h>

#include "Plugin.h"
#include "d3dhook.h"
#include "CLog.h"

extern "C" __declspec(dllexport) void TLD_CoreInit() {
    Plugin::getInstance().init();
}

extern "C" __declspec(dllexport) void TLD_CoreShutdown() {
    DestoryD3D9Hooks();
}

BOOL APIENTRY DllMain(HMODULE hModule, DWORD dwReason, LPVOID lpReserved) {
    switch (dwReason) {
        case DLL_PROCESS_ATTACH:
            // Only disable thread notifications here; real init happens in
            // TLD_CoreInit() so the loader controls ordering.
            DisableThreadLibraryCalls(hModule);
            break;

        case DLL_PROCESS_DETACH:
            break;

        default:
            break;
    }
    return TRUE;
}
