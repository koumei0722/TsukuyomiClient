#include "modules/ContainerRestock.h"

#include "bot/ContainerScreen.h"
#include "config/Config.h"
#include "config/WriteSwitches.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "core/Strings.h"
#include "game/ClientChat.h"
#include "game/GameData.h"
#include "hooks/Detours.h"
#include "modules/ContainerRestockLogic.h"
#include "modules/MaterialCollector.h"
#include "ui/Menu.h"

#include <Windows.h>

#include <algorithm>
#include <format>

namespace tsukuyomi {

namespace {
namespace cui = containerui;
namespace logic = containerrestock;

constexpr int kClicksPerTick = 16;
constexpr unsigned long long kContentWaitMs = 500;
constexpr unsigned long long kContentApplyMs = 100;
constexpr unsigned long long kContentBeforeScreenMs = 2000;
constexpr unsigned long long kNoStorageGiveUpMs = 1000;
constexpr unsigned long long kTypeGiveUpMs = 1000;
constexpr std::uint8_t kShulkerBoxType = 0x19;
constexpr unsigned long long kCloseWaitMs = 1500;
constexpr unsigned kMaxLogs = 64;
constexpr const char* kStorage = "container_items";

std::string shortName(const std::string& name)
{
    const auto colon = name.find(':');
    return colon == std::string::npos ? name : name.substr(colon + 1);
}

bool emptyStack(const void* stack)
{
    return stack == nullptr || cui::isEmpty(stack);
}

bool hasContents(const void* stack)
{
    int used = 0;
    int total = 0;
    return cui::nbtContents(stack, used, total) && total > 0;
}
}

ContainerRestock& ContainerRestock::instance()
{
    static ContainerRestock module;
    return module;
}

bool ContainerRestock::available() const
{
    return cui::available();
}

MenuItem ContainerRestock::buildMenu()
{
    std::vector<MenuItem> children;
    children.push_back(enabledItem());
    children.push_back(toggleKeyItem());
    children.push_back(menu::choice(
        L"Screen", {L"Close", L"Keep open"}, [this] { return m_screenMode.load(std::memory_order_relaxed); },
        [this](int value) { m_screenMode.store(value == kKeepOpen ? kKeepOpen : kClose, std::memory_order_relaxed); }));
    children.push_back(menu::toggle(
        L"Shulker boxes only", [this] { return m_shulkerOnly.load(std::memory_order_relaxed); },
        [this] { m_shulkerOnly.store(!m_shulkerOnly.load(std::memory_order_relaxed), std::memory_order_relaxed); }));
    MenuItem item = menu::submenu(name(), std::move(children));
    item.available = [this] { return available(); };
    item.isOn = [this] { return enabled(); };
    return item;
}

void ContainerRestock::loadConfig(const tsukuyomi::Json& section)
{
    Module::loadConfig(section);
    const int mode = Config::getInt(section, "screen", kClose);
    m_screenMode.store(mode == kKeepOpen ? kKeepOpen : kClose, std::memory_order_relaxed);
    m_shulkerOnly.store(Config::getBool(section, "shulkerOnly", false), std::memory_order_relaxed);
}

void ContainerRestock::saveConfig(tsukuyomi::Json& section) const
{
    Module::saveConfig(section);
    section["screen"] = m_screenMode.load(std::memory_order_relaxed);
    section["shulkerOnly"] = m_shulkerOnly.load(std::memory_order_relaxed);
}

void ContainerRestock::onScansReady()
{
    cui::onScansReady();
    cui::addObserver(this);
}

void ContainerRestock::shutdown()
{
    cui::removeObserver(this);
}

void ContainerRestock::onPlayerViewUpdate()
{
    std::vector<modtext::Text> lines;
    {
        const std::lock_guard lock(m_chatLock);
        lines.swap(m_chat);
    }
    for (const auto& line : lines) clientchat::printLocal(clientchat::kChatPrefix + line.resolve());
}

void ContainerRestock::say(modtext::Text chat)
{
    const std::lock_guard lock(m_chatLock);
    if (m_chat.size() < 8) m_chat.push_back(std::move(chat));
}

void ContainerRestock::reset()
{
    m_phase = Phase::Idle;
    m_ctrl = nullptr;
    m_closeRequested = false;
    m_op = Op{};
    m_taken.clear();
    m_stuck.clear();
    m_pressed = 0;
}

bool ContainerRestock::willRun(const void* ctrl) const
{
    return ctrl != nullptr && ctrl == m_ctrl && (m_phase == Phase::Waiting || m_phase == Phase::Running);
}

void ContainerRestock::deferClose()
{
    m_closeRequested = true;
    m_closingSince = GetTickCount64();
    m_closingMark = GameData::instance().replyMark();
}

void ContainerRestock::onScreenCreated(void* ctrl)
{
    reset();
    if (!enabled()) return;
    m_phase = Phase::Waiting;
    m_ctrl = ctrl;
    m_createdAt = GetTickCount64();
    m_createdMark = GameData::instance().replyMark();
}

void ContainerRestock::onScreenLost()
{
    if (m_phase == Phase::Running && m_said < kMaxLogs) {
        ++m_said;
        log().info(L"ContainerRestock: stopped because the container screen closed");
    }
    reset();
}

void ContainerRestock::onScreenTick()
{
    if (m_phase == Phase::Idle || m_phase == Phase::Finished) return;
    if (!cui::hasScreen() || cui::screenController() != m_ctrl) return;
    m_clicks = 0;
    if (!enabled() && m_phase != Phase::Closing) {
        if (m_op.active) {
            if (!m_op.presses.empty() && m_op.presses.front().when == When::CursorEmpty)
                m_op.presses.clear();
            else while (!m_op.presses.empty() && m_op.presses.front().when != When::CursorNotEmpty)
                m_op.presses.pop_front();
            m_op.aborted = true;
            if (!advanceOp()) return;
        }
        skip();
        if (m_phase != Phase::Closing) return;
    }
    if (m_phase == Phase::Waiting) prepare();
    if (m_phase == Phase::Running) run();
    if (m_phase == Phase::Closing) {
        const unsigned long long waited = GetTickCount64() - m_closingSince;
        const bool needsReply = m_pressed > 0 || m_closeRequested;
        const bool overdue = needsReply && GameData::instance().replyOverdue(m_closingMark, kCloseWaitMs);
        if (!needsReply || !pendingPredictions() || overdue) {
            if (overdue && m_said < kMaxLogs) {
                ++m_said;
                log().warn(L"ContainerRestock: closed the screen before the server confirmed every move (waited {} ms)", waited);
            }
            m_phase = Phase::Finished;
            if (!hooks::popTopScreen()) {
                notice::failOnce("ContainerRestock.close", L"ContainerRestock: could not close the container screen",
                                 "ContainerRestock: could not close the container screen");
            }
        }
    }
}

std::vector<ContainerRestock::SlotRef> ContainerRestock::playerSlots() const
{
    std::vector<SlotRef> out;
    const auto add = [&out](const char* coll) {
        const int n = cui::collectionSize(coll);
        for (int i = 0; i < n; ++i) out.emplace_back(coll, i);
    };
    if (cui::collectionSize("inventory_items") > 0 || cui::collectionSize("hotbar_items") > 0) {
        add("hotbar_items");
        add("inventory_items");
    } else {
        add("combined_hotbar_and_inventory_items");
    }
    return out;
}

bool ContainerRestock::stackable(const void* a, const void* b) const
{
    if (emptyStack(a) || emptyStack(b) || !cui::sameItem(a, b)) return false;
    std::uint64_t ha = 0, hb = 0;
    return cui::tagHashOf(a, ha) && cui::tagHashOf(b, hb) && ha == hb;
}

bool ContainerRestock::isStuck(const SlotRef& slot) const
{
    return std::find(m_stuck.begin(), m_stuck.end(), slot) != m_stuck.end();
}

void ContainerRestock::prepare()
{
    const unsigned long long age = GetTickCount64() - m_createdAt;
    const int storage = cui::collectionSize(kStorage);
    if (storage <= 0) {
        if (age >= kNoStorageGiveUpMs) m_phase = Phase::Finished;
        return;
    }
    if (m_shulkerOnly.load(std::memory_order_relaxed) && !isShulkerBox(age)) return;
    if (MaterialCollector::instance().busyOn(m_ctrl)) return;
    const char* arrival = nullptr;
    for (int i = 0; i < storage && arrival == nullptr; ++i) {
        if (!emptyStack(cui::stackAt(kStorage, i))) arrival = "items";
    }
    GameData& game = GameData::instance();
    const unsigned long long now = GetTickCount64();
    if (arrival == nullptr) {
        const unsigned long long packetAt = game.containerContentArrivedAt();
        if (packetAt != 0 && packetAt + kContentBeforeScreenMs >= m_createdAt && now - packetAt >= kContentApplyMs)
            arrival = "packet";
    }
    if (arrival == nullptr && game.replyOverdue(m_createdMark, kContentWaitMs)) arrival = "timeout";
    if (arrival == nullptr) return;
    if (m_said < kMaxLogs) {
        ++m_said;
        long long room = 0;
        for (const auto& [coll, index] : playerSlots()) {
            const void* stack = cui::stackAt(coll, index);
            if (!emptyStack(stack)) room += logic::roomOf({cui::countOf(stack), cui::maxStackOf(stack)});
        }
        log().info(L"ContainerRestock: started {} ms after the screen opened ({} slot(s), room {}, contents by {})",
                   age, storage, room, toUtf16(arrival));
    }
    m_phase = Phase::Running;
}

bool ContainerRestock::isShulkerBox(unsigned long long age)
{
    std::uint8_t type = 0;
    const bool blocked = writes::blocked("ContainerRestock:shulkerOnly");
    if (blocked || !bot::containerscreen::lastQueriedType(GetCurrentThreadId(), m_createdAt, type)) {
        if (!blocked && age < kTypeGiveUpMs) return false;
        if (m_said < kMaxLogs) {
            ++m_said;
            log().info(L"ContainerRestock: skipped a container whose type could not be read (Shulker boxes only)");
        }
        skip();
        return false;
    }
    if (type == kShulkerBoxType) return true;
    if (m_said < kMaxLogs) {
        ++m_said;
        log().info(L"ContainerRestock: skipped a container that is not a shulker box (block actor type {})", static_cast<int>(type));
    }
    skip();
    return false;
}

void ContainerRestock::skip()
{
    if (m_closeRequested) {
        m_phase = Phase::Closing;
        if (m_pressed > 0) {
            m_closingSince = GetTickCount64();
            m_closingMark = GameData::instance().replyMark();
        }
    } else {
        m_phase = Phase::Finished;
    }
}

void ContainerRestock::run()
{
    while (m_clicks < kClicksPerTick && m_phase == Phase::Running) {
        if (m_op.active) {
            if (!advanceOp()) return;
            continue;
        }
        if (!nextOp()) {
            finish();
            return;
        }
    }
}

bool ContainerRestock::nextOp()
{
    const int storage = cui::collectionSize(kStorage);
    const auto slots = playerSlots();
    for (const SlotRef& want : slots) {
        if (isStuck(want)) continue;
        const void* held = cui::stackAt(want.first, want.second);
        if (emptyStack(held) || logic::roomOf({cui::countOf(held), cui::maxStackOf(held)}) <= 0) continue;
        int source = -1;
        for (int i = 0; i < storage; ++i) {
            const void* stack = cui::stackAt(kStorage, i);
            if (!emptyStack(stack) && !hasContents(stack) && stackable(stack, held)) {
                source = i;
                break;
            }
        }
        if (source < 0) {
            m_stuck.push_back(want);
            continue;
        }
        const void* sourceStack = cui::stackAt(kStorage, source);
        Op op;
        op.active = true;
        op.source = source;
        op.name = cui::itemName(sourceStack);
        op.aux = cui::auxOf(sourceStack);
        if (op.name.empty() || !cui::tagHashOf(sourceStack, op.tagHash)) {
            m_stuck.push_back(want);
            continue;
        }
        for (const SlotRef& slot : slots) {
            const void* stack = cui::stackAt(slot.first, slot.second);
            if (isStuck(slot) || emptyStack(stack) || !stackable(stack, sourceStack)) continue;
            if (logic::roomOf({cui::countOf(stack), cui::maxStackOf(stack)}) <= 0) continue;
            op.targets.push_back(slot);
            op.before.push_back(cui::countOf(stack));
        }
        if (op.targets.empty()) {
            m_stuck.push_back(want);
            continue;
        }
        op.presses.push_back(Press{{kStorage, source}, cui::Click::Left, When::CursorEmpty});
        for (const SlotRef& target : op.targets)
            op.presses.push_back(Press{target, cui::Click::Left, When::CursorHoldsSource});
        op.presses.push_back(Press{{kStorage, source}, cui::Click::Left, When::CursorNotEmpty});
        m_op = std::move(op);
        return true;
    }
    return false;
}

bool ContainerRestock::advanceOp()
{
    while (!m_op.presses.empty()) {
        if (m_clicks >= kClicksPerTick) return false;
        Press press = m_op.presses.front();
        m_op.presses.pop_front();
        const void* cursor = cui::cursorStack();
        const bool cursorEmpty = emptyStack(cursor);
        const auto matches = [&](const void* stack) {
            std::uint64_t hash = 0;
            return !emptyStack(stack) && cui::itemName(stack) == m_op.name && cui::auxOf(stack) == m_op.aux
                && cui::tagHashOf(stack, hash) && hash == m_op.tagHash;
        };
        if (press.when != When::CursorEmpty && !cursorEmpty
            && (m_op.carry == 0 || cui::countOf(cursor) != m_op.carry || !matches(cursor))) {
            notice::failOnce("ContainerRestock.cursorChanged", L"ContainerRestock: the cursor stack changed",
                             modtext::Text{"tsukuyomi.notice.ContainerRestock.cursorChanged", "Restock stopped because the cursor stack changed."});
            m_op = Op{};
            m_phase = Phase::Finished;
            return false;
        }
        bool ok = true;
        int expectedCarry = 0;
        switch (press.when) {
        case When::CursorEmpty: {
            const void* source = cui::stackAt(press.slot.first, press.slot.second);
            ok = cursorEmpty && matches(source);
            if (ok) expectedCarry = cui::countOf(source);
            break;
        }
        case When::CursorHoldsSource: {
            const void* target = cui::stackAt(press.slot.first, press.slot.second);
            ok = !cursorEmpty && stackable(target, cursor) && cui::countOf(target) < cui::maxStackOf(target);
            if (ok) expectedCarry = std::max(0, m_op.carry - (cui::maxStackOf(target) - cui::countOf(target)));
            break;
        }
        case When::CursorNotEmpty: ok = !cursorEmpty; break;
        }
        if (!ok) {
            if (press.when == When::CursorEmpty) {
                m_op.aborted = true;
                m_op.presses.clear();
            }
            continue;
        }
        if (press.when == When::CursorNotEmpty) {
            const auto canReturn = [&](int index) {
                const void* target = cui::stackAt(kStorage, index);
                return target != nullptr && (cui::isEmpty(target) || (stackable(target, cursor)
                    && cui::maxStackOf(target) - cui::countOf(target) >= cui::countOf(cursor)));
            };
            if (!canReturn(press.slot.second)) {
                const int size = cui::collectionSize(kStorage);
                int i = 0;
                while (i < size && !canReturn(i)) ++i;
                if (i >= size) {
                    notice::failOnce("ContainerRestock.return", L"ContainerRestock: no slot to return the held stack to",
                                     "ContainerRestock: return the held stack manually");
                    m_op = Op{};
                    m_phase = Phase::Finished;
                    return false;
                }
                press.slot.second = i;
            }
        }
        ++m_clicks;
        const bool clicked = cui::click(press.slot.first, press.slot.second, press.kind);
        ++m_pressed;
        if (!clicked) {
            notice::failOnce("ContainerRestock.click", L"ContainerRestock: the container screen did not take a click",
                             "ContainerRestock: a click was not taken; restock stopped");
            if (press.when != When::CursorNotEmpty && !emptyStack(cui::cursorStack())) {
                while (!m_op.presses.empty() && m_op.presses.front().when != When::CursorNotEmpty) m_op.presses.pop_front();
                m_op.aborted = true;
                continue;
            }
            m_op = Op{};
            m_phase = Phase::Finished;
            return false;
        }
        m_op.carry = expectedCarry;
        const void* after = cui::cursorStack();
        if (emptyStack(after)) {
            m_op.presses.clear();
        } else if (press.when != When::CursorNotEmpty
                   && (cui::countOf(after) != expectedCarry || !matches(after))) {
            notice::failOnce("ContainerRestock.cursorChanged", L"ContainerRestock: the cursor stack changed",
                             modtext::Text{"tsukuyomi.notice.ContainerRestock.cursorChanged", "Restock stopped because the cursor stack changed."});
            m_op = Op{};
            m_phase = Phase::Finished;
            return false;
        }
        if (press.when == When::CursorNotEmpty && !emptyStack(after)) {
            notice::failOnce("ContainerRestock.returnFailed", L"ContainerRestock: could not return the held stack",
                             "ContainerRestock: return the held stack manually");
            m_op = Op{};
            m_phase = Phase::Finished;
            return false;
        }
    }
    long long moved = 0;
    for (std::size_t i = 0; i < m_op.targets.size(); ++i) {
        const void* stack = cui::stackAt(m_op.targets[i].first, m_op.targets[i].second);
        const int after = emptyStack(stack) ? 0 : cui::countOf(stack);
        moved += std::max(0, after - m_op.before[i]);
    }
    if (moved > 0) m_taken[m_op.name] += moved;
    if (moved == 0 || m_op.aborted) {
        for (const SlotRef& slot : m_op.targets) m_stuck.push_back(slot);
    }
    m_op = Op{};
    return true;
}

void ContainerRestock::finish()
{
    std::string line;
    for (const auto& [name, count] : m_taken) {
        if (!line.empty()) line += ", ";
        line += "+" + std::to_string(count) + " " + shortName(name);
    }
    if (m_said < kMaxLogs) {
        ++m_said;
        log().info(L"ContainerRestock: took {} kind(s) with {} click(s): {}", m_taken.size(), m_pressed,
                   toUtf16(line.empty() ? std::string("nothing") : line));
    }
    if (!line.empty()) say({"tsukuyomi.chat.containerRestock.taken", "Restock: %s", {std::move(line)}});
    if (closeAfter() || m_closeRequested) {
        m_phase = Phase::Closing;
        if (m_pressed > 0 || !m_closeRequested) {
            m_closingSince = GetTickCount64();
            m_closingMark = GameData::instance().replyMark();
        }
    } else {
        m_phase = Phase::Finished;
    }
}

bool ContainerRestock::pendingPredictions() const
{
    const auto pending = [](const void* stack) { return stack != nullptr && cui::netTagOf(stack) > 0; };
    for (const auto& [coll, index] : playerSlots()) {
        if (pending(cui::stackAt(coll, index))) return true;
    }
    const int storage = cui::collectionSize(kStorage);
    for (int i = 0; i < storage; ++i) {
        if (pending(cui::stackAt(kStorage, i))) return true;
    }
    return pending(cui::cursorStack());
}

}
