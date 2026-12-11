#include "core/Strings.h"
#include "core/Client.h"
#include "core/Notice.h"
#include "BotManager.h"
#include "BotScreen.h"
#include "game/ContainerUi.h"
#include "AccountStore.h"
#include "BotCompletion.h"
#include "Base64.h"
#include "BotNet.h"
#include "ContainerOpenActor.h"
#include "ContainerScreen.h"
#include "LocalPlayerIds.h"
#include "LoginRequest.h"
#include "Mpsd.h"
#include "Rta.h"
#include "GameConnection.h"
#include "GameCodec.h"
#include "GamePacket.h"
#include "GamePath.h"
#include "GamePlayer.h"
#include "GameTerrain.h"
#include "GameString.h"
#include "GameIdentity.h"
#include "GameKey.h"
#include "FriendWorld.h"
#include "NetherNetLink.h"
#include "PlayerInteract.h"
#include "modules/ItemScroller.h"
#include "Relog.h"
#include "Jwt.h"
#include "SkinPack.h"
#include "SkinPreview.h"
#include "SkinSteal.h"
#include "XboxAuth.h"
#include "Clipboard.h"
#include "ChatPacket.h"
#include "core/Logger.h"
#include "core/Paths.h"
#include "game/ClientChat.h"
#include "game/GameCommand.h"
#include "game/GameData.h"
#include "game/GameOptions.h"
#include "game/LevelPlayers.h"
#include "hooks/Detours.h"
#include "modules/ItemScrollerLogic.h"
#include <algorithm>
#include <chrono>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <map>
#include <span>
#include <Windows.h>
#include <objbase.h>

