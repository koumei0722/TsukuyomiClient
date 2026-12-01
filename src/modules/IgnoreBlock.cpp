#include "modules/IgnoreBlock.h"

#include "core/Logger.h"
#include "core/Notice.h"
#include "game/BlockRegistry.h"
#include "game/BlockWrite.h"
#include "input/GameButtons.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"

#include <Windows.h>

#include <atomic>
#include <format>
#include <utility>

namespace tsukuyomi {

namespace {

using SetBlockFn = bool(__fastcall*)(void* region, const std::int32_t* pos, const void* block, std::int32_t layer,
                                     std::int32_t updateFlags, void* actor);

constexpr std::int32_t kUpdateFlags = 3;

__declspec(noinline) bool setBlockRaw(SetBlockFn fn, void* region, const std::int32_t* pos, const void* block,
                                      std::int32_t layer, DWORD& code)
{
    __try {
        fn(region, pos, block, layer, kUpdateFlags, nullptr);
        return true;
    } __except (code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

}

IgnoreBlock& IgnoreBlock::instance()
{
    static IgnoreBlock module;
    return module;
}

bool IgnoreBlock::available() const
{
    return Scanner::instance().found(Target::BlockSourceSetBlock) && Scanner::instance().found(Target::BuildBlock)
           && m_useButton >= 0;
}

void IgnoreBlock::onScansReady()
{
    m_useButton = GameButtons::instance().watchButton(gamebuttonlogic::button::buildOrInteract);
    if (m_useButton < 0) do {
        static std::atomic_bool nbTold{false};
        if (!nbTold.exchange(true)) {
            notice::failOnce("IgnoreBlock.failure60", L"IgnoreBlock: the use button cannot be watched; the module is unavailable", "IgnoreBlock: the use button cannot be watched; the module is unavailable");
        }
    } while (false);
}

bool IgnoreBlock::onBuildBlock(const void* blockPos, bool& handled)
{
    handled = false;
    if (!enabled() || !available() || m_ignoreKey.empty() || !m_ignoreKey.isDown()) return false;
    handled = true;
    if (!m_armed.load(std::memory_order_acquire)) return false;
    std::array<std::int32_t, 3> pos{};
    if (blockPos == nullptr || !memory::copyGuarded(blockPos, pos.data(), sizeof(std::int32_t) * 3)) return false;
    m_armed.store(false, std::memory_order_release);
    std::lock_guard<std::mutex> guard(m_lock);
    m_pending.push_back({pos, blockwrite::regionGeneration()});
    return false;
}

void IgnoreBlock::onPlayerViewUpdate()
{
    if (m_useButton >= 0 && !GameButtons::instance().buttonHeld(m_useButton)) m_armed.store(true, std::memory_order_release);
    std::vector<Pending> pending;
    {
        std::lock_guard<std::mutex> guard(m_lock);
        if (m_pending.empty()) return;
        pending.swap(m_pending);
    }
    if (!enabled()) return;
    const auto setBlock = Scanner::instance().addressAs<SetBlockFn>(Target::BlockSourceSetBlock);
    void* const region = blockwrite::renderRegion();
    blocks::Table table;
    const void* air = nullptr;
    if (blocks::resolve({"minecraft:air"}, table)) {
        const auto found = table.find("minecraft:air");
        air = found != table.end() ? found->second : nullptr;
    }
    if (setBlock == nullptr || region == nullptr || !blockwrite::regionIsAlive(region) || air == nullptr) {
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("IgnoreBlock.notice99", std::format(L"IgnoreBlock: the client's chunks or the air block are not available; {} press(es) dropped",
                   pending.size()), "IgnoreBlock: the client's chunks or the air block are not available; the presses were dropped");
            }
        } while (false);
        return;
    }
    static std::atomic<int> logged{0};
    for (const auto& [pos, generation] : pending) {
        if (generation != blockwrite::regionGeneration()) continue;
        const void* extra = nullptr;
        const bool hasExtra = blockwrite::readWorldExtraAt(pos[0], pos[1], pos[2], extra) && extra != nullptr && extra != air;
        DWORD code = 0;
        bool ok = setBlockRaw(setBlock, region, pos.data(), air, 0, code);
        if (ok && hasExtra) ok = setBlockRaw(setBlock, region, pos.data(), air, 1, code);
        if (!ok) {
            notice::failOnce("IgnoreBlock.setBlock",
                             std::format(L"IgnoreBlock: BlockSource::setBlock faulted at ({}, {}, {}) (exception {:08X})",
                                         pos[0], pos[1], pos[2], code),
                             "IgnoreBlock failed: writing air into the client's chunk faulted");
            return;
        }
        if (logged.fetch_add(1, std::memory_order_relaxed) < 8) {
            log().info(L"IgnoreBlock: ({}, {}, {}) is air on this client only{}", pos[0], pos[1], pos[2],
                       hasExtra ? L" (with its second layer)" : L"");
        }
    }
}

MenuItem IgnoreBlock::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(toggleKeyItem());
    children.push_back(menu::keybind(
        L"Ignore key", [this] { return m_ignoreKey.combo(); },
        [this](std::vector<int> combo) {
            m_ignoreKey.set(std::move(combo));
            log().info(L"IgnoreBlock: ignore key set to {}", m_ignoreKey.name());
        },
        {}));
    bindPad(children.back(), m_ignoreKey);

    MenuItem item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

void IgnoreBlock::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    m_ignoreKey.set(readConfigKeys(section, "ignoreKeys"));
}

void IgnoreBlock::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    section["ignoreKeys"] = m_ignoreKey.combo();
}

}
