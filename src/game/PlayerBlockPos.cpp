#include "game/PlayerBlockPos.h"

#include "game/GameData.h"

#include <cmath>

namespace tsukuyomi::playerpos {

bool blockPos(int& outX, int& outY, int& outZ)
{
    float fx = 0.0F;
    float fy = 0.0F;
    float fz = 0.0F;
    const bool feetOk = GameData::instance().playerFeet(fx, fy, fz);
    bool viewOk = false;
    float vx = 0.0F;
    float vy = 0.0F;
    float vz = 0.0F;
    if (GameData::instance().hasPlayerView()) {
        const PlayerView view = GameData::instance().playerView();
        vx = view.x;
        vy = view.y - GameData::kEyeHeight;
        vz = view.z;
        viewOk = std::isfinite(vx) && std::isfinite(vy) && std::isfinite(vz);
    }
    float x = vx;
    float y = vy;
    float z = vz;
    bool ok = viewOk;
    if (feetOk) {
        constexpr float kNear = 6.0F;
        const bool close = viewOk && std::fabs(fx - vx) <= kNear && std::fabs(fy - vy) <= kNear
                           && std::fabs(fz - vz) <= kNear;
        if (close) {
            x = fx;
            y = fy;
            z = fz;
            ok = true;
        }
    }
    if (!ok) return false;
    outX = static_cast<int>(std::floor(x));
    outY = static_cast<int>(std::floor(y));
    outZ = static_cast<int>(std::floor(z));
    return ok;
}

}
