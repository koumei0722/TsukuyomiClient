#include "game/GameScreen.h"

#include "hooks/Detours.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include "memory/Signatures.h"

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace tsukuyomi::gamescreen {
namespace {

std::atomic<std::int32_t> g_guiDataField{0};
std::atomic<std::int32_t> g_sizeField{0};

bool resolve(std::int32_t& guiDataField, std::int32_t& sizeField)
{
    guiDataField = g_guiDataField.load(std::memory_order_acquire);
    sizeField = g_sizeField.load(std::memory_order_acquire);
    if (guiDataField != 0 && sizeField != 0) return true;
    const Scanner& scanner = Scanner::instance();
    const std::byte* const guiSite = scanner.address(Target::GuiDataFieldSite);
    const std::byte* const sizeSite = scanner.address(Target::GuiDataScreenSizeSite);
    std::int32_t field = 0;
    std::int8_t size = 0;
    if (guiSite == nullptr || sizeSite == nullptr
        || !memory::copyGuarded(guiSite + 3, &field, sizeof(field))
        || !memory::copyGuarded(sizeSite + 3, &size, sizeof(size))) return false;
    if (field <= 0 || field > 0x10000 || field % 8 != 0 || size <= 0 || size % 4 != 0) return false;
    g_guiDataField.store(field, std::memory_order_release);
    g_sizeField.store(size, std::memory_order_release);
    guiDataField = field;
    sizeField = size;
    return true;
}

}

bool pixelSize(float& width, float& height)
{
    std::int32_t guiDataField = 0;
    std::int32_t sizeField = 0;
    const auto* const client = static_cast<const std::byte*>(hooks::gameClientInstance());
    if (client == nullptr || !resolve(guiDataField, sizeField)) return false;
    const std::byte* guiData = nullptr;
    float size[2] = {};
    if (!memory::copyGuarded(client + guiDataField, &guiData, sizeof(guiData)) || guiData == nullptr
        || !memory::copyGuarded(guiData + sizeField, size, sizeof(size))) return false;
    if (!std::isfinite(size[0]) || !std::isfinite(size[1]) || size[0] < 1.0F || size[1] < 1.0F
        || size[0] > 32768.0F || size[1] > 32768.0F) return false;
    width = size[0];
    height = size[1];
    return true;
}

}
