#ifndef TLD_SHOWPLAYERID_H
#define TLD_SHOWPLAYERID_H

#include <string>
#include <unordered_map>

#include "CCheatModule.h"

namespace CheatModule::Visual {

// Draws each player's SA-MP id on their body (hip level by default), coloured by
// the player's current state, plus a "PE" tag under the id for mobile clients.
// Reimplementation of the "显示id" CLEO/sid script as a native module.
class ShowPlayerID : public CCheatModule {
public:
    // Distance (in game units) beyond which the label is skipped. 0 = unlimited.
    float maxDistance = 150.0f;
    // Vertical offset from the ped matrix origin, in world units.
    // The matrix origin of a CPed sits around the torso, not at the feet, so a
    // negative value is needed to reach hip/thigh level. Exposed in the menu so
    // it can be tuned in-game without rebuilding.
    float heightOffset = 0.0f;

    // Seconds without movement before a player counts as AFK.
    // 1.0 is the shipped default: a player shows the AFK colour almost
    // immediately after stopping. Set to 0 to disable the AFK state entirely.
    float afkSeconds = 1.0f;

    // Substring searched in the nickname to flag a mobile ("PE") player.
    // SA-MP only reports the client build to the SERVER, never to other clients,
    // so there is no protocol-level "is mobile" flag. Servers that care mark the
    // nickname instead, which is what this matches. Empty = feature off.
    std::string mobileKeyword = "PE";

    // Colours (D3DCOLOR, 0xAARRGGBB).
    static constexpr unsigned int kColorOnFoot = 0xFFFFFFFF;  // white
    static constexpr unsigned int kColorInCar  = 0xFFFFA500;  // #FFA500 orange
    static constexpr unsigned int kColorAfk    = 0xFF52D1FF;  // #52D1FF light blue
    static constexpr unsigned int kColorMobile = 0xFF00A30B;  // #00A30B green

    ShowPlayerID();

    void onProcessVisual() override;
    void onSave(nlohmann::json& j) override;
    void onLoad(const nlohmann::json& j) override;

private:
    struct PlayerTrack {
        float x = 0.0f, y = 0.0f, z = 0.0f;
        DWORD movedAt = 0;   // GetTickCount() of the last position change
        bool valid = false;
    };
    // Per-player movement tracking, used to derive the AFK state. SA-MP does not
    // expose an AFK flag to clients, so it has to be inferred from movement.
    std::unordered_map<int, PlayerTrack> tracks_;

    // Updates the track for this id and reports whether it looks AFK.
    bool updateAfk(int id, float x, float y, float z);
};

}  // namespace CheatModule::Visual

#endif  // TLD_SHOWPLAYERID_H
