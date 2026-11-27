#include <Windows.h>
#include <d3d9.h>
#include <imgui_impl_dx9.h>
#include <imgui_impl_win32.h>

#include <kthook/kthook.hpp>

#include "CCheatManager.h"
#include "CConfig.h"
#include "CLog.h"
#include "CMenu.h"
#include "CRenderer.h"
#include "CTextureManager.h"
#include "HueCycler.h"
#include "Plugin.h"
#include "default_style.h"
#include "keyhook.h"

#include "d3dhook.h"

bool initStatus = false;

extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd,
                                                             UINT msg,
                                                             WPARAM wParam,
                                                             LPARAM lParam);

using PresentSignature = HRESULT(__stdcall*)(IDirect3DDevice9*, const RECT*,
                                             const RECT*, HWND, const RGNDATA*);
using ResetSignature = HRESULT(__stdcall*)(IDirect3DDevice9*,
                                           D3DPRESENT_PARAMETERS*);
using InitGameInstance = HWND(__cdecl*)(HINSTANCE);

std::uintptr_t find_device(std::uint32_t Len) {
    static std::uintptr_t base = [](std::size_t Len) {
        std::string path_to(MAX_PATH, '\0');
        if (auto size = GetSystemDirectoryA(path_to.data(), MAX_PATH)) {
            path_to.resize(size);
            path_to += "\\d3d9.dll";
            std::uintptr_t dwObjBase =
                reinterpret_cast<std::uintptr_t>(LoadLibraryA(path_to.c_str()));
            while (dwObjBase++ < dwObjBase + Len) {
                if (*reinterpret_cast<std::uint16_t*>(dwObjBase + 0x00) ==
                        0x06C7 &&
                    *reinterpret_cast<std::uint16_t*>(dwObjBase + 0x06) ==
                        0x8689 &&
                    *reinterpret_cast<std::uint16_t*>(dwObjBase + 0x0C) ==
                        0x8689) {
                    dwObjBase += 2;
                    break;
                }
            }
            return dwObjBase;
        }
        return std::uintptr_t(0);
    }(Len);
    return base;
}

void* get_function_address(int VTableIndex) {
    return (*reinterpret_cast<void***>(find_device(0x128000)))[VTableIndex];
}

kthook::kthook_signal<InitGameInstance> game_instance_init_hook{0x745560};

HWND game_hwnd = []() {
    HWND* hwnd_ptr = *reinterpret_cast<HWND**>(0xC17054);
    if (hwnd_ptr != nullptr && IsWindow(*hwnd_ptr)) {
        return *hwnd_ptr;
    }
    game_instance_init_hook.after +=
        [](const auto& hook, HWND& return_value, HINSTANCE inst) {
            if (IsWindow(return_value))
                game_hwnd = return_value;
        };
    return HWND(0);
}();

kthook::kthook_signal<PresentSignature> present_hook{get_function_address(17)};
kthook::kthook_signal<ResetSignature> reset_hook{get_function_address(16)};
kthook::kthook_simple<WNDPROC> wndproc_hook{};

// Toggle state, shared by the message path and the per-frame poll.
//
// Once SA-MP takes over keyboard input (which it does as soon as the menu opens
// and the cursor mode changes), our window stops receiving WM_KEYDOWN entirely —
// visible in latest.log as dozens of checkbox clicks followed by zero "toggle key
// msg" lines. Relying on window messages alone therefore made the menu
// impossible to close.
//
// on_present() polls GetAsyncKeyState() every frame as a fallback, so the toggle
// works regardless of whether the message arrives. Both paths share this latch so
// one physical press can never toggle twice.
static bool g_toggle_latch = false;
static bool g_escape_latch = false;

// Returns true when this call represents a fresh press that should toggle.
static bool poll_toggle_key(int vk, bool& latch) {
    const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    if (!down) {
        latch = false;
        return false;
    }
    if (latch)
        return false;
    latch = true;
    return true;
}

