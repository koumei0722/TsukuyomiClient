#include "game/GameData.h"
#include "game/BlockWrite.h"
#include "game/UiSound.h"

#include <Windows.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <initializer_list>

#include "core/Logger.h"
#include "hooks/HookManager.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

namespace tsukuyomi {

namespace {

using PlaySoundFn = void(__fastcall*)(void* self, const void* name, const void* position, float a,
                                      float b, bool c, const void* extra);

PlaySoundFn g_playSound = nullptr;

void __fastcall detourPlaySound(void* self, const void* name, const void* position, float a,
                                float b, bool c, const void* extra)
{
    UiSound::instance().onPlayed(self, name, position, a, b, c, extra);
    if (g_playSound != nullptr) {
        g_playSound(self, name, position, a, b, c, extra);
    }
}

struct SsoString {
    char buffer[16]{};
    std::uintptr_t size = 0;
    std::uintptr_t capacity = 15;
};

SsoString makeString(const char* text)
{
    SsoString out;
    size_t length = std::strlen(text);
    if (length > 15) {
        length = 15;
    }
    std::memcpy(out.buffer, text, length);
    out.size = length;
    return out;
}

std::ptrdiff_t findDisp32(const unsigned char* code, std::size_t length, std::initializer_list<unsigned char> prefix,
                          std::initializer_list<unsigned char> suffix, std::size_t from, std::size_t& at)
{
    const std::size_t total = prefix.size() + 4 + suffix.size();
    for (std::size_t i = from; i + total <= length; ++i) {
        if (!std::equal(prefix.begin(), prefix.end(), code + i)) continue;
        if (!std::equal(suffix.begin(), suffix.end(), code + i + prefix.size() + 4)) continue;
        std::int32_t disp = 0;
        std::memcpy(&disp, code + i + prefix.size(), sizeof(disp));
        if (disp < 0x100 || disp > 0x8000) continue;
        at = i;
        return disp;
    }
    return -1;
}

bool readSelfLayout(const void* function, std::ptrdiff_t& control, std::ptrdiff_t& player, std::ptrdiff_t& listener,
                    std::size_t& selfSize)
{
    unsigned char code[0x400]{};
    if (!memory::copyGuarded(function, code, sizeof(code))) return false;
    std::size_t at = 0, controlAt = 0, ignored = 0;
    listener = findDisp32(code, sizeof(code), {0x0F, 0x10, 0x89}, {}, 0, ignored);
    control = findDisp32(code, sizeof(code), {0x48, 0x8B, 0x81}, {0x48, 0x85, 0xC0}, 0, controlAt);
    player = control > 0 ? findDisp32(code, sizeof(code), {0x48, 0x8B, 0x8B}, {}, controlAt, at) : -1;
    const std::ptrdiff_t last = findDisp32(code, sizeof(code), {0x80, 0xBB}, {0x01}, 0, ignored);
    selfSize = last > 0 ? static_cast<std::size_t>(last) + 1 : 0;
    return listener > 0 && control > 0 && player > 0 && selfSize > 0 && control < player;
}

}

UiSound& UiSound::instance()
{
    static UiSound sound;
    return sound;
}

void UiSound::onScansReady()
{
    if (g_playSound != nullptr) {
        return;
    }
    void* const target = Scanner::instance().address(Target::PlaySound);
    if (target == nullptr) {
        log().warn(L"UiSound: the sound function was not found; the toggle will be silent");
        return;
    }
    if (!readSelfLayout(target, kControlBlock, kSoundPlayer, kListener, kSelfSize)) {
        kControlBlock = kSoundPlayer = kListener = 0;
        kSelfSize = 0;
        log().warn(L"UiSound: the sound function has an unexpected shape; the toggle will be silent");
        return;
    }
    HookManager::instance().create(target, reinterpret_cast<void*>(&detourPlaySound),
                                   reinterpret_cast<void**>(&g_playSound), L"PlaySound");
}

void UiSound::request()
{
    m_wanted.store(true, std::memory_order_relaxed);
}

bool UiSound::selfIsAlive(const void* self)
{
    if (self == nullptr || kSelfSize == 0 || !memory::isReadable(self, kSelfSize)) {
        return false;
    }
    const auto* const base = static_cast<const char*>(self);

    const void* control = nullptr;
    std::memcpy(&control, base + kControlBlock, sizeof(control));
    if (control == nullptr || !memory::isReadable(control, 1)) {
        return false;
    }
    unsigned char valid = 0;
    std::memcpy(&valid, control, sizeof(valid));
    if (valid == 0) {
        return false;
    }

    const void* player = nullptr;
    std::memcpy(&player, base + kSoundPlayer, sizeof(player));
    if (player == nullptr || !memory::isReadable(player, sizeof(void*))) {
        return false;
    }
    const void* vtable = nullptr;
    std::memcpy(&vtable, player, sizeof(vtable));
    if (vtable == nullptr || !memory::isReadable(vtable, 0x18) || !memory::inGameModule(vtable)) {
        return false;
    }
    return true;
}

void UiSound::onPlayed(void* self, const void* name, const void* position, float a, float b,
                       bool c, const void* extra)
{
    (void)name;
    void* const player = GameData::instance().player();
    if (self == nullptr || !player) {
        return;
    }

    std::lock_guard lock(m_lock);
    const auto world = blockwrite::worldGeneration();
    void* const before = m_self;
    if (world != m_world || m_player != player || before != self) m_ready.store(false);
    m_player = player;
    m_world = world;
    m_self = self;
    if (before != self) {
        static std::atomic<int> said{0};
        if (said.fetch_add(1, std::memory_order_relaxed) < 8) {
            log().info(L"UiSound: remembered how the game plays a sound ({:#x} <- {:#x})",
                       reinterpret_cast<std::uintptr_t>(self),
                       reinterpret_cast<std::uintptr_t>(before));
        }
    }

    if (m_ready.load(std::memory_order_acquire)) {
        return;
    }
    if (position == nullptr || extra == nullptr || !memory::isReadable(position, sizeof(m_position))
        || !memory::isReadable(extra, sizeof(m_extra))) {
        return;
    }
    std::memcpy(m_position, position, sizeof(m_position));
    std::memcpy(m_extra, extra, sizeof(m_extra));
    m_a = a;
    m_b = b;
    m_c = c;
    m_ready.store(true, std::memory_order_release);
}

void UiSound::pump()
{
    if (!m_wanted.exchange(false, std::memory_order_relaxed)) {
        return;
    }
    std::unique_lock lock(m_lock);
    if (m_world != blockwrite::worldGeneration() || m_player != GameData::instance().player()) {
        m_ready.store(false);
        m_self = nullptr;
        return;
    }
    if (g_playSound == nullptr || !m_ready.load(std::memory_order_acquire)) {
        return;
    }
    void* const self = m_self;
    if (!selfIsAlive(self)) {
        m_self = nullptr;
        m_ready.store(false);
        static std::atomic<int> said{0};
        if (self != nullptr && said.fetch_add(1, std::memory_order_relaxed) < 8) {
            log().info(L"UiSound: the remembered sound source ({:#x}) is gone; it will be "
                       L"learned again the next time the game plays one",
                       reinterpret_cast<std::uintptr_t>(self));
        }
        return;
    }
    alignas(16) unsigned char position[16]{};
    std::memcpy(position, m_position, sizeof(position));
    std::memcpy(position, static_cast<const char*>(self) + kListener, sizeof(float) * 3);

    const SsoString name = makeString("random.click");
    alignas(16) unsigned char extra[sizeof(m_extra)];
    std::memcpy(extra, m_extra, sizeof(extra));
    const float a = m_a, b = m_b;
    const bool c = m_c;
    lock.unlock();
    g_playSound(self, &name, position, a, b, c, extra);
}

}
