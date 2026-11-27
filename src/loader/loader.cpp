#include "loader.h"

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <vector>

namespace tld_loader {

namespace {

// Supported versions and the core DLL built for each. Keep in sync with
// CMakeLists.txt (TLD_KNOWN_VERSIONS) and version.ini.
const VersionEntry kVersions[] = {
    {"0.3.7-R1", "TEM_Project_core_0.3.7-R1.dll"},
    {"0.3.DL-1", "TEM_Project_core_0.3.DL-1.dll"},
};

HMODULE g_core = nullptr;
std::string g_active_description;

// Exported by every core.
using CoreInitFn = void (*)();
using CoreShutdownFn = void (*)();

std::string Trim(const std::string& s) {
    const char* ws = " \t\r\n";
    const auto begin = s.find_first_not_of(ws);
    if (begin == std::string::npos)
        return std::string();
    const auto end = s.find_last_not_of(ws);
    return s.substr(begin, end - begin + 1);
}

// Write a line to the loader log next to the plugin. The core's own logger is
// not available yet when the version cannot be resolved.
void LogLine(const std::string& dir, const char* fmt, ...) {
    char buffer[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buffer, sizeof(buffer), fmt, ap);
    va_end(ap);

    std::string path = dir + "\\TEM_Project\\loader.log";
    CreateDirectoryA((dir + "\\TEM_Project").c_str(), nullptr);

    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "a") == 0 && f != nullptr) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        fprintf(f, "[%02d:%02d:%02d.%03d] %s\n", st.wHour, st.wMinute, st.wSecond,
                st.wMilliseconds, buffer);
        fclose(f);
    }
}

}  // namespace

const VersionEntry* GetVersionTable() { return kVersions; }

int GetVersionCount() { return static_cast<int>(sizeof(kVersions) / sizeof(kVersions[0])); }

std::string GetPluginDirectory() {
    // The loader sits in the game directory; resolve its own path rather than
    // relying on the process working directory.
    HMODULE self = nullptr;
    if (!GetModuleHandleExA(
            GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
            reinterpret_cast<LPCSTR>(&GetPluginDirectory), &self)) {
        char cwd[MAX_PATH]{};
        GetCurrentDirectoryA(MAX_PATH, cwd);
        return cwd;
    }

    char path[MAX_PATH]{};
    GetModuleFileNameA(self, path, MAX_PATH);

    std::string full(path);
    const auto slash = full.find_last_of("\\/");
    if (slash == std::string::npos)
        return std::string(".");
    return full.substr(0, slash);
}

std::string ReadConfiguredVersion(const std::string& plugin_dir) {
    // version.ini may live beside the asi or inside the TEM_Project data folder.
    const std::string candidates[] = {
        plugin_dir + "\\version.ini",
        plugin_dir + "\\TEM_Project\\version.ini",
    };

    for (const auto& path : candidates) {
        FILE* f = nullptr;
        if (fopen_s(&f, path.c_str(), "r") != 0 || f == nullptr)
            continue;

        char line[512];
        std::string value;
        while (fgets(line, sizeof(line), f) != nullptr) {
            std::string text = Trim(line);
            if (text.empty() || text[0] == ';' || text[0] == '#' || text[0] == '[')
                continue;

            const auto eq = text.find('=');
            if (eq == std::string::npos)
                continue;

            const std::string key = Trim(text.substr(0, eq));
            if (_stricmp(key.c_str(), "version") == 0) {
                value = Trim(text.substr(eq + 1));
                // Strip an inline comment.
                const auto comment = value.find_first_of(";#");
                if (comment != std::string::npos)
                    value = Trim(value.substr(0, comment));
                break;
            }
        }
        fclose(f);

        if (!value.empty())
            return value;
    }
    return std::string();
}

const char* ResolveCoreDll(const std::string& version_id) {
    for (const auto& entry : kVersions) {
        if (_stricmp(entry.id, version_id.c_str()) == 0)
            return entry.dll_name;
    }
    return nullptr;
}

bool LoadAndStartCore(HMODULE loader_module) {
    const std::string dir = GetPluginDirectory();
    std::string requested = ReadConfiguredVersion(dir);

    if (requested.empty()) {
        requested = "0.3.7-R1";
        LogLine(dir, "version.ini missing or has no 'version' key; defaulting to %s",
                requested.c_str());
    }

    const char* dll_name = ResolveCoreDll(requested);
    if (dll_name == nullptr) {
        std::string valid;
        for (int i = 0; i < GetVersionCount(); ++i) {
            if (i) valid += ", ";
            valid += kVersions[i].id;
        }
        LogLine(dir, "unsupported version '%s' in version.ini; valid values: %s",
                requested.c_str(), valid.c_str());
        MessageBoxA(nullptr,
                    ("TEM_Project: version.ini 里的 version 值无效：\n\n" + requested +
                     "\n\n可选值：\n" + valid).c_str(),
                    "TEM_Project", MB_ICONERROR | MB_OK);
        return false;
    }

    const std::string core_path = dir + "\\" + dll_name;

    // Load the core without resolving imports eagerly, so a mismatched core
    // still reports a clear message instead of failing silently.
    HMODULE core = LoadLibraryA(core_path.c_str());
    if (core == nullptr) {
        const DWORD err = GetLastError();
        LogLine(dir, "failed to load core '%s' (error %lu)", core_path.c_str(), err);
        MessageBoxA(nullptr,
                    ("TEM_Project: 无法加载核心模块：\n\n" + core_path +
                     "\n\n错误码：" + std::to_string(err) +
                     "\n\n请确认该 DLL 与 TEM_Project.asi 在同一目录。").c_str(),
                    "TEM_Project", MB_ICONERROR | MB_OK);
        return false;
    }

    auto init = reinterpret_cast<CoreInitFn>(GetProcAddress(core, "TLD_CoreInit"));
    if (init == nullptr) {
        LogLine(dir, "core '%s' does not export TLD_CoreInit", dll_name);
        FreeLibrary(core);
        MessageBoxA(nullptr,
                    ("TEM_Project: 核心模块缺少 TLD_CoreInit 导出：\n\n" + core_path).c_str(),
                    "TEM_Project", MB_ICONERROR | MB_OK);
        return false;
    }

    init();

    g_core = core;
    g_active_description = std::string(requested) + " (" + dll_name + ")";
    LogLine(dir, "core loaded: SA-MP %s -> %s", requested.c_str(), dll_name);
    return true;
}

void StopAndUnloadCore() {
    if (g_core == nullptr)
        return;

    auto shutdown = reinterpret_cast<CoreShutdownFn>(GetProcAddress(g_core, "TLD_CoreShutdown"));
    if (shutdown != nullptr)
        shutdown();

    FreeLibrary(g_core);
    g_core = nullptr;
    g_active_description.clear();
}

std::string GetActiveCoreDescription() { return g_active_description; }

}  // namespace tld_loader
