#pragma once

#include <Windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <vector>

#include "game/GameData.h"
#include "game/LookPlacement.h"
#include "memory/Patch.h"
#include "modules/Module.h"

namespace tsukuyomi {

class FreeCamera : public Module {
public:
    static FreeCamera& instance();

    const wchar_t* name() const override { return L"FreeCamera"; }
    bool available() const override;

    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;
    void saveConfig(tsukuyomi::Json& section) const override;

    void onScansReady() override;
    void shutdown() override;

    bool active() const { return m_active.load(std::memory_order_acquire); }

public:

    void onCameraWrite(void* cameraBase, void* frame);

    void onPlayerViewUpdate();

    bool freezesAim() const { return active() || m_look.load(std::memory_order_acquire) != kLookIdle; }

    bool blocksHotbarScroll() const;

    bool blocksDismount() const;

    void onMoveInput(void* input);

    void onMoveIntent(void* out, void* input);

    void onInputGatherBefore(void* out);
    void onInputGather(void* out, void* src);

    void setKeyInputFound(bool found) { m_keyInputFound.store(found, std::memory_order_release); }

    bool intentFresh() const;

    bool freezeViewVector(float* out);

    static constexpr ptrdiff_t kTrampolineOffset = 0x0C;

protected:
    void onEnabledChanged(bool enabled) override;
    void onUpdate() override;

private:
    FreeCamera() = default;

    void setActive(bool value);

    Hotkey m_cameraKey;
    std::atomic<bool> m_active{false};

    void freezeBody(bool on);

    Hotkey m_lookKey;
    static constexpr int kLookIdle = 0;
    static constexpr int kLookHolding = 1;
    static constexpr int kLookReleasing = 2;
    std::atomic<int> m_look{kLookIdle};
    std::mutex m_lookSnapshotMutex;
    std::atomic<bool> m_lookSnapWanted{false};
    std::atomic<bool> m_lookSnapped{false};
    bool m_lookPerspective = false;
    std::atomic<bool> m_lookRestored{false};
    GameData::Moment m_lookReleasedAt{};
    static constexpr unsigned long long kLookRestoreTimeoutMs = 300;
    static constexpr std::uint64_t kLookRestoreTimeoutFrames = 10;
    void updateLook();
    void takeLookSnapshot(void* frame);
    bool restoreLookSnapshot(void* frame);

    int m_ctxOffset = -1;

    struct LookSnapshot {
        std::uintptr_t registry = 0;
        std::uint32_t id = 0;
        bool hasDirect = false;
        bool hasOrbit = false;
        std::byte direct[0x14]{};
        std::byte orbit[0x18]{};
    };
    LookSnapshot m_lookSnap;
    bool m_lookSnapValid = false;

    static constexpr ptrdiff_t kCameraX = 0x48;
    static constexpr ptrdiff_t kCameraY = 0x4c;
    static constexpr ptrdiff_t kCameraZ = 0x50;

    static constexpr ptrdiff_t kCameraQuat = 0x38;

    static constexpr ptrdiff_t kWriteX = 0x11;
    static constexpr ptrdiff_t kWriteY = 0x1B;
    static constexpr ptrdiff_t kWriteZ = 0x25;
    static constexpr size_t kWriteSize = 5;

    static constexpr ptrdiff_t kWriteYaw = 0x1F;
    static constexpr ptrdiff_t kWriteYawFollow = 0xA0;
    static constexpr size_t kWriteYawSize = 4;
    static constexpr size_t kWriteYawFollowSize = 6;

    static constexpr ptrdiff_t kWriteHeadPacked = 0x09;
    static constexpr size_t kWriteHeadPackedSize = 4;
    static constexpr ptrdiff_t kWriteHeadAlt = 0xF1;
    static constexpr size_t kWriteHeadAltSize = 5;
    static constexpr ptrdiff_t kWriteHeadAltPair = 0xF6;
    static constexpr size_t kWriteHeadAltPairSize = 6;

    static constexpr ptrdiff_t kWriteHead = 0x09;
    static constexpr size_t kWriteHeadSize = 5;
    static constexpr ptrdiff_t kWriteHeadPair = 0x0E;
    static constexpr size_t kWriteHeadInputPairSize = 6;

    static constexpr std::byte kThirdPersonBack{1};

    static constexpr float kDefaultSpeed = 0.0625f;

