#ifndef TLD_SAMP_COMPAT_H
#define TLD_SAMP_COMPAT_H

// ---------------------------------------------------------------------------
// SA-MP 0.3.7 / 0.3.DL API compatibility layer
//
// The two SAMP-API revisions expose different player-pool interfaces:
//
//   0.3.7  CPlayerPool::GetAt(id)      -> CPlayerInfo*  (has m_szNick, m_bIsNPC)
//          CPlayerPool::IsNPC(id)
//          CPlayerPool::m_localInfo    (CPlayerInfo, has m_nId, m_szName)
//          CPed::IsInVehicle()
//
//   0.3.DL CPlayerPool::m_pObject[id]  -> CPlayerInfo*  (same fields)
//          (no IsNPC, no m_localInfo, no CPed::IsInVehicle)
//
// Rather than sprinkling #ifdefs through 18 source files, this header provides
// one set of helpers that work on both. Call sites keep using tld_samp::...
// and stay readable.
// ---------------------------------------------------------------------------

#include "samp.h"

namespace tld_samp {

// PlayerInfo for an id, or nullptr when the slot is empty.
// 0.3.7 has GetAt(); 0.3.DL exposes the raw m_pObject array.
inline samp::CPlayerInfo* GetPlayerInfo(samp::CPlayerPool* pool, int id) {
    if (pool == nullptr)
        return nullptr;
    if (id < 0 || id >= samp::CPlayerPool::MAX_PLAYERS)
        return nullptr;
#if defined(TLD_SAMP_HAS_GETAT)
    return pool->GetAt(static_cast<sampapi::ID>(id));
#else
    return pool->m_pObject[id];
#endif
}

// Nickname for an id; empty string when unavailable.
inline std::string GetPlayerNick(samp::CPlayerPool* pool, int id) {
    if (auto* info = GetPlayerInfo(pool, id))
        return info->m_szNick;
    return std::string();
}

// Whether the slot holds an NPC.
// 0.3.7-R1 exposes CPlayerPool::IsNPC(); other revisions only carry the flag on
// CPlayerInfo (m_bIsNPC), which GetPlayerInfo() already resolves.
inline bool IsNpc(samp::CPlayerPool* pool, int id) {
#if defined(TLD_SAMP_HAS_ISNPC)
    if (pool == nullptr)
        return false;
    if (id < 0 || id >= samp::CPlayerPool::MAX_PLAYERS)
        return false;
    return pool->IsNPC(static_cast<sampapi::ID>(id)) != 0;
#else
    if (auto* info = GetPlayerInfo(pool, id))
        return info->m_bIsNPC != 0;
    return false;
#endif
}

// Local player id.
inline int GetLocalPlayerId(samp::CPlayerPool* pool) {
    if (pool == nullptr)
        return -1;
#if defined(TLD_SAMP_HAS_LOCALINFO)
    return pool->m_localInfo.m_nId;
#else
    return pool->m_nLocalPlayerId;
#endif
}

// Local player nickname.
inline std::string GetLocalPlayerName(samp::CPlayerPool* pool) {
    if (pool == nullptr)
        return std::string();
#if defined(TLD_SAMP_HAS_LOCALINFO)
    return pool->m_localInfo.m_szName;
#else
    return pool->m_szLocalPlayerName;
#endif
}

// Whether a slot is occupied.
inline bool IsSlotOccupied(samp::CPlayerPool* pool, int id) {
    if (pool == nullptr)
        return false;
    if (id < 0 || id >= samp::CPlayerPool::MAX_PLAYERS)
        return false;
    return pool->m_bNotEmpty[id] != 0;
}

// Whether the ped is inside a vehicle.
// 0.3.DL has no IsInVehicle(); GetVehicle() returns null when on foot.
inline bool IsPedInVehicle(samp::CPed* ped) {
    if (ped == nullptr)
        return false;
#if defined(TLD_SAMP_HAS_ISINVEHICLE)
    return ped->IsInVehicle() != 0;
#else
    return ped->GetVehicle() != nullptr;
#endif
}

}  // namespace tld_samp

#endif  // TLD_SAMP_COMPAT_H
