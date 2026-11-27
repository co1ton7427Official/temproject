//
// Created by Administrator on 2025/2/15.
//

#ifndef TEM_PROJECT_TIMEWEATHERHACK_H
#define TEM_PROJECT_TIMEWEATHERHACK_H

#include "CCheatModule.h"

namespace CheatModule::Visual {
    class TimeWeatherHack : public CCheatModule {
    public:
        TimeWeatherHack();
        void onProcess() override;
        void onSave(nlohmann::json &j) override;
        void onLoad(const nlohmann::json &j) override;

        int time, weather;
    };

} // CCheatModule

#endif //TEM_PROJECT_TIMEWEATHERHACK_H
