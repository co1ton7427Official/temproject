//
// Created by Administrator on 2025/2/15.
//

#ifndef TEM_PROJECT_FAKEMOBILE_H
#define TEM_PROJECT_FAKEMOBILE_H

#include "../../CCheatModule.h"

constexpr char FakeMobileKey[] = "39FB2DEEDB49ACFB8D4EECE6953D2507988CCCF4410";

namespace CheatModule::Hack {
    class FakeMobile : public CCheatModule {
    public:
        FakeMobile();
        bool onProcess(bool fromServer, int rpc, RakNet::BitStream *bs) override;
    };
}


#endif //TEM_PROJECT_FAKEMOBILE_H