namespace tsukuyomi::bot {
namespace {
std::string readGameLanguage()
{
    std::string language;
    if (gameoptions::getString("game_language", language) && !language.empty()) return language;
    notice::failOnce("BotManager.language", L"Bot: login stopped because game_language could not be read.", "Bot: login stopped because game_language could not be read.");
    return {};
}

constexpr std::uint64_t kRelogTimeoutMs = 120000;
constexpr std::uint64_t kRelogRejoinBotDelayMs = 2000;
constexpr std::uint64_t kLeavingWaitMs = 5000;
constexpr std::uint64_t kRiderTimeoutMs = 60000;
constexpr std::uint64_t kPendingPossessTimeoutMs = 120000;
constexpr std::uint64_t kPendingPossessUuidTimeoutMs = 30000;
constexpr std::uint64_t kExtraLingerMs = 1500;
struct RejoinRoute { std::string packet; std::string where; std::string friendId; bool friendWorld = false; std::uint64_t netherNetId = 0; };
std::optional<RejoinRoute> rejoinRoute(std::string& error, void* game, std::uint32_t mainThread)
{
    if (GameData::instance().integratedServer()) {
        error = "switching is unavailable in your local world (after the world reloads, the game's server refuses the bot as a duplicate player)";
        return std::nullopt;
    }
    if (const auto address = net::serverAddress()) {
        auto packet = gamecodec::transferToGame(*address, false);
        if (packet.empty()) { error = "cannot build the transfer to the server"; return std::nullopt; }
        return RejoinRoute{std::move(packet), address->host + ":" + std::to_string(address->port), {}};
    }
    if (const auto id = nethernet::serverId(net::mainPeer()); id && id->type == 1) {
        if (!friendworld::available()) { error = "switching in a friend's world is unavailable in this game version"; return std::nullopt; }
        const std::string where = "the friend's world " + std::to_string(id->id);
        if (!game || GetCurrentThreadId() != mainThread) return RejoinRoute{{}, where, {}, true, id->id};
        auto friendId = friendworld::idFor(game, id->id);
        if (!friendId || friendId->empty()) {
            error = "this world is not in your game's list of friends' worlds, so the game cannot rejoin it";
            return std::nullopt;
        }
        return RejoinRoute{{}, where + " (list id " + *friendId + ")", std::move(*friendId), true, id->id};
    }
    error = "the server address is unknown (inject Tsukuyomi before joining the world)";
    return std::nullopt;
}
std::optional<std::string> translateOutput(const std::string& key, const std::vector<std::string>& params)
{
    if (params.size() > 256) return std::nullopt;
    alignas(16) std::byte keyString[sizeof(std::string)]{}, out[sizeof(std::string)]{};
    gamestring::initialize(keyString);
    if (!gamestring::assign(keyString, key)) return std::nullopt;
    const std::size_t bytes = params.size() * sizeof(std::string);
    auto* const data = bytes ? static_cast<std::byte*>(gamestring::allocate(bytes)) : nullptr;
    if (bytes && !data) { gamestring::destroy(keyString); return std::nullopt; }
    for (std::size_t i = 0; i < params.size(); ++i) gamestring::initialize(data + i * sizeof(std::string));
    bool built = true;
    for (std::size_t i = 0; i < params.size() && built; ++i) built = gamestring::assign(data + i * sizeof(std::string), params[i]);
    std::optional<std::string> text;
    if (built) {
        std::byte* const list[3] = {data, data + bytes, data + bytes};
        if (hooks::translateWith(out, keyString, list)) { text = gamestring::read(out); gamestring::destroy(out); }
    }
    for (std::size_t i = 0; i < params.size(); ++i) gamestring::destroy(data + i * sizeof(std::string));
    if (data) gamestring::free(data, bytes);
    gamestring::destroy(keyString);
    if (text && text->empty()) text.reset();
    return text;
}
std::uint64_t steadyMs()
{
    return static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count());
}
bool sendBotDisconnect(std::uint8_t sub)
{
    const auto packet = codec().disconnect(sub);
    return !packet.empty() && net::sendRaw(packet);
}
bool sameName(const std::string& a, const std::string& b) { return _stricmp(a.c_str(), b.c_str()) == 0; }
std::filesystem::path accountsPath() { return paths::dataDir() / "BotAccounts.json"; }
std::filesystem::path skinsPath() { return paths::dataDir() / "BotSkins.json"; }
std::string lowerKey(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(), [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; });
    return text;
}
std::vector<std::filesystem::path> skinRoots()
{
    std::error_code error;
    std::filesystem::create_directories(paths::dataDir() / "skins", error);
    return {paths::dataDir() / "skins"};
}
std::vector<std::filesystem::path> skinGeometryRoots()
{
    wchar_t exe[MAX_PATH * 2]{};
    const auto length = GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)));
    if (!length) return {};
    return {std::filesystem::path(std::wstring(exe, length)).parent_path() / "data" / "skin_packs"};
}
std::atomic<void*> g_completionConnection{nullptr};
std::atomic<int> g_announceLogs{0};
}
void BotManager::announceAccounts(const std::vector<StoredAccount>& accounts)
{
    const auto login = net::loginCount();
    void* const connection = net::mainConnection();
    if (connection == nullptr || connection != g_completionConnection.load(std::memory_order_acquire)) return;
    std::vector<std::string> names;
    for (const auto& account : accounts) names.push_back(account.name);
    if (auto gamertag = readUserGamertag(); !gamertag.empty()) names.push_back(std::move(gamertag));
    std::lock_guard lock(workMutex_);
    if (!stopping_) accountAnnouncement_ = AccountAnnouncement{connection, login, accountEnumValues(names)};
}
std::vector<std::string> savedAccountNames() { return accountStore::names(accountsPath()); }
std::string readUserGamertag()
{
    if (const auto parts = splitConnectionRequest(net::userRequest()))
        if (const auto payload = jwt::readPayload(parts->second); payload && payload->contains("ThirdPartyName") && (*payload)["ThirdPartyName"].is_string())
            return (*payload)["ThirdPartyName"].get<std::string>();
    return {};
}
std::vector<std::string> completionNames()
{
    auto names = savedAccountNames();
    if (auto gamertag = readUserGamertag(); !gamertag.empty()) names.push_back(std::move(gamertag));
    return names;
}
void noteAccountCompletion() { g_completionConnection.store(net::mainConnection(), std::memory_order_release); }
BotManager& BotManager::instance() { static BotManager value; return value; }
BotManager::~BotManager() { shutdown(); }
void BotManager::initialize()
{
    std::lock_guard lock(workMutex_);
    if (thread_.joinable()) return;
    stopping_ = false;
    {
        std::lock_guard sessionLock(sessionMutex_);
        modtext::Text message;
        if (!loadSkinSettings(message)) pendingChat_.push_back(std::move(message));
    }
    net::setPump(&BotManager::pumpFromReceive);
    net::setSendFilter(&InventoryView::filterSend);
    thread_ = std::thread([this] { worker(); });
    running_.store(true, std::memory_order_release);
}
void BotManager::shutdown()
{
    bool active = false;
    {
        std::lock_guard lock(sessionMutex_);
        active = std::any_of(slots_.begin(), slots_.end(), [](const Slot& slot) { return occupied(slot); }) || !extras_.empty() || gameterrain::active() || botscreen::anyWrappedAlive();
    }
    if (active && running_.load(std::memory_order_acquire)) {
        leaveDone_.store(false, std::memory_order_release);
        leaveRequested_.store(true, std::memory_order_release);
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(1);
        while (!leaveDone_.load(std::memory_order_acquire) && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        if (!leaveDone_.load(std::memory_order_acquire)) {
            (notice::failOnce("BotManager.nbD255", L"Bot: the game thread did not send Disconnect before unloading", "Bot: the game thread did not send Disconnect before unloading"), log().warn(L"Bot: the game thread did not send Disconnect before unloading"));
        }
        while (net::timedPending() && std::chrono::steady_clock::now() < deadline + std::chrono::seconds(1))
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    running_.store(false, std::memory_order_release);
    net::setPumpWanted(false); net::setPump(nullptr); net::setSendFilter(nullptr);
    {
        std::lock_guard lock(sessionMutex_);
        inventoryView_.abandon();
        if (botscreen::anyWrappedAlive() || gameterrain::active()) {
            notice::failOnce("BotManager.unloadHeld", L"Bot: a wrapped screen or terrain session is still live; the DLL stays loaded",
                             "Bot: a wrapped screen or terrain session is still live; the DLL stays loaded");
            Client::instance().markUnsafeToUnload();
        }
        net::setTerrainRoute(-1, false);
        leaveExtras(false);
        closeLingering(true);
    }
    {
        std::lock_guard lock(workMutex_);
        stopping_ = true;
        std::erase_if(jobs_, [](const Job& job) { return job.work != Work::LeaveSession; });
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
    {
        std::lock_guard lock(sessionMutex_);
        for(auto& capture:captures_)capture->stop(true);
        for (auto& slot : slots_) slot = {};
        possessing_ = false; possessed_.clear(); net::deactivateAll();
        gameplayer::shutdown();
        endGameAccount();
        captures_.clear();net::setRecordingSubs(0);net::setBlobTap(false);
    }
    gameidentity::release();
    gamekey::release();
    std::lock_guard lock(workMutex_);
    results_.clear(); accountAnnouncement_.reset(); loginBusy_ = false; guiSkinListPending_ = false;
}
void BotManager::post(Result result)
{
    std::lock_guard lock(workMutex_);
    if (!stopping_) results_.push_back(std::move(result));

}

void BotManager::postMessage(Delivery delivery, modtext::Text message, std::string name, std::uint64_t generation)
{
    Result result{delivery, {}, std::move(name), generation};
    result.message = std::move(message);
    if (delivery == Delivery::SkinFailed) result.text = result.message.english();
    post(std::move(result));
}
void BotManager::enqueue(Job job)
{
    { std::lock_guard lock(workMutex_); if (!stopping_) jobs_.push_back(std::move(job)); }
    wake_.notify_one();
}
bool BotManager::pauseUntil(std::chrono::steady_clock::time_point deadline)
{
    std::unique_lock lock(workMutex_);
    return !wake_.wait_until(lock, deadline, [this] { return stopping_; });
}
void BotManager::worker()
{
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    for (;;) {
        Job job;
        {
            std::unique_lock lock(workMutex_);
            wake_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
            if (jobs_.empty()) break;
            job = std::move(jobs_.front()); jobs_.pop_front();
        }
        try { run(job); }
        catch (const std::exception&) {
            if (job.work == Work::LeaveSession)
                log().warn(L"Bot: leaving the Xbox session raised an exception");
            postMessage(failureFor(job.work), modtext::Text{"tsukuyomi.chat.bot.authenticationOrAccountOperationFailed",
                "Bot: authentication or account operation failed"}, job.name, job.generation);
        }
        if (job.work == Work::Login) { std::lock_guard lock(workMutex_); loginBusy_ = false; }
        if (job.work == Work::SkinList) { std::lock_guard lock(workMutex_); guiSkinListPending_ = false; }
    }
    if (SUCCEEDED(com)) CoUninitialize();
}
void BotManager::run(const Job& job)
{
    if (job.work == Work::SkinList) {
        const auto packs = skin::listPacks(skinRoots());
        const auto key = [](std::string name) {
            name = lowerKey(name);
            std::erase_if(name, [](unsigned char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; });
            return name;
        };
        std::map<std::string, std::size_t> counts;
        for (const auto& pack : packs) for (const auto& name : pack.skins) if (!name.empty()) ++counts[key(name)];
        Result result{Delivery::SkinList, {}, {}, 0};
        std::set<std::pair<std::string, std::string>> seen;
        for (const auto& pack : packs) for (const auto& name : pack.skins) {
            if (name.empty() || !seen.emplace(pack.name, name).second) continue;
            result.skins.push_back({name, pack.name, counts[key(name)] > 1 ? pack.name + ":" + name : name});
        }
        post(std::move(result)); return;
    }
    if (job.work == Work::SkinSave) { saveStolenSkin(job); return; }
    if (job.work == Work::SkinPreview) {
        if (job.generation != previewSerial_.load(std::memory_order_acquire)) return;
        Result result{Delivery::SkinPreview, {}, job.name, job.generation};
        std::string error;
        try {
            auto skin = job.skin;
            if (!skin) {
                auto loaded = skin::load(job.name, skinRoots(), skinGeometryRoots());
                skin = std::move(loaded.skin); error = loaded.error;
            }
            if (skin) {
                const auto image = skin::renderPreview(*skin, error);
                if (image) if (const auto png = skin::encodePng(*image, error)) result.image = "data:image/png;base64," + base64::encode(*png);
            }
        } catch (const std::exception&) { error = "cannot draw the skin"; }
        result.text = result.image.empty() ? (error.empty() ? std::string("cannot load the skin") : error) : std::string{};
        post(std::move(result)); return;
    }
    if (job.work == Work::Skin) {
        auto loaded = skin::load(job.name, skinRoots(), skinGeometryRoots());
        if (!loaded.skin) { post({Delivery::SkinFailed, loaded.error.empty() ? std::string("cannot load the skin") : loaded.error, job.name, job.generation}); return; }
        post({Delivery::SkinReady, loaded.label.empty() ? job.name : loaded.label, job.name, job.generation, {}, {}, std::move(loaded.skin)});
        return;
    }
    const auto path = accountsPath();
    auto stored = accountStore::load(path);
    for (const auto& warning : stored.warnings) postMessage(Delivery::Notice, modtext::Text{"tsukuyomi.chat.bot.details",
        "Bot: %s", {std::string(warning)}}, {}, 0);
    if (!stored.warnings.empty() && job.work != Work::Accounts) {
        if (job.work == Work::LeaveSession) log().warn(L"Bot: cannot leave the Xbox session because the account file is unreadable");
        postMessage(failureFor(job.work), modtext::Text{"tsukuyomi.chat.bot.repairAccountFileBeforeChanging",
            "Bot: repair the account file before changing accounts"}, job.name, job.generation);
        return;
    }
    if (!unsavedRefresh_.empty() && stored.warnings.empty()) {
        for (auto& saved : stored.accounts)
            if (const auto it = unsavedRefresh_.find(saved.xuid); it != unsavedRefresh_.end()) saved.refreshToken = it->second;
        if (accountStore::save(path, stored.accounts)) unsavedRefresh_.clear();
        else if (job.work != Work::LeaveSession) {
            postMessage(failureFor(job.work), modtext::Text{"tsukuyomi.chat.bot.cannotSaveRefreshedAccount",
                "Bot: cannot save refreshed account"}, job.name, job.generation);
            return;
        }
    }
    if (job.work == Work::Accounts) {
        if (stored.accounts.empty()) postMessage(Delivery::Notice, modtext::Text{"tsukuyomi.chat.bot.noSavedAccounts",
            "Bot: no saved accounts"}, {}, 0);
        for (const auto& account : stored.accounts) postMessage(Delivery::Notice, modtext::Text{"tsukuyomi.chat.bot.account",
            "Bot account: %s", {std::string(account.name)}}, {}, 0);
        return;
    }
    if (job.work == Work::Logout) {
        std::lock_guard sessionLock(sessionMutex_);
        if (isActive(job.name) || std::any_of(relog_.members.begin(), relog_.members.end(),
            [&](const auto& member) { return sameName(member.name, job.name); })) {
            postMessage(Delivery::Notice, modtext::Text{"tsukuyomi.chat.bot.logoutAccountInUse",
                "Bot: leave with %s before removing the account", {std::string(job.name)}});
            return;
        }
        {
            std::lock_guard workLock(workMutex_);
            if (std::any_of(jobs_.begin(), jobs_.end(), [&](const Job& queued) {
                return queued.work == Work::LeaveSession && sameName(queued.name, job.name);
            })) {
                if (!stopping_) jobs_.push_back(job);
                return;
            }
        }
        const auto found = std::find_if(stored.accounts.begin(), stored.accounts.end(), [&](const auto& a) { return sameName(a.name, job.name); });
        if (found == stored.accounts.end()) { postMessage(Delivery::Notice, modtext::Text{"tsukuyomi.chat.bot.accountNotFound",
            "Bot: account not found"}, {}, 0); return; }
        const auto name = found->name;
        const auto xuid = found->xuid;
        accountStore::remove(stored.accounts, name);
        const bool saved = accountStore::save(path, stored.accounts);
        if (saved) {
            authCache_.erase(xuid);
            announceAccounts(stored.accounts);
        }
        postMessage(Delivery::Notice, saved ? modtext::Text{"tsukuyomi.chat.bot.removed",
            "Bot: removed %s", {std::string(name)}} : modtext::Text{"tsukuyomi.chat.bot.cannotSaveAccounts",
            "Bot: cannot save accounts"}, {}, 0);
        return;
    }
    WinHttp winHttp;
    CoolingHttp http(winHttp, httpCooldown_);
    if (job.work != Work::Login) {
        const auto earliest = lastNetworkJob_ + std::chrono::seconds(1);
        if (job.work == Work::LeaveSession) std::this_thread::sleep_until(earliest);
        else if (!pauseUntil(earliest)) return;
        lastNetworkJob_ = std::chrono::steady_clock::now();
    }
    if (job.work == Work::Login) {
        auto code = startDeviceCode(http);
        if (!code.value) { postMessage(Delivery::Notice, modtext::Text{"tsukuyomi.chat.bot.login",
            "Bot login: %s", {std::string(code.error)}}, {}, 0); return; }
        const auto& uri = code.value->verificationUri;
        const auto link = uri.find('?') == std::string::npos ? uri + "?otc=" + code.value->userCode : uri;
        const bool copied = clipboard::putText(link);
        if (!copied) log().warn(L"Bot: clipboard write failed");
        postMessage(Delivery::Notice, modtext::Text{"tsukuyomi.chat.bot.openAndEnter",
            "Open %s and enter %s%s",
                {std::string(uri), std::string(code.value->userCode), std::string((copied ? " (link copied to clipboard)" : ""))}}, {}, 0);
        const auto expires = std::chrono::steady_clock::now() + std::chrono::seconds(code.value->expiresInSec);
        auto interval = std::chrono::seconds(code.value->intervalSec);
        while (std::chrono::steady_clock::now() < expires) {
            if (!pauseUntil((std::min)(expires, std::chrono::steady_clock::now() + interval))) return;
            if (std::chrono::steady_clock::now() >= expires) break;
            auto polled = pollDeviceCode(http, *code.value);
            if (polled.first == PollState::SlowDown) { interval += std::chrono::seconds(5); continue; }
            if (polled.first == PollState::Pending) continue;
            if (polled.first != PollState::Done || !polled.second.value) {
                postMessage(Delivery::Notice, modtext::Text{"tsukuyomi.chat.bot.login",
                    "Bot login: %s", {std::string(polled.second.error)}}, {}, 0); return;
            }
            auto account = completeFirstLogin(http, *polled.second.value);
            if (!account.value) { postMessage(Delivery::Notice, modtext::Text{"tsukuyomi.chat.bot.login",
                "Bot login: %s", {std::string(account.error)}}, {}, 0); return; }
            const auto name = account.value->name;
            accountStore::upsert(stored.accounts, std::move(*account.value));
            const bool saved = accountStore::save(path, stored.accounts);
            if (saved) announceAccounts(stored.accounts);
            postMessage(Delivery::Notice, saved ? modtext::Text{"tsukuyomi.chat.bot.loggedAs",
                "Logged in as %s", {std::string(name)}} : modtext::Text{"tsukuyomi.chat.bot.cannotSaveAccounts",
                "Bot: cannot save accounts"}, {}, 0);
            return;
        }
        postMessage(Delivery::Notice, modtext::Text{"tsukuyomi.chat.bot.loginDeviceCodeExpired", "Bot login: device code expired"}, {}, 0);
        return;
    }
    const auto failed = failureFor(job.work);
    const auto found = std::find_if(stored.accounts.begin(), stored.accounts.end(), [&](const auto& a) { return sameName(a.name, job.name); });
    StoredAccount* account = found == stored.accounts.end() ? nullptr : &*found;
    if (!account) {
        if (job.work == Work::LeaveSession) log().warn(L"Bot: cannot leave the Xbox session because the account is missing");
        postMessage(failed, modtext::Text{"tsukuyomi.chat.bot.accountNotFoundUseTk",
            "Bot: account not found (use /tk bot accounts)"}, job.name, job.generation);
        return;
    }
    const auto previousRefresh = account->refreshToken;
    if (job.work == Work::LeaveSession) {
        auto authorization = xboxLiveAuthorization(http, *account, &authCache_[account->xuid]);
        if (account->refreshToken != previousRefresh) {
            if (accountStore::save(path, stored.accounts)) unsavedRefresh_.clear();
            else {
                unsavedRefresh_[account->xuid] = account->refreshToken;
                notice::failOnce("BotManager.leaveRefresh", L"Bot: cannot save refreshed account after leaving", "Bot: refreshed account could not be saved");
            }
        }
        const auto left = authorization.value ? mpsd::leave(http, *authorization.value, account->xuid, job.hostNetherNetId) : tsukuyomi::bot::Result<bool>{std::nullopt, authorization.error};
        if (left.value) log().info(L"Bot: {} left the host's Xbox session", std::wstring(account->name.begin(), account->name.end()));
        else (notice::failOnce("BotManager.nbD430", L"Bot: a bot could not leave the host's Xbox session", "Bot: a bot could not leave the host's Xbox session"), log().warn(L"Bot: {} could not leave the host's Xbox session ({})", std::wstring(account->name.begin(), account->name.end()),
            std::wstring(left.error.begin(), left.error.end())));
        return;
    }
    std::vector<std::uint8_t> foreignSpki;
    if (job.work == Work::Foreign) {
        const auto decoded = base64::decode(job.key);
        if (!decoded || decoded->empty()) { postMessage(failed, modtext::Text{"tsukuyomi.chat.bot.gameLoginKeyUnreadable",
            "Bot: the game's login key is unreadable"}, job.name, job.generation); return; }
        foreignSpki = *decoded;
    }
    const auto language = readGameLanguage();
    if (language.empty()) {
        postMessage(failed, modtext::Text{"tsukuyomi.chat.bot.cannotBuildLoginRequest",
            "Bot: cannot build login request"}, job.name, job.generation);
        return;
    }
    auto material = prepareLogin(http, *account, language, foreignSpki, job.hostNetherNetId != 0, &authCache_[account->xuid]);
    if (account->refreshToken != previousRefresh && !accountStore::save(path, stored.accounts)) {
        postMessage(failed, modtext::Text{"tsukuyomi.chat.bot.cannotSaveRefreshedAccount",
            "Bot: cannot save refreshed account"}, job.name, job.generation); return;
    }
    if (!material.value) { postMessage(failed, modtext::Text{"tsukuyomi.chat.bot.join",
        "Bot join: %s", {std::string(material.error)}}, job.name, job.generation); return; }
    std::string nonce;
    if ((job.work == Work::JoinExtra || job.work == Work::Foreign) && job.hostNetherNetId) {
        const auto asked = std::chrono::steady_clock::now();
        Rta rta;
        std::string rtaError;
        auto connection = rta.connectionId(material.value->xboxLiveAuthorization, rtaError);
        if (connection.empty()) {
            notice::failOnce("BotManager.activeJoin", L"Bot: Xbox RTA is unavailable; inactive join refused", "Bot join cancelled: Xbox RTA is unavailable");
            postMessage(failed, modtext::Text{"tsukuyomi.chat.bot.joinCannotJoinAsActive",
                "Bot join: cannot join as an active Xbox member: %s", {std::string(rtaError)}}, job.name, job.generation);
            return;
        }
        const mpsd::ActiveMember active{std::move(connection), crypto::newUuid()};
        bool told = false;
        auto got = mpsd::joinAndGetNonce(http, material.value->xboxLiveAuthorization, account->xuid, job.hostNetherNetId,
            [&](std::chrono::milliseconds delay) {
                if (!told && std::chrono::steady_clock::now() - asked >= std::chrono::seconds(10)) {
                    told = true;
                    postMessage(Delivery::Notice, modtext::Text{"tsukuyomi.chat.bot.waitingForHostHandOut",
                        "Bot %s: waiting for the host to hand out a join nonce (this can take about a minute)", {std::string(account->name)}}, {}, 0);
                }
                return pauseUntil(std::chrono::steady_clock::now() + delay);
            }, active);
        rta.close();
        const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - asked).count();
        if (!got.value) {
            log().warn(L"Bot: {} got no join nonce from the host's Xbox session after {} ms (as an active member)", std::wstring(account->name.begin(), account->name.end()), took);
            postMessage(failed, modtext::Text{"tsukuyomi.chat.bot.join", "Bot join: %s", {std::string(got.error)}}, job.name, job.generation); return;
        }
        log().info(L"Bot: {} joined the host's Xbox session as an active member and got a join nonce ({} ms)", std::wstring(account->name.begin(), account->name.end()), took);
        nonce = std::move(*got.value);
    }
    if (job.work == Work::Foreign) {
        if (material.value->foreignToken.empty()) { postMessage(failed, modtext::Text{"tsukuyomi.chat.bot.noTokenForGameKey",
            "Bot: no token for the game's key"}, job.name, job.generation); return; }
        post({Delivery::ForeignReady, {}, account->name, job.generation, std::move(material.value->foreignToken), {}, {}, std::move(nonce)});
        return;
    }
    auto data = defaultClientData(material.value->gamertag, material.value->playFabId, job.address, language,
        account->mcDeviceId, stableUuid("SelfSignedId:" + account->xuid + ":" + account->mcDeviceId));
    if (!data.empty() && !nonce.empty()) data["Nonce"] = nonce;
    const auto jwt = data.empty() ? std::string{} : clientDataJwt(material.value->loginKey, data);
    const auto request = jwt.empty() ? std::vector<std::uint8_t>{} : connectionRequest(loginJson(material.value->token), jwt);
    if (data.empty() || jwt.empty() || request.empty()) {
        postMessage(failed, modtext::Text{"tsukuyomi.chat.bot.cannotBuildLoginRequest",
            "Bot: cannot build login request"}, job.name, job.generation); return;
    }
    post({Delivery::PreparedExtra, {request.begin(), request.end()}, account->name, job.generation, material.value->token,
          std::make_shared<crypto::EcKey>(std::move(material.value->loginKey))});
}
BotManager::Delivery BotManager::failureFor(Work work)
{
    if (work == Work::Foreign) return Delivery::ForeignFailed;
    if (work == Work::Skin) return Delivery::SkinFailed;
    return work == Work::JoinExtra ? Delivery::Failed : Delivery::Notice;
}
std::optional<guest::Login> BotManager::guestLogin(const std::string& name, const Extra* host, std::string& error)
{
    if (host && !host->user) {
        if (!host->guestHost.known()) { error = host->name() + "'s login is unknown"; return std::nullopt; }
        auto login = guest::fromHost(host->guestHost, name, readGameLanguage());
        if (!login) error = "cannot build the login request";
        return login;
    }
    if (!isGuest(name)) { error = "not a seat"; return std::nullopt; }
    const auto seat = static_cast<std::uint8_t>(name[name.size() - 2] - '0');
    auto login = guest::fromGame(host ? net::userRequest() : net::sentRequest(), gamekey::sign, seat);
    if (!login) error = "your login is unknown; inject Tsukuyomi before joining the server";
    return login;
}
void BotManager::prepareSeat(bool relog, const std::string& name, std::uint64_t generation, const Extra* host)
{
    std::string error;
    auto login = guestLogin(name, host, error);
    if (!login) { postMessage(relog ? Delivery::RelogFailed : Delivery::Failed, modtext::Text{"tsukuyomi.chat.bot.cannotJoin",
        "Bot: %s cannot join (%s)", {std::string(name), std::string(error)}}, name, generation); return; }
    Result result{relog ? Delivery::RelogReady : Delivery::SeatReady, {}, name, generation};
    result.seat = std::move(*login);
    post(std::move(result));
}
BotManager::Extra* BotManager::findExtra(const std::string& name)
{
    for (auto& extra : extras_) if (!extra->user && sameName(extra->name(), name)) return extra.get();
    return nullptr;
}
bool BotManager::isActive(const std::string& name)
{
    if (findBot(name) || (possessing_ && sameName(possessed_, name))) return true;
    if (!gameAccount_.empty() && sameName(gameAccount_, name)) return true;
    if (extraRelog_.phase != ExtraRelog::Phase::None && extraRelog_.toBot() && sameName(extraRelog_.target, name)) return true;
    for (const auto& extra : extras_)
        for (std::size_t sub = extra->user ? 1 : 0; sub < net::kSubCount; ++sub)
            if (occupied(extra->slots[sub]) && sameName(extra->slots[sub].name, name)) return true;
    return false;
}
syntax::JoinMode BotManager::joinModeFor(const std::string& name) const
{
    const auto it = name.empty() ? joinModes_.end() : joinModes_.find(lowerKey(name));
    return it == joinModes_.end() ? syntax::JoinMode::Default : it->second;
}
void BotManager::setJoinMode(const std::string& name, syntax::JoinMode mode)
{
    if (mode == syntax::JoinMode::Default) joinModes_.erase(lowerKey(name));
    else joinModes_[lowerKey(name)] = mode;
}
void BotManager::applyJoinMode(Slot& slot)
{
    const auto mode = joinModeFor(slot.name);
    slot.session.setInvincible(mode == syntax::JoinMode::Invincible);
    slot.session.setRecording(mode == syntax::JoinMode::Replay);
    const int radius = net::gameRadius();
    if (mode == syntax::JoinMode::Replay && radius <= 0) {
        slot.session.setRecording(false);
        notice::failOnce("BotManager.replayRadius", L"Bot: recording radius is unknown; recording refused", "Bot recording refused: chunk radius is unknown");
        return;
    }
    slot.session.setChunkRadius(mode == syntax::JoinMode::Replay ? radius : 4);
    if (mode == syntax::JoinMode::Replay) {
        replay::BotCaptureSender sender;
        sender.subChunks = [&slot](std::int32_t dim, std::int32_t x, std::int32_t y, std::int32_t z, std::span<const std::array<std::int8_t, 3>> offsets) {
            return slot.session.sendPacket(codec().subChunkRequest(slot.session.sub(), dim, x, y, z, offsets), "subChunkRequest");
        };
        sender.blobStatus = [&slot](std::span<const std::uint64_t> misses, std::span<const std::uint64_t> hits) {
            return slot.session.sendPacket(codec().clientCacheBlobStatus(slot.session.sub(), misses, hits), "clientCacheBlobStatus");
        };
        std::string shown = slot.name;
        if (const std::string label = kUserLabel; shown.starts_with(label)) {
            const auto tag = readUserGamertag();
            if (tag.empty()) {
                slot.session.setRecording(false);
                notice::failOnce("BotManager.replayName", L"Bot: account name is unreadable; recording refused", "Bot recording refused: account name is unknown");
                return;
            }
            shown = tag + shown.substr(label.size());
        }
        slot.capture = std::make_shared<replay::BotCapture>(std::move(shown), std::move(sender));
        captures_.push_back(slot.capture);
    }
}
void BotManager::reapCaptures()
{
    for (auto it = captures_.begin(); it != captures_.end();) {
        auto& capture = *it;
        if (capture.use_count() == 1) capture->stop(true);
        for (auto& notice : capture->takeNotices()) pendingChat_.push_back(std::move(notice));
        replay::ReplayWorker::Result result;
        auto detach = [&] {
            auto clear = [&](Slot& slot) {
                if (slot.capture == capture) {
                    slot.capture.reset();
                    slot.session.setRecording(false);
                }
            };
            for (auto& slot : slots_) clear(slot);
            for (auto& extra : extras_)
                for (auto& slot : extra->slots) clear(slot);
        };
        if (capture->finished() && capture->takeResult(result)) {
            capture->stop(true);
            detach();
            modtext::Text text;
            if (result.saved) {
                char detail[96]{};
                std::snprintf(detail, sizeof(detail), " (%.1f s, %.1f MB)", result.ticks / 20.0, result.bytes / (1024.0 * 1024));
                const auto name = result.path.filename().string();
                text = result.sizeLimit
                    ? modtext::Text{"tsukuyomi.chat.replay.savedAtSizeLimit", "Replay: saved %s%s (3.5 GiB recording limit reached)", {name, detail}}
                    : modtext::Text{"tsukuyomi.chat.replay.saved", "Replay: saved %s%s", {name, detail}};
            } else if (!result.error.empty()) {
                text = {"tsukuyomi.chat.replay.saveFailed", "Replay: could not save: %s", {result.error}};
            }
            if (!text.pattern.empty()) {
                const auto english = text.english();
                log().info(L"Bot: {}", std::wstring(english.begin(), english.end()));
                pendingChat_.push_back(std::move(text));
            }
            if (result.unknownBlocks)
                pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.replayUnknownBlockIdsRecorded",
                    "Replay: %s: %s unknown block ids were recorded as stone", {std::string(capture->name()), std::to_string(result.unknownBlocks)}});
            it = captures_.erase(it);
        } else if (capture->stopped() && capture->finished()) {
            detach();
            it = captures_.erase(it);
        } else
            ++it;
    }
}
void BotManager::pumpCaptures(std::uint64_t now)
{
    std::uint8_t mask = 0;
    for (std::uint8_t sub = 0; sub < net::kSubCount; ++sub)
        if (slots_[sub].capture) mask |= static_cast<std::uint8_t>(1u << sub);
    net::setRecordingSubs(mask);
    net::setBlobTap(mask != 0);
    for (const auto& body : net::takeBlobCopies())
        for (auto& slot : slots_)
            if (slot.capture) slot.capture->onSharedBlobs(protocol::bytes(body));
    auto tick = [&](Slot& slot) {
        if (!slot.capture) return;
        if (slot.session.state() == State::Idle || slot.session.state() == State::Disconnected) {
            slot.capture.reset();
            return;
        }
        if (!online(slot)) return;
        const auto feet = slot.session.feet();
        gameplayer::CurrentScope scope(slot.gamePlayer.get() && gameplayer::authInputAvailable() ? &slot.gamePlayer : nullptr);
        slot.capture->tick(now, {feet.x, feet.y, feet.z, slot.session.yaw(), slot.session.pitch(), slot.session.onGround()}, static_cast<int>(std::floor(feet.x / 16.0f)),
                           static_cast<int>(std::floor(feet.z / 16.0f)));
    };
    for (auto& slot : slots_) tick(slot);
    for (auto& extra : extras_)
        for (auto& slot : extra->slots) tick(slot);
    reapCaptures();
}
const char* BotManager::joinModeLabel(const std::string& name) const
{
    return joinModeFor(name) == syntax::JoinMode::Replay ? "replay" : joinModeFor(name) == syntax::JoinMode::Invincible ? "invincible" : "";
}
chatcommand::TextReply BotManager::joinSub(std::string name, std::uint8_t sub)
{
    if (sub == 0 || sub >= net::kSubCount) return {{modtext::Text{"tsukuyomi.cmd.bot.seatNumber", "Bot: the seat number is 1 to 3"}}, true};
    const std::string hostLabel = gameAccount_.empty() ? std::string(kUserLabel) : gameAccount_;
    if (occupied(slots_[sub])) return {{modtext::Text{"tsukuyomi.cmd.bot.seatUseBy",
        "Bot: seat %s of %s is in use by %s", {std::to_string(sub), std::string(hostLabel), std::string(slots_[sub].name)}}}, true};
    if (possessing_ && sub == possessedSub_)
        return {{modtext::Text{"tsukuyomi.cmd.bot.seatBotYouControlling",
            "Bot: seat %s of %s is the bot you are controlling (%s)", {std::to_string(sub), std::string(hostLabel), std::string(possessed_)}}}, true};
    if (botCount() == 0 && !possessing_) {
        markMainPlayer();
        dropped_ = 0;
    }
    if (!possessing_ && !net::mainStartGame()) if (const auto local = readLocalPlayerIds()) net::setKeeperSelf(0, local->runtimeId);
    auto& slot = slots_[sub];
    slot = {};
    slot.name = std::move(name); slot.session.prepare(); slot.generation = ++generation_;
    prepareSeat(false, slot.name, slot.generation, nullptr);
    return {{modtext::Text{"tsukuyomi.cmd.bot.preparingLoginForSeatDetails",
        "Bot: preparing login for %s (seat %s)", {std::string(slot.name), std::to_string(sub)}}}, false};
}
chatcommand::TextReply BotManager::joinExtra(std::string name)
{
    if (!gameconn::available() || gameconn::protocolVersion() <= 0)
        return {{modtext::Text{"tsukuyomi.cmd.bot.botsTheirOwnConnectionsUnavailable",
            "Bot: bots on their own connections are unavailable in this game version (up to 3 bots share your connection)"}}, true};
    if (GameData::instance().integratedServer()) return {{modtext::Text{"tsukuyomi.cmd.bot.botsTheirOwnConnectionsNeed",
        "Bot: bots on their own connections need a server, not a local world (up to 3 bots share your connection)"}}, true};
    void* const mainPeer = net::mainPeer();
    if (!mainPeer) return {{modtext::Text{"tsukuyomi.cmd.bot.joinWorldWithMainPlayer", "Bot: join a world with the main player first"}}, true};
    if (!nethernet::available() || !nethernet::isNetherNet(mainPeer))
        return {{modtext::Text{"tsukuyomi.cmd.bot.yourConnectionNotNethernet", "Bot: your connection is not NetherNet"}}, true};
    std::string address;
    if (const auto server = net::serverAddress()) address = server->host + ":" + std::to_string(server->port);
    std::uint64_t hostNetherNetId = 0;
    if (address.empty())
        if (const auto host = nethernet::serverId(mainPeer); host && host->type == 1) hostNetherNetId = host->id;
    auto extra = std::make_unique<Extra>();
    extra->hostNetherNetId = hostNetherNetId;
    extra->address = address;
    auto& primary = extra->slots[0];
    primary.name = std::move(name);
    primary.generation = ++generation_;
    primary.session.prepare();
    enqueue({Work::JoinExtra, primary.name, primary.generation, address, {}, {}, hostNetherNetId});
    const auto reply = modtext::Text{"tsukuyomi.cmd.bot.preparingOwnConnection",
        "Bot: preparing login for %s (own connection, %s)",
            {std::string(primary.name), "NetherNet"}};
    extras_.push_back(std::move(extra));
    return {{reply}, false};
}
chatcommand::TextReply BotManager::joinExtraSub(std::string name, Extra& host, std::uint8_t sub)
{
    const std::string hostLabel = host.user ? std::string(kUserLabel) : host.name();
    if (host.slots[0].session.state() != State::Spawned) return {{modtext::Text{"tsukuyomi.cmd.bot.hasNotSpawnedYet",
        "Bot: %s has not spawned yet", {std::string(hostLabel)}}}, true};
    if (sub == 0 || sub >= net::kSubCount) return {{modtext::Text{"tsukuyomi.cmd.bot.seatNumber", "Bot: the seat number is 1 to 3"}}, true};
    if (occupied(host.slots[sub])) return {{modtext::Text{"tsukuyomi.cmd.bot.seatUseBy",
        "Bot: seat %s of %s is in use by %s", {std::to_string(sub), std::string(hostLabel), std::string(host.slots[sub].name)}}}, true};
    auto& slot = host.slots[sub];
    slot = {};
    slot.name = std::move(name); slot.session.prepare(); slot.generation = ++generation_;
    prepareSeat(false, slot.name, slot.generation, &host);
    return {{modtext::Text{"tsukuyomi.cmd.bot.preparingLoginForSeat",
        "Bot: preparing login for %s (seat %s of %s)", {std::string(slot.name), std::to_string(sub), std::string(hostLabel)}}}, false};
}
chatcommand::TextReply BotManager::joinSeat(const std::string& hostName, std::uint8_t sub)
{
    std::string name = guestKey(hostName, sub);
    const std::string hostLabel = hostName.empty() ? std::string(kUserLabel) : hostName;
    if (const auto rider = std::find_if(riders_.begin(), riders_.end(), [&](const Rider& r) {
            return r.sub == sub && (hostName.empty() ? r.host.empty() : sameName(r.host, hostName)); });
        rider != riders_.end())
        return {{modtext::Text{"tsukuyomi.cmd.bot.seatKeptForJoinsAgain",
            "Bot: seat %s of %s is kept for %s (it joins again after switching)",
                {std::to_string(sub), std::string(hostLabel), std::string(rider->name)}}}, true};
    const bool onGame = hostName.empty() ? gameAccount_.empty() : sameName(hostName, gameAccount_);
    if (onGame) return joinSub(std::move(name), sub);
    Extra* const host = hostName.empty() ? userExtra() : findExtra(hostName);
    if (!host) {
        if (hostName.empty()) return {{modtext::Text{"tsukuyomi.cmd.bot.yourAccountNotServerYet",
            "Bot: your account is not on the server yet"}}, true};
        if (isActive(hostName)) return {{modtext::Text{"tsukuyomi.cmd.bot.seatNameBotJoinedWith",
            "Bot: %s is in a seat; name a bot that joined with join <name> 0", {std::string(hostName)}}}, true};
        return {{modtext::Text{"tsukuyomi.cmd.bot.notActiveUseYourGamertag",
            "Bot: %s is not active (use your gamertag to share your account's connection)", {std::string(hostName)}}}, true};
    }
    return joinExtraSub(std::move(name), *host, sub);
}
std::optional<std::string> BotManager::seatOccupant(const std::string& hostName, std::uint8_t sub)
{
    if (const auto guest = guestKey(hostName, sub); isActive(guest)
        || std::any_of(riders_.begin(), riders_.end(), [&](const Rider& r) { return sameName(r.name, guest); }))
        return guest;
    const bool onGame = hostName.empty() ? gameAccount_.empty() : sameName(hostName, gameAccount_);
    if (onGame) {
        if (occupied(slots_[sub])) return slots_[sub].name;
        if (possessing_ && sub == possessedSub_) return possessed_;
    } else if (Extra* const host = hostName.empty() ? userExtra() : findExtra(hostName); host && occupied(host->slots[sub]))
        return host->slots[sub].name;
    for (const auto& rider : riders_)
        if (rider.sub == sub && (hostName.empty() ? rider.host.empty() : sameName(rider.host, hostName))) return rider.name;
    return std::nullopt;
}
void BotManager::leaveExtraSub(Extra& extra, std::uint8_t sub, bool send)
{
    if (sub == 0 || sub >= net::kSubCount) return;
    auto& slot = extra.slots[sub];
    if (send && online(slot)) {
        if (auto packet = codec().disconnect(sub); !packet.empty()) { extra.connection.send({packet}); extra.connection.flush(); }
        else notice::failOnce("BotManager.disconnectSub", L"Bot: sub-client Disconnect could not be built; graceful leave stopped", "Bot: could not send Disconnect for an extra sub-client");
    }
    if (gameterrain::owner() == &slot.session) terrainReleasePending_ = true;
    slot = {};
}
void BotManager::leaveExtra(std::size_t index, bool send, bool keepSession)
{
    if (index >= extras_.size()) return;
    auto& extra = *extras_[index];
    if (gameterrain::owner() == &extra.slots[0].session) terrainReleasePending_ = true;
    for (std::uint8_t sub = net::kSubCount - 1; sub > 0; --sub) leaveExtraSub(extra, sub, send);
    bool linger = false;
    if (send && online(extra.slots[0])) {
        if (auto packet = codec().disconnect(0); !packet.empty()) { extra.connection.send({packet}); extra.connection.flush(); linger = true; }
        else notice::failOnce("BotManager.disconnectExtra", L"Bot: extra-connection Disconnect could not be built; graceful leave stopped", "Bot: could not send Disconnect for an extra connection");
    }
    if (extra.hostNetherNetId && !extra.name().empty() && !keepSession)
        enqueue({Work::LeaveSession, extra.name(), 0, {}, {}, {}, extra.hostNetherNetId});
    if (linger) lingering_.push_back({std::move(extras_[index]), steadyMs() + kExtraLingerMs});
    else extra.connection.close("left");
    extras_.erase(extras_.begin() + static_cast<std::ptrdiff_t>(index));
}
void BotManager::closeLingering(bool all)
{
    const auto now = steadyMs();
    std::erase_if(lingering_, [&](Lingering& l) {
        if (!all && now < l.until) return false;
        l.extra->connection.close("left");
        return true;
    });
}
void BotManager::leaveExtras(bool send)
{
    while (!extras_.empty()) leaveExtra(extras_.size() - 1, send);
    mainGoneSince_ = 0;
}
void BotManager::pumpExtras()
{
    closeLingering(false);
    const auto now = steadyMs();
    for (std::size_t i = 0; i < extras_.size();) {
        auto& extra = *extras_[i];
        auto& primary = extra.slots[0];
        if (primary.session.state() == State::Preparing) { ++i; continue; }
        for (const auto& packet : extra.connection.pump(now)) {
            const auto header = protocol::readHeader(protocol::bytes(packet));
            if (!header || header->recipient >= net::kSubCount) continue;
            const auto body = protocol::bytes(packet).subspan(header->bodyOffset);
            if (header->recipient == 0) {
                if (header->id == 0x0b) {
                    if (const auto start = possess::readStartGameHead(body)) {
                        extra.keeper.setSelf(start->runtimeId);
                    }
                }
                if (possess::StateKeeper::wants(header->id)) {
                    extra.keeper.observe(header->id, body);
                }
            }
            if(header->id==0x88 && header->recipient==0)for(auto& s:extra.slots)if(s.capture && s.session.sub()!=0)s.capture->onSharedBlobs(body);
            auto& slot = extra.slots[header->recipient];
            if (const auto* const terrainOwner = gameterrain::owner()) {
                const bool ownerHere = std::any_of(extra.slots.begin(), extra.slots.end(), [&](const Slot& s) { return &s.session == terrainOwner; });
                if (header->id == 0xae && &slot.session == terrainOwner) { terrainExtra_.push_back(packet); if(slot.capture)slot.capture->onPacket(header->id,body); continue; }
                if (header->id == 0x88 && header->recipient == 0 && ownerHere) terrainExtra_.push_back(packet);
            }
            if (!online(slot)) continue;
            ++slot.received;
            {
                const auto* const game = gameScope(slot);
                gameplayer::CurrentScope scope(game);
                slot.session.setGameContext(game != nullptr);
                slot.session.onPacket(header->id, body);
            }
            if(slot.capture)slot.capture->onPacket(header->id,body);
        }
        const bool closed = extra.connection.phase() == ExtraConnection::Phase::Closed;
        for (std::uint8_t sub = 0; sub < net::kSubCount; ++sub) {
            auto& slot = extra.slots[sub];
            if (closed && online(slot)) slot.session.fail(extra.connection.reason());
            if (!closed && online(slot)) tickSession(slot, now);
            const auto outgoing = slot.session.takeOutgoing();
            if (!closed && !outgoing.empty()) extra.connection.send(outgoing);
        }
        extra.connection.flush();
        for (std::uint8_t sub = 0; sub < net::kSubCount; ++sub) {
            auto& slot = extra.slots[sub];
            const std::string label = sub == 0 ? slot.name + " (own connection)" : slot.name + " (seat of " + primary.name + ")";
            for (const auto& event : slot.session.takeEvents()) {
                log().info(L"Bot: {}: {}", std::wstring(label.begin(), label.end()), std::wstring(event.begin(), event.end()));
                pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.detailsDetails",
                    "Bot %s: %s", {std::string(slot.name), std::string(event)}});
            }
            for (const auto& note : slot.session.takeNotes())
                log().info(L"Bot: {}: {}", std::wstring(label.begin(), label.end()), std::wstring(note.begin(), note.end()));
            collectCommandOutputs(slot);
            if (sub != 0 && slot.session.state() == State::Disconnected) {
                if (gameterrain::owner() == &slot.session) terrainReleasePending_ = true;
                slot = {};
            }
        }
        if (closed || primary.session.state() == State::Disconnected) {
            for (std::uint8_t sub = 1; sub < net::kSubCount; ++sub)
                if (occupied(extra.slots[sub])) pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.leftWith",
                    "Bot %s left with %s", {std::string(extra.slots[sub].name), std::string(primary.name)}});
            leaveExtra(i, false);
            continue;
        }
        ++i;
    }
}
BotManager::Slot* BotManager::findBot(const std::string& name)
{
    for (std::uint8_t sub = 1; sub < net::kSubCount; ++sub)
        if (occupied(slots_[sub]) && sameName(slots_[sub].name, name)) return &slots_[sub];
    return nullptr;
}
std::size_t BotManager::botCount() const
{
    return static_cast<std::size_t>(std::count_if(slots_.begin() + 1, slots_.end(), [](const Slot& slot) { return occupied(slot); }));
}
void BotManager::leaveSlot(std::uint8_t sub, bool send)
{
    auto& slot = slots_[sub];
    if (send && online(slot) && !sendBotDisconnect(sub))
        clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.disconnectCouldNotSent",
            "Bot: disconnect could not be sent"}.resolve());
    if (gameterrain::owner() == &slot.session) terrainReleasePending_ = true;
    slot = {};
    net::deactivate(sub);
}
void BotManager::leaveAll(bool send)
{
    inventoryView_.abandon();
    const bool closeGame = send && (possessing_ || !gameAccount_.empty() || extraRelog_.phase == ExtraRelog::Phase::Rejoining);
    bool unsent = false;
    for (std::uint8_t sub = 0; sub < net::kSubCount; ++sub)
        if (send && online(slots_[sub]) && !sendBotDisconnect(sub)) unsent = true;
    if (unsent) clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.disconnectCouldNotSent",
        "Bot: disconnect could not be sent"}.resolve());
    gameterrain::end(true);
    terrainReleasePending_ = false;
    net::setTerrainRoute(-1, false);
    terrainExtra_.clear();
    for (auto& slot : slots_) slot = {};
    net::deactivateAll();
    possessing_ = false; possessed_.clear(); net::setPumpWanted(false);
    leaveExtras(send);
    endGameAccount();
    riders_.clear(); pendingPossess_ = {}; homes_.clear();
    if (closeGame) net::schedule(gamecodec::disconnectToGame("Tsukuyomi stopped while you were controlling the bot"), 0);
}
void BotManager::markMainPlayer()
{
    playerSerial_ = GameData::instance().playerSerial();
    mainPlayer_ = GameData::instance().player();
    mainLogin_ = net::loginCount();
}
bool BotManager::mainPlayerReplaced()
{
    const auto serial = GameData::instance().playerSerial();
    if (serial == playerSerial_) return false;
    if (GameData::instance().player() == mainPlayer_ && net::loginCount() == mainLogin_) {
        if (loggedRegrab_ < 4) {
            ++loggedRegrab_;
            log().info(L"Bot: the main player was re-grabbed (serial {} -> {}, same player and login); bots stay", playerSerial_, serial);
        }
        playerSerial_ = serial;
        return false;
    }
    return true;
}
void BotManager::releaseDisconnected()
{
    for (std::uint8_t sub = 0; sub < net::kSubCount; ++sub) {
        if (slots_[sub].session.state() != State::Disconnected) continue;
        if (gameterrain::owner() == &slots_[sub].session) terrainReleasePending_ = true;
        slots_[sub] = {};
        if (sub != 0) net::deactivate(sub);
    }
}
chatcommand::TextReply BotManager::command(const std::vector<std::string>& args)
{
    if (!running_.load(std::memory_order_acquire)) return {{modtext::Text{"tsukuyomi.cmd.bot.unavailable", "Bot is unavailable"}}, true};
    const auto words = syntax::toWords(args);
    if (!words) return {{modtext::Text{"tsukuyomi.cmd.bot.invalidNameCheckQuotes", "Bot: invalid name (check the quotes)"}}, true};
    const auto parsed = syntax::parse(*words);
    if (!parsed.command) return {syntax::usageTexts(words->empty() || words->front().quoted ? "" : words->front().text), true};
    const auto& c = *parsed.command;
    using syntax::Verb;
    std::lock_guard lock(sessionMutex_);
    const bool action = c.verb == Verb::Walk || c.verb == Verb::Follow || c.verb == Verb::Stop || c.verb == Verb::Build
        || c.verb == Verb::Eat || c.verb == Verb::Use || c.verb == Verb::Hotbar || c.verb == Verb::Inventory
        || c.verb == Verb::EnderChest || c.verb == Verb::Loader || c.verb == Verb::Craft;
    if ((action || c.verb == Verb::JoinAccount || c.verb == Verb::JoinGuest) && !gamecodec::instance())
        return {{modtext::Text{"tsukuyomi.cmd.bot.gamePacketFunctionsUnavailableSee",
            "Bot: the game's packet functions are unavailable (see Tsukuyomi.log)"}}, true};
    if (action) return actionCommand(c);
    const bool busy = relog_.phase != Relog::Phase::None;
    switch (c.verb) {
    case Verb::Status: return statusCommand();
    case Verb::Login: {
        { std::lock_guard workLock(workMutex_);
          if (loginBusy_) return {{modtext::Text{"tsukuyomi.cmd.bot.loginAlreadyRunning", "Bot login is already running"}}, true};
          loginBusy_ = true; }
        enqueue({Work::Login, {}, 0});
        return {{modtext::Text{"tsukuyomi.cmd.bot.requestingDeviceCode", "Bot: requesting device code"}}, false};
    }
    case Verb::Accounts: enqueue({Work::Accounts, {}, 0}); return {};
    case Verb::Logout:
        if (isActive(c.account)) return {{modtext::Text{"tsukuyomi.chat.bot.logoutAccountInUse",
            "Bot: leave with %s before removing the account", {std::string(c.account)}}}, true};
        enqueue({Work::Logout, c.account, 0}); return {};
    case Verb::JoinAccount: return joinAccountCommand(c, busy);
    case Verb::JoinGuest: return joinGuestCommand(c, busy);
    case Verb::LeaveAll: return leaveAllCommand(busy);
    default: break;
    }
    std::string target;
    if (c.target) {
        const auto resolved = resolveTarget(*c.target);
        if (resolved.error) return *resolved.error;
        target = resolved.name;
    }
    if (c.verb == Verb::Switch && (!gameAccount_.empty() || extraRelog_.phase != ExtraRelog::Phase::None)) {
        if (extraRelog_.phase != ExtraRelog::Phase::None) return {{modtext::Text{"tsukuyomi.cmd.bot.switchingProgress",
            "Bot: switching is in progress"}}, true};
        if (possessing_) {
            if (!target.empty() && sameName(target, possessed_)) return {{modtext::Text{"tsukuyomi.cmd.bot.youAlreadyControlling",
                "Bot: you are already controlling %s", {std::string(possessed_)}}}, true};
            if (!target.empty() && sameName(target, gameAccount_))
                return {{modtext::Text{"tsukuyomi.cmd.bot.switchBackYourAccountFirst",
                    "Bot: switch back to your account first (/tk bot switch), then to %s", {std::string(gameAccount_)}}}, true};
        }
        if (target.empty() || sameName(target, gameAccount_)) return extraRelogSwitch({});
        if (findExtra(target)) return extraRelogSwitch(target);
        if (isActive(target)) {
            pendingPossess_ = {target, steadyMs()};
            auto reply = extraRelogSwitch({});
            if (reply.error) { pendingPossess_ = {}; return reply; }
            reply.lines.push_back(modtext::Text{"tsukuyomi.cmd.bot.rejoiningAsYourAccountFirst",
                "Bot: rejoining as your account first, then switching to %s", {std::string(target)}});
            return reply;
        }
        return {{modtext::Text{"tsukuyomi.cmd.bot.notActive", "Bot: %s is not active", {std::string(target)}}}, true};
    }
    if (c.verb == Verb::Switch) {
        Extra* const extra = target.empty() ? nullptr : findExtra(target);
        if (extra) {
            if (relog_.phase != Relog::Phase::None) return {{modtext::Text{"tsukuyomi.cmd.bot.switchingProgress",
                "Bot: switching is in progress"}}, true};
            return extraRelogSwitch(extra->name());
        }
        return relogSwitch(target);
    }
    if (target.empty()) return {{modtext::Text{"tsukuyomi.cmd.bot.yourAccountNameBotOr",
        "Bot: that is your account; name a bot (or leaveall)"}}, true};
    if (busy) return {{modtext::Text{"tsukuyomi.cmd.bot.switchingProgress", "Bot: switching is in progress"}}, true};
    if (possessing_ && sameName(possessed_, target))
        return {{modtext::Text{"tsukuyomi.cmd.bot.youControllingSwitchBackYour",
            "Bot: you are controlling %s; switch back to your account first (/tk bot switch)", {std::string(possessed_)}}}, true};
    setHome(target, {});
    if (const auto rider = std::find_if(riders_.begin(), riders_.end(), [&](const Rider& r) { return sameName(r.name, target); });
        rider != riders_.end()) {
        const auto name = rider->name;
        riders_.erase(rider);
        return {{modtext::Text{"tsukuyomi.cmd.bot.left", "Bot: %s left", {std::string(name)}}}, false};
    }
    for (std::size_t i = 0; i < extras_.size(); ++i) {
        auto& extra = *extras_[i];
        if (!extra.user && sameName(extra.name(), target)) {
            const auto name = extra.name();
            std::string riders;
            for (std::uint8_t sub = 1; sub < net::kSubCount; ++sub)
                if (occupied(extra.slots[sub])) riders += (riders.empty() ? "" : ", ") + extra.slots[sub].name;
            leaveExtra(i, true);
            return {{modtext::Text{"tsukuyomi.cmd.bot.leftDetails",
                "Bot: %s left%s", {std::string(name), std::string((riders.empty() ? std::string() : " (with " + riders + ")"))}}}, false};
        }
        for (std::uint8_t sub = 1; sub < net::kSubCount; ++sub)
            if (occupied(extra.slots[sub]) && sameName(extra.slots[sub].name, target)) {
                const auto name = extra.slots[sub].name;
                leaveExtraSub(extra, sub, true);
                return {{modtext::Text{"tsukuyomi.cmd.bot.left", "Bot: %s left", {std::string(name)}}}, false};
            }
    }
    Slot* const slot = findBot(target);
    if (!slot) return {{modtext::Text{"tsukuyomi.cmd.bot.notActive", "Bot: %s is not active", {std::string(target)}}}, true};
    const auto name = slot->name;
    leaveSlot(static_cast<std::uint8_t>(slot - slots_.data()), true);
    return {{modtext::Text{"tsukuyomi.cmd.bot.left", "Bot: %s left", {std::string(name)}}}, false};
}
chatcommand::TextReply BotManager::statusCommand()
{
    std::vector<modtext::Text> lines;
    const auto displayState = [](State state) {
        const auto label = stateLabel(state);
        return modtext::text(label.key, label.english);
    };
    const auto yourAccount = modtext::text(kUserLabelText.key, kUserLabel);
    const auto gone = modtext::text("tsukuyomi.cmd.bot.accountGone", "(gone)");
    const auto addSeat = [&](const Slot& slot) {
        const auto* mode = joinModeLabel(slot.name);
        if (*mode) {
            lines.push_back({"tsukuyomi.cmd.bot.seatStatusWithMode", "Bot %s (%s): %s, received %s",
                             {slot.name, mode, displayState(slot.session.state()), std::to_string(slot.received)}});
        } else {
            lines.push_back({"tsukuyomi.cmd.bot.seatStatus", "Bot %s: %s, received %s",
                             {slot.name, displayState(slot.session.state()), std::to_string(slot.received)}});
        }
    };
    if (possessing_) {
        lines.push_back({"tsukuyomi.cmd.bot.controllingStatus", "Bot: you are controlling %s; %s: %s",
                         {possessed_, gameAccount_.empty() ? yourAccount : gameAccount_,
                          occupied(slots_[0]) ? displayState(slots_[0].session.state()) : gone}});
    }
    for (std::uint8_t sub = 1; sub < net::kSubCount; ++sub) {
        if (occupied(slots_[sub])) addSeat(slots_[sub]);
    }
    for (const auto& extra : extras_) {
        const auto& primary = extra->slots[0];
        if (!extra->user) {
            const auto* mode = joinModeLabel(primary.name);
            if (*mode) {
                lines.push_back({"tsukuyomi.cmd.bot.ownConnectionWithMode", "Bot %s (own connection, %s, %s): %s, received %s",
                                 {primary.name, "NetherNet", mode, displayState(primary.session.state()), std::to_string(primary.received)}});
            } else {
                lines.push_back({"tsukuyomi.cmd.bot.ownConnection", "Bot %s (own connection, %s): %s, received %s",
                                 {primary.name, "NetherNet", displayState(primary.session.state()), std::to_string(primary.received)}});
            }
        }
        for (std::uint8_t sub = 1; sub < net::kSubCount; ++sub) {
            if (occupied(extra->slots[sub])) addSeat(extra->slots[sub]);
        }
    }
    if (!gameAccount_.empty()) {
        const Extra* const user = userExtra();
        const auto status = user ? modtext::format("tsukuyomi.cmd.bot.accountOwnConnection", "%s on its own connection",
                                                  {displayState(user->slots[0].session.state())}) : gone;
        lines.push_back(possessing_ ? modtext::Text{"tsukuyomi.cmd.bot.yourAccountStatus", "Bot: your account: %s", {status}}
                                   : modtext::Text{"tsukuyomi.cmd.bot.rejoinedStatus", "Bot: you are %s (rejoined); your account: %s",
                                                   {gameAccount_, status}});
    }
    for (const auto& rider : riders_) {
        lines.push_back({"tsukuyomi.cmd.bot.waitingRejoinSeat", "Bot %s: waiting to rejoin in a seat of %s",
                         {rider.name, rider.host.empty() ? yourAccount : rider.host}});
    }
    if (!pendingPossess_.name.empty()) lines.push_back(modtext::Text{"tsukuyomi.cmd.bot.switchingAfterGettingReady",
        "Bot: switching to %s after getting it ready", {std::string(pendingPossess_.name)}});
    if (extraRelog_.phase == ExtraRelog::Phase::Preparing) lines.push_back(modtext::Text{"tsukuyomi.cmd.bot.preparingRejoin",
        "Bot: preparing to rejoin"});
    else if (extraRelog_.phase == ExtraRelog::Phase::Rejoining) lines.push_back(modtext::Text{"tsukuyomi.cmd.bot.rejoining", "Bot: rejoining"});
    if (relog_.phase == Relog::Phase::Preparing) lines.push_back(modtext::Text{"tsukuyomi.cmd.bot.preparingRejoin", "Bot: preparing to rejoin"});
    else if (relog_.phase == Relog::Phase::Rejoining) lines.push_back(modtext::Text{"tsukuyomi.cmd.bot.rejoining", "Bot: rejoining"});
    if (lines.empty()) lines.push_back(modtext::Text{"tsukuyomi.cmd.bot.noBotActive", "Bot: no bot is active"});
    if (dropped_) lines.push_back(modtext::Text{"tsukuyomi.cmd.bot.droppedReceivedPacket",
        "Bot: dropped %s received packet(s)", {std::to_string(dropped_)}});
    return {lines, false};
}
chatcommand::TextReply BotManager::leaveAllCommand(bool busy)
{
    if (busy || extraRelog_.phase != ExtraRelog::Phase::None) return {{modtext::Text{"tsukuyomi.cmd.bot.switchingProgress",
        "Bot: switching is in progress"}}, true};
    if (possessing_ || !gameAccount_.empty())
        return {{modtext::Text{"tsukuyomi.cmd.bot.youControllingBotSwitchBack",
            "Bot: you are controlling a bot; switch back to your account first (/tk bot switch)"}}, true};
    std::vector<std::string> names;
    for (std::uint8_t sub = 1; sub < net::kSubCount; ++sub) if (occupied(slots_[sub])) names.push_back(slots_[sub].name);
    for (const auto& extra : extras_)
        for (std::uint8_t sub = extra->user ? 1 : 0; sub < net::kSubCount; ++sub)
            if (occupied(extra->slots[sub])) names.push_back(extra->slots[sub].name);
    for (const auto& rider : riders_) names.push_back(rider.name);
    if (names.empty()) return {{modtext::Text{"tsukuyomi.cmd.bot.noBotActive", "Bot: no bot is active"}}, true};
    for (const auto& name : names) setHome(name, {});
    leaveAll(true);
    std::string list;
    for (const auto& name : names) list += (list.empty() ? "" : ", ") + name;
    return {{modtext::Text{"tsukuyomi.cmd.bot.left", "Bot: %s left", {std::string(list)}}}, false};
}
BotManager::ResolvedTarget BotManager::resolveTarget(const syntax::Target& target)
{
    const std::string& me = userGamertag();
    const bool isMe = !me.empty() && sameName(target.name, me);
    if (target.sub < 0 || target.sub >= static_cast<std::int32_t>(net::kSubCount))
        return {{}, chatcommand::TextReply{{modtext::Text{"tsukuyomi.cmd.bot.numberAccountItselfOrIts",
            "Bot: the number is 0 (the account itself) or 1 to 3 (its seats)"}}, true}};
    if (target.sub == 0) {
        if (isMe) return {};
        return {target.name, std::nullopt};
    }
    const auto sub = static_cast<std::uint8_t>(target.sub);
    const std::string host = isMe ? std::string() : target.name;
    if (const auto occupant = seatOccupant(host, sub)) return {*occupant, std::nullopt};
    std::string hint;
    if (!isMe && me.empty() && !findExtra(host) && !sameName(host, gameAccount_))
        hint = " (your own gamertag is unknown: inject before entering the world to use it)";
    return {{}, chatcommand::TextReply{{modtext::Text{"tsukuyomi.cmd.bot.noBotSeat",
        "Bot: no bot is in seat %s of %s%s", {std::to_string(sub), std::string((isMe ? std::string(kUserLabel) : host)), std::string(hint)}}}, true}};
}
const std::string& BotManager::userGamertag()
{
    if (userGamertagLogin_ != net::loginCount()) {
        userGamertagLogin_ = net::loginCount();
        userGamertagShown_ = readUserGamertag();
        userGamertag_ = lowerKey(userGamertagShown_);
    }
    return userGamertag_;
}
chatcommand::TextReply BotManager::actionCommand(const syntax::Command& c)
{
    using syntax::Verb;
    if (relog_.phase != Relog::Phase::None || extraRelog_.phase != ExtraRelog::Phase::None)
        return {{modtext::Text{"tsukuyomi.cmd.bot.switchingProgress", "Bot: switching is in progress"}}, true};
    const auto resolved = resolveTarget(*c.target);
    if (resolved.error) return *resolved.error;
    if (resolved.name.empty()) return {{modtext::Text{"tsukuyomi.cmd.bot.yourAccountNameBot", "Bot: that is your account; name a bot"}}, true};
    const auto& name = resolved.name;
    const bool screenVerb = c.verb == Verb::Inventory || c.verb == Verb::EnderChest;
    if (screenVerb && inventoryView_.isOpen()) {
        const auto opened = inventoryView_.name();
        inventoryView_.close(true);
        return {{modtext::Text{"tsukuyomi.cmd.bot.closedInventory", "Bot: closed %s's inventory", {std::string(opened)}}}, false};
    }
    if (possessing_ && sameName(possessed_, name)) return {{modtext::Text{"tsukuyomi.cmd.bot.youControlling",
        "Bot: you are controlling %s", {std::string(name)}}}, true};
    Slot* const slot = findActingBot(name);
    if (!slot) return {{modtext::Text{"tsukuyomi.cmd.bot.notActive", "Bot: %s is not active", {std::string(name)}}}, true};
    if (screenVerb && botscreen::alive(slot->gamePlayer.get()) && botscreen::hidden(slot->gamePlayer.get())) {
        return {{modtext::Text{"tsukuyomi.cmd.bot.loaderOrCraftUsingBot",
            "Bot: %s's loader or craft is using the bot screen; /tk bot stop it first", {std::string(slot->name)}}}, true};
    }
    if (screenVerb && botscreen::visiblePlayer()) {
        if (!hooks::popTopScreen()) return {{modtext::Text{"tsukuyomi.cmd.bot.cannotCloseBotScreen", "Bot: cannot close the bot's screen"}}, true};
        return {{modtext::Text{"tsukuyomi.cmd.bot.closingBotScreen", "Bot: closing the bot's screen"}}, false};
    }
    auto& session = slot->session;
    if (session.invincible()) return {{modtext::Text{"tsukuyomi.cmd.bot.usesInvincibleConnection",
        "Bot: %s uses the invincible connection", {std::string(name)}}}, true};
    if (!session.canAct()) return {{modtext::Text{"tsukuyomi.cmd.bot.cannotActBeforeSpawningOr",
        "Bot: %s cannot act before spawning or while dead", {std::string(name)}}}, true};
    const syntax::Origin origin{session.feet(), session.pitch(), session.yaw()};
    std::optional<std::string> reason;
    modtext::Text accepted;
    switch (c.verb) {
    case Verb::Hotbar:
        if (c.slot < 1 || c.slot > 9) return {{modtext::Text{"tsukuyomi.cmd.bot.hotbarSlot", "Bot: the hotbar slot is 1 to 9"}}, true};
        if (!slot->gamePlayer.get()) return {{modtext::Text{"tsukuyomi.cmd.bot.hasNoGamePlayerYet",
            "Bot: %s has no game player yet (see Tsukuyomi.log)", {std::string(name)}}}, true};
        slot->pendingHotbar = static_cast<std::uint8_t>(c.slot - 1);
        accepted = {"tsukuyomi.cmd.bot.holdingHotbarSlot", "Bot %s: holding hotbar slot %s", {slot->name, std::to_string(c.slot)}};
        break;
    case Verb::Inventory: {
        gameplayer::CurrentScope scope(slot->gamePlayer.get() && gameplayer::authInputAvailable() ? &slot->gamePlayer : nullptr);
        const auto refuse = [](modtext::Text reason) -> chatcommand::TextReply { return {{std::move(reason)}, true}; };
        if (!botscreen::available()) return refuse(modtext::Text{"tsukuyomi.cmd.bot.gameInventoryScreenForBots",
            "Bot: the game's inventory screen for bots is unavailable (see Tsukuyomi.log)"});
        if (!slot->gamePlayer.get() || !gameplayer::authInputAvailable()) return refuse(modtext::Text{"tsukuyomi.cmd.bot.hasNoGamePlayerYet",
            "Bot: %s has no game player yet (see Tsukuyomi.log)", {std::string(name)}});
        if (botscreen::visiblePlayer() || botscreen::expecting()) return refuse(modtext::Text{"tsukuyomi.cmd.bot.botInventoryScreenAlreadyOpen",
            "Bot: a bot's inventory screen is already open"});
        if (inventoryView_.isOpen() || containerui::hasScreen()) return refuse(modtext::Text{"tsukuyomi.cmd.bot.closeCurrentContainerScreenFirst",
            "Bot: close the current container screen first"});
        if (!net::connected()) return refuse(modtext::Text{"tsukuyomi.cmd.bot.mainPlayerNotConnected", "Bot: the main player is not connected"});
        botscreen::expect(slot->gamePlayer.get());
        session.setScreen(true, false); screenAsked_ = {session.serverAliveMs(), steadyMs()};
        if (!session.openInventoryOnServer()) {
            botscreen::cancel(); session.setScreen(false, false);
            return refuse(modtext::Text{"tsukuyomi.cmd.bot.cannotOpenBotInventoryServer", "Bot: cannot open the bot's inventory on the server"});
        }
        return {{modtext::Text{"tsukuyomi.cmd.bot.openingInventory", "Bot: opening %s's inventory", {std::string(name)}}}, false};
    }
    case Verb::EnderChest: {
        const auto refuse = [](modtext::Text reason) -> chatcommand::TextReply { return {{std::move(reason)}, true}; };
        if (!botscreen::available()) return refuse(modtext::Text{"tsukuyomi.cmd.bot.gameScreensForBotsUnavailable",
            "Bot: the game's screens for bots are unavailable (see Tsukuyomi.log)"});
        if (!slot->gamePlayer.get() || !gameplayer::authInputAvailable()) return refuse(modtext::Text{"tsukuyomi.cmd.bot.hasNoGamePlayerYet",
            "Bot: %s has no game player yet (see Tsukuyomi.log)", {std::string(name)}});
        if (botscreen::visiblePlayer() || botscreen::expecting()) return refuse(modtext::Text{"tsukuyomi.cmd.bot.botScreenAlreadyOpenOr",
            "Bot: a bot's screen is already open or opening"});
        if (inventoryView_.isOpen() || containerui::hasScreen()) return refuse(modtext::Text{"tsukuyomi.cmd.bot.closeCurrentContainerScreenFirst",
            "Bot: close the current container screen first"});
        if (!net::connected()) return refuse(modtext::Text{"tsukuyomi.cmd.bot.mainPlayerNotConnected", "Bot: the main player is not connected"});
        const auto mine = gamepath::playerDimension();
        const auto theirs = session.dimension();
        if (!mine || !theirs || *mine != *theirs) return refuse(modtext::Text{"tsukuyomi.cmd.bot.mustYourDimension",
            "Bot: %s must be in your dimension", {std::string(name)}});
        auto chests = ItemJob::findBlocks(session.position(), "minecraft:ender_chest", ItemJob::BotWorld{});
        if (chests.empty()) return refuse(modtext::Text{"tsukuyomi.cmd.bot.hasNoEnderChestWithin",
            "Bot: %s has no ender chest within %s blocks (the reach the server accepts)",
                {std::format("{}", name), std::format("{}", ItemJob::kServerReach)}});
        const auto first = chests.front();
        const auto count = chests.size();
        botscreen::expect(slot->gamePlayer.get());
        session.setScreen(true, false); screenAsked_ = {session.serverAliveMs(), steadyMs()};
        enderOpen_ = EnderOpen{slot->name, std::move(chests)};
        if (const auto why = clickNextEnderChest(*slot)) {
            enderOpen_.reset(); botscreen::cancel(); session.setScreen(false, false);
            return refuse(modtext::Text{"tsukuyomi.cmd.bot.cannotOpenEnderChest", "Bot: cannot open the ender chest: %s", {std::string(*why)}});
        }
        return {{modtext::Text{"tsukuyomi.cmd.bot.openingEnderChestAt",
            "Bot: opening %s's ender chest at (%s, %s, %s)%s",
                {std::format("{}", name), std::format("{}", first[0]), std::format("{}", first[1]), std::format("{}", first[2]), std::format("{}", count > 1 ? std::format(" ({} in reach)", count) : std::string())}}}, false};
    }
    case Verb::Follow:
        if (!gamepath::available()) return {{modtext::Text{"tsukuyomi.cmd.bot.gamePathfinderUnavailableSeeTsukuyomiIs",
            "Bot: the game's pathfinder is unavailable (see Tsukuyomi.log)"}}, true};
        reason = session.follow();
        accepted = {"tsukuyomi.cmd.bot.following", "Bot %s: following you", {slot->name}};
        break;
    case Verb::Walk: {
        const auto target = syntax::resolve(c.position, origin);
        const bool path = c.walkMode == syntax::WalkMode::Path;
        if (path && !gamepath::available()) return {{modtext::Text{"tsukuyomi.cmd.bot.gamePathfinderUnavailableSeeTsukuyomi",
            "Bot: the game's pathfinder is unavailable (see Tsukuyomi.log); use straight"}}, true};
        reason = session.walkTo(target, path ? WalkMode::Path : WalkMode::Straight);
        accepted = path
            ? modtext::Text{"tsukuyomi.cmd.bot.walkingPath", "Bot %s: walking to (%s, %s, %s) along a path",
                            {slot->name, std::format("{}", std::floor(target.x)), std::format("{}", std::floor(target.y)),
                             std::format("{}", std::floor(target.z))}}
            : modtext::Text{"tsukuyomi.cmd.bot.walkingStraight", "Bot %s: walking to (%s, %s)",
                            {slot->name, std::format("{}", target.x), std::format("{}", target.z)}};
        break;
    }
    case Verb::Stop:
        session.stopActions();
        accepted = {"tsukuyomi.cmd.bot.stopping", "Bot %s: stopping", {slot->name}};
        if (const auto task = std::find_if(itemTasks_.begin(), itemTasks_.end(), [&](const ItemTask& t) { return sameName(t.bot, slot->name); });
            task != itemTasks_.end()) {
            accepted = task->request.kind == ItemJob::Kind::Loader
                ? modtext::Text{"tsukuyomi.cmd.bot.stoppingLoader", "Bot %s: stopping (and stopped loading)", {slot->name}}
                : modtext::Text{"tsukuyomi.cmd.bot.stoppingCraft", "Bot %s: stopping (and stopped crafting)", {slot->name}};
            itemTasks_.erase(task);
        }
        if (auto* job = findItemJob(slot->name)) job->requestStop();
        break;
    case Verb::Build: {
        const auto blockPosition = syntax::resolveBlock(c.position, origin);
        if (!blockPosition) return {{modtext::Text{"tsukuyomi.cmd.bot.blockCoordinatesOutRange", "Bot: block coordinates are out of range"}}, true};
        const auto& block = *blockPosition;
        reason = session.build({static_cast<float>(block[0]), static_cast<float>(block[1]), static_cast<float>(block[2])}, c.face);
        accepted = {"tsukuyomi.cmd.bot.clickingFace", "Bot %s: clicking the %s face of (%s, %s, %s)",
                    {slot->name, syntax::kFaces[c.face], std::to_string(block[0]), std::to_string(block[1]), std::to_string(block[2])}};
        break;
    }
    case Verb::Eat: case Verb::Use: {
        const bool eat = c.verb == Verb::Eat;
        reason = session.useItem(eat);
        accepted = eat ? modtext::Text{"tsukuyomi.cmd.bot.eating", "Bot %s: eating", {slot->name}}
                       : modtext::Text{"tsukuyomi.cmd.bot.usingItem", "Bot %s: using", {slot->name}};
        break;
    }
    case Verb::Loader: case Verb::Craft: return itemJobCommand(c, *slot, origin);
    default: return {syntax::usageTexts({}), true};
    }
    if (reason) return {{modtext::Text{"tsukuyomi.cmd.bot.actionError",
        "Bot %s: %s", {std::string(slot->name), std::string(*reason)}}}, true};
    return {{std::move(accepted)}, false};
}
chatcommand::TextReply BotManager::itemJobCommand(const syntax::Command& c, Slot& slot, const syntax::Origin& origin)
{
    const auto refuse = [](modtext::Text reason) -> chatcommand::TextReply { return {{std::move(reason)}, true}; };
    if (!botscreen::available()) return refuse(modtext::Text{"tsukuyomi.cmd.bot.gameScreensForBotsUnavailable",
        "Bot: the game's screens for bots are unavailable (see Tsukuyomi.log)"});
    if (!slot.gamePlayer.get() || !gameplayer::authInputAvailable()) return refuse(modtext::Text{"tsukuyomi.cmd.bot.hasNoGamePlayerYet",
        "Bot: %s has no game player yet (see Tsukuyomi.log)", {std::string(slot.name)}});
    if (!playerinteract::layoutReady()) return refuse(modtext::Text{"tsukuyomi.cmd.bot.cannotReadBotInventorySee",
        "Bot: cannot read the bot's inventory (see Tsukuyomi.log)"});
    if (!net::connected()) return refuse(modtext::Text{"tsukuyomi.cmd.bot.mainPlayerNotConnected", "Bot: the main player is not connected"});
    const auto mine = gamepath::playerDimension();
    const auto theirs = slot.session.dimension();
    if (!mine || !theirs) return refuse(modtext::Text{"tsukuyomi.cmd.bot.cannotTellWhichDimensionOr",
        "Bot: cannot tell which dimension %s or you are in", {std::string(slot.name)}});
    const bool otherDimension = *mine != *theirs;
    if (otherDimension) {
        if (!gameterrain::available()) return refuse(modtext::Text{"tsukuyomi.cmd.bot.anotherDimensionAndGameTerrain",
            "Bot: %s is in another dimension and the game's terrain functions are unavailable (see Tsukuyomi.log)", {std::string(slot.name)}});
        if (!terrainFeedable(slot)) return refuse(modtext::Text{"tsukuyomi.cmd.bot.anotherDimensionOnlyBotsSeats",
            "Bot: %s is in another dimension; only bots in seats 1-3 can load or craft there", {std::string(slot.name)}});
    }
    ItemJob::Request request;
    std::string accepted;
    if (c.verb == syntax::Verb::Loader) {
        request.kind = ItemJob::Kind::Loader;
        const auto block = syntax::resolveBlock(c.position, origin);
        if (!block) return refuse(modtext::Text{"tsukuyomi.cmd.bot.blockCoordinatesOutRange", "Bot: block coordinates are out of range"});
        request.block = *block;
        request.item = c.item;
        const auto item = c.item.empty() ? modtext::text("tsukuyomi.cmd.bot.loaderEverything", "everything it picks up") : c.item;
        accepted = modtext::format("tsukuyomi.cmd.bot.loaderAccepted", "putting %s into (%s, %s, %s)",
            {item, std::to_string(request.block[0]), std::to_string(request.block[1]), std::to_string(request.block[2])});
    } else {
        if (c.recipe < 1 || c.recipe > itemscrollerlogic::kRecipeCount)
            return refuse(modtext::Text{"tsukuyomi.cmd.bot.recipeNumber",
                "Bot: the recipe number is 1 to %s", {std::to_string(itemscrollerlogic::kRecipeCount)}});
        request.kind = ItemJob::Kind::Craft;
        request.recipe = c.recipe;
        accepted = modtext::format("tsukuyomi.cmd.bot.craftAccepted", "mass crafting recipe %s and dropping the results (2x2 if it fits, else a crafting table)",
            {std::to_string(c.recipe)});
    }
    request.leaveOne = c.leaveOne;
    if (c.leaveOne) accepted += modtext::text("tsukuyomi.cmd.bot.leaveOne", ", leaving 1 in each slot,");
    if (otherDimension) accepted += modtext::text("tsukuyomi.cmd.bot.jobOtherDimension", " (in another dimension: starts once the blocks around the bot are loaded)");
    if (auto* job = findItemJob(slot.name)) job->requestStop();
    if (ItemTask* const task = findItemTask(slot.name)) *task = ItemTask{slot.name, std::move(request)};
    else itemTasks_.push_back(ItemTask{slot.name, std::move(request)});
    return {{modtext::Text{"tsukuyomi.cmd.bot.whileThisTkBotStop",
        "Bot %s: %s while this is on (/tk bot stop %s %s to stop)",
            {std::string(slot.name), std::string(accepted), std::string(c.target->name), std::to_string(c.target->sub)}}}, false};
}
ItemJob* BotManager::findItemJob(const std::string& bot)
{
    for (auto& job : itemJobs_) if (sameName(job.bot(), bot)) return &job;
    return nullptr;
}
BotManager::ItemTask* BotManager::findItemTask(const std::string& bot)
{
    for (auto& task : itemTasks_) if (sameName(task.bot, bot)) return &task;
    return nullptr;
}
bool BotManager::itemTaskHasWork(Slot& slot, const ItemTask& task)
{
    struct Visit { std::map<std::string, int> counts; bool leaveOne; } v{{}, task.request.leaveOne};
    const auto visit = [](void* context, int index, const void* stack) {
        if (index >= 36 || !stack || containerui::isEmpty(stack)) return;
        auto& w = *static_cast<Visit*>(context);
        if (const int n = containerui::countOf(stack) - (w.leaveOne ? 1 : 0); n > 0) w.counts[containerui::itemName(stack)] += n;
    };
    if (!playerinteract::visitStacks(slot.gamePlayer.get(), visit, &v)) return false;
    auto& counts = v.counts;
    if (task.request.kind == ItemJob::Kind::Loader) return task.request.item.empty() ? !counts.empty() : counts.count(task.request.item) != 0;
    const auto recipe = ItemScroller::instance().recipeByNumber(task.request.recipe);
    if (recipe.empty()) return true;
    std::map<std::string, int> need;
    for (const auto& ing : recipe.items) if (!ing.empty()) ++need[ing.name];
    for (const auto& [name, n] : need)
        if (counts[name] < n) return false;
    return true;
}
void BotManager::pumpItemJob()
{
    constexpr std::uint64_t kTaskCheckMs = 500, kTaskRetryMs = 5000, kInterruptRetryMs = 1000;
    const auto now = steadyMs();
    const auto mine = gamepath::playerDimension();
    const auto ready = [&](ItemTask& task) {
        if (now < task.nextCheck) return false;
        task.nextCheck = now + kTaskCheckMs;
        Slot* const slot = findActingBot(task.bot);
        if (!slot || !online(*slot) || slot->session.invincible()) return false;
        const auto theirs = slot->session.dimension();
        if (!slot->session.canAct() || !slot->gamePlayer.get() || !mine || !theirs) return false;
        if (*mine != *theirs && !itemWorld(*slot).terrain) return false;
        const auto serial = slot->session.inventory().serial;
        if (serial == task.seenSerial) return false;
        task.seenSerial = serial;
        return itemTaskHasWork(*slot, task);
    };
    for (auto it = itemJobs_.begin(); it != itemJobs_.end();) {
        auto& job = *it;
        std::vector<std::string> lines;
        Slot* const slot = findActingBot(job.bot());
        bool done = false;
        if (!slot || !online(*slot) || slot->session.invincible()) {
            job.abort("the bot left", lines);
            done = true;
        } else if (auto world = itemWorld(*slot); world.other != job.world().other) {
            job.abort("the bot or you changed dimension", lines);
            done = true;
        } else {
            job.setWorld(std::move(world));
            done = job.tick(slot->session, slot->gamePlayer, now, lines);
        }
        const auto name = job.bot();
        ItemTask* const task = findItemTask(name);
        if (task) {
            if (job.rounds() != task->roundsSeen) { task->roundsSeen = job.rounds(); task->lastError.clear(); }
            if (const auto& error = job.roundError(); !error.empty() && error != task->lastError) {
                pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.still", "Bot %s: %s (still on)", {std::string(name), std::string(error)}});
                task->lastError = error;
            }
        }
        if (!done) { ++it; continue; }
        if (task) {
            if (job.notable()) {
                if (job.message() != task->lastError)
                    pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.stillTryingAgainLater",
                        "Bot %s: %s (still on; trying again later)", {std::string(name), std::string(job.message())}});
                task->lastError = job.message();
                task->nextCheck = now + kTaskRetryMs;
            } else {
                task->nextCheck = now + kInterruptRetryMs;
            }
            task->seenSerial = ~0ull;
            task->roundsSeen = 0;
        }
        it = itemJobs_.erase(it);
    }
    if (itemTasks_.empty() || botscreen::expecting() || !botscreen::hasFreeScreen() || botscreen::visiblePlayer() || inventoryView_.isOpen()) return;
    if (botscreen::localScreenOpen()) return;
    for (std::size_t k = 0; k < itemTasks_.size(); ++k) {
        const std::size_t i = (itemTaskCursor_ + k) % itemTasks_.size();
        ItemTask& task = itemTasks_[i];
        if (now < task.nextCheck) continue;
        Slot* const slot = findActingBot(task.bot);
        if (!slot || !online(*slot) || slot->session.invincible()) {
            pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.stoppedBotLeft",
                "Bot %s: stopped %s (the bot left)",
                    {std::string(task.bot), std::string((task.request.kind == ItemJob::Kind::Loader ? "loading" : "crafting"))}});
            itemTasks_.erase(itemTasks_.begin() + static_cast<std::ptrdiff_t>(i));
            return;
        }
        if (findItemJob(task.bot) || !ready(task)) continue;
        itemJobs_.emplace_back(task.bot, task.request);
        itemJobs_.back().setWorld(itemWorld(*slot));
        itemTaskCursor_ = i + 1;
        return;
    }
}
void BotManager::abortItemJob(const std::string& why)
{
    std::vector<std::string> lines;
    for (auto& job : itemJobs_) job.abort(why, lines);
    itemJobs_.clear();
    itemTasks_.clear();
    hooks::releaseAllBotScreens(L"the bots are leaving");
    for (const auto& line : lines) pendingChat_.push_back(modtext::Text{{}, std::string(line), {}});
}
BotManager::Slot* BotManager::findActingBot(const std::string& name)
{
    if (Slot* const slot = findBot(name)) return slot;
    for (auto& extra : extras_) {
        for (std::size_t sub = 0; sub < extra->slots.size(); ++sub) {
            if (sub == 0 && extra->user) continue;
            auto& candidate = extra->slots[sub];
            if (occupied(candidate) && sameName(candidate.name, name)) return &candidate;
        }
    }
    return nullptr;
}
chatcommand::TextReply BotManager::sayCommand(const syntax::Target& who, const std::string& text)
{
    const auto line = chat::classify(text);
    if (!line) return {{modtext::Text{"tsukuyomi.cmd.bot.typeMessageOrCommand", "Bot: type a message or a /command"}}, true};
    std::optional<std::string> gameBody;
    if (line->command) {
        if (!gamecommand::available()) return {{modtext::Text{"tsukuyomi.cmd.bot.gameChatCommandFunctionUnavailable",
            "Bot: the game's chat command function is unavailable (see Tsukuyomi.log)"}}, true};
        net::armCommandCapture();
        bool handled = false;
        const bool ran = gamecommand::run(line->text, handled);
        gameBody = net::takeCommandCapture();
        if (!ran) return {{modtext::Text{"tsukuyomi.cmd.bot.runningCommandThroughGameFaulted",
            "Bot: running the command through the game faulted"}}, true};
        if (!gameBody) return {{modtext::Text{"tsukuyomi.cmd.bot.gameDidNotSendCommand",
            "Bot: the game did not send the command (see the chat for the reason)"}}, true};
    }
    std::lock_guard lock(sessionMutex_);
    if (!gamecodec::instance()) return {{modtext::Text{"tsukuyomi.cmd.bot.gamePacketFunctionsUnavailableSee",
        "Bot: the game's packet functions are unavailable (see Tsukuyomi.log)"}}, true};
    if (relog_.phase != Relog::Phase::None || extraRelog_.phase != ExtraRelog::Phase::None) return {{modtext::Text{"tsukuyomi.cmd.bot.switchingProgress",
        "Bot: switching is in progress"}}, true};
    const auto resolved = resolveTarget(who);
    if (resolved.error) return *resolved.error;
    if (resolved.name.empty()) return {{modtext::Text{"tsukuyomi.cmd.bot.yourAccountNameBot", "Bot: that is your account; name a bot"}}, true};
    const auto& name = resolved.name;
    if (possessing_ && sameName(possessed_, name)) return {{modtext::Text{"tsukuyomi.cmd.bot.youControllingUseChat",
        "Bot: you are controlling %s; use the chat", {std::string(name)}}}, true};
    Slot* const slot = findActingBot(name);
    if (!slot) return {{modtext::Text{"tsukuyomi.cmd.bot.notActive", "Bot: %s is not active", {std::string(name)}}}, true};
    auto& session = slot->session;
    const auto listed = net::listedSkin(slot->name);
    const auto reason = line->command ? session.command(*gameBody)
                                      : session.chat(listed ? listed->name : slot->name, line->text, listed ? listed->xuid : std::string());
    if (reason) return {{modtext::Text{"tsukuyomi.cmd.bot.actionError",
        "Bot %s: %s", {std::string(slot->name), std::string(*reason)}}}, true};
    log().info(L"Bot: {} sent {} ({} bytes)", std::wstring(slot->name.begin(), slot->name.end()), line->command ? L"a command" : L"a chat message",
               line->text.size());
    return {{modtext::Text{"tsukuyomi.cmd.bot.detailsDetails",
        "Bot %s%s%s", {std::string(slot->name), std::string((line->command ? " ran " : " said: ")), std::string(line->text)}}}, false};
}
std::optional<chatcommand::TextReply> BotManager::joinBlocked(bool busy)
{
    if (busy) return chatcommand::TextReply{{modtext::Text{"tsukuyomi.cmd.bot.switchingProgress", "Bot: switching is in progress"}}, true};
    if (!net::connected()) return chatcommand::TextReply{{modtext::Text{"tsukuyomi.cmd.bot.joinWorldWithMainPlayer",
        "Bot: join a world with the main player first"}}, true};
    return std::nullopt;
}
chatcommand::TextReply BotManager::joinAccountCommand(const syntax::Command& c, bool busy)
{
    const std::string& me = userGamertag();
    if (isGuest(c.account)) return {{modtext::Text{"tsukuyomi.cmd.bot.notAccountName",
        "Bot: %s is not an account name", {std::string(c.account)}}}, true};
    if (!me.empty() && sameName(c.account, me)) return {{modtext::Text{"tsukuyomi.cmd.bot.yourAccount",
        "Bot: %s is your account", {std::string(c.account)}}}, true};
    if (auto blocked = joinBlocked(busy)) return *blocked;
    if (isActive(c.account)) return {{modtext::Text{"tsukuyomi.cmd.bot.alreadyActive", "Bot: %s is already active", {std::string(c.account)}}}, true};
    setJoinMode(c.account, c.joinMode);
    return joinExtra(c.account);
}
chatcommand::TextReply BotManager::joinGuestCommand(const syntax::Command& c, bool busy)
{
    if (c.seat < 1 || c.seat >= static_cast<std::int32_t>(net::kSubCount))
        return {{modtext::Text{"tsukuyomi.cmd.bot.numberAccountItselfItsOwn",
            "Bot: the number is 0 (the account itself on its own connection) or 1 to 3 (a seat)"}}, true};
    const auto seat = static_cast<std::uint8_t>(c.seat);
    const std::string& me = userGamertag();
    std::string hostName = me.empty() || !sameName(c.host, me) ? c.host : std::string();
    if (me.empty() && !sameName(hostName, gameAccount_) && !findExtra(hostName))
        return {{modtext::Text{"tsukuyomi.cmd.bot.notBotItsOwnConnection",
            "Bot: %s is not a bot on its own connection (your own gamertag is unknown: inject before entering the world to use it)",
                {std::string(c.host)}}}, true};
    if (!hostName.empty()) {
        if (sameName(hostName, gameAccount_)) hostName = gameAccount_;
        else if (const Extra* const host = findExtra(hostName)) hostName = host->name();
    }
    if (auto blocked = joinBlocked(busy)) return *blocked;
    const std::string name = guestKey(hostName, seat);
    if (isActive(name)) return {{modtext::Text{"tsukuyomi.cmd.bot.alreadyActive", "Bot: %s is already active", {std::string(name)}}}, true};
    setJoinMode(name, c.joinMode);
    return joinSeat(hostName, seat);
}
void BotManager::watchMainGone()
{
    if (!extras_.empty() && relog_.phase == Relog::Phase::None && extraRelog_.phase == ExtraRelog::Phase::None && !possessing_
        && !net::connected()) {
        if (!mainGoneSince_) mainGoneSince_ = steadyMs();
        else if (steadyMs() - mainGoneSince_ > 5000) {
            log().info(L"Bot: bots on their own connections are leaving with the main player");
            if (!gameAccount_.empty() && gameAccountHost_) enqueue({Work::LeaveSession, gameAccount_, 0, {}, {}, {}, gameAccountHost_});
            leaveExtras(true); endGameAccount(); riders_.clear(); pendingPossess_ = {};
            pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.botsTheirOwnConnectionsLeft",
                "Bot: bots on their own connections left with the main player"});
        }
    } else mainGoneSince_ = 0;
}
void BotManager::onGameUpdate(void* game)
{
    if (!viewThread_) return;
    if (!gameUpdateChecked_) {
        gameUpdateChecked_ = true;
        gameUpdateUsable_ = GetCurrentThreadId() == viewThread_;
        if (gameUpdateUsable_) log().info(L"Bot: the game's main loop runs on the view-update thread ({})", viewThread_);
        else (notice::failOnce("BotManager.nbD1380", L"Bot: the game's main loop runs on another thread than the view update - bots stay after you leave until the game closes, and switching in a friend's world is unavailable", "Bot: the game's main loop runs on another thread than the view update - bots stay after you leave until the game closes, and switching in a friend's world is unavailable"), log().warn(L"Bot: the game's main loop runs on thread {}, not the view-update thread {} - bots stay after you leave until the game closes"
            L" and switching in a friend's world is unavailable", GetCurrentThreadId(), viewThread_));
    }
    if (!gameUpdateUsable_ || !running_.load(std::memory_order_acquire)) return;
    std::unique_lock lock(sessionMutex_, std::try_to_lock);
    if (!lock.owns_lock() || !running_.load(std::memory_order_acquire)) return;
    game_ = game;
    closeLingering(false);
    friendRejoinTick(game, steadyMs());
    rejoinTimeouts(steadyMs());
    watchMainGone();
    if (!net::connected())
        for (auto& slot : slots_)
            if (slot.capture) { slot.capture.reset(); slot.session.setRecording(false); }
    reapCaptures();
}
void BotManager::scheduleRejoin(std::string packet, std::uint64_t friendWorld)
{
    if (friendWorld) friendRejoin_ = {FriendRejoin::Phase::Leave, friendWorld, 0};
    else net::schedule(std::move(packet), 0);
}
void BotManager::friendRejoinTick(void* game, std::uint64_t nowMs)
{
    auto& r = friendRejoin_;
    if (r.phase == FriendRejoin::Phase::None) return;
    if (r.phase == FriendRejoin::Phase::Leave) {
        net::clearRouting();
        const auto id = friendworld::idFor(game, r.netherNetId);
        if (!id) { failFriendRejoin("the world is no longer in your game's list of friends' worlds"); return; }
        friendworld::expectRejoin(r.netherNetId, GetTickCount64() + kRelogTimeoutMs);
        if (!friendworld::leaveThenJoin(game, *id)) { failFriendRejoin("the game did not leave the world"); return; }
        log().info(L"Bot: the game is leaving the friend's world and joining it again (list id {})", std::wstring(id->begin(), id->end()));
        r.phase = FriendRejoin::Phase::Joining; r.since = nowMs;
        return;
    }
    if (r.phase == FriendRejoin::Phase::Joining) {
        switch (friendworld::takeLookup()) {
        case friendworld::Lookup::Matched: r = {}; return;
        case friendworld::Lookup::Missing: failFriendRejoin("the world is no longer in your game's list of friends' worlds"); return;
        case friendworld::Lookup::Pending:
            if (nowMs - r.since > kRelogTimeoutMs) failFriendRejoin("the game did not leave the world");
            return;
        }
    }
}
void BotManager::failFriendRejoin(const std::string& why)
{
    log().warn(L"Bot: rejoining the friend's world failed ({})", std::wstring(why.begin(), why.end()));
    friendRejoin_ = {};
    friendworld::cancelRejoin();
    net::armRelog(false); net::setPumpWanted(false);
    if (extraRelog_.phase != ExtraRelog::Phase::None) endGameAccount();
    relog_ = {}; extraRelog_ = {};
    clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.switchingFailed",
        "Bot: switching failed (%s)", {std::string(why)}}.resolve());
}
void BotManager::rejoinTimeouts(std::uint64_t nowMs)
{
    if (net::connected()) return;
    if (relog_.phase == Relog::Phase::Rejoining && nowMs - relog_.since >= kRelogTimeoutMs) {
        net::armRelog(false); net::setPumpWanted(false);
        if (relog_.combined) endGameAccount();
        relog_ = {};
        log().warn(L"Bot: rejoining timed out outside a world");
        clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.rejoiningTimedOut", "Bot: rejoining timed out"}.resolve());
    }
    if (extraRelog_.phase == ExtraRelog::Phase::Rejoining && nowMs - extraRelog_.since >= kRelogTimeoutMs) {
        endGameAccount(); net::setPumpWanted(false);
        log().warn(L"Bot: rejoining timed out outside a world");
        clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.rejoiningTimedOut", "Bot: rejoining timed out"}.resolve());
    }
}
void BotManager::onPlayerViewUpdate(bool enabled)
{
    if (!viewThread_) viewThread_ = GetCurrentThreadId();
    if (!running_.load(std::memory_order_acquire)) return;
    std::lock_guard lock(sessionMutex_);
    if (!running_.load(std::memory_order_acquire)) return;
    if (static bool tried = false; !std::exchange(tried, true)) {
        gamepath::initialize();
        if ((gamepacket::available() || gamepacket::initialize()) && gamecodec::initialize()) setCodec(gamecodec::instance());
    }
    for (const auto& line : std::exchange(pendingChat_, {})) guiPrint(line);
    botscreen::dropEnded();
    if (leaveRequested_.exchange(false, std::memory_order_acq_rel)) {
        abortItemJob("unloading");
        pumpBotScreen();
        leaveAll(true);
        leaveDone_.store(true, std::memory_order_release);
        return;
    }
    if (possessing_) markMainPlayer();
    const bool any = possessing_ || std::any_of(slots_.begin(), slots_.end(), [](const Slot& slot) { return occupied(slot); });
    if (!enabled) { if (any || !extras_.empty() || gameterrain::active()) { abortItemJob("Bot was switched off"); pumpBotScreen(); leaveAll(true); } }
    else if (const bool connected = net::connected(); any && (!connected || mainPlayerReplaced())) {
        const bool sameLogin = connected && mainLogin_ == net::loginCount();
        log().info(L"Bot: leaving with the main player (connected {}, same login {}, serial {} -> {})",
            connected, sameLogin, playerSerial_, GameData::instance().playerSerial());
        leaveAll(sameLogin); guiPrint(modtext::Text{"tsukuyomi.chat.bot.leftWithMainPlayer", "Bot: left with the main player"});
    }
    std::vector<Result> results;
    std::optional<AccountAnnouncement> announcement;
    {
        std::lock_guard workLock(workMutex_);
        results.swap(results_);
        announcement = std::exchange(accountAnnouncement_, std::nullopt);
    }
    if (announcement && announcement->login == net::loginCount() && announcement->connection == net::mainConnection()
        && announcement->connection == g_completionConnection.load(std::memory_order_acquire)) {
        if (auto packet = gamecodec::updateSoftEnumToGame(kAccountSoftEnum, announcement->values, 2); !packet.empty()) {
            net::schedule(std::move(packet), 0);
            if (g_announceLogs.fetch_add(1) < 16)
                log().info(L"Bot: account name candidates updated ({} name(s))", announcement->values.size());
        }
    }
    for (auto& result : results) {
        if (result.delivery == Delivery::Notice) { guiPrint(result.message); continue; }
        if (result.delivery == Delivery::SkinList) { guiSkins_ = std::move(result.skins); continue; }
        if (result.delivery == Delivery::SkinPreview) {
            if (result.generation == previewSerial_.load(std::memory_order_acquire) && guiPreview_.pending) {
                guiPreview_.pending = false; guiPreview_.image = std::move(result.image); guiPreview_.error = std::move(result.text);
            }
            continue;
        }
        if (result.delivery == Delivery::SkinReady || result.delivery == Delivery::SkinFailed) { onSkinResult(std::move(result)); continue; }
        if (result.delivery == Delivery::RelogReady || result.delivery == Delivery::RelogFailed) { onRelogPrepared(std::move(result), enabled); continue; }
        if (result.delivery == Delivery::ForeignReady || result.delivery == Delivery::ForeignFailed) { onForeignPrepared(std::move(result), enabled); continue; }
        if (result.delivery == Delivery::PreparedExtra || result.delivery == Delivery::Failed) {
            const auto it = std::find_if(extras_.begin(), extras_.end(), [&](const auto& extra) {
                return extra->slots[0].generation == result.generation && extra->slots[0].session.state() == State::Preparing; });
            if (it != extras_.end()) {
                auto& extra = **it;
                auto& primary = extra.slots[0];
                if (!enabled || result.delivery == Delivery::Failed) {
                    if (result.delivery == Delivery::Failed) {
                        log().warn(L"Bot: {} could not join on its own connection ({})", std::wstring(result.name.begin(), result.name.end()),
                            toUtf16(result.message.english()));
                        clientchat::printLocal(clientchat::kChatPrefix + chatcommand::resolveLine(result.message));
                    }
                    if (result.delivery == Delivery::PreparedExtra) leaveExtra(static_cast<std::size_t>(it - extras_.begin()), false);
                    else extras_.erase(it);
                    continue;
                }
                primary.name = std::move(result.name);
                std::string error;
                bool started = false;
                try {
                    extra.guestHost = guest::Host(result.token, result.key, extra.address);
                    started = extra.connection.start(net::mainPeer(), gameconn::protocolVersion(), std::move(result.text), std::move(result.token),
                                                     std::move(result.key), steadyMs(), error);
                } catch (const std::exception& e) { error = std::string("exception: ") + e.what(); }
                if (!started) {
                    clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.cannotOpenItsOwnConnection",
                        "Bot %s: cannot open its own connection (%s)", {std::string(primary.name), std::string(error)}}.resolve());
                    leaveExtra(static_cast<std::size_t>(it - extras_.begin()), false);
                    continue;
                }
                applyJoinMode(primary);
                primary.session.beginPrimary();
                continue;
            }
            if (result.delivery == Delivery::PreparedExtra) continue;
        }
        Slot* extraSlot = nullptr;
        Extra* extraHost = nullptr;
        for (auto& extra : extras_)
            for (std::uint8_t sub = 1; sub < net::kSubCount && !extraSlot; ++sub)
                if (extra->slots[sub].generation == result.generation && extra->slots[sub].session.state() == State::Preparing) {
                    extraSlot = &extra->slots[sub]; extraHost = extra.get();
                }
        if (extraSlot) {
            if (!enabled || result.delivery == Delivery::Failed || !online(extraHost->slots[0])) {
                if (result.delivery == Delivery::Failed) clientchat::printLocal(clientchat::kChatPrefix + chatcommand::resolveLine(result.message));
                *extraSlot = {};
                continue;
            }
            extraSlot->name = std::move(result.name);
            applyJoinMode(*extraSlot);
            extraSlot->session.begin(static_cast<std::uint8_t>(extraSlot - extraHost->slots.data()), result.seat);
            continue;
        }
        const auto found = std::find_if(slots_.begin() + 1, slots_.end(), [&](const Slot& slot) {
            return slot.generation == result.generation && slot.session.state() == State::Preparing; });
        if (found == slots_.end()) continue;
        const auto sub = static_cast<std::uint8_t>(found - slots_.begin());
        if (!enabled) { *found = {}; continue; }
        if (result.delivery == Delivery::Failed) { *found = {}; clientchat::printLocal(clientchat::kChatPrefix + chatcommand::resolveLine(result.message)); continue; }
        found->name = std::move(result.name);
        applyJoinMode(*found);
        net::activate(sub); found->session.begin(sub, result.seat);
    }
    relogTick(steadyMs());
    extraRelogTick(steadyMs());
    riderTick(steadyMs());
    possessTick(steadyMs());
    gameContext_ = true;
    gameplayer::primeNetworkSettingsRequest();
    pump();
    watchMainGone();
    pumpExtras();
    gameContext_ = false;
    pumpGamePlayers();
    pumpCaptures(steadyMs());
    pumpPlayerView(steadyMs());
    pumpInventoryView(steadyMs());
    if (enabled) servePaths();
    if (enabled) applySkins(steadyMs());
    for (const auto& line : std::exchange(pendingChat_, {})) guiPrint(line);
    flushCommandOutputs();
}
void BotManager::pumpGamePlayer(Slot& slot)
{
    constexpr int kQuickRetries = 8;
    constexpr std::uint64_t kQuickRetryMs = 250, kLaterRetryMs = 1000;
    if (!online(slot) || slot.session.invincible()) {
        if (botscreen::holds(slot.gamePlayer.get())) return;
        slot.gamePlayer.reset();
        slot.gamePlayer.failed = false;
        return;
    }
    auto packets = slot.session.takeGamePackets();
    if (auto late = slot.session.takeLateOpen(); late && slot.gamePlayer.get()) {
        log().info(L"Bot: {}: kept a ContainerOpen that came after the bot stopped waiting (window {}); handing it when the bot opens next",
                   std::wstring(slot.name.begin(), slot.name.end()), late->empty() ? -1 : static_cast<int>(static_cast<std::uint8_t>((*late)[0])));
        slot.retryOpen = std::move(*late);
        slot.retryOpenCloses = slot.session.containerCloses();
        slot.retryOpenTries = kQuickRetries + 1;
        slot.retryOpenAt = 0;
    }
    if (slot.retryOpen) {
        const bool newer = std::any_of(packets.begin(), packets.end(), [](const auto& p) { return p.id == 0x2e; });
        if (newer || slot.session.containerCloses() != slot.retryOpenCloses || !slot.gamePlayer.get()) {
            if (!newer && slot.gamePlayer.get())
                log().info(L"Bot: {}: the server closed the window the game did not open", std::wstring(slot.name.begin(), slot.name.end()));
            slot.retryOpen.reset(); slot.retryOpenTries = 0;
        } else if (botscreen::expectingFor(slot.gamePlayer.get()) && steadyMs() >= slot.retryOpenAt) {
            packets.insert(packets.begin(), {0x2e, *slot.retryOpen});
        }
    }
    if (!slot.gamePlayer.get() && !slot.gamePlayer.failed) {
        std::string error;
        const std::string label = slot.name.empty() ? std::string("(your account)") : slot.name;
        slot.gamePlayer = gameplayer::create(label, slot.session.sub(), error);
        slot.gamePlayerMode.reset(); slot.gamePlayerModeFailed = false;
        if (!slot.gamePlayer.get()) {
            slot.gamePlayer.failed = true;
            log().warn(L"Bot: {}: cannot make the game's player ({}) - its inventory is not updated", std::wstring(label.begin(), label.end()),
                std::wstring(error.begin(), error.end()));
            pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.cannotMakeGamePlayerIts",
                "Bot %s: cannot make the game's player (%s); its inventory is not updated", {std::string(label), std::string(error)}});
        }
    }
    if (!slot.gamePlayer.get()) return;
    if (const auto mode = slot.session.gameMode(); mode && slot.gamePlayerMode != mode) {
        if (gameplayer::setGameType(slot.gamePlayer, *mode)) slot.gamePlayerMode = mode;
        else if (!std::exchange(slot.gamePlayerModeFailed, true))
            (notice::failOnce("BotManager.gameType", L"Bot: cannot give a bot's game player its game mode; mass crafting cannot drop the results",
                              "Bot: cannot set a bot's game mode; mass crafting cannot drop"),
             log().warn(L"Bot: {}: cannot give the bot's game player its game mode {}", std::wstring(slot.name.begin(), slot.name.end()), *mode));
    }
    for (const auto& packet : packets) {
        if (packet.id == 0x2e) giveWorld(slot, true);
        GameInventory before, after;
        std::uint64_t sent = 0;
        std::optional<openactor::Scope> actorScope;
        if (packet.id == 0x2e && botscreen::expectingFor(slot.gamePlayer.get())) actorScope.emplace(slot.gamePlayer.get());
        if (packet.id == 0xbb) {
            bool applied = false;
            if (!gameplayer::applyAbilities(slot.gamePlayer, protocol::bytes(packet.body), slot.session.uniqueId(), applied))
                (notice::failOnce("BotManager.abilities", L"Bot: cannot give a bot's game player its abilities; mass crafting cannot drop the results",
                                  "Bot: cannot set a bot's abilities; mass crafting cannot drop"),
                 log().warn(L"Bot: {}: cannot give the bot's game player its abilities", std::wstring(slot.name.begin(), slot.name.end())));
            else if (applied && !std::exchange(slot.abilitiesNoted, true))
                log().info(L"Bot: {}: gave the bot's game player its abilities", std::wstring(slot.name.begin(), slot.name.end()));
            continue;
        }
        if (actorScope) botscreen::setHanding(slot.gamePlayer.get());
        if (actorScope) net::beginScreenSends(slot.gamePlayer.get());
        const bool handed = gameplayer::read(slot.gamePlayer, before) && gameplayer::hand(slot.gamePlayer, packet.id, protocol::bytes(packet.body), sent);
        if (actorScope) net::endScreenSends();
        botscreen::setHanding(nullptr);
        if (actorScope) {
            log().info(L"Bot: {}: ContainerOpen handed to the game ({})", std::wstring(slot.name.begin(), slot.name.end()),
                       openactor::Scope::redirected() ? L"the handler looked the bot up" : L"no actor lookup");
            actorScope.reset();
        }
        if (!handed || !gameplayer::read(slot.gamePlayer, after)) {
            (notice::failOnce("BotManager.nbD1623", L"Bot: handing an inventory packet to a bot's game player faulted", "Bot: handing an inventory packet to a bot's game player faulted"), log().warn(L"Bot: {}: handing an inventory packet ({:#x}) to the game's player faulted", std::wstring(slot.name.begin(), slot.name.end()), packet.id));
            slot.gamePlayer.reset();
            slot.gamePlayer.failed = true;
            return;
        }
        if (packet.id == 0x2e && botscreen::adopt(slot.gamePlayer.get())) {
            if (slot.retryOpenTries)
                log().info(L"Bot: {}: the game opened the screen when the ContainerOpen was handed again ({} retries)",
                           std::wstring(slot.name.begin(), slot.name.end()), slot.retryOpenTries);
            slot.retryOpen.reset(); slot.retryOpenTries = 0;
        } else if (packet.id == 0x2e && botscreen::expectingFor(slot.gamePlayer.get())) {
            const bool hidden = botscreen::expectingHidden();
            bool closed = false;
            for (auto& [owner, id, body] : net::takeScreenSendsOf(slot.gamePlayer.get())) {
                std::string out;
                protocol::writeVarUInt32(out, protocol::header(id, 0, slot.session.sub()));
                slot.session.sendPacket(out + body, "botScreen");
                if (id == 0x2f) closed = true;
                log().info(L"Bot: {}: sent the game's {:#x} for the screen it did not open", std::wstring(slot.name.begin(), slot.name.end()), id);
            }
            if (!closed) {
                if (!slot.retryOpen) slot.retryOpenCloses = slot.session.containerCloses();
                if (slot.retryOpenTries++ == 0)
                    log().info(L"Bot: {}: the game did not open the {} screen for the bot's ContainerOpen; handing it again in {} ms",
                               std::wstring(slot.name.begin(), slot.name.end()), hidden ? L"hidden" : L"inventory", kQuickRetryMs);
                slot.retryOpen = packet.body;
                slot.retryOpenAt = steadyMs() + (slot.retryOpenTries <= kQuickRetries ? kQuickRetryMs : kLaterRetryMs);
                if (slot.retryOpenTries != kQuickRetries + 1) continue;
            }
            botscreen::cancel(); slot.session.setScreen(false, false);
            log().warn(L"Bot: {}: the game did not open the {} screen for the bot's ContainerOpen{}", std::wstring(slot.name.begin(), slot.name.end()),
                       hidden ? L"hidden" : L"inventory", !closed ? std::format(L" after {} tries (kept to hand again when the bot opens it next)", slot.retryOpenTries) : std::wstring(L" (it sent a ContainerClose)"));
            if (closed) { slot.retryOpen.reset(); slot.retryOpenTries = 0; slot.session.noteGameClosedOpen(); }
            if (!hidden) pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.gameDidNotOpenScreen",
                "Bot: the game did not open %s's screen (see Tsukuyomi.log)", {std::string(slot.name)}});
        }
        if (sent) {
            static int logged = 0;
            if (logged++ < 16) log().warn(L"Bot: the game sent {} packet(s) while handling a bot's inventory packet ({:#x})", sent, packet.id);
        }
        const bool inventoryContent = packet.inventoryContent();
        slot.session.applyGameInventory(before, after, inventoryContent);
        if (inventoryContent) slot.session.noteInventoryResent();
    }
}
const gameplayer::Handle* BotManager::gameScope(const Slot& slot) const
{
    return gameContext_ && slot.gamePlayer.get() && gameplayer::authInputAvailable() ? &slot.gamePlayer : nullptr;
}
void BotManager::tickSession(Slot& slot, std::uint64_t now)
{
    const bool game = gameScope(slot) != nullptr;
    if (game && slot.session.runtimeId() && !gameplayer::setIds(slot.gamePlayer, *slot.session.runtimeId(), slot.session.uniqueId())) return;
    if (game) {
        giveWorld(slot, botscreen::holds(slot.gamePlayer.get()));
    }
    slot.session.setGameContext(game);
    gameplayer::CurrentScope scope(game ? &slot.gamePlayer : nullptr);
    slot.session.onTick(now);
    if (game && slot.pendingHotbar) {
        const auto hotbar = *std::exchange(slot.pendingHotbar, std::nullopt);
        if (const auto reason = slot.session.selectSlot(hotbar)) pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.detailsDetails",
            "Bot %s: %s", {std::string(slot.name), std::string(*reason)}});
    }
}
void BotManager::pumpGamePlayers()
{
    if (static bool tried = false; !std::exchange(tried, true)) gameplayer::initialize();
    if (gameplayer::available()) {
        for (auto& slot : slots_) pumpGamePlayer(slot);
        for (auto& extra : extras_) for (auto& slot : extra->slots) pumpGamePlayer(slot);
    } else {
        for (auto& slot : slots_) slot.session.takeGamePackets();
        for (auto& extra : extras_) for (auto& slot : extra->slots) slot.session.takeGamePackets();
    }
    pumpBotScreen();
    gameplayer::tick();
}
BotManager::Slot* BotManager::slotOfPlayer(void* player)
{
    if (!player) return nullptr;
    for (auto& slot : slots_) if (slot.gamePlayer.get() == player) return &slot;
    for (auto& extra : extras_) for (auto& slot : extra->slots) if (slot.gamePlayer.get() == player) return &slot;
    return nullptr;
}
std::optional<std::string> BotManager::clickNextEnderChest(Slot& slot)
{
    if (!enderOpen_ || enderOpen_->next >= enderOpen_->chests.size()) return "no ender chest left to try";
    const auto chest = enderOpen_->chests[enderOpen_->next++];
    enderOpen_->tried = {slot.session.serverAliveMs(), steadyMs()};
    const auto eye = slot.session.position();
    const protocol::Vec3 block{float(chest[0]), float(chest[1]), float(chest[2])};
    if (auto why = slot.session.build(block, ItemJob::faceToward(eye, chest), ItemJob::kServerReach + 1, false)) return why;
    log().info(L"Bot: {}: opening the ender chest at ({}, {}, {}) ({} of {})", std::wstring(slot.name.begin(), slot.name.end()), chest[0], chest[1],
               chest[2], enderOpen_->next, enderOpen_->chests.size());
    return std::nullopt;
}
void BotManager::pumpBotScreen()
{
    Slot* expected = nullptr;
    const auto flags = [&](Slot& slot) {
        void* const player = slot.gamePlayer.get();
        const bool waiting = botscreen::expectingFor(player);
        slot.session.setScreen(waiting, botscreen::alive(player));
        if (waiting) expected = &slot;
    };
    for (auto& slot : slots_) flags(slot);
    for (auto& extra : extras_) for (auto& slot : extra->slots) flags(slot);
    pumpItemJob();
    if (enderOpen_) {
        Slot* const bot = findActingBot(enderOpen_->bot);
        if (!bot || !expected || expected != bot || !botscreen::expectingFor(bot->gamePlayer.get())) enderOpen_.reset();
        else if (replywait::overdue(enderOpen_->tried, bot->session.serverAliveMs(), steadyMs(), kEnderTryMs)) {
            if (enderOpen_->next < enderOpen_->chests.size() && !clickNextEnderChest(*bot))
                screenAsked_ = {bot->session.serverAliveMs(), steadyMs()};
            else {
                const auto tried = enderOpen_->chests.size();
                enderOpen_.reset();
                botscreen::cancel(); bot->session.setScreen(false, false);
                pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.serverOpenedNoneEnderChest",
                    "Bot %s: the server opened none of the %s ender chest(s) in reach (a block on top keeps an ender chest shut)",
                        {std::format("{}", bot->name), std::format("{}", tried)}});
            }
        }
    }
    if (botscreen::expecting() && !botscreen::expectingHidden()
        && (!expected || !online(*expected)
            || replywait::overdue(screenAsked_, expected->session.serverAliveMs(), steadyMs(), kScreenOpenWaitMs))) {
        botscreen::cancel();
        if (expected) expected->session.setScreen(false, false);
        pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.serverDidNotOpenBot", "Bot: the server did not open the bot's screen"});
    }
    for (void* const player : botscreen::heldPlayers()) {
        Slot* const owner = slotOfPlayer(player);
        if ((!owner || !online(*owner)) && hooks::botScreenHeld(player))
            hooks::releaseBotScreen(player, L"the bot left");
    }
    void* const visible = botscreen::visiblePlayer();
    Slot* const owner = slotOfPlayer(visible);
    if (visible && (!owner || !online(*owner)) && !std::exchange(screenPopAsked_, true)) {
        log().info(L"Bot: the bot of the open inventory screen left; closing the screen");
        if (!hooks::popTopScreen()) (notice::failOnce("BotManager.nbD1706", L"Bot: cannot close the bot's inventory screen", "Bot: cannot close the bot's inventory screen"), log().warn(L"Bot: cannot close the bot's inventory screen"));
    }
    if (!botscreen::visiblePlayer()) screenPopAsked_ = false;
    botscreen::tick();
    for (auto& [player, id, body] : net::takeScreenSends()) {
        Slot* const target = slotOfPlayer(player);
        if (!target || !online(*target)) continue;
        if (id == 0x93) target->session.noteStackRequests(protocol::bytes(body));
        else if (id == 0x2f) target->session.noteOwnClose(protocol::bytes(body));
        std::string packet;
        protocol::writeVarUInt32(packet, protocol::header(id, 0, target->session.sub()));
        target->session.sendPacket(packet + body, "botScreen");
    }
}
void BotManager::pumpPlayerView(std::uint64_t now)
{
    const auto request = playerinteract::takeRequest();
    if (!request || inventoryView_.isOpen() || botscreen::visiblePlayer() || botscreen::expecting()) return;
    const auto refused = [](const chatcommand::TextReply& reply) {
        if (reply.error) for (const auto& line : reply.lines) clientchat::printLocal(clientchat::kChatPrefix + chatcommand::resolveLine(line));
    };
    std::optional<std::string> botName;
    const auto match = [&](const Slot& slot) {
        if (!botName && occupied(slot) && slot.session.runtimeId() == request->runtimeId) botName = slot.name;
    };
    for (const auto& slot : slots_) match(slot);
    for (const auto& extra : extras_)
        for (std::size_t sub = 0; sub < extra->slots.size(); ++sub) if (sub != 0 || !extra->user) match(extra->slots[sub]);
    if (botName) {
        log().info(L"Bot: right-clicked bot {}{}", std::wstring(botName->begin(), botName->end()), request->sneaking ? L" while sneaking" : L"");
        syntax::Command command;
        command.verb = request->sneaking ? syntax::Verb::EnderChest : syntax::Verb::Inventory;
        command.target = syntax::Target{*botName, 0};
        refused(actionCommand(command));
        return;
    }
    if (!playerinteract::stillValid(*request)) {
        clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.playerGone", "Bot: the player is gone"}.resolve());
        return;
    }
    auto snapshot = playerinteract::snapshot(request->actor);
    if (!snapshot) {
        clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.cannotReadPlayerInventorySee",
            "Bot: cannot read the player's inventory (see the log)"}.resolve());
        return;
    }
    const auto name = net::playerName(0, request->runtimeId);
    if (!name || name->empty()) {
        notice::failOnce("BotManager.inventoryName", L"Bot: player name is unreadable; inventory display refused", "Player inventory display refused: player name is unknown");
        return;
    }
    refused(inventoryView_.openSnapshot(*name, std::move(*snapshot), now));
}
void BotManager::pumpInventoryView(std::uint64_t now)
{
    containerscreen::poll();
    if (!net::connected()) inventoryView_.abandon();
    inventoryView_.tick(now, [](const modtext::Text& line) {
        clientchat::printLocal(clientchat::kChatPrefix + line.resolve());
    });
}
void BotManager::pump()
{
    auto& main = slots_[0];
    if (relog_.phase == Relog::Phase::Rejoining && relog_.toBot() && !occupied(main) && net::relogRouted()) {
        main = {}; main.session.attach(0);
        possessing_ = true; possessed_ = relog_.target; possessedSub_ = relog_.viewSub;
        log().info(L"Bot: the main account now stays without a screen (rejoined as {})", std::wstring(possessed_.begin(), possessed_.end()));
    }
    if (possessing_ && relog_.phase == Relog::Phase::None && !net::relogRouted()) {
        leaveAll(false); pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.rejoinedConnectionEnded", "Bot: the rejoined connection ended"});
        return;
    }
    if (std::none_of(slots_.begin(), slots_.end(), [](const Slot& slot) { return occupied(slot); })) return;
    for (auto& slot : slots_) slot.session.noteSharedReceive(net::lastReceivedMs());
    auto incoming = net::takeIncoming();
    dropped_ += incoming.dropped;
    for (std::uint8_t sub = 0; sub < net::kSubCount; ++sub) slots_[sub].received += incoming.perSub[sub];
    for (const auto& packet : incoming.packets)
        if (packet.recipient < net::kSubCount) {
            auto& slot = slots_[packet.recipient];
            {
                const auto* const game = gameScope(slot);
                gameplayer::CurrentScope scope(game);
                slot.session.setGameContext(game != nullptr);
                slot.session.onPacket(packet.id, protocol::bytes(packet.body));
            }
            if (slot.capture) slot.capture->onPacket(packet.id, protocol::bytes(packet.body));
        }
    const auto now = steadyMs();
    for (std::uint8_t sub = 0; sub < net::kSubCount; ++sub) {
        auto& slot = slots_[sub];
        if (online(slot)) tickSession(slot, now);
        for (const auto& packet : slot.session.takeOutgoing()) {
            if (!net::sendRaw(packet)) { slot.session.fail("send failed"); break; }
        }
    }
    for (std::uint8_t sub = 0; sub < net::kSubCount; ++sub) {
        const std::string label = sub == 0 ? std::string("(your account)") : slots_[sub].name;
        for (const auto& event : slots_[sub].session.takeEvents()) {
            log().info(L"Bot: {}: {}", std::wstring(label.begin(), label.end()), std::wstring(event.begin(), event.end()));
            pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.detailsDetails", "Bot %s: %s", {std::string(label), std::string(event)}});
        }
        for (const auto& note : slots_[sub].session.takeNotes())
            log().info(L"Bot: {}: {}", std::wstring(label.begin(), label.end()), std::wstring(note.begin(), note.end()));
        collectCommandOutputs(slots_[sub]);
    }
    if (relog_.phase == Relog::Phase::Rejoining && relog_.toBot() && possessing_ && main.session.state() == State::Spawned && !relog_.botLoginSent) {
        relog_.botLoginSent = true;
        const auto target = std::find_if(relog_.members.begin(), relog_.members.end(), [&](const auto& m) { return sameName(m.name, relog_.target); });
        guest::Login seat;
        if (target != relog_.members.end()) {
            std::string error;
            if (auto fresh = guestLogin(target->name, nullptr, error)) seat = std::move(*fresh);
            else log().warn(L"Bot: cannot build {}'s login after rejoining ({})", std::wstring(target->name.begin(), target->name.end()), std::wstring(error.begin(), error.end()));
        }
        const auto loginPacket = seat.empty() ? std::string{} : codec().subClientLogin(relog_.viewSub, seat);
        const bool sent = !loginPacket.empty() && net::sendRaw(loginPacket);
        log().info(L"Bot: sent the seat's login after rejoining ({})", sent ? L"ok" : L"failed");
        pendingChat_.push_back(sent ? modtext::Text{"tsukuyomi.chat.bot.youNow",
            "Bot: you are now %s", {std::string(possessed_)}} : modtext::Text{"tsukuyomi.chat.bot.cannotSendSeatLogin",
            "Bot: cannot send the seat's login"});
        rejoinMembers();
        relog_ = {};
    }
    releaseDisconnected();
}
void BotManager::pumpFromReceive()
{
    auto& self = instance();
    if (!self.running_.load(std::memory_order_acquire)) return;
    std::unique_lock lock(self.sessionMutex_, std::try_to_lock);
    if (!lock.owns_lock() || !self.running_.load(std::memory_order_acquire)) return;
    self.pump();
    if (self.extraRelog_.phase != ExtraRelog::Phase::None) self.pumpExtras();
}
chatcommand::TextReply BotManager::relogSwitch(const std::string& name)
{
    if (relog_.phase != Relog::Phase::None) {
        if (steadyMs() - relog_.since < kRelogTimeoutMs || relog_.phase == Relog::Phase::Preparing) return {{modtext::Text{"tsukuyomi.cmd.bot.switchingProgress",
            "Bot: switching is in progress"}}, true};
        net::armRelog(false); relog_ = {};
    }
    std::string target;
    if (!name.empty() && !findBot(name) && !(possessing_ && sameName(name, possessed_))
        && (isActive(name) || std::any_of(riders_.begin(), riders_.end(), [&](const Rider& r) { return sameName(r.name, name); })))
        return moveThenPossess(name);
    if (name.empty() && !possessing_) return {{modtext::Text{"tsukuyomi.cmd.bot.youAlreadyYourAccountName",
        "Bot: you are already on your account (name the bot to control: /tk bot switch <name>)"}}, true};
    std::uint8_t viewSub = 1;
    if (!possessing_ || (!name.empty() && !sameName(name, possessed_))) {
        const Slot* const slot = findBot(name);
        if (!slot || slot->session.state() != State::Spawned) return {{modtext::Text{"tsukuyomi.cmd.bot.notSpawned",
            "Bot: %s is not spawned", {std::string(name)}}}, true};
        if (!relogUuids(slot->name)) return {{modtext::Text{"tsukuyomi.cmd.bot.hasNotSeenYourPlayer",
            "Bot: %s has not seen your player yet (try again in a moment)", {std::string(slot->name)}}}, true};
        target = slot->name;
        viewSub = static_cast<std::uint8_t>(slot - slots_.data());
    }
    if (std::string error; !rejoinRoute(error, game_, viewThread_)) return {{modtext::Text{"tsukuyomi.cmd.bot.details",
        "Bot: %s", {std::string(error)}}}, true};
    relog_ = {};
    relog_.phase = Relog::Phase::Preparing; relog_.target = target; relog_.generation = ++relogGeneration_; relog_.since = steadyMs();
    relog_.viewSub = viewSub;
    if (possessing_) relog_.members.push_back({possessed_, {}, false, false, possessedSub_});
    for (std::uint8_t sub = 1; sub < net::kSubCount; ++sub)
        if (online(slots_[sub])) relog_.members.push_back({slots_[sub].name, {}, false, false, sub});
    for (const auto& member : relog_.members) prepareSeat(true, member.name, relog_.generation, nullptr);
    return {{relog_.toBot() ? modtext::Text{"tsukuyomi.cmd.bot.preparingRejoinAs",
        "Bot: preparing to rejoin as %s", {std::string(target)}} : modtext::Text{"tsukuyomi.cmd.bot.preparingRejoinAsYourAccount",
        "Bot: preparing to rejoin as your account"}}, false};
}
void BotManager::onRelogPrepared(Result result, bool enabled)
{
    if (relog_.phase != Relog::Phase::Preparing || result.generation != relog_.generation) return;
    const auto member = std::find_if(relog_.members.begin(), relog_.members.end(), [&](const auto& m) { return sameName(m.name, result.name); });
    if (member == relog_.members.end()) return;
    if (result.delivery == Delivery::RelogFailed) {
        member->failed = true;
        if (sameName(member->name, relog_.target)) {
            if (relog_.combined) extraRelog_ = {};
            relog_ = {};
            clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.reasonSwitchingCancelled",
                "%s (switching was cancelled)", {std::string(result.message.resolve())}}.resolve());
            return;
        }
        clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.willNotRejoin",
            "%s (%s will not rejoin)", {std::string(result.message.resolve()), std::string(member->name)}}.resolve());
    } else { member->seat = std::move(result.seat); member->ready = true; }
    if (std::any_of(relog_.members.begin(), relog_.members.end(), [](const auto& m) { return !m.ready && !m.failed; })) return;
    if (std::string error; !enabled || !net::connected() || !rejoinRoute(error, game_, viewThread_)) {
        if (relog_.combined) extraRelog_ = {};
        relog_ = {};
        clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.switchingCancelled",
            "Bot: switching was cancelled"}.resolve());
        return;
    }
    if (relog_.combined) { startCombined(); return; }
    startRelog();
}
void BotManager::startRelog()
{
    std::string routeError;
    auto route = rejoinRoute(routeError, game_, viewThread_);
    if (route && route->friendWorld && route->friendId.empty()) { route.reset(); routeError = "switching is busy (try again in a moment)"; }
    if (!route) { relog_ = {}; clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.switchingCancelledWithReason",
        "Bot: switching was cancelled (%s)", {std::string(routeError)}}.resolve()); return; }
    std::erase_if(relog_.members, [&](const auto& m) {
        return !(possessing_ && sameName(m.name, possessed_)) && !findBot(m.name); });
    std::optional<std::pair<possess::Uuid, possess::Uuid>> uuids;
    if (relog_.toBot()) {
        uuids = relogUuids(relog_.target);
        if (!uuids) {
            log().warn(L"Bot: player UUIDs are unknown; not rejoining as {}", std::wstring(relog_.target.begin(), relog_.target.end()));
            relog_ = {};
            clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.switchingCancelledPlayersUuidsUnknown",
                "Bot: switching was cancelled (the players' UUIDs are unknown; try again in a moment)"}.resolve());
            return;
        }
    }
    for (std::uint8_t sub = 1; sub < net::kSubCount; ++sub) if (occupied(slots_[sub])) leaveSlot(sub, true);
    slots_[0] = {};
    possessing_ = false; possessed_.clear();
    net::armRelog(relog_.toBot(), uuids, relog_.viewSub);
    net::setPumpWanted(relog_.toBot());
    scheduleRejoin(std::move(route->packet), route->netherNetId);
    relog_.phase = Relog::Phase::Rejoining; relog_.since = steadyMs(); relog_.serial = GameData::instance().playerSerial();
    log().info(L"Bot: rejoining {} as {} ({} bot(s) to rejoin)", std::wstring(route->where.begin(), route->where.end()),
        relog_.toBot() ? std::wstring(relog_.target.begin(), relog_.target.end()) : std::wstring(L"the main account"), relog_.members.size());
    clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.rejoiningAs",
        "Bot: rejoining as %s", {std::string((relog_.toBot() ? relog_.target : std::string("your account")))}}.resolve());
}
std::optional<std::pair<possess::Uuid, possess::Uuid>> BotManager::relogUuids(const std::string& target) const
{
    std::optional<std::uint64_t> mainRuntime;
    std::optional<std::int64_t> mainUnique;
    if (const auto ids = mainIds()) {
        mainRuntime = ids->first; mainUnique = ids->second;
    } else {
        notice::failOnce("BotManager.relogIds", L"Bot: main account ids unavailable; relog UUID lookup refused", "Bot switch refused: main account ids are unknown");
        return std::nullopt;
    }
    for (std::uint8_t sub = 1; sub < net::kSubCount; ++sub) {
        const auto& slot = slots_[sub];
        if (!occupied(slot) || !sameName(slot.name, target)) continue;
        auto mainUuid = mainRuntime ? net::playerUuid(sub, *mainRuntime) : std::nullopt;
        if (!mainUuid && mainUnique) mainUuid = net::listedUuid(*mainUnique);
        auto botUuid = slot.session.runtimeId() ? net::playerUuid(0, *slot.session.runtimeId()) : std::nullopt;
        if (!botUuid && slot.session.runtimeId()) botUuid = net::listedUuid(slot.session.uniqueId());
        if (!mainUuid || !botUuid) return std::nullopt;
        return std::pair{*mainUuid, *botUuid};
    }
    return std::nullopt;
}
void BotManager::rejoinMembers()
{
    std::string joined;
    const auto now = steadyMs();
    for (auto& member : relog_.members) {
        if (!member.ready || sameName(member.name, relog_.target)) continue;
        if (sendHome(member.name, member.sub, now)) { joined += (joined.empty() ? "" : ", ") + member.name; continue; }
        const auto sub = member.sub;
        if (sub == 0 || sub >= net::kSubCount || occupied(slots_[sub]) || (possessing_ && sub == possessedSub_)) {
            pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.seatUseSoDidNot",
                "Bot: seat %s is in use, so %s did not join again", {std::to_string(sub), std::string(member.name)}});
            continue;
        }
        std::string error;
        if (auto fresh = guestLogin(member.name, nullptr, error)) member.seat = std::move(*fresh);
        else { pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.cannotJoinAgain",
            "Bot: %s cannot join again (%s)", {std::string(member.name), std::string(error)}}); continue; }
        auto& slot = slots_[sub];
        slot = {};
        slot.name = member.name; slot.generation = ++generation_;
        applyJoinMode(slot);
        net::activate(sub); slot.session.begin(sub, member.seat);
        joined += (joined.empty() ? "" : ", ") + member.name;
    }
    if (!joined.empty()) pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.joiningAgain", "Bot: %s joining again", {std::string(joined)}});
}
void BotManager::relogTick(std::uint64_t nowMs)
{
    if (relog_.phase != Relog::Phase::Rejoining) return;
    if (relog_.toBot()) {
        if (nowMs - relog_.since < kRelogTimeoutMs) return;
        net::armRelog(false); net::setPumpWanted(false); relog_ = {};
        clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.rejoiningTimedOut", "Bot: rejoining timed out"}.resolve());
        return;
    }
    if (GameData::instance().playerSerial() == relog_.serial || !net::connected()) {
        if (nowMs - relog_.since >= kRelogTimeoutMs) { relog_ = {}; clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.rejoiningTimedOut",
            "Bot: rejoining timed out"}.resolve()); }
        return;
    }
    if (!relog_.joinAt) { relog_.joinAt = nowMs + kRelogRejoinBotDelayMs; return; }
    if (nowMs < relog_.joinAt) return;
    markMainPlayer();
    dropped_ = 0;
    clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.youBackYourAccount",
        "Bot: you are back on your account"}.resolve());
    rejoinMembers();
    relog_ = {};
}
std::optional<std::pair<std::uint64_t, std::int64_t>> BotManager::mainIds() const
{
    if (possessing_) {
        const auto& session = slots_[0].session;
        if (online(slots_[0]) && session.runtimeId()) return std::pair{*session.runtimeId(), session.uniqueId()};
        return std::nullopt;
    }
    if (const auto start = net::mainStartGame()) return std::pair{start->runtimeId, start->uniqueId};
    if (const auto local = readLocalPlayerIds()) return std::pair{local->runtimeId, local->uniqueId};
    return std::nullopt;
}
BotManager::Extra* BotManager::userExtra()
{
    for (auto& extra : extras_) if (extra->user) return extra.get();
    return nullptr;
}
void BotManager::endGameAccount()
{
    gameAccount_.clear(); gameAccountHost_ = 0; extraRelog_ = {};
    net::disarmMainSwap(); gameidentity::disarmTokenSwap();
}
std::optional<chatcommand::TextReply> BotManager::extraRelogBlocked(std::string& key, bool returning)
{
    if (relog_.phase != Relog::Phase::None || extraRelog_.phase != ExtraRelog::Phase::None)
        return chatcommand::TextReply{{modtext::Text{"tsukuyomi.cmd.bot.switchingProgress", "Bot: switching is in progress"}}, true};
    if (GameData::instance().integratedServer()) return chatcommand::TextReply{{modtext::Text{"tsukuyomi.cmd.bot.botsTheirOwnConnectionUnavailable",
        "Bot: bots on their own connection are unavailable in a local world"}}, true};
    if (!net::sendInternalTarget()) return chatcommand::TextReply{{modtext::Text{"tsukuyomi.cmd.bot.switchingAccountsUnavailableNoSend",
        "Bot: switching accounts is unavailable (no send hook)"}}, true};
    void* const peer = net::mainPeer();
    if (!peer || !net::connected()) return chatcommand::TextReply{{modtext::Text{"tsukuyomi.cmd.bot.joinWorldWithMainPlayer",
        "Bot: join a world with the main player first"}}, true};
    if (returning) return std::nullopt;
    if (!nethernet::available() || !nethernet::isNetherNet(peer))
        return chatcommand::TextReply{{modtext::Text{"tsukuyomi.cmd.bot.yourConnectionNotNethernet",
            "Bot: your connection is not NetherNet"}}, true};
    if (!gameidentity::ctorTarget())
        return chatcommand::TextReply{{modtext::Text{"tsukuyomi.cmd.bot.switchingBotItsOwnConnection",
            "Bot: switching to a bot on its own connection is unavailable in this game version"}}, true};
    key = net::gameLoginKey();
    if (std::string error; !rejoinRoute(error, game_, viewThread_) || key.empty() || net::userRequest().empty() || !gameidentity::held())
        return chatcommand::TextReply{{modtext::Text{"tsukuyomi.cmd.bot.gameLoginUnknownInjectTsukuyomi",
            "Bot: the game's login is unknown (inject Tsukuyomi before joining the server)"}}, true};
    return std::nullopt;
}
void BotManager::rememberUserUuid(const Extra* to)
{
    if (!gameAccount_.empty()) return;
    if (const auto main = mainIds()) {
        auto uuid = to ? to->keeper.listedUuid(main->second) : std::nullopt;
        if (!uuid) uuid = net::listedUuid(main->second);
        if (uuid) userUuid_ = uuid;
    }
}
chatcommand::TextReply BotManager::extraRelogSwitch(const std::string& targetName)
{
    std::string key;
    if (auto blocked = extraRelogBlocked(key, targetName.empty())) return std::move(*blocked);
    ExtraRelog next;
    next.generation = ++extraRelogGeneration_; next.since = steadyMs(); next.key = key;
    if (!gameAccount_.empty()) next.rejoin.push_back(gameAccount_);
    if (targetName.empty()) {
        if (gameAccount_.empty()) return {{modtext::Text{"tsukuyomi.cmd.bot.youAlreadyYourAccount", "Bot: you are already on your account"}}, true};
        extraRelog_ = std::move(next);
        extraRelog_.phase = ExtraRelog::Phase::Preparing;
        startExtraRelog();
        return {};
    }
    Extra* const to = findExtra(targetName);
    if (!to) return {{modtext::Text{"tsukuyomi.cmd.bot.notItsOwnConnection",
        "Bot: %s is not on its own connection", {std::string(targetName)}}}, true};
    if (to->slots[0].session.state() != State::Spawned) return {{modtext::Text{"tsukuyomi.cmd.bot.notSpawned",
        "Bot: %s is not spawned", {std::string(to->name())}}}, true};
    rememberUserUuid(to);
    auto targetUuid = to->keeper.listedUuid(to->slots[0].session.uniqueId());
    if (!targetUuid) targetUuid = net::listedUuid(to->slots[0].session.uniqueId());
    if (!userUuid_ || !targetUuid)
        return {{modtext::Text{"tsukuyomi.cmd.bot.playerUuidsUnknownYourAccountYour",
            "Bot: player UUIDs are unknown (your account: %s, %s: %s); try again in a moment",
                {std::string((userUuid_ ? "ok" : "?")), std::string(to->name()), std::string((targetUuid ? "ok" : "?"))}}}, true};
    next.target = to->name(); next.targetUuid = *targetUuid; next.host = to->hostNetherNetId;
    next.phase = ExtraRelog::Phase::Preparing;
    extraRelog_ = std::move(next);
    enqueue({Work::Foreign, extraRelog_.target, extraRelog_.generation, {}, key, {}, extraRelog_.host});
    return {{modtext::Text{"tsukuyomi.cmd.bot.preparingRejoinAs", "Bot: preparing to rejoin as %s", {std::string(extraRelog_.target)}}}, false};
}
void BotManager::onForeignPrepared(Result result, bool enabled)
{
    if (extraRelog_.phase != ExtraRelog::Phase::Preparing || result.generation != extraRelog_.generation) return;
    if (result.delivery == Delivery::ForeignFailed || !enabled) {
        extraRelog_ = {};
        if (relog_.combined) relog_ = {};
        if (result.delivery == Delivery::ForeignFailed) clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.reasonSwitchingCancelled",
            "%s (switching was cancelled)", {std::string(result.message.resolve())}}.resolve());
        return;
    }
    if (net::gameLoginKey() != extraRelog_.key) {
        extraRelog_ = {};
        if (relog_.combined) relog_ = {};
        clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.switchingCancelledGameLoginChanged",
            "Bot: switching was cancelled (the game's login changed)"}.resolve());
        return;
    }
    extraRelog_.token = std::move(result.token);
    extraRelog_.nonce = std::move(result.nonce);
    if (relog_.combined) { startCombined(); return; }
    startExtraRelog();
}
void BotManager::startExtraRelog()
{
    const auto cancel = [this](const std::string& why) {
        extraRelog_ = {};
        clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.switchingCancelledWithReason",
            "Bot: switching was cancelled (%s)", {std::string(why)}}.resolve());
    };
    std::string routeError;
    auto route = rejoinRoute(routeError, game_, viewThread_);
    if (route && route->friendWorld && route->friendId.empty()) { route.reset(); routeError = "switching is busy (try again in a moment)"; }
    if (!net::connected()) { cancel("not connected"); return; }
    if (!route) { cancel(routeError); return; }
    if (extraRelog_.toBot() && !findExtra(extraRelog_.target)) { cancel(extraRelog_.target + " left"); return; }
    leaveRiders();
    const auto leavingUnique = [](const Extra* extra) { return extra && extra->slots[0].session.state() == State::Spawned ? extra->slots[0].session.uniqueId() : 0; };
    const auto lingeringNow = [this](const Extra* extra) {
        return std::any_of(lingering_.begin(), lingering_.end(), [&](const Lingering& l) { return l.extra.get() == extra; }) ? extra : nullptr;
    };
    if (extraRelog_.toBot()) {
        const auto it = std::find_if(extras_.begin(), extras_.end(), [&](const auto& e) { return !e->user && sameName(e->name(), extraRelog_.target); });
        const Extra* const closing = it->get();
        extraRelog_.leavingUnique = leavingUnique(closing);
        leaveExtra(static_cast<std::size_t>(it - extras_.begin()), true, !extraRelog_.nonce.empty());
        extraRelog_.leavingConnection = lingeringNow(closing);
        net::armMainSwap(extraRelog_.token, extraRelog_.key, *userUuid_, extraRelog_.targetUuid, extraRelog_.nonce);
        gameidentity::armTokenSwap(extraRelog_.token);
    } else {
        net::disarmMainSwap(); gameidentity::disarmTokenSwap();
        const auto it = std::find_if(extras_.begin(), extras_.end(), [](const auto& e) { return e->user; });
        if (it != extras_.end()) {
            const Extra* const closing = it->get();
            extraRelog_.leavingUnique = leavingUnique(closing);
            leaveExtra(static_cast<std::size_t>(it - extras_.begin()), true);
            extraRelog_.leavingConnection = lingeringNow(closing);
        }
    }
    net::setPumpWanted(true);
    extraRelog_.transfer = std::move(route->packet); extraRelog_.friendWorld = route->netherNetId; extraRelog_.where = route->where;
    if ((extraRelog_.leavingUnique && net::listedUuid(extraRelog_.leavingUnique)) || extraRelog_.leavingConnection) {
        extraRelog_.phase = ExtraRelog::Phase::Leaving; extraRelog_.since = steadyMs();
        return;
    }
    rejoinAfterLeaving(steadyMs(), false);
}
void BotManager::rejoinAfterLeaving(std::uint64_t nowMs, bool timedOut)
{
    const auto waited = extraRelog_.phase == ExtraRelog::Phase::Leaving ? nowMs - extraRelog_.since : 0;
    scheduleRejoin(std::exchange(extraRelog_.transfer, {}), extraRelog_.friendWorld);
    extraRelog_.phase = ExtraRelog::Phase::Rejoining; extraRelog_.since = nowMs; extraRelog_.serial = GameData::instance().playerSerial();
    const auto who = relog_.combined ? relog_.target + " (in a seat of " + extraRelog_.target + ")"
        : extraRelog_.toBot() ? extraRelog_.target : std::string(kUserLabel);
    log().info(L"Bot: rejoining {} as {} (waited {} ms for the closed connection to leave{})", std::wstring(extraRelog_.where.begin(), extraRelog_.where.end()),
        std::wstring(who.begin(), who.end()), waited, timedOut ? L"; timed out" : L"");
    clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.rejoiningAs",
        "Bot: rejoining as %s", {std::string(who)}}.resolve());
}
chatcommand::TextReply BotManager::combinedSwitch(const std::string& name, Extra& host, std::uint8_t sub)
{
    std::string key;
    if (auto blocked = extraRelogBlocked(key)) return std::move(*blocked);
    if (!gameAccount_.empty() || host.user || sub == 0 || sub >= net::kSubCount) return {{modtext::Text{"tsukuyomi.cmd.bot.switchBackYourAccountFirstAccount",
        "Bot: switch back to your account first (/tk bot switch)"}}, true};
    const auto& slot = host.slots[sub];
    if (!occupied(slot) || !sameName(slot.name, name)) return {{modtext::Text{"tsukuyomi.cmd.bot.notConnection",
        "Bot: %s is not on %s's connection", {std::string(name), std::string(host.name())}}}, true};
    if (slot.session.state() != State::Spawned) return {{modtext::Text{"tsukuyomi.cmd.bot.notSpawned",
        "Bot: %s is not spawned", {std::string(slot.name)}}}, true};
    if (host.slots[0].session.state() != State::Spawned) return {{modtext::Text{"tsukuyomi.cmd.bot.notSpawned",
        "Bot: %s is not spawned", {std::string(host.name())}}}, true};
    rememberUserUuid(&host);
    const auto listed = [&](std::int64_t unique) {
        auto uuid = host.keeper.listedUuid(unique);
        return uuid ? uuid : net::listedUuid(unique);
    };
    const auto hostUuid = listed(host.slots[0].session.uniqueId());
    const auto botUuid = listed(slot.session.uniqueId());
    if (!userUuid_ || !hostUuid || !botUuid)
        return {{modtext::Text{"tsukuyomi.cmd.bot.playerUuidsUnknownYourAccount",
            "Bot: player UUIDs are unknown (your account: %s, %s: %s, %s: %s); try again in a moment",
                {std::string((userUuid_ ? "ok" : "?")), std::string(host.name()), std::string((hostUuid ? "ok" : "?")), std::string(slot.name), std::string((botUuid ? "ok" : "?"))}}}, true};
    ExtraRelog next;
    next.generation = ++extraRelogGeneration_; next.since = steadyMs(); next.key = key;
    next.target = host.name(); next.targetUuid = *hostUuid; next.host = host.hostNetherNetId;
    next.phase = ExtraRelog::Phase::Preparing;
    extraRelog_ = std::move(next);
    relog_ = {};
    relog_.phase = Relog::Phase::Preparing; relog_.target = slot.name; relog_.generation = ++relogGeneration_; relog_.since = steadyMs();
    relog_.combined = true; relog_.host = host.name(); relog_.viewSub = sub; relog_.uuids = std::pair{*userUuid_, *botUuid};
    relog_.members.push_back({slot.name});
    prepareSeat(true, slot.name, relog_.generation, nullptr);
    enqueue({Work::Foreign, extraRelog_.target, extraRelog_.generation, {}, key, {}, extraRelog_.host});
    log().info(L"Bot: preparing to rejoin as {} (seat {} of {})", std::wstring(slot.name.begin(), slot.name.end()), sub,
        std::wstring(extraRelog_.target.begin(), extraRelog_.target.end()));
    return {{modtext::Text{"tsukuyomi.cmd.bot.preparingRejoinAsSeat",
        "Bot: preparing to rejoin as %s (in a seat of %s)", {std::string(slot.name), std::string(host.name())}}}, false};
}
void BotManager::startCombined()
{
    if (!relog_.combined || relog_.phase != Relog::Phase::Preparing || extraRelog_.phase != ExtraRelog::Phase::Preparing) return;
    if (extraRelog_.token.empty() || std::any_of(relog_.members.begin(), relog_.members.end(), [](const auto& m) { return !m.ready; })) return;
    const auto cancel = [this](const std::string& why) {
        relog_ = {}; extraRelog_ = {};
        clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.switchingCancelledWithReason",
            "Bot: switching was cancelled (%s)", {std::string(why)}}.resolve());
    };
    if (std::string error; !net::connected() || !rejoinRoute(error, game_, viewThread_)) { cancel(net::connected() ? error : std::string("not connected")); return; }
    if (net::gameLoginKey() != extraRelog_.key) { cancel("the game's login changed"); return; }
    Extra* const host = findExtra(relog_.host);
    if (!host) { cancel(relog_.host + " left"); return; }
    const auto sub = relog_.viewSub;
    if (!occupied(host->slots[sub]) || !sameName(host->slots[sub].name, relog_.target)) { cancel(relog_.target + " is no longer on " + relog_.host); return; }
    leaveExtraSub(*host, sub, true);
    setHome(relog_.target, relog_.host);
    startExtraRelog();
    if (extraRelog_.phase != ExtraRelog::Phase::Rejoining && extraRelog_.phase != ExtraRelog::Phase::Leaving) { relog_ = {}; return; }
    net::armRelog(true, relog_.uuids, sub);
    relog_.phase = Relog::Phase::Rejoining; relog_.since = steadyMs(); relog_.serial = GameData::instance().playerSerial();
}
bool BotManager::startUserExtra(std::string& error)
{
    auto request = net::userRequest();
    void* const peer = net::mainPeer();
    if (request.empty()) { error = "the game's login is unknown"; return false; }
    if (!peer) { error = "not connected"; return false; }
    if (!nethernet::available() || !nethernet::isNetherNet(peer)) { error = "the connection is not NetherNet"; return false; }
    if (!gameidentity::held()) { error = "the game's identity is unknown"; return false; }
    auto extra = std::make_unique<Extra>();
    extra->user = true;
    auto& primary = extra->slots[0];
    primary.name = kUserLabel; primary.generation = ++generation_; primary.session.prepare();
    bool started = false;
    try {
        started = extra->connection.start(peer, gameconn::protocolVersion(), std::move(request), {}, nullptr, steadyMs(), error);
    } catch (const std::exception& e) { error = std::string("exception: ") + e.what(); }
    if (!started) return false;
    primary.session.beginPrimary();
    extras_.push_back(std::move(extra));
    log().info(L"Bot: your account is joining on its own connection (NetherNet; the game's login and identity)");
    return true;
}
void BotManager::extraRelogTick(std::uint64_t nowMs)
{
    if (extraRelog_.phase == ExtraRelog::Phase::Leaving) {
        if (extraRelog_.leavingConnection && std::none_of(lingering_.begin(), lingering_.end(), [&](const Lingering& l) { return l.extra.get() == extraRelog_.leavingConnection; }))
            extraRelog_.leavingConnection = nullptr;
        const bool gone = !extraRelog_.leavingConnection && !(extraRelog_.leavingUnique && net::listedUuid(extraRelog_.leavingUnique));
        if (gone) rejoinAfterLeaving(nowMs, false);
        else if (nowMs - extraRelog_.since >= kLeavingWaitMs) {
            extraRelog_ = {};
            if (relog_.combined) { relog_ = {}; net::armRelog(false); }
            net::disarmMainSwap();
            gameidentity::disarmTokenSwap();
            net::setPumpWanted(possessing_ || relog_.phase != Relog::Phase::None);
            notice::failOnce("BotManager.leaving", L"Bot: previous connection has not left; rejoin cancelled", "Bot rejoin cancelled: departure could not be confirmed");
        }
        return;
    }
    if (extraRelog_.phase != ExtraRelog::Phase::Rejoining) return;
    if (GameData::instance().playerSerial() == extraRelog_.serial || !net::connected()) {
        if (nowMs - extraRelog_.since >= kRelogTimeoutMs) {
            endGameAccount(); net::setPumpWanted(false);
            clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.rejoiningTimedOut",
                "Bot: rejoining timed out"}.resolve());
        }
        return;
    }
    markMainPlayer();
    net::setPumpWanted(possessing_ || relog_.phase != Relog::Phase::None);
    gameidentity::disarmTokenSwap();
    ridersNotBefore_ = nowMs + kRelogRejoinBotDelayMs;
    auto rejoin = std::move(extraRelog_.rejoin);
    if (extraRelog_.toBot()) {
        if (net::mainSwapped()) { gameAccount_ = extraRelog_.target; gameAccountHost_ = extraRelog_.host; }
        else {
            const auto error = net::takeMainSwapError();
            pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.couldNotRejoinAsYou",
                "Bot: could not rejoin as %s (%s); you are on your account",
                    {std::string(extraRelog_.target), std::string((error.empty() ? std::string("unknown") : error))}});
            gameAccount_.clear();
            rejoin.push_back(extraRelog_.target);
        }
    } else { gameAccount_.clear(); gameAccountHost_ = 0; }
    extraRelog_ = {};
    if (!gameAccount_.empty() && !userExtra()) {
        std::string error;
        if (!startUserExtra(error)) pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.yourAccountCannotJoinIts",
            "Bot: your account cannot join on its own connection (%s)", {std::string(error)}});
    }
    if (!possessing_ && relog_.phase == Relog::Phase::None)
        pendingChat_.push_back(gameAccount_.empty() ? modtext::Text{"tsukuyomi.chat.bot.youBackYourAccount",
            "Bot: you are back on your account"} : modtext::Text{"tsukuyomi.chat.bot.youNow",
            "Bot: you are now %s", {std::string(gameAccount_)}});
    for (const auto& name : rejoin) {
        if (isActive(name)) continue;
        for (const auto& line : joinExtra(name).lines) pendingChat_.push_back(line);
    }
}
void BotManager::leaveRiders()
{
    const auto now = steadyMs();
    std::string names;
    const auto keep = [&](const std::string& name, const std::string& host, std::uint8_t sub) {
        riders_.push_back({name, host, now, sub});
        names += (names.empty() ? "" : ", ") + name;
    };
    for (std::uint8_t sub = 1; sub < net::kSubCount; ++sub)
        if (occupied(slots_[sub])) { keep(slots_[sub].name, gameAccount_, sub); leaveSlot(sub, true); }
    if (possessing_) {
        keep(possessed_, takeHome(possessed_), possessedSub_);
        slots_[0] = {};
        possessing_ = false; possessed_.clear();
        net::armRelog(false);
    }
    Extra* const closing = extraRelog_.toBot() ? findExtra(extraRelog_.target) : userExtra();
    if (closing)
        for (std::uint8_t sub = 1; sub < net::kSubCount; ++sub)
            if (occupied(closing->slots[sub])) {
                keep(closing->slots[sub].name, closing->user ? std::string() : closing->name(), sub);
                leaveExtraSub(*closing, sub, true);
            }
    if (names.empty()) return;
    log().info(L"Bot: {} left for switching; rejoining them afterwards", std::wstring(names.begin(), names.end()));
    clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.leftForSwitchingTheyJoin",
        "Bot: %s left for switching (they join again after it)", {std::string(names)}}.resolve());
}
void BotManager::setHome(const std::string& name, const std::string& host)
{
    std::erase_if(homes_, [&](const Home& home) { return sameName(home.name, name); });
    if (!host.empty()) homes_.push_back({name, host});
}
std::string BotManager::takeHome(const std::string& name)
{
    const auto it = std::find_if(homes_.begin(), homes_.end(), [&](const Home& home) { return sameName(home.name, name); });
    if (it == homes_.end()) return {};
    auto host = std::move(it->host);
    homes_.erase(it);
    return host;
}
bool BotManager::sendHome(const std::string& name, std::uint8_t sub, std::uint64_t nowMs)
{
    const auto host = takeHome(name);
    if (host.empty()) return false;
    if (sameName(host, gameAccount_)) return false;
    if (!findExtra(host)) {
        notice::failOnce("BotManager.homeGone", L"Bot: original host is gone; rejoin refused", "Bot rejoin refused: the original host is gone");
        return true;
    }
    riders_.push_back({name, host, nowMs, sub});
    log().info(L"Bot: {} goes back to {} (it was moved from there to be controlled)", std::wstring(name.begin(), name.end()),
        std::wstring(host.begin(), host.end()));
    return true;
}
void BotManager::riderTick(std::uint64_t nowMs)
{
    if (riders_.empty() || extraRelog_.phase != ExtraRelog::Phase::None || relog_.phase != Relog::Phase::None)
        return;
    for (auto it = riders_.begin(); it != riders_.end();) {
        const Rider rider = *it;
        const std::string hostLabel = rider.host.empty() ? std::string(kUserLabel) : rider.host;
        if (isActive(rider.name)) { it = riders_.erase(it); continue; }
        const bool hostIsUser = rider.host.empty();
        const bool onGame = hostIsUser ? gameAccount_.empty() : sameName(rider.host, gameAccount_);
        Extra* const host = onGame ? nullptr : hostIsUser ? userExtra() : findExtra(rider.host);
        if (!onGame && !host) {
            pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.didNotJoinAgainGone",
                "Bot: %s did not join again (%s is gone)", {std::string(rider.name), std::string(hostLabel)}});
            it = riders_.erase(it); continue;
        }
        if (nowMs - rider.since > kRiderTimeoutMs) {
            pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.didNotJoinAgainDid",
                "Bot: %s did not join again (%s did not spawn in time)", {std::string(rider.name), std::string(hostLabel)}});
            it = riders_.erase(it); continue;
        }
        chatcommand::TextReply reply;
        if (onGame) {
            if (nowMs < ridersNotBefore_ || !net::connected()) { ++it; continue; }
            reply = joinSub(rider.name, rider.sub);
        } else {
            if (host->slots[0].session.state() != State::Spawned) { ++it; continue; }
            reply = joinExtraSub(rider.name, *host, rider.sub);
        }
        log().info(L"Bot: joining {} again in a seat of {}", std::wstring(rider.name.begin(), rider.name.end()),
            std::wstring(hostLabel.begin(), hostLabel.end()));
        for (const auto& line : reply.lines) pendingChat_.push_back(line);
        it = riders_.erase(it);
    }
}
chatcommand::TextReply BotManager::moveThenPossess(const std::string& name)
{
    if (const auto rider = std::find_if(riders_.begin(), riders_.end(), [&](const Rider& r) { return sameName(r.name, name); }); rider != riders_.end()) {
        pendingPossess_ = {rider->name, steadyMs()};
        return {{modtext::Text{"tsukuyomi.cmd.bot.switchingAfterJoinsAgain",
            "Bot: switching to %s after it joins %s again",
                {std::string(rider->name), std::string((rider->host.empty() ? std::string("your connection") : rider->host + "'s connection"))}}}, false};
    }
    for (auto& extra : extras_) {
        if (extra->user) continue;
        for (std::uint8_t sub = 1; sub < net::kSubCount; ++sub)
            if (occupied(extra->slots[sub]) && sameName(extra->slots[sub].name, name)) return combinedSwitch(extra->slots[sub].name, *extra, sub);
    }
    return {{modtext::Text{"tsukuyomi.cmd.bot.switchingNotSupportedHere", "Bot: switching to %s is not supported here", {std::string(name)}}}, true};
}
void BotManager::possessTick(std::uint64_t nowMs)
{
    if (pendingPossess_.name.empty()) return;
    if (extraRelog_.phase != ExtraRelog::Phase::None || relog_.phase != Relog::Phase::None) return;
    const auto name = pendingPossess_.name;
    const auto giveUp = [&](const std::string& why) {
        pendingPossess_ = {};
        pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.notSwitching",
            "Bot: not switching to %s (%s)", {std::string(name), std::string(why)}});
    };
    if (nowMs - pendingPossess_.since > kPendingPossessTimeoutMs) { giveUp("it did not get ready in time"); return; }
    if (!gameAccount_.empty()) { giveUp("you are still " + gameAccount_); return; }
    if (possessing_ && sameName(possessed_, name)) { pendingPossess_ = {}; return; }
    if (const Slot* const slot = findBot(name)) {
        if (slot->session.state() != State::Spawned) return;
        if (!relogUuids(name)) {
            if (!pendingPossess_.uuidSince) {
                pendingPossess_.uuidSince = nowMs;
                log().info(L"Bot: {} spawned on your connection; waiting for the players' UUIDs before switching", std::wstring(name.begin(), name.end()));
            } else if (nowMs - pendingPossess_.uuidSince > kPendingPossessUuidTimeoutMs) giveUp("it has not seen your player");
            return;
        }
        pendingPossess_ = {};
        log().info(L"Bot: {} is ready on your connection; switching to it", std::wstring(name.begin(), name.end()));
        for (const auto& line : relogSwitch(name).lines) pendingChat_.push_back(line);
        return;
    }
    if (std::any_of(riders_.begin(), riders_.end(), [&](const Rider& r) { return sameName(r.name, name); })) return;
    const bool onExtra = std::any_of(extras_.begin(), extras_.end(), [&](const auto& extra) {
        return std::any_of(extra->slots.begin() + 1, extra->slots.end(), [&](const Slot& slot) { return occupied(slot) && sameName(slot.name, name); }); });
    if (onExtra) {
        pendingPossess_ = {};
        const auto reply = moveThenPossess(name);
        for (const auto& line : reply.lines) pendingChat_.push_back(line);
        return;
    }
    giveUp(name + " is not active");
}
std::string BotManager::currentAccount() const
{
    if (possessing_) return possessed_;
    return gameAccount_.empty() ? std::string(kUserLabel) : gameAccount_;
}
bool BotManager::loadSkinSettings(modtext::Text& message)
{
    std::error_code error;
    std::filesystem::create_directories(paths::dataDir() / "skins", error);
    const auto path = skinsPath();
    const bool existed = std::filesystem::exists(path, error);
    std::string reason;
    auto loaded = skin::loadSettings(path, reason);
    if (!loaded) { message = modtext::Text{"tsukuyomi.cmd.skin.cannotReadBotskinsJsonSkins",
        "Bot: cannot read BotSkins.json (%s); the skins stay as they were", {std::string(reason)}}; return false; }
    if (!existed && !error) skin::saveSettings(path, {});
    skinSettings_ = std::move(*loaded);
    const auto show = [](const std::string& spec) { return spec.empty() ? std::string("-") : spec; };
    message = modtext::Text{"tsukuyomi.cmd.skin.skinsReloadedCurrentMainSub",
        "Bot: skins reloaded (current %s, main %s, sub %s, %s by name)",
            {std::string(show(skinSettings_.current)), std::string(show(skinSettings_.main)), std::string(show(skinSettings_.sub)), std::to_string(skinSettings_.names.size())}};
    return true;
}
std::string BotManager::resolveSkin(const std::string& key, std::uint8_t sub) const
{
    const auto& names = skinSettings_.names;
    if (const auto it = names.find(key); it != names.end()) return it->second;
    std::string host = key, suffix;
    if (isGuest(key)) { host = key.substr(0, key.size() - 4); suffix = key.substr(key.size() - 4); }
    if (host == lowerKey(kUserLabel) && !userGamertag_.empty()) host = userGamertag_;
    for (const auto& alias : {host + suffix, suffix.empty() ? std::string() : host.substr(0, 16 - suffix.size()) + suffix})
        if (const auto it = names.find(alias); !alias.empty() && it != names.end()) return it->second;
    if (!skinSettings_.current.empty() && key == lowerKey(currentAccount())) return skinSettings_.current;
    return sub == 0 ? skinSettings_.main : skinSettings_.sub;
}
void BotManager::requestSkin(const std::string& spec)
{
    skinBuilds_[spec] = {};
    enqueue({Work::Skin, spec, skinGeneration_});
}
chatcommand::TextReply BotManager::skin(const std::vector<std::string>& args)
{
    if (!running_.load(std::memory_order_acquire)) return {{modtext::Text{"tsukuyomi.cmd.bot.unavailable", "Bot is unavailable"}}, true};
    std::lock_guard lock(sessionMutex_);
    return skinCommand(args);
}
chatcommand::TextReply BotManager::skinCommand(const std::vector<std::string>& args)
{
    if (!args.empty() && args[0] == "steal") return stealSkin(args);
    if (args.size() != 1 || args[0] != "reload")
        return {{modtext::Text{"tsukuyomi.cmd.skin.reloadSetSkinsTsukuyomiBotskins",
            "/tk skin reload (set the skins in Tsukuyomi/BotSkins.json: current / main / sub / names, with the names in Tsukuyomi/skins/skins.json) | skin steal <gamertag> [name]"}}, true};
    modtext::Text message;
    if (!loadSkinSettings(message)) return {{message}, true};
    ++skinGeneration_;
    skinBuilds_.clear();
    skinReported_.clear();
    std::set<std::string> specs{skinSettings_.current, skinSettings_.main, skinSettings_.sub};
    for (const auto& [name, spec] : skinSettings_.names) specs.insert(spec);
    for (const auto& spec : specs) if (!spec.empty()) requestSkin(spec);
    return {{message}, false};
}
chatcommand::TextReply BotManager::stealSkin(const std::vector<std::string>& args)
{
    constexpr displaytext::Literal usage{
        "tsukuyomi.cmd.skin.stealUsage", "/tk skin steal <gamertag> [name] (saves the player's skin to Tsukuyomi/skins/<name>; "
        "quote names with spaces like /tp: \"Some Player\"; without a name the player's name is used)"
    };
    if (args.size() != 2 && args.size() != 3) return {{{usage.key, usage.english}}, true};
    const auto unquote = [](const std::string& value) -> std::optional<std::string> {
        if (!value.starts_with('"')) return value;
        const auto parsed = tsukuyomi::Json::parse(value, nullptr, false);
        if (!parsed.is_string()) return std::nullopt;
        return parsed.get<std::string>();
    };
    const bool named = args.size() == 3;
    const auto name = named ? unquote(args[2]) : std::optional<std::string>(std::string());
    auto gamertag = unquote(args[1]);
    if (!name || !gamertag || gamertag->empty()) return {{{usage.key, usage.english}}, true};
    if (gamertag->starts_with('@')) {
        if (*gamertag != "@s") return {{modtext::Text{"tsukuyomi.cmd.bot.givePlayerNameNotSelector",
            "Bot: give a player name, not a selector (only @s is accepted, for your account)"}}, true};
        *gamertag = readUserGamertag();
        if (gamertag->empty()) return {{modtext::Text{"tsukuyomi.cmd.bot.yourGamertagUnknownInjectBefore",
            "Bot: your gamertag is unknown (inject before joining the server)"}}, true};
    }
    if (named && !skin::validSkinName(*name))
        return {{modtext::Text{"tsukuyomi.cmd.bot.invalidSkinNameUpCharacters",
            "Bot: invalid skin name (up to 64 characters, without \\ / : * ? \" < > |)"}}, true};
    const auto player = net::listedSkin(*gamertag);
    if (!player || !player->skin) {
        std::string seen;
        const auto names = net::listedSkinNames();
        for (std::size_t i = 0; i < names.size() && i < 12; ++i) seen += (i ? ", " : "") + names[i];
        if (names.size() > 12) seen += ", ...";
        return {{modtext::Text{"tsukuyomi.cmd.bot.noSkinHasBeenReceived",
            "Bot: no skin of %s has been received (%s). Skins arrive when a player joins or changes skin, so inject before joining the server",
                {std::string(*gamertag), std::string((seen.empty() ? std::string("no players yet") : "players: " + seen))}}}, true};
    }
    const auto saveName = named ? *name : player->name;
    if (!skin::validSkinName(saveName))
        return {{modtext::Text{"tsukuyomi.cmd.bot.cannotUsedAsSkinName",
            "Bot: %s cannot be used as a skin name; give one: /tk skin steal \"%s\" <name>",
                {std::string(player->name), std::string(player->name)}}}, true};
    enqueue({Work::SkinSave, saveName, 0, player->name, {}, player->skin});
    return {{modtext::Text{"tsukuyomi.cmd.bot.savingSkinAs",
        "Bot: saving %s's skin as %s%s",
            {std::string(player->name), std::string(saveName), std::string((player->present ? std::string() : " (the player has left)"))}}}, false};
}
void BotManager::saveStolenSkin(const Job& job)
{
    skin::SaveResult saved;
    try { saved = skin::saveSkinPack(skinRoots().front(), job.name, *job.skin, job.address); }
    catch (const std::exception&) { saved.error = "cannot write the files"; }
    if (!saved.error.empty()) { postMessage(Delivery::Notice, modtext::Text{"tsukuyomi.chat.bot.cannotSaveSkin",
        "Bot: cannot save the skin %s (%s)", {std::string(job.name), std::string(saved.error)}}, {}, 0); return; }
    guiRefreshSkins();
    std::string detail = saved.geometryName + (saved.geometryFile ? ", own geometry" : "") + (saved.cape ? ", cape" : "");
    if (saved.fullSkin) detail += ", persona (kept as received in skin.bin)";
    else if (!job.skin->animations.empty()) detail += ", " + std::to_string(job.skin->animations.size()) + " animation image(s) not saved";
    log().info(L"Bot: saved {}'s skin to {} ({}x{}, {}{})", std::wstring(job.address.begin(), job.address.end()), saved.dir.wstring(),
               job.skin->image.width, job.skin->image.height, std::wstring(detail.begin(), detail.end()), saved.replaced ? L", replaced" : L"");
    const auto loaded = skin::load(job.name, skinRoots(), skinGeometryRoots());
    if (!loaded.skin) {
        postMessage(Delivery::Notice, modtext::Text{"tsukuyomi.chat.bot.savedSkinTsukuyomiSkinsBut",
            "Bot: saved %s's skin to Tsukuyomi/skins/%s, but it cannot be loaded (%s)",
                {std::string(job.address), std::string(job.name), std::string(loaded.error)}}, {}, 0);
        return;
    }
    postMessage(Delivery::Notice, modtext::Text{"tsukuyomi.chat.bot.skinAsPutTsukuyomiBotskins",
        "Bot: %s%s's skin as %s (%s). Put \"%s\" in Tsukuyomi/BotSkins.json and run /tk skin reload",
            {std::string(saved.replaced ? "replaced " : "saved "), std::string(job.address), std::string(job.name), std::string(detail), std::string(job.name)}}, {}, 0);
}
void BotManager::onSkinResult(Result result)
{
    if (result.generation != skinGeneration_) return;
    const auto& spec = result.name;
    auto& build = skinBuilds_[spec];
    const bool ok = result.delivery == Delivery::SkinReady && result.skin;
    build.ready = ok; build.failed = !ok;
    build.skin = ok ? result.skin : nullptr;
    if (ok) build.label = result.text; else build.error = result.text;
    if (ok) log().info(L"Bot: loaded the skin {}", std::wstring(build.label.begin(), build.label.end()));
    else clientchat::printLocal(clientchat::kChatPrefix + modtext::Text{"tsukuyomi.chat.bot.cannotLoadSkin",
        "Bot: cannot load the skin %s (%s)", {std::string(spec), std::string(build.error)}}.resolve());
}
void BotManager::applySkins(std::uint64_t nowMs)
{
    if (skinSettings_.empty() && std::none_of(skinSent_.begin(), skinSent_.end(), [](const auto& s) { return !s.second.spec.empty(); })) return;
    if (relog_.phase != Relog::Phase::None || extraRelog_.phase != ExtraRelog::Phase::None) return;
    struct Live {
        std::string key, stamp;
        std::uint8_t sub = 0;
        Extra* extra = nullptr;
        std::optional<possess::Uuid> uuid;
    };
    if (!skinSettings_.names.empty()) userGamertag();
    std::vector<Live> lives;
    const auto add = [&](const std::string& name, std::string stamp, std::uint8_t sub, Extra* extra, std::optional<possess::Uuid> uuid) {
        auto key = lowerKey(name);
        if (std::any_of(lives.begin(), lives.end(), [&](const Live& l) { return l.key == key; })) return;
        lives.push_back({std::move(key), std::move(stamp), sub, extra, uuid});
    };
    for (std::uint8_t sub = 0; sub < net::kSubCount; ++sub) {
        const auto& slot = slots_[sub];
        if (slot.session.state() != State::Spawned || !slot.session.spawnSerial()) continue;
        const std::string name = sub == 0 ? (gameAccount_.empty() ? std::string(kUserLabel) : gameAccount_) : slot.name;
        add(name, "m" + std::to_string(slot.session.spawnSerial()), sub, nullptr, net::listedUuid(slot.session.uniqueId()));
    }
    for (auto& extra : extras_) {
        for (std::uint8_t sub = 0; sub < net::kSubCount; ++sub) {
            const auto& slot = extra->slots[sub];
            if (slot.session.state() != State::Spawned || !slot.session.spawnSerial()) continue;
            const std::string name = sub == 0 && extra->user ? std::string(kUserLabel) : slot.name;
            auto uuid = extra->keeper.listedUuid(slot.session.uniqueId());
            if (!uuid) uuid = net::listedUuid(slot.session.uniqueId());
            add(name, "e" + std::to_string(slot.session.spawnSerial()), sub, extra.get(), uuid);
        }
    }
    if (net::connected()) {
        std::optional<possess::Uuid> uuid;
        if (possessing_) {
            if (const auto ids = net::currentIds(); ids.active && ids.uuids) uuid = ids.uuidB;
        } else if (const auto main = mainIds()) {
            uuid = net::listedUuid(main->second);
            if (!uuid) {
                static std::int64_t cachedId = 0;
                static std::optional<possess::Uuid> cached;
                if (cachedId != main->second || !cached) {
                    possess::Uuid id{};
                    cachedId = main->second;
                    cached = levelplayers::uuidOf(main->second, id.data()) ? std::optional<possess::Uuid>(id) : std::nullopt;
                }
                uuid = cached;
            }
        }
        const std::uint8_t sub = possessing_ ? possessedSub_ : 0;
        add(currentAccount(), "g" + std::to_string(net::loginCount()) + "." + std::to_string(GameData::instance().playerSerial()) + "." + std::to_string(sub),
            sub, nullptr, uuid);
    }
    for (const auto& live : lives) {
        const std::string spec = resolveSkin(live.key, live.sub);
        auto& sent = skinSent_[live.key];
        if (spec.empty() ? sent.spec.empty() : sent.stamp == live.stamp && sent.spec == spec && sent.generation == skinGeneration_) continue;
        std::shared_ptr<const skin::Skin> chosen;
        if (spec.empty()) {
            std::optional<skin::Skin> login;
            const std::string user = lowerKey(kUserLabel);
            if (live.key == user || live.key.starts_with(user + " (")) {
                auto request = net::userRequest();
                if (const auto parts = splitConnectionRequest(request))
                    if (const auto payload = jwt::readPayload(parts->second)) login = skin::fromClientData(*payload);
                if (!login) {
                    sent.spec.clear();
                    pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.yourLoginSkinUnknownComes",
                        "Bot: your login skin is unknown; it comes back when you join again"});
                    continue;
                }
            } else login = skin::defaultSkin();
            chosen = std::make_shared<const skin::Skin>(std::move(*login));
        } else {
            const auto build = skinBuilds_.find(spec);
            if (build == skinBuilds_.end()) { requestSkin(spec); continue; }
            if (!build->second.ready) continue;
            chosen = build->second.skin;
        }
        if (sent.seenStamp != live.stamp) { sent.seenStamp = live.stamp; sent.seenAt = nowMs; }
        if (nowMs - sent.seenAt < 1500) continue;
        if (!live.uuid) {
            if (nowMs - sent.seenAt >= 10000 && skinReported_.insert(live.key + "|" + live.stamp).second) {
                pendingChat_.push_back(modtext::Text{"tsukuyomi.chat.bot.cannotSendSkinYetIts",
                    "Bot: cannot send %s's skin yet (its player id is unknown)", {std::string(live.key)}});
                log().warn(L"Bot: cannot send {}'s skin yet (no PlayerList row for it)", std::wstring(live.key.begin(), live.key.end()));
            }
            continue;
        }
        sent.stamp = live.stamp; sent.spec = spec; sent.generation = skinGeneration_;
        const auto packet = gamecodec::playerSkinPacket(live.sub, *live.uuid, *chosen);
        bool ok = false;
        if (live.extra) { ok = live.extra->connection.send({packet}); live.extra->connection.flush(); }
        else ok = net::sendRaw(packet);
        log().info(L"Bot: sent PlayerSkin for {} (sub {}, {} bytes, {}, {})", std::wstring(live.key.begin(), live.key.end()), live.sub,
                   packet.size(), spec.empty() ? std::wstring(L"login skin") : std::wstring(spec.begin(), spec.end()), ok ? L"ok" : L"failed");
        if (!ok) {
            notice::failOnce("BotManager.sendSkin", L"Bot: PlayerSkin send failed; no retry until the skin or connection changes", "Bot skin could not be sent");
            continue;
        }
    }
}
chatcommand::Reply BotManager::guiCommand(const std::vector<std::string>& args)
{
    auto reply = command(args);
    { std::lock_guard lock(sessionMutex_); for (const auto& line : reply.lines) guiRecord(line, reply.error); }
    return reply.resolve();
}
chatcommand::Reply BotManager::guiSkin(const std::vector<std::string>& args)
{
    auto reply = skin(args);
    { std::lock_guard lock(sessionMutex_); for (const auto& line : reply.lines) guiRecord(line, reply.error); }
    if (args == std::vector<std::string>{"reload"}) guiRefreshSkins();
    return reply.resolve();
}
chatcommand::Reply BotManager::guiSay(const std::string& host, int sub, const std::string& text)
{
    if (!running_.load(std::memory_order_acquire)) return chatcommand::TextReply{{{"tsukuyomi.cmd.bot.unavailable", "Bot is unavailable"}}, true}.resolve();
    auto reply = sayCommand({host, sub}, text);
    { std::lock_guard lock(sessionMutex_); for (const auto& line : reply.lines) guiRecord(line, reply.error); }
    return reply.resolve();
}
void BotManager::collectCommandOutputs(Slot& slot)
{
    for (auto& output : slot.session.takeCommandOutputs()) {
        if (commandResults_.size() == 32) commandResults_.erase(commandResults_.begin());
        commandResults_.push_back({slot.name.empty() ? std::string(kUserLabel) : slot.name, std::move(output)});
    }
}
void BotManager::flushCommandOutputs()
{
    if (commandResults_.empty()) return;
    refreshCommandOutputLanguage();
    for (const auto& result : std::exchange(commandResults_, {})) {
        for (const auto& out : result.output.lines) {
            auto text = translateOutput(out.key, out.params);
            if (!text)
                notice::failOnce("BotManager.commandTranslation", L"Bot: command output translation is unavailable", "Bot command output could not be translated");
            modtext::Text line{"tsukuyomi.chat.bot.commandOutput", "Bot %s: %s", {result.bot, out.key}};
            for (const auto& param : out.params) line.params.back() += " " + param;
            auto display = line;
            if (text) display.params.back() = *text;
            clientchat::printLocal(clientchat::kChatPrefix + display.resolve());
            guiRecord(std::move(line), !out.success, out, std::move(text));
        }
    }
}
void BotManager::refreshCommandOutputLanguage()
{
    std::string language;
    if (!gameoptions::getString("game_language", language) || language == guiLogLanguage_) return;
    const bool knewLanguage = !guiLogLanguage_.empty();
    guiLogLanguage_ = std::move(language);
    if (!knewLanguage) return;
    for (auto& entry : guiLog_)
        if (entry.output) entry.translated = translateOutput(entry.output->key, entry.output->params);
}
void BotManager::guiRecord(modtext::Text line, bool error, std::optional<chat::OutputLine> output,
                           std::optional<std::string> translated)
{
    if (line.pattern.empty()) return;
    guiLog_.push_back({++guiLogSerial_, std::move(line), error, std::move(output), std::move(translated)});
    if (guiLog_.size() > 30) guiLog_.erase(guiLog_.begin());
}
void BotManager::guiPrint(const modtext::Text& line)
{
    clientchat::printLocal(clientchat::kChatPrefix + chatcommand::resolveLine(line));
    guiRecord(line, false);
}
void BotManager::guiNote(modtext::Text line, bool error)
{
    std::lock_guard lock(sessionMutex_);
    guiRecord(std::move(line), error);
}

