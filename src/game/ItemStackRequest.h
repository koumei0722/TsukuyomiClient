#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>

namespace tsukuyomi {

class ItemStackRequest {
public:
    static ItemStackRequest& instance();

    void observePacket(void* packet);
    static int packetId(void* packet);

    static std::byte* findContainerOpenHandle();
    static std::byte* findInventoryContentReader();

    bool captureOpenShell(const void* packet, std::byte* shell);
    static bool readOpenKind(const void* packet, const void* result, int& windowId, int& type, bool& isInventory);
    static bool restoreOpenShell(void* packet, const std::byte* shell);
    static constexpr std::ptrdiff_t kOpenShellOffset = 0x30;
    static constexpr std::size_t kOpenShellBytes = 0x18;
    static constexpr int kContainerTypeInventory = -1;

    unsigned inventoryOpenSends() const
    {
        return m_inventoryOpenSends.load(std::memory_order_acquire);
    }

private:
    ItemStackRequest() = default;
    static std::byte* findPacketHandle(std::byte* getId, const wchar_t* what,
                                       std::ptrdiff_t vtableOffset);
    std::atomic<unsigned> m_inventoryOpenSends{0};

    static constexpr std::ptrdiff_t kOpenResultTagOffset = 0x40;
    static constexpr std::ptrdiff_t kHandleVtableOffset = 0x48;
    static constexpr std::ptrdiff_t kReadVtableOffset = 0x80;
    static constexpr int kGetIdVtableIndex = 1;
    static constexpr int kInteractPacketId = 33;
    static constexpr std::size_t kInteractPacketSize = 0x40;
    static constexpr std::size_t kInteractActionOffset = 0x30;
    static constexpr std::uint8_t kInteractOpenInventory = 6;
};

}
