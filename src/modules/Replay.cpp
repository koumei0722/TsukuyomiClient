#include <atomic>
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
void Replay::onEnabledChanged(bool on)
{
    bool rejected = false;
    {
        std::lock_guard lock(mutex_);
        if (on) {
            void* region = blockwrite::renderRegion();
            rejected = GameData::instance().viewLost(GameData::kViewLiveFrames, 200) || !region || !blockwrite::regionIsAlive(region) || capture_.busy() || !capture_.start();
        } else capture_.stop();
    }
    if (rejected) { do {
        static std::atomic_bool nbFixedTold{false};
        if (!nbFixedTold.exchange(true)) {
            notice::failOnce("Replay.recording", L"Replay: recording stopped because the world is unavailable or the previous save is still busy.", "Replay: enter a world and wait for the previous save before recording.");
        }
    } while (false); setEnabled(false); }
}
void Replay::onPlayerViewUpdate()
{
    std::lock_guard lock(mutex_);
    capture_.poll();
    capture_.onPlayerViewUpdate();
}
void Replay::onUpdate()
{
    bool stopped = false; replay::ReplayWorker::Result result; bool hasResult = false;
    {
        std::lock_guard lock(mutex_); capture_.poll(); stopped = !capture_.recording(); hasResult = capture_.takeResult(result);
    }
    if (stopped && enabled()) setEnabled(false);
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
    setEnabled(false);
    std::lock_guard lock(mutex_); capture_.stop(); capture_.wait();
}
}
