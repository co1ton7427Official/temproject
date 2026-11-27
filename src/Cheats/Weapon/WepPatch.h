//
// Created by Administrator on 2025/2/15.
//

#ifndef TEM_PROJECT_WEPPATCH_H
#define TEM_PROJECT_WEPPATCH_H

#include "../../CPatchModule.h"

namespace CheatModule::Weapon {
    class AllAxisAim : public CPatchModule{
    private:
        void work() override;
    public:
        AllAxisAim();
    };

} // CheatModule

#endif //TEM_PROJECT_WEPPATCH_H
