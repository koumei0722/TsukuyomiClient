#include "core/Notice.h"
#include "InventoryView.h"
#include "BotNet.h"
#include "ContainerScreen.h"
#include "GameCodec.h"
#include "core/Logger.h"
#include "game/ClientChat.h"
#include "game/ContainerUi.h"
#include <atomic>
#include <cmath>
#include <limits>
#include <mutex>
#include <utility>

namespace tsukuyomi::bot {
namespace {
std::atomic<bool> g_intercept{false};
std::mutex g_queueMutex;
struct Queued { std::uint16_t id; std::string body; };
std::vector<Queued> g_queue;
void toGame(std::string packet) { net::schedule(std::move(packet), 0); }
int g_logs = 0;
bool canLog() { return g_logs < 80 && ++g_logs; }
}
bool InventoryView::filterSend(std::uint16_t id, protocol::Bytes body)
{
    if (!g_intercept.load(std::memory_order_acquire)) return false;
    if (id != 0x93 && !(id == 0x2f && !body.empty() && body[0] == kWindow)) return false;
    std::lock_guard lock(g_queueMutex);
    if (!g_intercept.load(std::memory_order_relaxed)) return false;
    g_queue.push_back({id, std::string(reinterpret_cast<const char*>(body.data()), body.size())});
    return true;
}
InventoryView::Shown InventoryView::shown(const Item& item)
{
    return item.empty() ? Shown{} : Shown{false, item.netId, item.count};
}
std::optional<modtext::Text> InventoryView::prepare(const std::string& name)
{
    if (!gamecodec::inventoryViewAvailable()) return modtext::Text{"tsukuyomi.cmd.bot.gameInventoryViewPacketsUnavailable",
        "Bot: the game's inventory view packets are unavailable (see Tsukuyomi.log)"};
    if (!containerscreen::available()) return modtext::Text{"tsukuyomi.cmd.bot.chestScreenUnavailableSeeTsukuyomi",
        "Bot: the chest screen is unavailable (see Tsukuyomi.log)"};
    if (!net::connected()) return modtext::Text{"tsukuyomi.cmd.bot.mainPlayerNotConnected", "Bot: the main player is not connected"};
    if (containerui::hasScreen()) return modtext::Text{"tsukuyomi.cmd.bot.closeCurrentContainerScreenFirst",
        "Bot: close the current container screen first"};
    const auto input = net::lastGameInput();
    if (!input) return modtext::Text{"tsukuyomi.cmd.bot.mainPlayerPositionUnknown", "Bot: the main player's position is unknown"};
    const double x = std::floor(input->position.x), y = std::floor(static_cast<double>(input->position.y) - 1.62),
                 z = std::floor(input->position.z);
    const auto inRange = [](double n) { return std::isfinite(n) && n >= (std::numeric_limits<std::int32_t>::min)()
        && n <= (std::numeric_limits<std::int32_t>::max)(); };
    if (!inRange(x) || !inRange(y) || !inRange(z)) return modtext::Text{"tsukuyomi.cmd.bot.mainPlayerPositionInvalid",
        "Bot: the main player's position is invalid"};
    position_ = {static_cast<std::int32_t>(x), static_cast<std::int32_t>(y), static_cast<std::int32_t>(z)};
    log().info(L"Bot: inventory view of {} at ({}, {}, {})", std::wstring(name.begin(), name.end()), position_[0], position_[1], position_[2]);
    return std::nullopt;
}
chatcommand::TextReply InventoryView::openSnapshot(const std::string& name, BotSession::InventorySnapshot snapshot, std::uint64_t now)
{
    if (isOpen()) return {{{"tsukuyomi.cmd.bot.inventoryViewAlreadyOpen", "Bot: an inventory view is already open"}}, true};
    if (auto reason = prepare(name)) return {{std::move(*reason)}, true};
    snapshot.cursor = {};
    snapshot_ = std::move(snapshot);
    name_ = name; shown_ = {};
    openAt_ = now; state_ = State::Opening;
    {
        std::lock_guard lock(g_queueMutex);
        g_queue.clear(); g_intercept.store(true, std::memory_order_release);
    }
    return {{{"tsukuyomi.cmd.bot.openingReadOnlyInventory", "Bot: opening %s's inventory (read only)", {name}}}, false};
}
void InventoryView::updateShown(bool initial)
{
    int pushed = 0;
    for (std::uint8_t f = 0; f < shown_.size(); ++f) {
        auto c = kChestContainer, s = f;
        Item item;
        if (inventorylayout::toBot(c, s)) {
            if (c == 28 || c == 29) item = snapshot_.slots[s];
            else if (c == 6) item = snapshot_.armor[s];
            else if (c == 34) item = snapshot_.offhand;
        }
        if (!item.empty() && !item.handle) {
            notice::failOnce("InventoryView.item", L"Bot: item descriptor unavailable; inventory item omitted", "Bot: an inventory item could not be displayed");
            continue;
        }
        const auto value = shown(item);
        if (initial || shown_[f] != value) {
            auto packet = gamecodec::inventorySlotToGame(kWindow, f, item);
            if (!packet.empty()) { toGame(std::move(packet)); shown_[f] = value; ++pushed; }
        }
    }
    if (initial) toGame(gamecodec::inventorySlotToGame(124, 0, {}));
    if (pushed && canLog()) log().info(L"Bot: inventory view sent {} slot(s)", pushed);
}
void InventoryView::tick(std::uint64_t now, void (*show)(const modtext::Text&))
{
    if (!isOpen()) return;
    std::vector<Queued> queue;
    { std::lock_guard lock(g_queueMutex); queue.swap(g_queue); }
    for (const auto& packet : queue) {
        if (packet.id == 0x2f) { close(false); return; }
        std::vector<std::int32_t> ids;
        gamecodec::translateStackRequest(protocol::bytes(packet.body), 0, [](std::uint8_t&, std::uint8_t&) { return false; }, ids);
        toGame(gamecodec::stackFailureToGame(ids));
        forgetShown();
        if (canLog()) log().info(L"Bot: read-only inventory view refused request {}", ids.empty() ? 0 : ids[0]);
    }
    if (state_ == State::Opening) {
        if (auto reason = containerscreen::open(name_, kWindow, position_[0], position_[1], position_[2])) {
            if (show) show({"tsukuyomi.chat.bot.inventoryOpenFailed", "Bot: %s", {*reason}});
            else clientchat::printLocal(clientchat::kChatPrefix + "Bot: " + *reason);
            abandon();
            return;
        }
        state_ = State::Assigning; openAt_ = now;
        return;
    }
    if (containerscreen::gone()) { close(false); return; }
    if (state_ == State::Assigning) {
        if (!containerscreen::ready()) {
            if (now - openAt_ > 2000) {
                (notice::failOnce("InventoryView.nbD123", L"Bot: the chest screen did not take the window number; closing the inventory view", "Bot: the chest screen did not take the window number; closing the inventory view"), log().warn(L"Bot: the chest screen did not take the window number; closing the inventory view"));
                close(true);
            }
            return;
        }
        state_ = State::Open;
        updateShown(true);
    } else updateShown(false);
}
void InventoryView::forgetShown()
{
    const Shown unknown{false, -1, 0xffff};
    shown_.fill(unknown);
}
void InventoryView::close(bool serverInitiated)
{
    if (!isOpen()) return;
    closeServerInitiated_ = closeServerInitiated_ || serverInitiated;
    toGame(gamecodec::containerCloseToGame(kWindow, 0, closeServerInitiated_));
    toGame(gamecodec::inventorySlotToGame(124, 0, {}));
    abandon();
}
void InventoryView::abandon()
{
    std::lock_guard lock(g_queueMutex);
    g_intercept.store(false, std::memory_order_release); g_queue.clear();
    if (state_ != State::Closed) containerscreen::finish();
    state_ = State::Closed; name_.clear(); snapshot_ = {}; shown_ = {};
    openAt_ = 0; position_ = {}; closeServerInitiated_ = false;
}
}
