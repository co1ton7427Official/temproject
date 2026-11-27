#include "ShowPlayerID.h"

#include <cctype>
#include <string>

#include <common.h>
#include <CPed.h>
#include <d3d9.h>
#include <d3dx9.h>

#include <sampapi/CNetGame.h>
#include <sampapi/CPed.h>
#include <sampapi/CPlayerPool.h>
#include <sampapi/CRemotePlayer.h>

#include "../../samp.h"
#include "../../samp_compat.h"
#include "../../Plugin.h"
#include "../../CRenderer.h"
#include "../../d3drender.h"
#include "../../matrix.h"

namespace CheatModule::Visual {

namespace {
// SA-MP decides "paused" from the last sync-packet timestamp, not from the ped's
// position. CRemotePlayer::GetStatus() returns PLAYER_STATUS_TIMEOUT when no
// update arrived recently — this is what SAMPFUNCS' SAMP.IsPlayerPaused exposes.
// Using it means turning the camera, crouching or typing no longer register as
// AFK, because those still produce sync packets even though the coordinates and
// the reported position stay the same.
//
// Kept SEH-guarded and free of C++ objects: the call goes through a samp.dll
// function pointer, and a wrong offset must degrade, not crash the render thread.
int readPlayerStatusSafe(samp::CRemotePlayer* player) {
    if (player == nullptr)
        return -1;
    __try {
        return player->GetStatus();
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}
}  // namespace

ShowPlayerID::ShowPlayerID()
    : CCheatModule("显示玩家ID", "Show Player ID") {}

bool ShowPlayerID::updateAfk(int id, float x, float y, float z) {
    const DWORD now = GetTickCount();

    auto& track = tracks_[id];
    if (!track.valid) {
        // First sighting: start tracking, not AFK yet.
        track.x = x;
        track.y = y;
        track.z = z;
        track.movedAt = now;
        track.valid = true;
        return false;
    }

    // Movement threshold in world units. Deliberately small (5 mm): a remote
    // ped that starts walking must clear AFK on the very next sample, otherwise
    // the label visibly lags behind the player coming back.
    const float dx = x - track.x;
    const float dy = y - track.y;
    const float dz = z - track.z;
    const float distSq = dx * dx + dy * dy + dz * dz;
    if (distSq > 0.005f * 0.005f) {
        track.x = x;
        track.y = y;
        track.z = z;
        track.movedAt = now;
        return false;
    }

    if (afkSeconds <= 0.0f)
        return false;
    return (now - track.movedAt) >= static_cast<DWORD>(afkSeconds * 1000.0f);
}

namespace {
// Case-insensitive substring test for the mobile nickname marker.
bool nicknameHasMarker(const std::string& nick, const std::string& marker) {    if (marker.empty() || nick.empty())
        return false;
    if (marker.size() > nick.size())
        return false;

    for (size_t i = 0; i + marker.size() <= nick.size(); ++i) {
        bool match = true;
        for (size_t j = 0; j < marker.size(); ++j) {
            const unsigned char a = static_cast<unsigned char>(nick[i + j]);
            const unsigned char b = static_cast<unsigned char>(marker[j]);
            if (std::toupper(a) != std::toupper(b)) {
                match = false;
                break;
            }
        }
        if (match)
            return true;
    }
    return false;
}
}  // namespace

void ShowPlayerID::onProcessVisual() {
    // Renderer must be ready: its fonts are created on D3D9 device init and
    // destroyed on reset. Drawing with an invalidated font crashes the device.
    auto* renderer = Plugin::getInstance().getRenderer();
    if (renderer == nullptr || !renderer->IsInited() ||
        renderer->idFont == nullptr)
        return;

    auto* netgame = samp::RefNetGame();
    if (netgame == nullptr)
        return;
    auto* pool = netgame->GetPlayerPool();
    if (pool == nullptr)
        return;

    const int localId = tld_samp::GetLocalPlayerId(pool);

    // Cache the local ped position once for distance culling.
    float localX = 0.0f, localY = 0.0f, localZ = 0.0f;
    bool haveLocal = false;
    if (auto* local = pool->GetLocalPlayer()) {
        if (local->m_pPed != nullptr && local->m_pPed->m_pGamePed != nullptr &&
            local->m_pPed->m_pGamePed->m_matrix != nullptr) {
            const auto& p = local->m_pPed->m_pGamePed->m_matrix->pos;
            localX = p.x;
            localY = p.y;
            localZ = p.z;
            haveLocal = true;
        }
    }

    const int maxId = pool->m_nLargestId;
    for (int id = 0; id <= maxId && id < samp::CPlayerPool::MAX_PLAYERS; ++id) {
        if (!tld_samp::IsSlotOccupied(pool, id))
            continue;

        auto* remote = pool->GetPlayer(static_cast<sampapi::ID>(id));
        if (remote == nullptr || remote->m_pPed == nullptr ||
            remote->m_pPed->m_pGamePed == nullptr)
            continue;

        CPed* gamePed = remote->m_pPed->m_pGamePed;
        if (gamePed->m_matrix == nullptr)
            continue;

        const auto& pos = gamePed->m_matrix->pos;

        // Movement tracking must run BEFORE any culling so the state stays
        // correct even while the player is off-screen.
        const bool posAfk = updateAfk(id, pos.x, pos.y, pos.z);
        const bool inCar = tld_samp::IsPedInVehicle(remote->m_pPed);

        // Prefer SA-MP's own pause detection. It is driven by the last sync
        // packet, so camera-only movement, crouching or typing do not count as
        // AFK — only a real timeout does. The position heuristic remains as a
        // fallback in case the samp.dll call is unavailable.
        const int status = readPlayerStatusSafe(remote);
        const bool afk =
            status >= 0 ? (status == samp::CRemotePlayer::PLAYER_STATUS_TIMEOUT)
                        : posAfk;

        // Distance culling from the local player.
        if (haveLocal && maxDistance > 0.0f) {
            const float dx = pos.x - localX;
            const float dy = pos.y - localY;
            const float dz = pos.z - localZ;
            if (sqrtf(dx * dx + dy * dy + dz * dz) > maxDistance)
                continue;
        }

        // Height offset from the ped matrix origin (torso area, not the feet).
        D3DXVECTOR3 world(pos.x, pos.y, pos.z + heightOffset);
        D3DXVECTOR3 screen;
        CalcScreenCoors(&world, &screen);
        if (screen.z <= 1.0f)  // behind the camera / clipped
            continue;

        // ---- state colour -------------------------------------------------
        // Priority: in-vehicle > AFK > on-foot.
        //
        // AFK used to win, which made every occupied vehicle show the AFK colour:
        // a ped sitting in a car does not refresh its own matrix position, so the
        // movement tracker sees a frozen coordinate and declares the player AFK
        // even while the car is being driven. "In a vehicle" is an observed fact,
        // AFK is only an inference, so the fact wins.
        unsigned int color = kColorOnFoot;
        if (inCar)
            color = kColorInCar;
        else if (afk)
            color = kColorAfk;

        // ---- id text ------------------------------------------------------
        char label[32];
        sprintf_s(label, sizeof(label), "%d", id);

        const float textWidth = renderer->idFont->DrawLength(label);
        const float textHeight = renderer->idFont->DrawHeight();
        const float x = screen.x - textWidth * 0.5f;
        const float y = screen.y - textHeight;

        renderer->idFont->PrintShadow(x, y, static_cast<D3DCOLOR>(color), label);

        // ---- PE marker for mobile clients ---------------------------------
        if (!mobileKeyword.empty()) {
            const std::string nick = tld_samp::GetPlayerNick(pool, id);
            if (nicknameHasMarker(nick, mobileKeyword)) {
                const char* pe = "PE";
                const float peWidth = renderer->idFont->DrawLength(pe);
                const float peX = screen.x - peWidth * 0.5f;
                const float peY = y + textHeight;  // one line below the id
                renderer->idFont->PrintShadow(peX, peY,
                                              static_cast<D3DCOLOR>(kColorMobile), pe);
            }
        }
    }

    // Drop tracking entries for players who are no longer in the pool. SA-MP
    // reuses ids, so a leftover entry would hand the next player who joins on
    // that id a stale position and "last moved" time — they would show up as AFK
    // the moment they connect.
    for (auto it = tracks_.begin(); it != tracks_.end();) {
        if (!tld_samp::IsSlotOccupied(pool, it->first))
            it = tracks_.erase(it);
        else
            ++it;
    }
}

void ShowPlayerID::onSave(nlohmann::json& j) {
    saveData<float>(j, "maxDistance", maxDistance);
    saveData<float>(j, "heightOffset", heightOffset);
    saveData<float>(j, "afkSeconds", afkSeconds);
    saveData<std::string>(j, "mobileKeyword", mobileKeyword);
}

void ShowPlayerID::onLoad(const nlohmann::json& j) {
    loadData<float>(j, "maxDistance", maxDistance);
    loadData<float>(j, "heightOffset", heightOffset);
    loadData<float>(j, "afkSeconds", afkSeconds);
    loadData<std::string>(j, "mobileKeyword", mobileKeyword);

    if (maxDistance < 0.0f)
        maxDistance = 150.0f;
    if (heightOffset < -3.0f || heightOffset > 3.0f)
        heightOffset = 0.0f;
    if (afkSeconds < 0.0f || afkSeconds > 600.0f)
        afkSeconds = 1.0f;
}

}  // namespace CheatModule::Visual
