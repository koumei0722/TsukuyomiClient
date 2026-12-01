#include "modules/BotPage.h"
#include "game/ModTextDisplay.h"
#include "bot/BotManager.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "core/Paths.h"
#include "bot/BotModule.h"
#include "bot/BotScreen.h"
#include "game/ClientChat.h"
#include "game/GameData.h"
#include "hooks/Detours.h"
#include "input/Foreground.h"
#include "input/GameButtons.h"
#include "input/GameInput.h"
#include "modules/FastUseItem.h"
#include "modules/ClickGui.h"
#include "modules/Waypoints.h"
#include <Windows.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <optional>
#include <mutex>
#include <utility>

namespace tsukuyomi::botpage {
namespace {
std::mutex draftMutex;
bool closed = false;
bot::page::Draft draft;
struct Pending { std::vector<std::string> args; std::uint64_t since = 0; } pending;
int worldScreens = 0;
std::uint64_t countedAt = 0, lookedAtAt = 0;
std::optional<std::array<std::int32_t, 3>> lookedAt;
void rememberLookedAt()
{
    unsigned char hit[hooks::kHitResultBytes]{};
    if (!hooks::readHitResult(hit)) return;
    if (hit[0x18] != 0) { lookedAt.reset(); return; }
    std::array<std::int32_t, 3> block{};
    std::memcpy(block.data(), hit + 0x20, sizeof(block));
    lookedAt = block;
}
bool usable() { return Bot::instance().enabled() && Bot::instance().available(); }
std::filesystem::path actionsPath() { return paths::dataDir() / "BotActions.json"; }
bool actionsLoaded = false, actionsBlocked = false;
std::string actionsSaved;
std::uint64_t actionsCheckedAt = 0;
void loadActions()
{
    actionsLoaded = true;
    const auto path = actionsPath();
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) && !ec) return;
    std::ifstream in(path, std::ios::binary);
    const auto json = tsukuyomi::Json::parse(in, nullptr, false);
    in.close();
    if (!json.is_discarded() && bot::page::actionsFromJson(draft, json)) { actionsSaved = bot::page::actionsToJson(draft).dump(2); return; }
    draft.actions.clear();
    auto bad = path;
    bad += L".bad-" + std::to_wstring(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count());
    std::filesystem::rename(path, bad, ec);
    actionsBlocked = static_cast<bool>(ec);
    notice::failOnce("Bot.actionsRead", L"Bot: cannot read BotActions.json; the original file was moved aside and the action inputs start empty.",
        "Bot: could not read the saved action inputs; the original file was preserved.");
}
void saveActions()
{
    if (!actionsLoaded || actionsBlocked) return;
    auto text = bot::page::actionsToJson(draft).dump(2);
    if (text == actionsSaved) return;
    const auto path = actionsPath();
    auto temp = path; temp += L".tmp";
    bool ok = false;
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (out) { out << text; out.flush(); out.close(); ok = out.good() && MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE; }
    }
    if (ok) actionsSaved = std::move(text);
    else notice::failOnce("Bot.actionsWrite", L"Bot: could not save BotActions.json; the original file was kept.", "Bot: could not save the action inputs.");
}
void syncServer()
{
    if (!actionsLoaded) loadActions();
    draft.server = Waypoints::instance().worldKey();
}
void print(const chatcommand::Reply& reply)
{
    for (const auto& line : reply.lines) clientchat::printLocal(clientchat::kChatPrefix + line);
}
}
tsukuyomi::Json build(std::string& tab, bool back)
{
    std::lock_guard lock(draftMutex);
    if (closed) return {};
    syncServer();
    return bot::page::buildPage(bot::BotManager::instance().guiSnapshot(), draft, tab, back, GetTickCount64(), &modtext::display);
}
tsukuyomi::Json buildSkin(std::string& tab, bool back)
{
    std::lock_guard lock(draftMutex);
    if (closed) return {};
    syncServer();
    return bot::page::buildSkinPage(bot::BotManager::instance().guiSnapshot(), draft, tab, back, GetTickCount64(), &modtext::display);
}
std::string apply(std::string_view action)
{
    std::lock_guard lock(draftMutex);
    if (closed) return {};
    auto& manager = bot::BotManager::instance();
    if (!usable()) { manager.guiNote("Bot is disabled or unavailable", true); return {}; }
    syncServer();
    std::string swapped;
    if (action.starts_with("inventory:")) {
        auto& buttons = GameButtons::instance();
        static const int shiftButton = buttons.watchButton(gamebuttonlogic::button::shift);
        if (buttons.buttonHeld(shiftButton) || FastUseItem::actorSneaking(GameData::instance().player())
            || input::sneakHeld()) {
            swapped = "enderchest:" + std::string(action.substr(10));
            action = swapped;
            log().info(L"Bot: menu Inventory with Shift: opening the ender chest");
        }
    }
    const auto intent = bot::page::applyAction(draft, manager.guiSnapshot(), action, GetTickCount64());
    using Kind = bot::page::Intent::Kind;
    switch (intent.kind) {
    case Kind::Bot: manager.guiCommand(intent.args); break;
    case Kind::Skin: manager.guiSkin(intent.args); break;
    case Kind::Assign: manager.guiAssignSkin(intent.assignKind, intent.name, intent.spec); break;
    case Kind::ListSkins: manager.guiRefreshSkins(); break;
    case Kind::Say: manager.guiSay(intent.name, intent.sub, intent.text); break;
    case Kind::Preview: manager.guiPreview(intent.spec, intent.name); break;
    case Kind::Here: {
        int x = 0, y = 0, z = 0;
        if (Waypoints::instance().playerBlock(x, y, z)) bot::page::inputs(draft).walk = {std::to_string(x), std::to_string(y), std::to_string(z)};
        else manager.guiNote("Bot: the player's position is unavailable", true);
        break;
    }
    case Kind::LookedAt:
        if (lookedAt) bot::page::inputs(draft).loader = {std::to_string((*lookedAt)[0]), std::to_string((*lookedAt)[1]), std::to_string((*lookedAt)[2])};
        else manager.guiNote("Bot: you were not looking at a block before opening the menu", true);
        break;
    case Kind::BotAfterClose:
        if (pending.args.empty()) { pending = {intent.args, GetTickCount64()}; ClickGui::instance().requestClose(); }
        break;
    default: break;
    }
    return intent.tab;
}
void onEnterSkinPage() { if (usable()) bot::BotManager::instance().guiRefreshSkins(); }
void tick()
{
    std::lock_guard lock(draftMutex);
    if (closed) return;
    const auto now = GetTickCount64();
    if (now - actionsCheckedAt >= 1000) { actionsCheckedAt = now; saveActions(); }
    if (pending.args.empty()) {
        if (!ClickGui::instance().isOpen() && now - lookedAtAt >= 50 && !bot::botscreen::localScreenOpen()) { lookedAtAt = now; rememberLookedAt(); }
        if (now - countedAt >= 250 && !ClickGui::instance().isOpen() && input::isInGameplay()) {
            countedAt = now; worldScreens = hooks::sceneStackCount();
        }
        return;
    }
    auto& manager = bot::BotManager::instance();
    if (now - pending.since >= 5000) {
        const auto line = "Bot: the menu did not close; " + pending.args.front() + " was not run";
        pending = {}; manager.guiNote(line, true); clientchat::printLocal(clientchat::kChatPrefix + line); return;
    }
    const int screens = hooks::sceneStackCount();
    if (screens <= 0 || worldScreens <= 0 || screens > worldScreens || ClickGui::instance().isOpen() || !input::isInGameplay()) return;
    const auto args = std::move(pending.args); pending = {};
    if (usable()) print(manager.guiCommand(args));
    else { manager.guiNote("Bot is disabled or unavailable", true); print({{"Bot is disabled or unavailable"}, true}); }
}
void shutdown()
{
    std::lock_guard lock(draftMutex);
    if (closed) return;
    closed = true;
    saveActions();
}
}
