#include "core/Strings.h"
#include "core/Notice.h"
#include "modules/Replay.h"
#include "modules/ModuleManager.h"
#include "game/BlockWrite.h"
#include "game/GameData.h"
#include "config/WriteSwitches.h"
#include <cstdio>

namespace tsukuyomi {
Replay& Replay::instance() { static Replay instance; return instance; }
bool Replay::writeBlocked() const
{
    return !writes::allowed("SubChunkSetBlock");
}
void Replay::setEnabled(bool value)
{
    std::lock_guard lock(mutex_);
    if (!stopping_) Module::setEnabled(value);
}

void Replay::onEnabledChanged(bool on)
{
    if (!on) {
        capture_.stop();
        return;
    }
    void* region = blockwrite::renderRegion();
    if (GameData::instance().viewLost(GameData::kViewLiveFrames, 200) || !region
        || !blockwrite::regionIsAlive(region) || capture_.busy() || !capture_.start()) {
        notice::failOnce("Replay.recording", L"Replay: recording stopped because the world is unavailable or the previous save is still busy.",
                         "Replay: enter a world and wait for the previous save before recording.");
        Module::setEnabled(false);
    }
}
void Replay::onPlayerViewUpdate()
{
    std::lock_guard lock(mutex_);
    capture_.poll();
    capture_.onPlayerViewUpdate();
}
void Replay::onUpdate()
{
    replay::ReplayWorker::Result result;
    bool hasResult = false;
    {
        std::lock_guard lock(mutex_);
        capture_.poll();
        if (!capture_.recording() && enabled()) Module::setEnabled(false);
        hasResult = capture_.takeResult(result);
    }
    if (hasResult) {
        if (result.saved) {
            char detail[96]{}; std::snprintf(detail, sizeof(detail), " (%.1f s, %.1f MB)", result.ticks / 20.0, result.bytes / (1024.0 * 1024));
            const auto name = result.path.filename().string();
            ModuleManager::instance().postNotice(result.sizeLimit
                ? modtext::Text{"tsukuyomi.chat.replay.savedAtSizeLimit", "Replay: saved %s%s (3.5 GiB recording limit reached)", {name, detail}}
                : modtext::Text{"tsukuyomi.chat.replay.saved", "Replay: saved %s%s", {name, detail}});
        } else {
            notice::failOnce("Replay.save", L"Replay: saving stopped: " + toUtf16(result.error), "Replay: recording could not be saved.");
        }
    }
}
void Replay::shutdown()
{
    std::lock_guard lock(mutex_);
    stopping_ = true;
    Module::setEnabled(false);
    capture_.stop();
    capture_.wait();
}
}