// Applies a menu open/close transition.
static void apply_menu_toggle(CMenu* menu, const char* reason) {
    const bool open = !menu->isEnabled();
    menu->enableCursor(open);
    menu->setEnable(open);
    Plugin::getInstance().getLog()->log("ImGui menu toggled: %s (%s)",
                                        open ? "open" : "closed", reason);
}

HRESULT __stdcall on_wndproc(const decltype(wndproc_hook)& hook, HWND hwnd,
                             UINT uMsg, WPARAM wParam, LPARAM lParam) {

    CMenu* m = Plugin::getInstance().getMenu();

    // The toggle key is read from config (interface.menu_key, default "Delete")
    // instead of being hardcoded, so it can be changed without a rebuild.
    int toggle_vk = VK_DELETE;
    if (auto* cfg = Plugin::getInstance().getConfig()) {
        if (cfg->menu_key != 0)
            toggle_vk = cfg->menu_key;
    }

    // Toggle-key latch bookkeeping must run in BOTH menu states.
    //
    // Previously the KEYUP reset only lived in the closed-menu branch, so once the
    // menu opened the latch stayed stuck at true. The per-frame poll then cleared
    // it on release and re-fired on the next press — one physical tap produced
    // close-then-immediately-reopen. Reset it unconditionally here.
    if (uMsg == WM_KEYUP && static_cast<int>(wParam) == toggle_vk)
        g_toggle_latch = false;
    if (uMsg == WM_KILLFOCUS) {
        g_toggle_latch = false;
        g_escape_latch = false;
    }

    // Keep the toggle key usable even while another GTA menu is active.
    //
    // While OUR menu is closed, hand the message straight to the game and touch
    // nothing else: running keyhook_process() and ImGui_ImplWin32_WndProcHandler()
    // on every message mutates shared input state the game also reads.
    if (!m->isEnabled()) {
        if (uMsg == WM_KEYDOWN && static_cast<int>(wParam) == toggle_vk &&
            !g_toggle_latch) {
            g_toggle_latch = true;
            apply_menu_toggle(m, "key msg");
        }
        return hook.get_trampoline()(hwnd, uMsg, wParam, lParam);
    }

    keyhook_process(hwnd, uMsg, wParam, lParam);

    // Escape closes the menu while it is open.
    const bool escape_msg = uMsg == WM_KEYDOWN && wParam == VK_ESCAPE;
    if (escape_msg && !g_escape_latch) {
        g_escape_latch = true;
        m->setEnable(false);
        m->enableCursor(false);
        Plugin::getInstance().getLog()->log("ImGui menu closed by Escape");
    }
    if (uMsg == WM_KEYUP && wParam == VK_ESCAPE)
        g_escape_latch = false;
    if (uMsg == WM_KILLFOCUS)
        g_escape_latch = false;

    // Let ImGui see every message first.
    const bool imgui_handled =
        ImGui_ImplWin32_WndProcHandler(hwnd, uMsg, wParam, lParam);

    if (m->isEnabled()) {
        ImGuiIO& io = ImGui::GetIO();

        // Keyboard messages that ImGui is actually using (text fields) stay away
        // from the game. Mouse messages are NOT swallowed: the game must keep
        // seeing the full down/up pair, otherwise its input state machine latches
        // a held button and the camera stops responding after the menu closes.
        if (io.WantTextInput || imgui_handled)
            return false;
    }

    return hook.get_trampoline()(hwnd, uMsg, wParam, lParam);
}

