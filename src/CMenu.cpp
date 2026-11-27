#include "CMenu.h"

#include <common.h>
#include <CPad.h>

#include <D3dx9tex.h>
#include <d3d9.h>
#include <d3dx9.h>
#include <imgui.h>
#include <imgui_internal.h>
#include <imgui_impl_dx9.h>
#include <imgui_impl_win32.h>
#include <imgui_stdlib.h>

#include <sampapi/CGame.h>
#include <sampapi/CNetGame.h>
#include <sampapi/CVehiclePool.h>

#include <initializer_list>
#include <string>
#include <algorithm>
#include <cctype>
#include <cfloat>
#include <vector>

#include "Plugin.h"
#include "CCheatManager.h"
#include "CConfig.h"
#include "CLog.h"
#include "colors.h"
#include "CTexture.h"
#include "CTextureManager.h"
#include "HueCycler.h"
#include "default_style.h"
#include "encoding.h"
#include "samp.h"
#include "samp_compat.h"
#include "TargetSelector.h"
#include "Utils.h"
#include "imTypes.h"
#include "LicenseStuff.h"

#include "Cheats/Bot/CBotManager.h"
#include "Cheats/Vehicle/CarRespawner.h"



CMenu::CMenu(/* args */) {
    currentCategory = Category_Player;
    enabled = false;
}

CMenu::~CMenu() {
}

void CMenu::setEnable(bool enable) {
    if (enabled == enable)
        return;
    enabled = enable;

    // Reset transient ImGui interaction state on every transition. If the menu is
    // closed while a widget is mid-interaction (a checkbox held down, a popup
    // open, a drag in progress), that state survives into the next open and the
    // widget can appear stuck — clicks do nothing and the window will not close.
    // Clearing it makes each open start from a clean slate.
    if (ImGui::GetCurrentContext() != nullptr) {
        ImGuiIO& io = ImGui::GetIO();
        io.ClearInputKeys();
        io.ClearInputMouse();

        // Dropping keyboard focus matters most: while an InputScalar/InputFloat is
        // active ImGui keeps reporting WantTextInput, and the WndProc withheld key
        // messages in that state — which included the toggle key, so the menu
        // could not be closed at all. Releasing the active item guarantees
        // WantTextInput goes false once the menu is closed.
        if (!enable) {
            ImGuiContext& g = *GImGui;
            g.ActiveId = 0;
            g.ActiveIdPreviousFrame = 0;
            g.WantTextInputNextFrame = 0;

            // Also drop any latched mouse state. While the menu was open we mirror
            // the physical button into ImGui every frame; if the last mirrored
            // value was "down", ImGui keeps it after the menu closes and the game
            // sees a permanently held button — camera and movement stop.
            io.MouseDown[0] = false;
            io.MouseDown[1] = false;
            io.MouseDown[2] = false;
            g.IO.MouseClicked[0] = false;
            g.IO.MouseClicked[1] = false;
            g.IO.MouseClicked[2] = false;
            g.IO.MouseReleased[0] = false;
            g.IO.MouseReleased[1] = false;
            g.IO.MouseReleased[2] = false;
            g.IO.MouseDownDuration[0] = -1.0f;
            g.IO.MouseDownDuration[1] = -1.0f;
            g.IO.MouseDownDuration[2] = -1.0f;
        }
    }
}

void CMenu::tickInputRestore() {
    if (inputRestoreFrames <= 0)
        return;

    --inputRestoreFrames;

    // Observation only. The diagnostic proved the engine gates are already open
    // (cursorMode=0, wait=0, menuActive=0, DisablePlayerControls=0x0000) after
    // closing the menu, so forcibly rewriting those fields every frame only
    // fought the game's own logic without fixing anything.
    if (inputRestoreFrames == 55 && samp::RefGame() != nullptr) {
        CPad* pad = CPad::GetPad(0);
        HWND game = GetActiveWindow();
        Plugin::getInstance().getLog()->log(
            "input diag: cursorMode=%d wait=%u menuActive=%d disControls=0x%04X "
            "focus=%d fgIsGame=%d capture=%d clipCursor=%d",
            samp::RefGame()->m_nCursorMode,
            samp::RefGame()->m_nInputEnableWaitFrames,
            *reinterpret_cast<uint8_t*>(0x00BA67A4),
            pad != nullptr ? pad->DisablePlayerControls : 0,
            GetFocus() != nullptr ? 1 : 0,
            GetForegroundWindow() == game ? 1 : 0,
            GetCapture() != nullptr ? 1 : 0,
            [&] {
                RECT r{};
                return GetClipCursor(&r) ? 1 : 0;
            }());
    }
}
bool CMenu::isEnabled() { return enabled; }

