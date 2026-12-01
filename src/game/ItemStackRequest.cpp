#include "game/ItemStackRequest.h"
#include <format>
#include <atomic>
#include "core/Notice.h"

#include <Windows.h>

#include <cstring>

#include "core/Logger.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

namespace tsukuyomi {

namespace {

int accessViolationFilter(unsigned long code)
{
    return (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR)
               ? EXCEPTION_EXECUTE_HANDLER
               : EXCEPTION_CONTINUE_SEARCH;
}

bool readPointerGuarded(const void* address, void*& value)
{
    __try {
        value = *static_cast<void* const*>(address);
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        return false;
    }
}

bool readBytesGuarded(const void* address, void* out, std::size_t size)
{
    __try {
        std::memcpy(out, address, size);
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        return false;
    }
}

bool writeBytesGuarded(void* address, const void* in, std::size_t size)
{
    __try {
        std::memcpy(address, in, size);
        return true;
    } __except (accessViolationFilter(GetExceptionCode())) {
        return false;
    }
}

struct ModuleRange {
    const std::byte* base = nullptr;
    std::size_t size = 0;

    bool contains(const void* address) const
    {
        const auto* const value = static_cast<const std::byte*>(address);
        return base != nullptr && value >= base && value < base + size;
    }
};

const ModuleRange& mainModule()
{
    static const ModuleRange range = [] {
        ModuleRange result;
        const auto* const base = reinterpret_cast<const std::byte*>(GetModuleHandleW(nullptr));
        if (base == nullptr) {
            return result;
        }
        const auto* const dos = reinterpret_cast<const IMAGE_DOS_HEADER*>(base);
        if (dos->e_magic != IMAGE_DOS_SIGNATURE) {
            return result;
        }
        const auto* const nt = reinterpret_cast<const IMAGE_NT_HEADERS64*>(base + dos->e_lfanew);
        if (nt->Signature != IMAGE_NT_SIGNATURE) {
            return result;
        }
        result.base = base;
        result.size = nt->OptionalHeader.SizeOfImage;
        return result;
    }();
    return range;
}

}

ItemStackRequest& ItemStackRequest::instance()
{
    static ItemStackRequest object;
    return object;
}

int ItemStackRequest::packetId(void* packet)
{
    void** vtable = nullptr;
    if (!memory::plausiblePointer(packet) || !readBytesGuarded(packet, &vtable, sizeof(vtable))
        || !memory::inGameModule(vtable)) {
        return -1;
    }
    void* getIdAt = nullptr;
    if (!readBytesGuarded(vtable + kGetIdVtableIndex, &getIdAt, sizeof(getIdAt))
        || !memory::inGameModule(getIdAt)) {
        return -1;
    }
    using GetIdFn = int(__fastcall*)(void*);
    return reinterpret_cast<GetIdFn>(getIdAt)(packet);
}

void ItemStackRequest::observePacket(void* packet)
{
    if (packetId(packet) == kInteractPacketId && memory::isReadable(packet, kInteractPacketSize)) {
        const auto* const bytes = static_cast<const std::uint8_t*>(packet);
        if (bytes[kInteractActionOffset] == kInteractOpenInventory) {
            m_inventoryOpenSends.fetch_add(1, std::memory_order_acq_rel);
        }
    }
}

std::byte* ItemStackRequest::findContainerOpenHandle()
{
    return findPacketHandle(Scanner::instance().address(Target::ContainerOpenGetId),
                            L"container-open", kHandleVtableOffset);
}

std::byte* ItemStackRequest::findInventoryContentReader()
{
    return findPacketHandle(Scanner::instance().address(Target::InventoryContentGetId),
                            L"inventory-content reader", kReadVtableOffset);
}

std::byte* ItemStackRequest::findPacketHandle(std::byte* getId, const wchar_t* what,
                                              std::ptrdiff_t vtableOffset)
{
    if (getId == nullptr) {
        return nullptr;
    }

    static constexpr char kDigits[] = "0123456789ABCDEF";
    const auto value = reinterpret_cast<std::uintptr_t>(getId);
    char text[8 * 3];
    for (int i = 0; i < 8; ++i) {
        const auto byte = static_cast<unsigned>((value >> (i * 8)) & 0xFF);
        text[i * 3] = kDigits[byte >> 4];
        text[i * 3 + 1] = kDigits[byte & 0xF];
        text[i * 3 + 2] = ' ';
    }
    const ScanHit hit = scanMainModule(std::string_view(text, sizeof(text) - 1), ".rdata");
    if (hit.count != 1) {
        {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) notice::failOnce("ItemStackRequest.couldNotPinDownTheVtableMatches", std::format(L"ItemStackRequest: could not pin down the {} vtable ({} matches)", what,
                   hit.count), "Inventory requests stopped: a request type could not be found");
        }
        return nullptr;
    }

    std::byte* const vtable = hit.address - sizeof(void*);
    void* handle = nullptr;
    if (!readPointerGuarded(vtable + vtableOffset, handle) || handle == nullptr) {
        return nullptr;
    }
    if (!mainModule().contains(handle)) {
        return nullptr;
    }
    return static_cast<std::byte*>(handle);
}

bool ItemStackRequest::captureOpenShell(const void* packet, std::byte* shell)
{
    return packet != nullptr && shell != nullptr
           && readBytesGuarded(static_cast<const std::byte*>(packet) + kOpenShellOffset, shell,
                               kOpenShellBytes);
}

bool ItemStackRequest::readOpenKind(const void* packet, const void* result, int& windowId, int& type, bool& isInventory)
{
    std::byte tag{};
    std::uint8_t head[2]{};
    if (packet == nullptr || result == nullptr
        || !readBytesGuarded(static_cast<const std::byte*>(result) + kOpenResultTagOffset, &tag, 1)
        || !readBytesGuarded(static_cast<const std::byte*>(packet) + kOpenShellOffset, head, sizeof(head))) {
        return false;
    }
    windowId = head[0];
    type = static_cast<std::int8_t>(head[1]);
    isInventory = tag != std::byte{0} && type == kContainerTypeInventory;
    return true;
}

bool ItemStackRequest::restoreOpenShell(void* packet, const std::byte* shell)
{
    return packet != nullptr && shell != nullptr
           && writeBytesGuarded(static_cast<std::byte*>(packet) + kOpenShellOffset, shell, kOpenShellBytes);
}

}
