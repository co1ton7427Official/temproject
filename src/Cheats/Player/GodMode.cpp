#include "GodMode.h"

#include <BitStream.h>
#include <common.h>
#include <sampapi/CEntity.h>
#include <sampapi/CLocalPlayer.h>
#include <sampapi/CNetGame.h>
#include <sampapi/CPed.h>
#include <sampapi/CPlayerPool.h>

#include "../../samp.h"
#include "../../Plugin.h"
#include "../../CLog.h"

namespace CheatModule {
namespace Player {
GodMode::GodMode() : CCheatModule("无敌", "God Mode") {}

// ---------------------------------------------------------------------------
// Local engine damage (explosions, fire, melee, armour loss) is computed by GTA
// itself, so network tricks cannot stop it. Health/armour have to be restored on
// the game object.
//
// IMPORTANT: earlier versions wrote CPhysical's proof bitfields at 0x40-0x43
// and broke ALL input, because those bits include bCollidable / bDisableMoveForce
// and the SDK layout does not match this game build. This version writes ONLY
// CPed::m_fHealth (0x540) and CPed::m_fArmour (0x548) — plain float fields far
// away from the physical-flag word. Writing a float there cannot touch the
// control bits.
//
// A read-only dump previously showed health@0x540 = 9999999.0, i.e. a typical
// "god mode" oversized health value, which confirms this is the health slot.
// We only raise it when it drops below 100, so an existing oversized value set
// by the server or another module is preserved.
// ---------------------------------------------------------------------------

namespace {
constexpr float kFull = 100.0f;
constexpr size_t kOffHealth = 0x540;  // CPed::m_fHealth
constexpr size_t kOffArmour = 0x548;  // CPed::m_fArmour
constexpr DWORD kRefreshMs = 50;

// Guarded float reads/writes: no C++ objects with destructors in these helpers,
// so MSVC permits __try here.
static float readFloatAt(const void* base, size_t off) {
    __try {
        return *reinterpret_cast<const float*>(
            static_cast<const unsigned char*>(base) + off);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1.0f;
    }
}

static void topUpFloatAt(void* base, size_t off, float* observed) {
    __try {
        float* slot = reinterpret_cast<float*>(static_cast<unsigned char*>(base) + off);
        const float cur = *slot;
        if (observed != nullptr)
            *observed = cur;
        // Sanity: only touch a plausible health/armour value, never a wild
        // pointer that happens to be readable.
        if (cur >= 0.0f && cur < 100000000.0f && cur < kFull)
            *slot = kFull;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        if (observed != nullptr)
            *observed = -1.0f;
    }
}
}  // namespace

void GodMode::onProcess() {
    const DWORD now = GetTickCount();
    if (now - tick < kRefreshMs)
        return;
    tick = now;

    void* ped = reinterpret_cast<void*>(FindPlayerPed(-1));
    if (ped == nullptr)
        return;

    float hp = -1.0f, ar = -1.0f;
    topUpFloatAt(ped, kOffHealth, &hp);
    topUpFloatAt(ped, kOffArmour, &ar);

    // Also keep SAMP's own record full, so outgoing sync and the server agree.
    auto netgame = samp::RefNetGame();
    auto pool = netgame != nullptr ? netgame->GetPlayerPool() : nullptr;
    auto local = pool != nullptr ? pool->GetLocalPlayer() : nullptr;
    if (local != nullptr) {
        if (auto sped = local->GetPed()) {
            if (sped->GetHealth() < kFull)
                sped->SetHealth(kFull);
            if (sped->GetArmour() < kFull)
                sped->SetArmour(kFull);
        }
    }

    // Throttled diagnostic: shows the real engine values so a "still losing HP"
    // report can be distinguished from "the write never happened".
    static DWORD last_log = 0;
    if (now - last_log > 1000) {
        last_log = now;
        Plugin::getInstance().getLog()->log(
            "god: ped=%p engineHP=%.1f engineAR=%.1f",
            ped, readFloatAt(ped, kOffHealth), readFloatAt(ped, kOffArmour));
    }
}

// Outgoing on-foot sync: always report full health/armour.
bool GodMode::onProcess(stOnFootData* data) {
    if (data == nullptr)
        return true;
    data->byteHealth = static_cast<uint8_t>(kFull);
    data->byteArmor = static_cast<uint8_t>(kFull);
    return true;
}

// Outgoing in-car sync: same.
bool GodMode::onProcess(stInCarData* data) {
    if (data == nullptr)
        return true;
    data->bytePlayerHealth = static_cast<uint8_t>(kFull);
    data->byteArmor = static_cast<uint8_t>(kFull);
    return true;
}

bool GodMode::onProcess(bool fromServer, int rpc, RakNet::BitStream* bs) {
    if (rpc == RPC_SetPlayerHealth || rpc == RPC_SetPlayerArmour)
        return false;

    if (rpc == RPC_GiveTakeDamage && !fromServer && bs != nullptr) {
        bool bGiveOrTake = true;
        bs->SetReadOffset(0);
        if (!bs->Read(bGiveOrTake)) {
            bs->SetReadOffset(0);
            return true;
        }
        bs->SetReadOffset(0);
        if (!bGiveOrTake)
            return false;
    }

    return true;
}

void GodMode::onEnable() {
    tick = 0;
}

void GodMode::onDisable() {
    // Leave current values as-is; no forced reset.
}

}  // namespace Player
}