void CMenu::enableCursor(bool enable) {
    // Release any mouse capture held from menu interaction. While the menu is open
    // SA-MP and ImGui both call SetCapture(); if it is still held after closing,
    // the game never receives the mouse-move messages that drive the camera.
    if (!enable) {
        if (GetCapture() != nullptr)
            ReleaseCapture();
    }

    // RefGame() is null before SA-MP finishes initialising (and briefly during
    // level changes). Calling through it would crash the game thread, which
    // looks exactly like a hard freeze with no way to close the menu.
    if (samp::RefGame() == nullptr) {
        enabled = enable;
        return;
    }

    // Second argument is "hide cursor immediately" — it matches the cursor state
    // we are switching to, exactly as the original implementation did.
    const int before = samp::RefGame()->m_nCursorMode;
    const unsigned before_wait = samp::RefGame()->m_nInputEnableWaitFrames;
    samp::RefGame()->SetCursorMode(enable ? 3 : 0, !enable);
    const int after = samp::RefGame()->m_nCursorMode;

    Plugin::getInstance().getLog()->log(
        "enableCursor(%d): game=%p cursorMode %d -> %d, wait %u -> %u",
        enable ? 1 : 0, static_cast<void*>(samp::RefGame()), before, after,
        before_wait, samp::RefGame()->m_nInputEnableWaitFrames);

    if (!enable) {
        inputRestoreFrames = 60;
    }
}

