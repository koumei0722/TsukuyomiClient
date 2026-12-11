#include "game/PlayerBlockPos.h"

#include "game/GameData.h"

#include <cmath>

namespace tsukuyomi::playerpos {

bool blockPos(int& outX, int& outY, int& outZ)
{
    float fx = 0.0F;
    float fy = 0.0F;
    float fz = 0.0F;
    if (!GameData::instance().playerFeet(fx, fy, fz)) return false;
    outX = static_cast<int>(std::floor(fx));
    outY = static_cast<int>(std::floor(fy));
    outZ = static_cast<int>(std::floor(fz));
    return true;
}

}
