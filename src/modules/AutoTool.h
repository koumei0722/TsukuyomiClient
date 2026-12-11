#pragma once
#include "core/ShutdownGate.h"

#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <mutex>

#include "modules/Module.h"

namespace tsukuyomi {

class AutoTool : public Module {
public:
    static AutoTool& instance();

    const wchar_t* name() const override { return L"AutoTool"; }
    bool available() const override;

    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;
    void saveConfig(tsukuyomi::Json& section) const override;

    void onScansReady() override;
    void shutdown() override;

    static void* playerOfHolder(void* holder);

    bool attackSwitch() const { return m_attackSwitch.load(std::memory_order_relaxed); }
    bool preferSilkTouch() const { return m_preferSilkTouch.load(std::memory_order_relaxed); }

    float onGetDestroySpeed(void* rcx, void* rdx, void* r8, void* r9);
    void onSetSelectedSlot(void* rcx, void* rdx, void* r8, void* r9);

    bool onAttack(void* gameMode, void* target, bool direct, const void* hitPos);
    bool onSendTransaction(void* player, void** transaction);

    void onPlayerViewUpdate();
    bool selectHotbarSlot(int slot);
    int selectedSlotAnnounced() const;

protected:
    void onEnabledChanged(bool enabled) override;
    void onUpdate() override;

private:
    AutoTool() = default;

    using Clock = std::chrono::steady_clock;

    struct Owner {
        void* holder = nullptr;
        std::byte* slots = nullptr;
        int slot = -1;
    };

    void restoreSlot();

    bool applySlot(void* owner, void* twin, int slot);

    void trackHolder(void* holder);
    void forgetHolder(void* holder);
    std::size_t snapshotHolders(void** out, std::size_t capacity);

    static bool resolveSlots(void* holder, std::byte*& slots, bool* faulted = nullptr);
    bool canTellLive() const;
    bool holderIsLive(void* holder, int* side = nullptr) const;
    bool speedQueryIsForeign(void* context);
    std::byte* contextPlayer(void* context, int* side = nullptr) const;
    static bool readServerNetIds(const std::byte* slots, std::int32_t* out);

    bool findOwner(void* item, Owner& out);

    static bool looksLikeSlotArray(const std::byte* slotZero, bool* faulted = nullptr);

    static constexpr ptrdiff_t kContainerOffset = 0xB8;
    static constexpr ptrdiff_t kSlotsOffset = 0x198;
    static constexpr ptrdiff_t kContainerPlayerOffset = 0x1B0;

    static constexpr ptrdiff_t kItemOffset = 0x08;
    static constexpr ptrdiff_t kCountOffset = 0x22;
    static constexpr ptrdiff_t kNetValueOffset = 0x80;
    static constexpr ptrdiff_t kNetTagOffset = 0x90;
    static constexpr int kInventorySlots = 36;
    static constexpr ptrdiff_t kContextPlayerOffset = 0x08;

    static constexpr ptrdiff_t kItemPointerOffset = 0x10;

    static constexpr int kIdleRestoreMs = 250;

    static constexpr std::size_t kHolderSlots = 16;
    void noteOwnerOnce(void* holder, std::size_t seen);
    void* m_ownerLogged[4] = {};

    struct Tracked {
        void* holder = nullptr;
        unsigned long long seenAt = 0;
    };
    std::mutex m_holdersMutex;
    Tracked m_holders[kHolderSlots];
    unsigned long long m_holderSeq = 0;
    std::atomic<void*> m_owner{nullptr};
    std::atomic<void*> m_ownClient{nullptr};
    std::atomic<int> m_ownerLogs{0};
    static constexpr int kUnresolvedNotice = 600;
    std::atomic<int> m_unresolvedStreak{0};

    std::atomic<Clock::rep> m_lastSpeedQuery{0};

    std::atomic<bool> m_restoreWanted{false};

    ShutdownGate m_switchGate;
    std::atomic<int> m_unloadStage{0};

    struct Switch {
        void* owner = nullptr;
        void* twin = nullptr;
        int originalSlot = -1;
    };
    static constexpr std::size_t kSwitchSlots = 4;

    std::mutex m_stateMutex;
    Switch m_switches[kSwitchSlots];

    bool hasSwitchFor(void* owner);
    bool anySwitched();

    struct AttackApi {
        void* damageCalc = nullptr;
        std::ptrdiff_t inventory = -1;
        std::ptrdiff_t announced = -1;
        const void* localPlayerVtable = nullptr;
        bool ready = false;
    };
    AttackApi m_attack;
    void resolveAttack();
    bool callAttackHoldingIfUnannounced(void* gameMode, void* target, bool direct, const void* hitPos, void* player,
                                        std::byte* inv);

    static thread_local bool t_holdAttackTx;
    static thread_local void* t_holdPlayer;
    struct Held {
        void* tx = nullptr;
        void* player = nullptr;
        int slot = -1;
        unsigned long long atMs = 0;
        std::uint64_t atInput = 0;
    };
    static constexpr std::size_t kMaxHeld = 8;
    Held m_held[kMaxHeld];
    std::size_t m_heldCount = 0;
    int m_attackButton = -1;
    void flushHeld(bool dropAll);
    std::atomic<unsigned long long> m_lastAttackMs{0};
    std::atomic<void*> m_attackOwner{nullptr};
    std::atomic<int> m_attackSlot{-1};
    static constexpr unsigned long long kAttackRestoreMs = kIdleRestoreMs;
    bool attackedRecently() const;
    static constexpr unsigned long long kHeldTimeoutMs = 500;
    static constexpr std::uint64_t kHeldTimeoutInputs = 10;
    static constexpr unsigned long long kHeldCapMs = 3000;
    std::atomic<int> m_attackLogs{0};
    static constexpr bool kDefaultAttackSwitch = true;
    std::atomic<bool> m_attackSwitch{kDefaultAttackSwitch};
    static constexpr bool kDefaultPreferSilkTouch = false;
    std::atomic<bool> m_preferSilkTouch{kDefaultPreferSilkTouch};
};

}