// Runs a module's enable/disable transition with faults contained.
// Kept free of objects that need unwinding so MSVC permits __try here.
static bool safe_set_enabled(CCheatModule* module, bool value) {
    __try {
        module->setEnabled(value);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void CMenu::renderModuleCheckbox(CCheatModule *module) {
    if (module == nullptr)
        return;

    bool tmp = module->isEnabled();

    // Scope every module widget by its object pointer. ImGui derives item IDs
    // from labels, so a module named "显示玩家ID" collided with a
    // CollapsingHeader("显示玩家ID") in the same window ("2 visible items with
    // conflicting ID"). PushID(pointer) makes each module's ID unique regardless
    // of its display name, and also prevents duplicate module names from ever
    // clashing.
    ImGui::PushID(module);

    // getName() returns std::string by value; keep it alive for the call so the
    // label pointer stays valid while ImGui hashes it into an item ID.
    const std::string label = module->getName();
    if (ImGui::Checkbox(label.c_str(), &tmp)) {
        Plugin::getInstance().getLog()->log(
            "checkbox clicked: '%s' -> %s", module->getNameEn().c_str(),
            tmp ? "on" : "off");
        // Enabling a module runs its onEnable(), which touches game memory.
        // A fault there (null ped, unavailable pool, bad patch target) would
        // take down the game thread mid-frame — the menu then freezes with
        // Escape dead. Contain it and report which module misbehaved.
        if (!safe_set_enabled(module, tmp)) {
            Plugin::getInstance().getLog()->log(
                "setEnabled crashed in module '%s'; toggle reverted",
                module->getNameEn().c_str());
        }
    }

    ImGui::PopID();
}

void CMenu::renderGoc() {
    auto config = Plugin::getInstance().getConfig();
    static const char *items[] = {"车内", "车内 & 步行", "空车", "拖车 (适合远距离射车)", "自己车内 (慎用!)", "仅本地"};
    ImGui::Combo("同步模式", &config->gocMode, items, IM_ARRAYSIZE(items));
    if (ImGui::InputScalar("延迟 (全局)", ImGuiDataType_U32, &config->gocDelay, &u32_one, &u32_fifty, "%u")) {
        auto r = CCheatManager::getAll();
        for (auto &it: r) {
            if (auto goc = dynamic_cast<CheatModule::Vehicle::GocModule *>(it)) {
                goc->delay = config->gocDelay;
            }
        }
    }
    if (ImGui::InputFloat("速度 (全局)", &config->gocSpeed)) {
        auto r = CCheatManager::getAll();
        for (auto &it: r) {
            if (auto goc = dynamic_cast<CheatModule::Vehicle::GocModule *>(it)) {
                goc->speed = config->gocSpeed;
            }
        }
    }
    if (ImGui::InputFloat("范围 (全局)", &config->gocRange)) {
    }

    ImGui::InputInt("特定载具", &config->gocVehicle);
    if (ImGui::Button("设置为附近最近的载具")) {
        config->gocVehicle = samp::RefNetGame()->GetVehiclePool()->GetNearest();
    }
    ImGui::SameLine();
    if (ImGui::Button("清除")) {
        config->gocVehicle = -1;
    }

    ImGui::Checkbox("同步的时候修复载具", &config->gocFix);
    if (config->gocSpeed < 0.f) config->gocSpeed = 0.f;
}

void CMenu::RenderSidebarButtons(std::initializer_list<std::string> v) {
    ImGuiStyle *style = &ImGui::GetStyle();

    float length = ImGui::GetWindowSize().x - (style->WindowPadding.x * 2) - (style->FramePadding.x * 2);
    ImVec2 sz(length, length);

    // GTA:SA style rail: flat blocks, gold outline, a gold bar marking the active
    // tab, and a warm tint on the artwork so the old cyan icons sit in the gold
    // palette instead of fighting it.
    const ImVec4 k_gold_accent(240 / 255.0f, 192 / 255.0f, 64 / 255.0f, 1.00f);
    const ImVec4 k_bg_idle(24 / 255.0f, 19 / 255.0f, 14 / 255.0f, 0.85f);
    const ImVec4 k_bg_active(92 / 255.0f, 71 / 255.0f, 26 / 255.0f, 0.95f);
    const ImVec4 k_bg_hover(58 / 255.0f, 46 / 255.0f, 20 / 255.0f, 0.95f);

    int i = 0;
    for (auto &it: v) {
        const bool selected = (currentCategory == i);

        ImGui::PushID(i);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 5.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 1.0f);
        ImGui::PushStyleColor(ImGuiCol_Border,
                              selected ? k_gold_accent : ImVec4(0.55f, 0.43f, 0.20f, 0.55f));
        ImGui::PushStyleColor(ImGuiCol_Button, selected ? k_bg_active : k_bg_idle);
        ImGui::PushStyleColor(ImGuiCol_ButtonHovered, k_bg_hover);
        ImGui::PushStyleColor(ImGuiCol_ButtonActive, k_bg_active);

        auto tex = Plugin::getInstance().getTexs()->getTexture(it);
        bool clicked = false;

        // A texture may be missing when data.bin failed to load or the device was
        // reset. Passing a null texture into ImageButton() makes ImGui compute
        // with an invalid handle, so fall back to a plain button of the same size.
        if (tex == nullptr || tex->getTexture() == nullptr) {
            clicked = ImGui::Button("##side", sz);
        } else {
            // Warm tint pushes the cyan artwork towards the gold palette.
            const ImVec4 tint = selected ? ImVec4(1.00f, 0.93f, 0.74f, 1.00f)
                                         : ImVec4(0.82f, 0.74f, 0.58f, 1.00f);
            clicked = ImGui::ImageButton(it.c_str(),
                                         reinterpret_cast<ImTextureID>(tex->getTexture()),
                                         sz, ImVec2(0, 0), ImVec2(1, 1),
                                         ImVec4(0, 0, 0, 0), tint);
        }

        if (clicked)
            currentCategory = i;

        // Gold marker on the active entry.
        if (selected) {
            const ImVec2 mn = ImGui::GetItemRectMin();
            const ImVec2 mx = ImGui::GetItemRectMax();
            ImGui::GetWindowDrawList()->AddRectFilled(
                ImVec2(mn.x + 2.0f, mn.y + 8.0f),
                ImVec2(mn.x + 5.0f, mx.y - 8.0f),
                ImGui::ColorConvertFloat4ToU32(k_gold_accent), 1.5f);
        }

        ImGui::PopStyleColor(4);
        ImGui::PopStyleVar(2);
        ImGui::PopID();
        i++;
    }
}

void DrawRainbowBar(float height) {
    auto cycler = Plugin::getInstance().getHueCycler();
    ImDrawList *drawList = ImGui::GetWindowDrawList();
    ImGuiStyle *style = &ImGui::GetStyle();

    auto sz = ImGui::GetWindowSize();
    auto pos = ImGui::GetCursorScreenPos();
    auto c = cycler->currentRgb();
    // Draw each band
    drawList->AddRectFilled(
        ImVec2(pos.x - style->WindowPadding.x, pos.y - style->WindowPadding.x),
        ImVec2(pos.x + sz.x, pos.y + height),
        ImColor(ImVec4(c.r, c.g, c.b, 1.0f)));

    ImGui::SetCursorScreenPos(
        ImVec2(pos.x, pos.y + height + style->WindowPadding.y));
}

void CMenu::render() {
    // The menu window is only submitted while enabled. Nothing is opened in the
    // disabled case, so there is no Begin()/End() pair to balance — returning
    // early here is safe. (An earlier version closed the window from inside
    // Begin()'s p_open and then returned before End(), leaving ImGui's window
    // stack unbalanced; repeated toggling corrupted it and froze the game.)
    if (!enabled) {
        return;
    }

    auto drawlist = ImGui::GetBackgroundDrawList();
    auto tex = Plugin::getInstance().getTexs();

    // p_open is passed as nullptr: closing is driven exclusively by the hotkey
    // and by the explicit close handling below, so there is exactly one owner of
    // this state.
    ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(520, 330));
    ImGui::SetNextWindowBgAlpha(menuTransparency);
    // Do NOT call SetNextWindowFocus() here. FocusWindow() internally invokes
    // ClosePopupsOverWindow(), so forcing focus every frame closed combo popups
    // on the very frame they were opened — the dropdowns could never stay open.
    ImGui::SetNextWindowSizeConstraints(ImVec2(520, 330), ImVec2(FLT_MAX, FLT_MAX));
    // NoMove is intentionally NOT set: it propagates to child windows and fights
    // SetWindowPos. The drag below drives the position directly instead.
    // Height of the custom header that replaces the ImGui title bar.
    constexpr float kTopBarH = 58.0f;

    const bool window_visible = ImGui::Begin(
        "##TEM_MainWindow", nullptr,
        ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoScrollbar |
            ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleVar();

    // Always balance Begin(), even when the window is collapsed.
    if (!window_visible) {
        ImGui::End();
        return;
    }

    ImGuiIO& io = ImGui::GetIO();

    // Drag handling: the custom header strip is the drag handle.
    //
    // Absolute positioning (anchor + total cursor travel) is used instead of
    // accumulating MouseDelta, so the window tracks the pointer 1:1 even when
    // the game drops WM_MOUSEMOVE messages.
    static bool dragging = false;
    static ImVec2 drag_anchor_window;
    static ImVec2 drag_anchor_cursor;

    const ImVec2 win_pos = ImGui::GetWindowPos();
    const ImVec2 win_size = ImGui::GetWindowSize();

    const bool over_top_bar =
        ImGui::IsWindowHovered(ImGuiHoveredFlags_ChildWindows) &&
        io.MousePos.y >= win_pos.y && io.MousePos.y <= win_pos.y + kTopBarH;

    if (!dragging) {
        if (over_top_bar && !ImGui::IsAnyItemActive() &&
            ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
            dragging = true;
            drag_anchor_window = win_pos;
            drag_anchor_cursor = io.MousePos;
        }
    } else {
        if (!ImGui::IsMouseDown(ImGuiMouseButton_Left)) {
            dragging = false;
        } else {
            const ImVec2 travel(io.MousePos.x - drag_anchor_cursor.x,
                                io.MousePos.y - drag_anchor_cursor.y);
            ImGui::SetWindowPos(ImVec2(drag_anchor_window.x + travel.x,
                                       drag_anchor_window.y + travel.y));
        }
    }

    backgroundImage.draw();

    // ---- custom header: logo artwork + build tag ---------------------------
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();

        // GTA:SA palette sampled from the logo artwork.
        const ImU32 c_gold = IM_COL32(224, 176, 48, 255);    // #E0B030
        const ImU32 c_gold_lt = IM_COL32(240, 192, 64, 255);  // #F0C040
        const ImU32 c_text = IM_COL32(247, 233, 201, 255);   // #F7E9C9
        const ImU32 c_sub = IM_COL32(179, 155, 114, 255);    // #B39B72
        const ImU32 c_bar = IM_COL32(26, 21, 18, 238);       // warm black
        const ImU32 c_line = IM_COL32(224, 176, 48, 64);     // gold hairline

        dl->AddRectFilled(win_pos,
                          ImVec2(win_pos.x + win_size.x, win_pos.y + kTopBarH),
                          c_bar);

        // Logo image, scaled to the header height. Falls back to a drawn
        // wordmark if logo.png is missing, so a broken asset never leaves an
        // empty header.
        auto* logo = tex->getTexture("logo");
        if (logo != nullptr && logo->getTexture() != nullptr &&
            logo->getWidth() > 0 && logo->getHeight() > 0) {
            const float logo_h = 38.0f;
            const float logo_w = logo_h * static_cast<float>(logo->getWidth()) /
                                 static_cast<float>(logo->getHeight());
            const float logo_y = win_pos.y + (kTopBarH - logo_h) * 0.5f;
            dl->AddImage(reinterpret_cast<ImTextureID>(logo->getTexture()),
                         ImVec2(win_pos.x + 16.0f, logo_y),
                         ImVec2(win_pos.x + 16.0f + logo_w, logo_y + logo_h));
        } else {
            ImFont* font = ImGui::GetFont();
            dl->AddText(font, 18.0f, ImVec2(win_pos.x + 18.0f, win_pos.y + 12.0f),
                        c_gold_lt, "TEM");
            dl->AddText(font, 10.5f, ImVec2(win_pos.x + 18.0f, win_pos.y + 34.0f),
                        c_sub, "PROJECT");
        }

        // Build tag on the right edge of the header.
        ImFont* font = ImGui::GetFont();
        const std::string ver = "v" + Plugin::CurrentVersion;
        const ImVec2 ver_size = font->CalcTextSizeA(11.0f, FLT_MAX, 0.0f, ver.c_str());
        dl->AddText(font, 11.0f,
                    ImVec2(win_pos.x + win_size.x - ver_size.x - 18.0f,
                           win_pos.y + kTopBarH * 0.5f - ver_size.y * 0.5f),
                    c_gold, ver.c_str());

        dl->AddLine(ImVec2(win_pos.x, win_pos.y + kTopBarH),
                    ImVec2(win_pos.x + win_size.x, win_pos.y + kTopBarH),
                    c_line, 1.0f);
    }

    // Reserve the header's vertical space so the content starts below it.
    {
        ImGuiStyle* s = &ImGui::GetStyle();
        ImGui::SetCursorScreenPos(
            ImVec2(win_pos.x + s->WindowPadding.x,
                   win_pos.y + kTopBarH + s->WindowPadding.y * 0.5f));
    }

    ImGuiStyle *style = &ImGui::GetStyle();
    auto window_size = ImGui::GetWindowSize();

    // Content height: window height minus the header strip and the padding the
    // cursor was offset by above.
    const float content_top = kTopBarH + style->WindowPadding.y * 0.5f;
    float area_y = window_size.y - content_top - style->WindowPadding.y;

    ImVec2 button_area(74, area_y);
    ImVec2 main_area(
        window_size.x - button_area.x - style->ItemSpacing.x - style->WindowPadding.x * 2,
        area_y
    );

    // Flat icon rail: a subtle warm panel behind the icons so the rail reads as
    // its own column without a hard border.
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(18 / 255.0f, 14 / 255.0f, 10 / 255.0f, 0.55f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
    ImGui::BeginChild("horizon_1", button_area, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar);
    RenderSidebarButtons({
        "player.png", "vehicle.png", "weapon.png", "target.png",
        "visual.png", "hack.png", "bot.png", "settings.png"
    });
    ImGui::EndChild();
    ImGui::PopStyleVar();
    ImGui::PopStyleColor();

    static const char *titles[] = {
        "玩家模块", "车辆模块", "武器模块", "目标模块",
        "显示模块", "Hacking 模块", "Bot模块", "设置"
    };

    ImGui::SameLine();

    // Content panel: a single rounded translucent card instead of a bordered child.
    // Opacity is high enough that the wallpaper cannot tint the widgets.
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(20 / 255.0f, 16 / 255.0f, 12 / 255.0f, 0.90f));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 10.0f);
    ImGui::BeginChild(titles[currentCategory], main_area, ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar);

    ImGui::SeparatorText(titles[currentCategory]);

    auto cheat = Plugin::getInstance().getCheat();
    switch (currentCategory) {
        case Category_Player: {
            renderModuleCheckbox(&cheat->invis);
            ImGui::SameLine(); {
                const char *items[] = {
                    "坐标", "观察模式", "遥控器bug", "车辆",
                    "OBJ"
                };
                ImGui::Combo("模式##1", &cheat->invis.mode, items,
                             IM_ARRAYSIZE(items));
            }

            renderModuleCheckbox(&cheat->twist);
            ImGui::SameLine(); {
                const char *items[] = {"扭曲全身", "MJ走路", "倒立", "旋转"};
                ImGui::Combo("模式##2", &cheat->twist.mode, items,
                             IM_ARRAYSIZE(items));
            }
            ImGui::Text("装逼的功能只有别人可以看到");

            renderModuleCheckbox(&cheat->god);
            ImGui::SameLine();
            renderModuleCheckbox(&cheat->unmoving);

            renderModuleCheckbox(&cheat->fastwalk);
            ImGui::SameLine();
            ImGui::SliderFloat("速度", &cheat->fastwalk.speed, 1.0f, 16.0f, "%0.3f");

            renderModuleCheckbox(&cheat->fastSpawn);
            renderModuleCheckbox(&cheat->randomArmor);
            ImGui::SameLine();
            renderModuleCheckbox(&cheat->randomHealth);
            renderModuleCheckbox(&cheat->noCameraCol);
            renderModuleCheckbox(&cheat->infiniteRun);
            renderModuleCheckbox(&cheat->antiFall);
            renderModuleCheckbox(&cheat->longHP);

            break;
        }
        case Category_Vehicle: {
            if (ImGui::CollapsingHeader("R人类")) {
                std::initializer_list<CheatModule::Vehicle::GocModule *> gocs = {
                    &cheat->carShooter,
                    &cheat->carLagger,
                    &cheat->carStorm,
                    &cheat->carWall
                };

                for (auto it: gocs) {
                    ImGui::Columns(3);
                    renderModuleCheckbox(it);
                    ImGui::NextColumn();
                    ImGui::Text("延迟");
                    ImGui::SameLine();
                    ImGui::InputScalar(("##delay" + it->getNameEn()).c_str(), ImGuiDataType_U32, &it->delay, &u32_one,
                                       &u32_fifty, "%u");
                    ImGui::NextColumn();
                    ImGui::Text("速度");
                    ImGui::SameLine();
                    ImGui::InputFloat(("##speed" + it->getNameEn()).c_str(), &it->speed);
                    ImGui::Columns(1);
                }

                renderGoc();
                ImGui::Separator();
            }
            renderModuleCheckbox(&cheat->doorStorm);
            renderModuleCheckbox(&cheat->steathDriver);
            renderModuleCheckbox(&cheat->allVanish);

            ImGui::SameLine();
            if (ImGui::Button("强制刷新附近车辆")) {
                CheatModule::Vehicle::CarRespawner::hack();
            }

            renderModuleCheckbox(&cheat->supremeDashing);
            ImGui::SameLine();
            ImGui::SliderFloat("速度##2", &cheat->supremeDashing.speed, 1.0f, 50.0f, "%0.3f");

            renderModuleCheckbox(&cheat->masterDriver);
            break;
        }
        case Category_Weapon: {
            renderModuleCheckbox(&cheat->fastShot);
            ImGui::InputFloat("速度", &cheat->fastShot.speed, 0.1f, 0.3f, "%0.1f");

            renderModuleCheckbox(&cheat->noReload);
            renderModuleCheckbox(&cheat->noSpread);
            renderModuleCheckbox(&cheat->npcKiller);
            ImGui::SameLine();
            if (ImGui::Button("杀死附近所有NPC")) {
                cheat->npcKiller.killAll();
            }

            renderModuleCheckbox(&cheat->triggerBot);
            ImGui::InputFloat("距离", &cheat->triggerBot.range, 0.5f, 1.5f, "%0.1f");

            break;
        }
        case Category_Target: {
            auto target = Plugin::getInstance().getTarget();

            static int last_target = 0x3f3f3f3f;
            static char szTargetName[SAMP_MAX_PLAYER_NAME * 4];
            if (last_target != target->targetPlayerID) {
                if (target->targetPlayerID == -1) {
                    strcpy(szTargetName, "不可用");
                    last_target = target->targetPlayerID;
                } else {
                    const std::string nick = tld_samp::GetPlayerNick(
                        samp::RefNetGame()->GetPlayerPool(), target->targetPlayerID);
                    char *unicoded = EncodingUtil::g2u(nick.c_str());
                    strcpy(szTargetName, unicoded);
                    delete[] unicoded;
                    last_target = target->targetPlayerID;
                }
            }
            ImGui::Text("当前目标: %s", szTargetName);

            if (ImGui::CollapsingHeader("目标策略")) {
                static const char *items[] = {"最近的", "随机的", "全服随机", "固定"};
                ImGui::Combo("选择策略", &target->mode, items, IM_ARRAYSIZE(items));

                if (ImGui::InputInt("固定目标 (ID)", &target->specifiedPlayerID, 1, 1,
                                    ImGuiInputTextFlags_EnterReturnsTrue)) {
                    if (target->specifiedPlayerID < 0)
                        target->specifiedPlayerID = 0;
                    if (target->specifiedPlayerID >= SAMP_MAX_PLAYERS)
                        target->specifiedPlayerID = SAMP_MAX_PLAYERS - 1;
                }

                ImGui::Checkbox("包含NPC", &target->NPCIncluded);
                ImGui::SameLine();
                ImGui::InputScalar("延迟##2", ImGuiDataType_U32, &target->delay, &u32_one, &u32_fifty, "%u");
            }

            if (ImGui::CollapsingHeader("R人类")) {
                std::initializer_list<CheatModule::Vehicle::GocModule *> gocs = {
                    &cheat->smasher,
                    &cheat->elevator,
                    &cheat->deathCross,
                    &cheat->deathTornado
                };

                for (auto it: gocs) {
                    ImGui::Columns(3);
                    renderModuleCheckbox(it);
                    ImGui::NextColumn();
                    ImGui::Text("延迟");
                    ImGui::SameLine();
                    ImGui::InputScalar(("##delay" + it->getNameEn()).c_str(), ImGuiDataType_U32, &it->delay, &u32_one,
                                       &u32_fifty, "%u");
                    ImGui::NextColumn();
                    ImGui::Text("速度");
                    ImGui::SameLine();
                    ImGui::InputFloat(("##speed" + it->getNameEn()).c_str(), &it->speed);
                    ImGui::Columns(1);
                }
                renderGoc();
                ImGui::Separator();
            }

            renderModuleCheckbox(&cheat->targetRenderer);
            renderModuleCheckbox(&cheat->mimic);
            static const char *oim[] = {"前面", "后面", "左边", "右边"};
            ImGui::Columns(2);
            ImGui::Combo("位置偏移", &cheat->mimic.offset_mode, oim, IM_ARRAYSIZE(oim));
            ImGui::NextColumn();
            ImGui::Checkbox("在本地也应用位置", &cheat->mimic.local);
            ImGui::Columns(1);

            renderModuleCheckbox(&cheat->darkStab);
            ImGui::Columns(2);
            ImGui::InputFloat("有效距离", &cheat->darkStab.range); ImGui::SameLine();
            ImGui::NextColumn();
            ImGui::Checkbox("需要手里拿刀", &cheat->darkStab.use_own_weapon);
            ImGui::Columns(1);
            break;
        }
        case Category_Visual: {
            if (ImGui::CollapsingHeader("HUD颜色")) {
                renderModuleCheckbox(&cheat->hud);

                ImGui::Checkbox("HUD", &cheat->hud.bVisHUD);
                ImGui::Checkbox("武器栏", &cheat->hud.bVisWeaponSlot);
                ImGui::Checkbox("文字TD", &cheat->hud.bVisTextdraw);
                ImGui::Checkbox("界面", &cheat->hud.bVisMenu);
                ImGui::Checkbox("打字输入", &cheat->hud.bVisInput);
                ImGui::Checkbox("准星", &cheat->hud.bVisCrossHair);
                ImGui::Checkbox("车灯", &cheat->hud.bVisCarLight);
                ImGui::Checkbox("雷达", &cheat->hud.bVisRadar);

                ImGui::Checkbox("使用彩虹渐变", &cheat->hud.bVisRainbow);
                if (ImGui::ColorEdit4("自定义颜色##2", (float *) &cheat->hud.vVisColor, ImGuiColorEditFlags_DisplayRGB)) {
                    cheat->hud.dVisColorHex = ImColorToD3DColor(cheat->hud.vVisColor);
                }
            }
            if (ImGui::CollapsingHeader("透视")) {
                renderModuleCheckbox(&cheat->playerESP);
                if (ImGui::TreeNode("详细设置")) {
                    ImGui::Checkbox("方框", &cheat->playerESP.box);
                    ImGui::SameLine();
                    ImGui::Checkbox("骨骼", &cheat->playerESP.bone);
                    ImGui::Checkbox("线条", &cheat->playerESP.line);
                    ImGui::SameLine();
                    ImGui::Checkbox("信息", &cheat->playerESP.info);

                    ImGui::Checkbox("彩虹渐变", &cheat->playerESP.rainbow);
                    if (ImGui::ColorEdit4("自定义颜色##3", (float *) &cheat->playerESP.color_cache, ImGuiColorEditFlags_DisplayRGB)) {
                        cheat->playerESP.color = ImColorToD3DColor(cheat->playerESP.color_cache);
                    }
                    ImGui::SliderFloat("线条粗细", &cheat->playerESP.thickness, 1.0f, 5.0f, "%0.3f");

                    ImGui::TreePop();
                }
            }
            renderModuleCheckbox(&cheat->timeWeatherHack);
            ImGui::SliderInt("时间", &cheat->timeWeatherHack.time, 0, 23); // Slider for selecting hour in range [0, 23]
            ImGui::InputInt("天气", &cheat->timeWeatherHack.weather);

            renderModuleCheckbox(&cheat->cheat_list);
            renderModuleCheckbox(&cheat->console);
            ImGui::SameLine();
            ImGui::Checkbox("总是显示", &cheat->console.always_on_top);

            renderModuleCheckbox(&cheat->fovChanger);
            ImGui::SameLine();
            ImGui::SliderFloat("##fov", &cheat->fovChanger.fov, 50, 150); // Slider for selecting hour in range [0, 23]

            if (ImGui::CollapsingHeader("显示玩家ID##showid_header")) {
                renderModuleCheckbox(&cheat->showPlayerID);
                ImGui::SliderFloat("最大显示距离##showid_dist", &cheat->showPlayerID.maxDistance,
                                   10.0f, 500.0f, "%.0f");
                ImGui::SliderFloat("高度偏移##showid_height", &cheat->showPlayerID.heightOffset,
                                   -2.0f, 1.5f, "%.2f");
                ImGui::SliderFloat("AFK判定秒数##showid_afk", &cheat->showPlayerID.afkSeconds,
                                   0.2f, 120.0f, "%.1f");
                // imgui_stdlib binds ImGui::InputText directly to std::string, so
                // there is no static buffer to get out of sync with the config.
                ImGui::InputText("手机端标记##showid_pe", &cheat->showPlayerID.mobileKeyword);
                ImGui::TextDisabled("白=步行  橙=车内(优先)  蓝=步行挂机  绿PE=手机端");
            }

            break;
        }
        case Category_Hack: {
            if (ImGui::CollapsingHeader("对话框Hack")) {
                renderModuleCheckbox(&cheat->NoDialog);
                renderModuleCheckbox(&cheat->dialogSpam);
                if (ImGui::TreeNode("刷对话框 - 选项")) {
                    ImGui::Checkbox("右边按钮", &cheat->dialogSpam.r_button);
                    ImGui::InputText("内容", cheat->dialogSpam.content, sizeof(cheat->dialogSpam.content));
                    ImGui::InputInt("对话框选项", &cheat->dialogSpam.item);
                    ImGui::InputScalar("延迟##3", ImGuiDataType_U32, &cheat->dialogSpam.delay, &u32_one, &u32_fifty,
                                       "%u");
                    ImGui::TreePop();
                }
            }
            if (ImGui::CollapsingHeader("自由城自动刷僵尸")) {
                renderModuleCheckbox(&cheat->zombieAutomata);
                ImGui::SameLine();
                {
                    static const char *combos[] = {"只攻击僵尸", "只攻击Boss", "全屏攻击"};
                    ImGui::Combo("选择策略", &cheat->zombieAutomata.pattern, combos, IM_ARRAYSIZE(combos));
                }
                ImGui::SliderFloat("频率系数", &cheat->zombieAutomata.rate_factor, 1.0f, 6.0f, "%0.3f");

                ImGui::Columns(3);
                ImGui::Checkbox("强化效果", &cheat->zombieAutomata.override_damage);
                ImGui::NextColumn();
                ImGui::Checkbox("自动吸钱", &cheat->zombieAutomata.money_hack);
                ImGui::NextColumn();
                ImGui::Checkbox("使用隐形模式", &cheat->zombieAutomata.use_invis);
                ImGui::Columns(1);
                if (ImGui::TreeNode("自动拿家具")) {
                    ImGui::Checkbox("开启", &cheat->zombieAutomata.furniture_stash);

                    float vec[3] = {
                        cheat->zombieAutomata.stash_position.x,
                        cheat->zombieAutomata.stash_position.y,
                        cheat->zombieAutomata.stash_position.z
                    };
                    ImGui::InputFloat3("要放置的位置", vec);
                    if (ImGui::Button("设置为目前位置")) {
                        cheat->zombieAutomata.setCurrentStashPosition();
                    }
                    ImGui::TreePop();
                }
            }
            renderModuleCheckbox(&cheat->captchaSolver);
            ImGui::SameLine();
            ImGui::Text("缺陷: 双开时，只有前一个玩家可以过检测");
            renderModuleCheckbox(&cheat->autoLogin); ImGui::SameLine();
            ImGui::Text("密码自己在config设置");

            renderModuleCheckbox(&cheat->fakeMobile);
            renderModuleCheckbox(&cheat->rpcAnalysis);
            break;
        }
        case Category_Bot: {
            auto bot = Plugin::getInstance().getBotManager();
            bot->renderBotManager();
            ImGui::Separator();

            break;
        }
        case Category_Setting: {
            ImGui::TextDisabled("每个分类可调整对应参数；勾选框用于立即启用/关闭模块。");
            static char module_filter[128]{};
            ImGui::InputTextWithHint("##module_filter", "搜索模块名称", module_filter,
                                     sizeof(module_filter));

            const bool module_list_visible =
                ImGui::BeginChild("module_toggle_list", ImVec2(0, 300),
                                  ImGuiChildFlags_Border);
            int enabled_count = 0;
            int shown_count = 0;
            auto all_modules = cheat->getAll();
            std::vector<CCheatModule*> modules(all_modules.begin(), all_modules.end());
            std::sort(modules.begin(), modules.end(), [](auto* left, auto* right) {
                return left->getNameEn() < right->getNameEn();
            });

            if (module_list_visible) {
                const std::string query = module_filter;
                auto contains_query = [&query](std::string value) {
                    if (query.empty())
                        return true;
                    auto lower = [](unsigned char c) { return static_cast<char>(std::tolower(c)); };
                    std::transform(value.begin(), value.end(), value.begin(), lower);
                    std::string lowered_query = query;
                    std::transform(lowered_query.begin(), lowered_query.end(),
                                   lowered_query.begin(), lower);
                    return value.find(lowered_query) != std::string::npos;
                };
                for (auto* module : modules) {
                    if (module == nullptr)
                        continue;
                    if (module->isEnabled())
                        ++enabled_count;
                    if (!contains_query(module->getName()) &&
                        !contains_query(module->getNameEn()))
                        continue;
                    // renderModuleCheckbox() scopes its own ID by the module pointer.
                    renderModuleCheckbox(module);
                    ++shown_count;
                }
                if (shown_count == 0)
                    ImGui::TextDisabled("没有匹配的模块。");
            }
            ImGui::EndChild();
            ImGui::Text("已启用：%d / %d", enabled_count,
                        static_cast<int>(modules.size()));

            auto config = Plugin::getInstance().getConfig();

            ImGui::Separator();
            if (ImGui::TreeNode("热键设置")) {
                static const char *hotkeys[] = {
                    "Delete", "Insert", "Home", "End", "PageUp", "PageDown",
                    "F1", "F2", "F3", "F4", "F5", "F6", "F7", "F8", "F9", "F10", "F11", "F12"
                };
                int current_hotkey = 0;
                for (int i = 0; i < IM_ARRAYSIZE(hotkeys); ++i) {
                    if (config->menu_key_str == hotkeys[i]) {
                        current_hotkey = i;
                        break;
                    }
                }
                if (ImGui::Combo("菜单开关按键", &current_hotkey, hotkeys,
                                 IM_ARRAYSIZE(hotkeys))) {
                    config->menu_key_str = hotkeys[current_hotkey];
                    config->menu_key = CUtils::mapStringToVK(config->menu_key_str);
                }

                ImGui::TextDisabled("当前生效按键: %s (VK 0x%02X)",
                                    config->menu_key_str.c_str(), config->menu_key);
                ImGui::TextDisabled("切换后点击下方保存，重进游戏依然有效。");
                ImGui::TreePop();
            }

            if (ImGui::Button("保存当前的TEM设置")) {
               config->save(
                    Plugin::getInstance().getDirectory() + PLUGIN_CONFIG_FILE);
            }

            ImGui::Bullet();
            ImGui::Text("字体设置需要自己去 config.json 改");
            break;
        }
    }

    ImGui::EndChild();
    ImGui::PopStyleVar();    // ChildRounding
    ImGui::PopStyleColor();  // ChildBg
    ImGui::End();
}

void CMenu::render_menu_bar() {
    if (ImGui::BeginMenuBar()) {
        if (ImGui::BeginMenu("Menu")) {
            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Examples")) {
            ImGui::SeparatorText("Mini apps");

            ImGui::EndMenu();
        }
        if (ImGui::BeginMenu("Tools")) {
            ImGui::Separator();
            ImGui::EndMenu();
        }
        ImGui::EndMenuBar();
    }
}
