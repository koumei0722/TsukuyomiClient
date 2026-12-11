#pragma once

#include "game/ModText.h"
#include <atomic>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <vector>

#include "game/ContainerUi.h"
#include "game/ReplyWait.h"
#include "modules/Module.h"

namespace tsukuyomi {

class ContainerRestock : public Module, public containerui::Listener {
public:
    static ContainerRestock& instance();

    const wchar_t* name() const override { return L"ContainerRestock"; }
    bool available() const override;

    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;
    void saveConfig(tsukuyomi::Json& section) const override;
    void onScansReady() override;
    void shutdown() override;

    void onPlayerViewUpdate();

    bool willRun(const void* ctrl) const;
    void deferClose();

    bool onSlotButton(std::uint32_t, int, const std::string&, int) override { return false; }
    void onScreenTick() override;
    void onScreenLost() override;
    void onScreenCreated(void* ctrl) override;

private:
    ContainerRestock() = default;

    enum ScreenMode { kClose = 0, kKeepOpen = 1 };
    std::atomic<int> m_screenMode{kClose};
    std::atomic<bool> m_shulkerOnly{false};
    bool closeAfter() const { return m_screenMode.load(std::memory_order_relaxed) == kClose; }

    enum class Phase { Idle, Waiting, Running, Closing, Finished };
    Phase m_phase = Phase::Idle;
    void* m_ctrl = nullptr;
    unsigned long long m_createdAt = 0;
    unsigned long long m_closingSince = 0;
    replywait::Mark m_createdMark{}, m_closingMark{};
    bool m_closeRequested = false;
    int m_clicks = 0;
    int m_pressed = 0;

    using SlotRef = std::pair<std::string, int>;
    enum class When { CursorEmpty, CursorHoldsSource, CursorNotEmpty };
    struct Press {
        SlotRef slot;
        containerui::Click kind = containerui::Click::Left;
        When when;
    };
    struct Op {
        bool active = false;
        int source = -1;
        std::string name;
        int aux = 0;
        std::uint64_t tagHash = 0;
        int carry = 0;
        std::vector<SlotRef> targets;
        std::vector<int> before;
        std::deque<Press> presses;
        bool aborted = false;
    };
    Op m_op;
    std::map<std::string, long long> m_taken;
    std::vector<SlotRef> m_stuck;
    unsigned m_said = 0;

    void reset();
    void prepare();
    bool isShulkerBox(unsigned long long age);
    void skip();
    void run();
    bool advanceOp();
    bool nextOp();
    void finish();
    std::vector<SlotRef> playerSlots() const;
    bool stackable(const void* a, const void* b) const;
    bool pendingPredictions() const;
    bool isStuck(const SlotRef& slot) const;

    std::mutex m_chatLock;
    std::vector<modtext::Text> m_chat;
    void say(modtext::Text chat);
};

}
