#ifndef DD33AD86_6D04_4140_BDA5_EE860567D2DC
#define DD33AD86_6D04_4140_BDA5_EE860567D2DC

#include <RakHook/rakhook.hpp>

#include "../../CCheatModule.h"
namespace CheatModule
{
namespace Player 
{

class GodMode : public CCheatModule
{
private:
    float previous_hp;
    // Initialised so GetTickCount() - tick is not garbage on the first call.
    // An uninitialised value could make the difference negative, which kept the
    // condition permanently true and ran FindPlayerPed() every single frame.
    int tick = 0;
public:
    GodMode(/* args */);
    void onProcess() override;
    bool onProcess(stOnFootData* data) override;
    bool onProcess(stInCarData* data) override;
    bool onProcess(bool fromServer, int rpc, RakNet::BitStream* bs) override;
    void onEnable() override;
    void onDisable() override;
};

}
}


#endif /* DD33AD86_6D04_4140_BDA5_EE860567D2DC */