void BotManager::guiNote(std::string line, bool error)
{
    constexpr displaytext::Literal notes[] = {
        {"tsukuyomi.chat.bot.disabledOrUnavailable", "Bot is disabled or unavailable"},
        {"tsukuyomi.chat.bot.playerPositionUnavailable", "Bot: the player's position is unavailable"},
        {"tsukuyomi.chat.bot.noBlockBeforeMenu", "Bot: you were not looking at a block before opening the menu"},
    };
    for (const auto& note : notes) {
        if (line == note.english) {
            guiNote({note.key, std::move(line)}, error);
            return;
        }
    }
    constexpr std::string_view prefix = "Bot: the menu did not close; ";
    constexpr std::string_view suffix = " was not run";
    if (line.starts_with(prefix) && line.ends_with(suffix)) {
        guiNote({"tsukuyomi.chat.bot.menuDidNotClose", "Bot: the menu did not close; %s was not run",
                 {line.substr(prefix.size(), line.size() - prefix.size() - suffix.size())}}, error);
    } else {
        guiNote(modtext::Text{{}, std::move(line), {}}, error);
    }
}
void BotManager::guiPreview(const std::string& spec, const std::string& player)
{
    std::shared_ptr<const skin::Skin> skin;
    if (spec.empty()) {
        const auto listed = net::listedSkin(player);
        skin = listed ? listed->skin : nullptr;
    }
    std::lock_guard lock(sessionMutex_);
    const auto serial = previewSerial_.fetch_add(1, std::memory_order_acq_rel) + 1;
    guiPreview_ = {spec.empty() ? "player:" + player : "skin:" + spec, spec.empty() ? player : spec, {}, {}, true};
    if (spec.empty() && !skin) { guiPreview_.pending = false; guiPreview_.error = "no skin has been received"; return; }
    enqueue({Work::SkinPreview, spec.empty() ? player : spec, serial, {}, {}, std::move(skin)});
}
void BotManager::guiRefreshSkins()
{
    { std::lock_guard lock(workMutex_);
      if (guiSkinListPending_ || stopping_) return;
      guiSkinListPending_ = true; jobs_.push_back({Work::SkinList, {}, 0}); }
    wake_.notify_one();
}
chatcommand::Reply BotManager::guiAssignSkin(page::AssignKind kind, const std::string& name, const std::string& spec)
{
    chatcommand::TextReply reply;
    {
        std::lock_guard lock(sessionMutex_);
        std::string error;
        auto settings = skin::loadSettings(skinsPath(), error);
        if (!settings) reply = {{modtext::Text{"tsukuyomi.cmd.bot.cannotReadBotskinsJson",
            "Bot: cannot read BotSkins.json (%s)", {std::string(error)}}}, true};
        else if (kind == page::AssignKind::Name && name.empty()) reply = {{modtext::Text{"tsukuyomi.cmd.bot.chooseAccountForSkin",
            "Bot: choose an account for the skin"}}, true};
        else {
            switch (kind) {
            case page::AssignKind::Current: settings->current = spec; break;
            case page::AssignKind::Main: settings->main = spec; break;
            case page::AssignKind::Sub: settings->sub = spec; break;
            case page::AssignKind::Name:
                if (spec.empty()) settings->names.erase(lowerKey(name)); else settings->names[lowerKey(name)] = spec;
                break;
            }
            if (!skin::saveSettings(skinsPath(), *settings)) reply = {{modtext::Text{"tsukuyomi.cmd.bot.cannotSaveBotskinsJson",
                "Bot: cannot save BotSkins.json"}}, true};
            else reply = skinCommand({"reload"});
        }
        for (const auto& line : reply.lines) guiRecord(line, reply.error);
    }
    if (!reply.error) guiRefreshSkins();
    return reply.resolve();
}
page::State BotManager::guiSnapshot()
{
    std::unique_lock lock(sessionMutex_);
    page::State out;
    out.connected = net::connected();
    out.busy = relog_.phase != Relog::Phase::None || extraRelog_.phase != ExtraRelog::Phase::None;
    { std::lock_guard workLock(workMutex_); out.loginBusy = loginBusy_; }
    userGamertag();
    out.gamertag = userGamertagShown_;
    out.controlling = possessing_ ? possessed_ : gameAccount_;
    const auto gameHost = gameAccount_.empty() ? out.gamertag : gameAccount_;
    const auto add = [&](const std::string& name, const std::string& host, int sub, const Slot* slot, bool controlling, bool waiting) {
        page::Bot b;
        b.name = name; b.host = host; b.sub = sub; b.targetKnown = !host.empty(); b.controlling = controlling; b.waiting = waiting;
        b.mode = joinModeLabel(name);
        if (slot) {
            b.state = stateName(slot->session.state()); b.invincible = slot->session.invincible();
            b.canAct = slot->session.canAct() && !b.invincible;
            b.spawned = slot->session.spawnSerial() != 0;
            const auto pos = slot->session.feet(); b.feet = {pos.x, pos.y, pos.z};
        } else if (controlling) {
            b.state = "controlling";
            if (GameData::instance().hasPlayerView()) {
                const auto pos = GameData::instance().playerView(); b.spawned = true; b.feet = {pos.x, pos.y - GameData::kEyeHeight, pos.z};
            }
        }
        out.bots.push_back(std::move(b));
    };
    if (possessing_) add(possessed_, gameHost, possessedSub_, nullptr, true, false);
    for (std::uint8_t sub = 1; sub < net::kSubCount; ++sub)
        if (occupied(slots_[sub])) add(slots_[sub].name, gameHost, sub, &slots_[sub], false, false);
    for (const auto& extra : extras_) {
        const auto host = extra->user ? out.gamertag : extra->name();
        if (!extra->user) add(extra->name(), host, 0, &extra->slots[0], false, false);
        for (std::uint8_t sub = 1; sub < net::kSubCount; ++sub)
            if (occupied(extra->slots[sub])) add(extra->slots[sub].name, host, sub, &extra->slots[sub], false, false);
    }
    if (!gameAccount_.empty()) add(gameAccount_, gameAccount_, 0, possessing_ && occupied(slots_[0]) ? &slots_[0] : nullptr, !possessing_, false);
    for (const auto& rider : riders_) add(rider.name, rider.host.empty() ? out.gamertag : rider.host, rider.sub, nullptr, false, true);
    for (auto& b : out.bots) {
        const auto task = std::find_if(itemTasks_.begin(), itemTasks_.end(), [&](const ItemTask& t) { return sameName(t.bot, b.name); });
        if (task == itemTasks_.end()) continue;
        const auto& r = task->request;
        b.task = r.kind == ItemJob::Kind::Loader
            ? std::format("Loading {} into ({}, {}, {})", r.item.empty() ? std::string("everything") : r.item, r.block[0], r.block[1], r.block[2])
            : "Crafting recipe " + std::to_string(r.recipe);
        if (r.leaveOne) b.task += " leaving 1 in each slot";
        if (auto* job = findItemJob(b.name)) b.task += job->idle() ? ", open and waiting for items" : ", working";
        else b.task += ", waiting (opens when it has items and no menu is open)";
    }
    const auto now = steadyMs();
    if (!guiAccountsRead_ || now - guiAccountsAt_ >= 1000) { guiAccounts_ = savedAccountNames(); guiAccountsAt_ = now; guiAccountsRead_ = true; }
    for (const auto& name : guiAccounts_) out.accounts.push_back({name, isActive(name)});
    const auto host = [&](const std::string& name, bool user) {
        if (name.empty() || std::any_of(out.hosts.begin(), out.hosts.end(), [&](const page::Host& h) { return sameName(h.name, name); })) return;
        page::Host h; h.name = name; h.user = user;
        for (std::uint8_t sub = 1; sub < net::kSubCount; ++sub) h.occupied[sub - 1] = seatOccupant(user ? std::string{} : name, sub).has_value();
        out.hosts.push_back(std::move(h));
    };
    host(out.gamertag, true);
    for (const auto& extra : extras_) if (!extra->user) host(extra->name(), false);
    host(gameAccount_, false);
    out.currentSkin = skinSettings_.current; out.mainSkin = skinSettings_.main; out.subSkin = skinSettings_.sub; out.namedSkins = skinSettings_.names;
    out.skins = guiSkins_; out.players = net::listedSkinNames(); out.preview = guiPreview_;
    if (!guiLog_.empty()) refreshCommandOutputLanguage();
    auto messages = guiLog_;
    lock.unlock();
    out.messages.reserve(messages.size());
    for (auto& entry : messages) {
        auto& line = entry.line;
        if (entry.translated) line.params.back() = *entry.translated;
        out.messages.push_back({entry.id, chatcommand::resolveLine(line), entry.error});
    }
    return out;
}
}