    static constexpr float kMinSpeed = 0.03125f;
    static constexpr float kMaxSpeed = 1.0f;

    static constexpr float kNoMovement = 360.0f;
    bool directionHeld() const;
    static constexpr int kStaleIntentNotice = 120;
    int m_staleIntentFrames = 0;

    static float cameraYaw(const float* quat);

    enum class MoveKey {
        Forward,
        Back,
        Left,
        Right,
        Up,
        Down,
        Fast,
        Count,
    };

    static constexpr size_t kMoveKeyCount = static_cast<size_t>(MoveKey::Count);

    bool held(MoveKey key) const;

    static constexpr std::uint32_t kRawJumpBit = 1u << 7;
    static constexpr std::uint32_t kRawSneakBit = 1u << 0;
    static constexpr std::uint64_t kRawHoldGraceInputs = 3;
    static constexpr unsigned long long kRawHoldCapMs = 1000;

    std::atomic<float> m_intentStrafe{0.0f};
    std::atomic<float> m_intentForward{0.0f};
    lookplace::InputStamp m_intentAt;

    std::atomic<bool> m_keyInputFound{false};
    std::atomic<unsigned long> m_keyThread{0};
    static constexpr std::uint64_t kIntentFreshInputs = 2;
    static constexpr unsigned long long kIntentCapMs = 1000;

    std::atomic<float> m_speed{kDefaultSpeed};

    Patch m_patchX;
    Patch m_patchY;
    Patch m_patchZ;

    Patch m_patchYaw;
    Patch m_patchYawFollow;

    Patch m_patchHead;
    Patch m_patchHeadAlt;
    Patch m_patchHeadAltPair;
    Patch m_patchHeadInput;
    Patch m_patchHeadInputPair;

    Patch m_patchPerspective;

    std::atomic<bool> m_vehicleLook{true};
    Patch m_patchVehicleOrbit;
    Patch m_patchVehicleLook;
    Patch m_patchVehicleOrbitLimit;
    Patch m_patchVehicleOrbitClamp;
    Patch m_patchVehicleLookLimit;
    Patch m_patchVehicleLookClamp;
    void syncVehicleLook();
    static constexpr ptrdiff_t kVehicleOrbitStore = 0xE7;
    static constexpr ptrdiff_t kVehicleLookStore = 0xFB;
    static constexpr size_t kVehicleOrbitStoreSize = 5;
    static constexpr size_t kVehicleLookStoreSize = 6;
    static constexpr ptrdiff_t kVehicleOrbitLimit = 0x78;
    static constexpr ptrdiff_t kVehicleOrbitClamp = 0x7D;
    static constexpr ptrdiff_t kVehicleLookLimit = 0xAF;
    static constexpr ptrdiff_t kVehicleLookClamp = 0xBE;

    int m_dismountButton = -1;
    std::atomic<bool> m_scrollSpeed{true};
    int m_wheelLeftButton = -1;
    int m_wheelRightButton = -1;
    int m_spectatorWheelLeftButton = -1;
    int m_spectatorWheelRightButton = -1;
    std::uint64_t m_wheelLeftSeen = 0;
    std::uint64_t m_wheelRightSeen = 0;
    void updateWheel();
    static constexpr float kSpeedStep = 0.03125f;
    static constexpr unsigned long long kSpeedShownMs = 1500;
    std::atomic<unsigned long long> m_speedChangedAt{0};

    int m_moveButtons[kMoveKeyCount]{-1, -1, -1, -1, -1, -1, -1};
    lookplace::InputStamp m_rawSeen[kMoveKeyCount]{};

    float m_frozenView[3]{};
    bool m_hasFrozenView = false;

    float m_x = 0.0f;
    float m_y = 0.0f;
    float m_z = 0.0f;
    bool m_synced = false;

    std::atomic<bool> m_showCoords{true};
    std::atomic<float> m_shownX{0.0f};
    std::atomic<float> m_shownY{0.0f};
    std::atomic<float> m_shownZ{0.0f};
    std::atomic<float> m_shownYaw{0.0f};
    std::atomic<bool> m_shownValid{false};
    std::string m_lastBar;
    unsigned long long m_lastBarAt = 0;
    bool m_barShown = false;
    static constexpr unsigned long long kBarRefreshMs = 1000;
    static constexpr unsigned long long kBarMinIntervalMs = 50;
};

}