std::optional<HRESULT> on_present(const decltype(present_hook)& hook,
                                  IDirect3DDevice9* device_ptr, const RECT*,
                                  const RECT*, HWND, const RGNDATA*) {

    // Lazily create the device resources on the first Present.
    //
    // They used to be created only from the Reset hook (on_reset). With SAMP
    // Addon (SAMP.asi / SAMPFix) installed, D3D9 Reset is hooked by that plugin
    // too and our after-callback never runs — latest.log contained no Reset line
    // at all. The textures were therefore never loaded: the sidebar icons fell
    // back to blank buttons (the teal squares) and CBackground::draw() returned
    // early, which is why the menu showed no background.
    //
    // Doing it here is safe: Present runs on the render thread with a live
    // device, initStatus guarantees it happens once, and on_lost still clears it
    // so a real Reset re-creates everything.
    if (!initStatus) {
        auto* lazy_renderer = Plugin::getInstance().getRenderer();
        auto* lazy_textures = Plugin::getInstance().getTexs();
        if (lazy_renderer != nullptr && lazy_textures != nullptr) {
            const std::string dir = Plugin::getInstance().getDirectory();
            lazy_renderer->init(device_ptr);
            CTexture::setDevice(device_ptr);
            lazy_textures->loadFromBin(dir + "/data.bin");
            lazy_textures->loadFromFile("background", dir + "/bg.png");
            // Header logo artwork: IMG subfolder first, then the old flat location.
            lazy_textures->loadFromFile("logo", dir + "/IMG/temproject.png");
            if (auto* logoTex = lazy_textures->getTexture("logo");
                logoTex == nullptr || logoTex->getTexture() == nullptr)
                lazy_textures->loadFromFile("logo", dir + "/logo.png");
            initStatus = true;
            Plugin::getInstance().getLog()->log(
                "device resources loaded from Present (Reset hook did not fire)");
        }
    }

    // Run one module's visual callback, containing any fault it raises.
    // Declared as a plain function (no C++ objects with destructors in scope) so
    // MSVC allows __try here: an unhandled access violation in a module used to
    // kill the render thread and freeze the game with no way to close the menu.
    static auto run_module_visual = [](CCheatModule* module) -> bool {
        __try {
            module->onProcessVisual();
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    };

    static auto run_menu_render = [](CMenu* menu) -> bool {
        __try {
            menu->render();
            return true;
        } __except (EXCEPTION_EXECUTE_HANDLER) {
            return false;
        }
    };

    static bool ImGui_inited = false;
    if (!ImGui_inited) {
        if (!IsWindow(game_hwnd))
            return std::nullopt;

        const auto latest_wndproc_ptr = GetWindowLongPtrA(game_hwnd, GWLP_WNDPROC);
        if (latest_wndproc_ptr == 0) {
            Plugin::getInstance().getLog()->log(
                "ImGui initialization deferred: game WndProc is unavailable (error %lu)",
                GetLastError());
            return std::nullopt;
        }

        ImGui::CreateContext();
        if (!ImGui_ImplWin32_Init(game_hwnd)) {
            Plugin::getInstance().getLog()->log(
                "ImGui initialization failed: Win32 backend rejected game HWND");
            ImGui::DestroyContext();
            return std::nullopt;
        }
        if (!ImGui_ImplDX9_Init(device_ptr)) {
            Plugin::getInstance().getLog()->log(
                "ImGui initialization failed: Direct3D9 backend initialization failed");
            ImGui_ImplWin32_Shutdown();
            ImGui::DestroyContext();
            return std::nullopt;
        }

        auto setting = Plugin::getInstance().getConfig();
        SetupImGuiStyle(setting->color_theme);
        ImGuiIO& io = ImGui::GetIO();
        static std::string imgui_ini_path;
        imgui_ini_path = Plugin::getInstance().getDirectory() + "/imgui.ini";
        io.IniFilename = imgui_ini_path.c_str();

        const auto font_path =
            Plugin::getInstance().getDirectory() + '/' + setting->font_str;
        if (!io.Fonts->AddFontFromFileTTF(font_path.c_str(), setting->font_size,
                                           nullptr,
                                           io.Fonts->GetGlyphRangesChineseFull())) {
            Plugin::getInstance().getLog()->log(
                "Font %s not found; using ImGui's built-in font", font_path.c_str());
            io.Fonts->AddFontDefault();
        }
        io.Fonts->Build();

        // Trickling splits multiple queued input events across frames. With the
        // game feeding us a fresh cursor position every frame, that makes the
        // reported delta lag behind the real pointer and drag feel sluggish.
        // Process all queued events in the frame they arrive instead.
        io.ConfigInputTrickleEventQueue = false;

        wndproc_hook.set_dest(latest_wndproc_ptr);
        wndproc_hook.set_cb(&on_wndproc);
        wndproc_hook.install();
        ImGui_inited = true;

        Plugin::getInstance().getLog()->log("ImGui_inited finished");
    }

    auto r = Plugin::getInstance().getCheat()->getAll();
    for (auto& it : r) {
        if (it == nullptr || !it->isEnabled())
            continue;
        if (!run_module_visual(it)) {
            it->setEnabled(false);
            Plugin::getInstance().getLog()->log(
                "onProcessVisual crashed in module '%s'; disabled it",
                it->getNameEn().c_str());
        }
    }
    // Hotkey polling.
    //
    // This is the primary path, not a fallback: once SA-MP owns keyboard input it
    // stops routing WM_KEYDOWN to our window (latest.log showed dozens of clicks
    // and then zero toggle-key messages), so a message-only hotkey could open the
    // menu but never close it. Polling the physical key state each frame is
    // immune to that. The shared latch keeps it in sync with the message path.
    {
        CMenu* menu = Plugin::getInstance().getMenu();
        int poll_vk = VK_DELETE;
        if (auto* cfg = Plugin::getInstance().getConfig()) {
            if (cfg->menu_key != 0)
                poll_vk = cfg->menu_key;
        }

        if (poll_toggle_key(poll_vk, g_toggle_latch))
            apply_menu_toggle(menu, "poll");

        if (menu->isEnabled() && poll_toggle_key(VK_ESCAPE, g_escape_latch)) {
            menu->setEnable(false);
            menu->enableCursor(false);
            Plugin::getInstance().getLog()->log("ImGui menu closed by Escape");
        }

        // Hand input back to the game over the next few frames after closing.
        menu->tickInputRestore();
    }

    ImGui_ImplDX9_NewFrame();
    ImGui_ImplWin32_NewFrame();

    // Mouse position and button state.
    //
    // The Win32 backend only updates MousePos from WM_MOUSEMOVE, and only updates
    // the button state from WM_LBUTTONDOWN/UP. Inside the game SA-MP competes for
    // the mouse: it calls SetCapture() itself, so after a few clicks our window
    // stops receiving WM_LBUTTONUP while still receiving the downs. ImGui then
    // believes the button is permanently held — ActiveId stays latched to the
    // checkbox, further clicks are ignored, and the menu can no longer be closed.
    // That matches the recording exactly: three toggles, then nothing.
    //
    // So the button state is now mirrored from GetAsyncKeyState() every frame.
    // AddMouseButtonEvent de-duplicates, so this only emits a real transition and
    // cannot flood the queue; it guarantees ImGui always sees the true up/down
    // state even when the up-message is lost.
    if (Plugin::getInstance().getMenu()->isEnabled()) {
        static POINT last_cursor{-1, -1};
        if (HWND hwnd = game_hwnd; IsWindow(hwnd) && GetForegroundWindow() == hwnd) {
            ImGuiIO& io = ImGui::GetIO();

            POINT cursor{};
            if (GetCursorPos(&cursor) && ScreenToClient(hwnd, &cursor)) {
                if (cursor.x != last_cursor.x || cursor.y != last_cursor.y) {
                    last_cursor = cursor;
                    io.AddMousePosEvent(static_cast<float>(cursor.x),
                                        static_cast<float>(cursor.y));
                }
            }

            // Mirror the real button state every frame. AddMouseButtonEvent
            // de-duplicates, so this only emits genuine transitions and cannot
            // flood the queue; it guarantees ImGui sees the true up/down state
            // even when a WM_LBUTTONUP is lost to the game.
            //
            // Deliberately NOT calling SetCapture() here: holding capture for the
            // whole session stole keyboard focus routing from the game window, so
            // after opening the menu the toggle key stopped reaching our WndProc
            // and the menu could never be closed again.
            const bool left_down = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
            io.AddMouseButtonEvent(0, left_down);
        } else {
            last_cursor = POINT{-1, -1};
        }
    }

    // Draw the pointer ourselves while the menu is open.
    //
    // SA-MP's SetCursorMode(3) enables mouse input but does not guarantee a
    // visible system cursor, and SAMP Addon can hide it outright — after the
    // Addon was installed the menu had no pointer at all, so nothing could be
    // clicked. ImGui's software cursor lives in the draw data, so it works
    // regardless of ShowCursor() state or what SA-MP does with the real one.
    ImGui::GetIO().MouseDrawCursor =
        Plugin::getInstance().getMenu()->isEnabled();

    ImGui::NewFrame();
    if (Plugin::getInstance().getMenu()->isEnabled()) {
        // A crash while building the menu would leave ImGui's frame half
        // submitted (no matching EndFrame), corrupting its state and hanging the
        // next frame. Recover by closing the menu instead of freezing the game.
        if (!run_menu_render(Plugin::getInstance().getMenu())) {
            Plugin::getInstance().getLog()->log(
                "menu render crashed; closing the menu to recover");
            Plugin::getInstance().getMenu()->setEnable(false);
            Plugin::getInstance().getMenu()->enableCursor(false);
        }
    }
    Plugin::getInstance().getCheat()->console.draw();

    ImGui::EndFrame();
    ImGui::Render();

    // Diagnostic for "menu opens but nothing is drawn" (reported after SAMP
    // Addon / SAMP.asi was installed). Splits the failure in two: empty draw data
    // means the UI was never built, non-empty data means the submit or the device
    // state is being lost — SAMP Addon hooks EndScene/Present as well.
    {
        static DWORD last_draw_log = 0;
        const DWORD now = GetTickCount();
        if (now - last_draw_log > 2000) {
            last_draw_log = now;
            ImDrawData* dd = ImGui::GetDrawData();
            ImGuiIO& dio = ImGui::GetIO();
            D3DVIEWPORT9 vp{};
            const HRESULT vp_hr = device_ptr->GetViewport(&vp);
            Plugin::getInstance().getLog()->log(
                "draw diag: menu=%d cmd=%d vtx=%d vp=%ux%u(hr=0x%08lX) disp=%.0fx%.0f",
                Plugin::getInstance().getMenu()->isEnabled() ? 1 : 0,
                dd != nullptr ? dd->CmdListsCount : -1,
                dd != nullptr ? dd->TotalVtxCount : -1,
                vp.Width, vp.Height, static_cast<unsigned long>(vp_hr),
                dio.DisplaySize.x, dio.DisplaySize.y);
        }
    }

    ImGui_ImplDX9_RenderDrawData(ImGui::GetDrawData());

    *Plugin::getInstance().getHueCycler() += 1;

    return std::nullopt;
}

std::optional<HRESULT> on_lost(const decltype(reset_hook)& hook,
                               IDirect3DDevice9* device_ptr,
                               D3DPRESENT_PARAMETERS* parameters) {
    ImGui_ImplDX9_InvalidateDeviceObjects();
    auto r = Plugin::getInstance().getRenderer();
    auto t = Plugin::getInstance().getTexs();
    if (initStatus) {
        r->uninit();
        t->clear();
        initStatus = false;
    }

    return std::nullopt;
}
bool isBadPtr_handlerAny(void* pointer, ULONG size, DWORD dwFlags) {
    DWORD dwSize;
    MEMORY_BASIC_INFORMATION meminfo;

    if (NULL == pointer) return true;

    memset(&meminfo, 0x00, sizeof(meminfo));
    dwSize = VirtualQuery(pointer, &meminfo, sizeof(meminfo));

    if (0 == dwSize) return true;

    if (MEM_COMMIT != meminfo.State) return true;

    if (0 == (meminfo.Protect & dwFlags)) return true;

    if (size > meminfo.RegionSize) return true;

    if ((unsigned)((char*)pointer - (char*)meminfo.BaseAddress) >
        (unsigned)(meminfo.RegionSize - size))
        return true;

    return false;
}

bool isBadPtr_readAny(void* pointer, ULONG size) {
    return isBadPtr_handlerAny(pointer, size,
                               PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY |
                                   PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE |
                                   PAGE_EXECUTE_WRITECOPY);
}

bool isBadPtr_writeAny(void* pointer, ULONG size) {
    return isBadPtr_handlerAny(pointer, size,
                               PAGE_READWRITE | PAGE_WRITECOPY |
                                   PAGE_EXECUTE_READWRITE |
                                   PAGE_EXECUTE_WRITECOPY);
}

// Reload device resources after a Reset.
//
// No __try here: the texture manager takes std::string parameters, and MSVC
// rejects SEH in a function that needs object unwinding (C2712). The important
// fix is that this is called ONCE per Reset instead of from an unbounded loop,
// so a failure can no longer spin the game thread forever.
static bool reload_device_resources(IDirect3DDevice9* device_ptr,
                                    CRenderer* renderer,
                                    CTextureManager* textures,
                                    const std::string& dir) {
    if (renderer == nullptr || textures == nullptr)
        return false;

    renderer->init(device_ptr);
    CTexture::setDevice(device_ptr);
    textures->loadFromBin(dir + "/data.bin");
    textures->loadFromFile("background", dir + "/bg.png");
    // Header logo artwork: IMG subfolder first, then the old flat location.
    textures->loadFromFile("logo", dir + "/IMG/temproject.png");
    if (auto* logoTex = textures->getTexture("logo");
        logoTex == nullptr || logoTex->getTexture() == nullptr)
        textures->loadFromFile("logo", dir + "/logo.png");
    return true;
}

void on_reset(const decltype(reset_hook)& hook, HRESULT& return_value,
              IDirect3DDevice9* device_ptr, D3DPRESENT_PARAMETERS* parameters) {

    if (return_value == D3D_OK) {
        // variable for checking the pointers
        short badPointerCount_g_pGTAPresent = 0;
        bool badPointerBreak_g_pGTAPresent = false;
        short badPointerCount_pPresentationParameters = 0;
        bool badPointerBreak_pPresentationParameters = false;
        D3DPRESENT_PARAMETERS	*g_pGTAPresent = (D3DPRESENT_PARAMETERS *)0xC9C040;
        

        // Wait for the presentation parameters to become writable, but only
        // briefly. The original waited up to 50 x 100 ms = 5 seconds inside the
        // Reset hook, which blocks the game thread outright — indistinguishable
        // from a freeze. Three short retries are enough in practice; past that
        // we proceed rather than stall the frame.
        while (isBadPtr_writeAny(parameters, sizeof(D3DPRESENT_PARAMETERS)) &&
               badPointerCount_pPresentationParameters < 3) {
            ++badPointerCount_pPresentationParameters;
            Sleep(10);
        }
        if (isBadPtr_writeAny(parameters, sizeof(D3DPRESENT_PARAMETERS))) {
            Plugin::getInstance().getLog()->log(
                "D3D9 Reset: pPresentationParameters still invalid; skipping");
            return;
        }
        // Reload device resources after a Reset.
        //
        // This used to be `while (!initStatus) { ... initStatus = true; }`, an
        // unbounded loop that only ever ran once. If anything inside it threw,
        // initStatus stayed false and the next Reset re-entered forever — the
        // game thread spun here with no rendering, which is exactly the "menu
        // frozen, cannot close, icons gone" state seen in the recording.
        // A single guarded attempt is enough: on failure we leave initStatus
        // false so the next Reset retries, but never block this one.
        if (!initStatus) {
            const std::string dir = Plugin::getInstance().getDirectory();
            if (reload_device_resources(device_ptr,
                                        Plugin::getInstance().getRenderer(),
                                        Plugin::getInstance().getTexs(), dir)) {
                initStatus = true;
            } else {
                Plugin::getInstance().getLog()->log(
                    "D3D9 Reset: resource reload skipped (missing objects)");
            }
        }
        Plugin::getInstance().getMenu()->pPresentParam = *parameters;
    }
}

void SetD3D9Hooks() {
    present_hook.before += on_present;
    reset_hook.before += on_lost;
    reset_hook.after += on_reset;

    Plugin::getInstance().getLog()->log("D3D9 hook setup finished");
}

void DestoryD3D9Hooks() {}
