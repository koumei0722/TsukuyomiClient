#pragma once

#include <atomic>
#include <mutex>
#include <optional>
#include <mutex>
#include <cstddef>
#include <cstdint>

#include "modules/Module.h"

namespace tsukuyomi {

class OffhandSwap : public Module {
public:
    static OffhandSwap& instance();

    const wchar_t* name() const override { return L"OffhandSwap"; }
    bool available() const override;

    MenuItem buildMenu() override;

    void onScansReady() override;

    void onPlayerViewUpdate();

    void onAuthInputSent(void* packet);

    void onInventoryContent(const void* payload);

private:
    OffhandSwap() = default;

    struct StackView {
        void* vtable = nullptr;
        void* item = nullptr;
        std::int32_t netValue = 0;
        std::uint8_t count = 0;
        bool operator==(const StackView&) const = default;
    };

    struct Hands {
        void* holder = nullptr;
        void* container = nullptr;
        void* player = nullptr;
        std::byte* slots = nullptr;
        std::byte* offhand = nullptr;
        int selected = -1;
        StackView heldView;
        StackView offhandView;
    };

    bool resolve(void* holder, Hands& out) const;

    bool looksLikeInventory(std::byte* slots) const;

    bool readStack(const std::byte* stack, StackView& out) const;

    bool refusedForItem(const Hands& hands, const wchar_t*& why) const;

    bool swapHeld(const Hands& hands);

    static constexpr std::ptrdiff_t kPacketContainerIdOffset = 0x30;
    static constexpr std::size_t kPacketMinSize = 0xB8;

    static constexpr std::ptrdiff_t kAuthInputHighBits = 0x90;
    static constexpr std::uint64_t kSwapOffhandBit = 1ULL << (65 - 64);

    static constexpr int kSlotCount = 36;
    static constexpr int kHotbarSlots = 9;
    static constexpr std::ptrdiff_t kSlotStride = 0x98;

    static constexpr std::ptrdiff_t kSelectedSlotOffset = 0x10;
    static constexpr std::ptrdiff_t kContainerOffset = 0xB8;
    static constexpr std::ptrdiff_t kSlotsOffset = 0x198;
    static constexpr std::ptrdiff_t kPlayerOffset = 0x1B0;

    static constexpr std::ptrdiff_t kOffhandOffset = 0xDD0;
    static constexpr std::ptrdiff_t kMainhandOffset = 0xE68;

    static constexpr std::ptrdiff_t kStackItemOffset = 0x08;
    static constexpr std::ptrdiff_t kStackCountOffset = 0x22;
    static constexpr std::ptrdiff_t kStackNetValueOffset = 0x80;

    using CanSwapFn = bool(__fastcall*)(void* actor);
    CanSwapFn m_canSwap = nullptr;
    std::ptrdiff_t m_allowOffhandOffset = 0;

    struct Request {
        Hands hands;
        std::uint64_t world;
        unsigned long long at;
        bool takeOver;
    };
    std::mutex m_requestMutex;
    std::optional<Request> m_request;
    std::atomic<bool> m_waitForRecovery{false};
    std::atomic<bool> m_lastSwapBit{false};
    std::atomic<bool> m_suppressing{false};

    static constexpr unsigned long long kStaleRequestMs = 2000;

};

}
