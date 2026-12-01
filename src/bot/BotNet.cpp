#include "BotNet.h"
#include "GameString.h"
#include "BotCodec.h"
#include "BotProtocol.h"
#include "BotSignatures.h"
#include "GameCodec.h"
#include "SkinSteal.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "game/GameData.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include "replay/BedrockPackets.h"
#include "replay/PacketTap.h"
#include <Windows.h>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <deque>
#include <limits>
#include <format>
#include <iterator>
#include <mutex>
#include <map>
#include <set>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

namespace tsukuyomi::bot::net {
namespace {
struct Offsets {
    std::uint32_t disconnect = 0, peer = 0, begin = 0, end = 0;
    std::uint8_t sendSlot = 0, receiveSlot = 0, kind = 0, cns = 0, sub = 0;
} g_offsets;
std::array<std::byte*, static_cast<std::size_t>(Site::Count)> g_sites{};
std::atomic<bool> g_offsetsReady{false}, g_hooksReady{false};
std::atomic<void*> g_cns{nullptr};
std::mutex g_mutex;
std::deque<Received> g_queue;
std::array<std::uint64_t, kSubCount> g_perSub{};
std::uint64_t g_dropped = 0;
bool g_dropLogged = false;
std::uint8_t g_view = 0, g_headlessMask = 0;
constexpr std::uint8_t subBit(std::uint8_t sub) { return static_cast<std::uint8_t>(1u << sub); }
bool headless(std::uint8_t sub) { return sub < kSubCount && (g_headlessMask & subBit(sub)) != 0; }
possess::Ids g_swap;
std::int64_t g_tickOffset = 0;
std::optional<possess::AuthInputHead> g_lastInput;
std::optional<possess::StartGameHead> g_mainStart;
std::int32_t g_gameRadius = 0;
std::string g_gameRadiusPacket;
std::int32_t g_serverRadius = 0;
std::int32_t g_radiusOverride = 0;
std::optional<std::array<std::int32_t, 3>> g_publisherCenter;
TerrainTapFn g_terrainTap = nullptr;
BlockEventTapFn g_blockEventTap = nullptr;
bool g_commandOutputTap = false;
std::deque<std::string> g_commandOutputs;
std::size_t g_commandOutputsDropped = 0;
constexpr std::size_t kCommandOutputLimit = 16;
bool g_trackLevelChunks = false, g_levelChunksFromLogin = false;
constexpr std::size_t kLevelChunksMax = 65536;
std::set<std::tuple<int, int, int>> g_levelChunks;
possess::StateKeeper g_keepers[kSubCount];
skin::SkinCatalog g_skins;
unsigned g_skinReadFailures = 0;
using ChunkKey = std::tuple<int, int, int>;
struct Timed {
    std::uint64_t due;
    std::string bytes;
    std::optional<ChunkKey> chunk;
    Timed(std::uint64_t when, std::string packet) : due(when), bytes(std::move(packet))
    {
        const auto data = protocol::bytes(bytes);
        const auto head = protocol::readHeader(data);
        if (head && head->id == 0x3a) {
            const auto pos = gamecodec::readChunkPosition(data.subspan(head->bodyOffset));
            if (pos && pos->dimension) chunk.emplace(*pos->dimension, pos->x, pos->z);
        }
    }
};
std::deque<Timed> g_timed;
constexpr std::ptrdiff_t kSystemFromCns = 0x20;
std::byte* g_sendInternal = nullptr;
std::atomic<SendFilter> g_sendFilter{nullptr};
std::atomic<bool> g_commandCaptureArmed{false};
std::optional<std::string> g_commandCapture;
std::atomic<int> g_captureId{-1};
std::optional<std::string> g_capture;
std::atomic<bool> g_captureAll{false};
std::atomic<unsigned long> g_captureThread{0};
std::vector<std::pair<std::uint16_t, std::string>> g_captured;
int g_rewriteFailures = 0, g_assignFailures = 0;
std::optional<relog::ServerAddress> g_serverAddress;
bool g_loginUnreadableLogged = false;
bool g_relogArmed = false, g_relogRouted = false;
std::optional<std::pair<possess::Uuid, possess::Uuid>> g_relogUuids;
std::uint8_t g_relogView = 1;
std::string g_gameKey, g_userRequest, g_sentRequest;
std::uint64_t g_loginCount = 0;
int g_disconnectLogs = 0;
struct MainSwapArm { bool armed = false; std::string token, key; possess::Ids ids; std::string nonce; } g_mainSwapArm;
possess::Ids g_mainSwap;
bool g_mainSwapped = false;
std::string g_mainSwapError;
int g_terrainSub = -1;
std::uint8_t g_recordingSubs = 0;
bool g_blobTap = false, g_blobDropLogged = false;
std::deque<std::string> g_blobCopies;
bool recordedPacket(std::uint16_t id) { return replay::bedrock::wanted(id, false) || id == 0x15 || id == 0x3a || id == 0xac || id == 0xae || id == 0x79 || id == 0x88; }
bool g_terrainMisses = false;
std::deque<std::string> g_terrain;
constexpr std::size_t kTerrainQueue = 4096;
constexpr std::size_t kGameBlobs = 256;
std::unordered_set<std::uint64_t> g_gameMisses;
std::deque<std::uint64_t> g_gameBlobs;
void rememberGameHits(protocol::Bytes body)
{
    const auto status = gamecodec::readBlobStatus(body);
    if (!status) return;
    for (auto hash : status->missing) g_gameMisses.insert(hash);
    for (auto hash : status->found) {
        if (std::find(g_gameBlobs.begin(), g_gameBlobs.end(), hash) != g_gameBlobs.end()) continue;
        g_gameBlobs.push_front(hash);
        if (g_gameBlobs.size() > kGameBlobs) g_gameBlobs.pop_back();
    }
}
bool primaryOnly(std::uint16_t id) { return id == 0xa2 || id == 0x88 || id == 0x140 || id == 0x152; }
int gameBlobsOnly(protocol::Bytes whole, std::size_t bodyOffset, std::string& keep)
{
    std::string body;
    const int result = gamecodec::filterBlobs(whole.subspan(bodyOffset),
        [](std::uint64_t hash) { return g_gameMisses.erase(hash) != 0; }, body);
    if (result == 2) {
        keep.assign(reinterpret_cast<const char*>(whole.data()), bodyOffset);
        keep += body;
    }
    return result;
}

bool g_viewStarted = false;
std::deque<std::string> g_heldForView;
void* g_lastConnection = nullptr;
std::atomic<void (*)()> g_pump{nullptr};
std::atomic<bool> g_pumpWanted{false};
std::uint64_t g_lastPump = 0;
std::uint64_t nowMs() { return GetTickCount64(); }
std::atomic<std::uint64_t> g_lastReceivedMs{0};
void resetRouting()
{
    g_headlessMask = 0; g_queue.clear(); g_perSub = {}; g_dropped = 0;
    g_view = 0; g_swap = g_mainSwap; g_tickOffset = 0; g_timed.clear();
    g_relogRouted = false; g_viewStarted = false; g_heldForView.clear();
    for (std::uint8_t sub = 1; sub < kSubCount; ++sub) g_keepers[sub].reset();
}
void dropQueued(std::uint8_t sub)
{
    std::erase_if(g_queue, [sub](const Received& packet) { return packet.recipient == sub; });
}
int memoryException(unsigned code)
{
    return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR
        ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}
void* senderCns(void* sender)
{
    __try {
        if (!memory::plausiblePointer(sender)) return nullptr;
        const auto* p = static_cast<const std::uint8_t*>(sender);
        if (p[g_offsets.kind] != 0 || p[g_offsets.sub] != 0) return nullptr;
        void* const cns = *reinterpret_cast<void* const*>(p + g_offsets.cns);
        return memory::plausiblePointer(cns) ? cns : nullptr;
    } __except (memoryException(GetExceptionCode())) { return nullptr; }
}
void* firstConnection(void* cns)
{
    __try {
        if (!memory::plausiblePointer(cns)) return nullptr;
        const auto* p = static_cast<const std::uint8_t*>(cns);
        const auto begin = *reinterpret_cast<const std::uintptr_t*>(p + g_offsets.begin);
        const auto end = *reinterpret_cast<const std::uintptr_t*>(p + g_offsets.end);
        if (!memory::plausiblePointer(begin) || end <= begin || (end - begin) % sizeof(void*) != 0) return nullptr;
        void* const conn = *reinterpret_cast<void* const*>(begin);
        return memory::plausiblePointer(conn) ? conn : nullptr;
    } __except (memoryException(GetExceptionCode())) { return nullptr; }
}
bool sendGuarded(void* cns, const std::string* bytes)
{
    __try {
        auto* const conn = static_cast<const std::uint8_t*>(firstConnection(cns));
        if (!conn || conn[g_offsets.disconnect] != 0) return false;
        void* const peer = *reinterpret_cast<void* const*>(conn + g_offsets.peer);
        if (!memory::plausiblePointer(peer)) return false;
        const auto* table = *reinterpret_cast<const std::uint8_t* const*>(peer);
        if (!memory::plausiblePointer(table)) return false;
        using SendFn = void(__fastcall*)(void*, const std::string*, int, int);
        const auto fn = *reinterpret_cast<const SendFn*>(table + g_offsets.sendSlot);
        if (!memory::inGameModule(reinterpret_cast<const void*>(fn))
            || !memory::isExecutable(reinterpret_cast<const void*>(fn), 1)) return false;
        fn(peer, bytes, 1, 0);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
bool peekGuarded(const void* out, char* destination, std::size_t length, std::size_t* size)
{
    __try {
        const auto* p = static_cast<const std::uint8_t*>(out);
        const auto have = *reinterpret_cast<const std::size_t*>(p + 0x10);
        const auto capacity = *reinterpret_cast<const std::size_t*>(p + 0x18);
        if (have == 0 || have > capacity) return false;
        if (length > have) length = have;
        const auto* source = capacity >= 16 ? *reinterpret_cast<const char* const*>(p) : reinterpret_cast<const char*>(p);
        std::memcpy(destination, source, length);
        *size = have;
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
bool copyGuarded(const void* out, char* destination, std::size_t length)
{
    __try {
        const auto* p = static_cast<const std::uint8_t*>(out);
        const auto size = *reinterpret_cast<const std::size_t*>(p + 0x10);
        const auto capacity = *reinterpret_cast<const std::size_t*>(p + 0x18);
        if (size != length || size > capacity) return false;
        const auto* source = capacity >= 16 ? *reinterpret_cast<const char* const*>(p) : reinterpret_cast<const char*>(p);
        std::memcpy(destination, source, length);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
bool assignGameString(void* out, const std::string& bytes)
{
    return gamestring::assign(out, bytes);
}
void scanSites()
{
    const auto* const base = reinterpret_cast<const std::byte*>(GetModuleHandleW(nullptr));
    std::vector<ScanRequest> requests;
    requests.reserve(std::size(kSites));
    for (const SiteInfo& info : kSites) requests.push_back(ScanRequest{info.signature, {}});
    scanMainModuleBatch(requests);
    for (std::size_t at = 0; at < requests.size(); ++at) {
        const SiteInfo& info = kSites[at];
        const ScanHit& hit = requests[at].hit;
        const auto index = static_cast<std::size_t>(info.site);
        g_sites[index] = hit.count == 1 ? hit.address : nullptr;
        if (hit.count == 1)
            log().success(L"{} found (RVA {:#x})", info.name, static_cast<std::uintptr_t>(hit.address - base));
        else if (hit.count == 0)
            log().warn(L"{} not found - {} is unavailable", info.name, info.purpose);
        else
            log().warn(L"{} matched more than once - ignoring to avoid a false positive", info.name);
    }
}
std::byte* siteAddress(Site site) { return g_sites[static_cast<std::size_t>(site)]; }
template<class T> bool immediate(Site target, std::size_t offset, T& value)
{
    const auto* site = siteAddress(target);
    if (!site || !memory::isReadable(site + offset, sizeof(T))) return false;
    return memory::copyGuarded(site + offset, &value, sizeof(T));
}
}
bool initialize()
{
    scanSites();
    const bool ok = siteAddress(Site::NetworkReceivePacket) != nullptr
        && immediate(Site::NetworkReceivePacket, 0x16, g_offsets.receiveSlot)
        && immediate(Site::PeerSendSite, 3, g_offsets.disconnect)
        && immediate(Site::PeerSendSite, 13, g_offsets.peer)
        && immediate(Site::PeerSendSite, 0x24, g_offsets.sendSlot)
        && immediate(Site::SenderToServerSite, 2, g_offsets.kind)
        && immediate(Site::SenderToServerSite, 16, g_offsets.cns)
        && immediate(Site::SenderToServerSite, 20, g_offsets.begin)
        && immediate(Site::SenderToServerSite, 27, g_offsets.end)
        && immediate(Site::SenderSubIdSite, 3, g_offsets.sub);
    if (!ok || !g_offsets.disconnect || !g_offsets.peer || !g_offsets.cns
        || g_offsets.end != g_offsets.begin + sizeof(void*) || g_offsets.sendSlot != sizeof(void*)
        || g_offsets.receiveSlot != 8 * sizeof(void*)) {
        notice::failOnce("BotOffsets", L"Bot: cannot read the network signature immediates", "Bot is unavailable");
        return false;
    }
    if (auto* site = siteAddress(Site::PeerSendSite)) {
        DWORD64 imageBase = 0;
        if (const auto* entry = RtlLookupFunctionEntry(reinterpret_cast<DWORD64>(site), &imageBase, nullptr))
            g_sendInternal = reinterpret_cast<std::byte*>(imageBase + entry->BeginAddress);
    }
    g_offsetsReady.store(true, std::memory_order_release);
    return true;
}
void* receiveTarget() { return siteAddress(Site::NetworkReceivePacket); }
std::byte* site(Site which) { return siteAddress(which); }
namespace {
void* peerGuarded(void* cns)
{
    __try {
        auto* const conn = static_cast<const std::uint8_t*>(firstConnection(cns));
        if (!conn || conn[g_offsets.disconnect] != 0) return nullptr;
        void* const peer = *reinterpret_cast<void* const*>(conn + g_offsets.peer);
        return memory::plausiblePointer(peer) ? peer : nullptr;
    } __except (memoryException(GetExceptionCode())) { return nullptr; }
}
}
void* mainPeer() { return available() ? peerGuarded(g_cns.load(std::memory_order_acquire)) : nullptr; }
void setSendFilter(SendFilter filter) { g_sendFilter.store(filter, std::memory_order_release); }
void armCommandCapture()
{
    { std::lock_guard lock(g_mutex); g_commandCapture.reset(); }
    g_commandCaptureArmed.store(true, std::memory_order_release);
}
bool commandCaptureArmed() { return g_commandCaptureArmed.load(std::memory_order_acquire); }
std::optional<std::string> takeCommandCapture()
{
    g_commandCaptureArmed.store(false, std::memory_order_release);
    std::lock_guard lock(g_mutex);
    return std::exchange(g_commandCapture, std::nullopt);
}
void armCapture(std::uint16_t id)
{
    { std::lock_guard lock(g_mutex); g_capture.reset(); }
    g_captureThread.store(GetCurrentThreadId(), std::memory_order_release);
    g_captureId.store(id, std::memory_order_release);
}
std::optional<std::string> takeCapture()
{
    g_captureId.store(-1, std::memory_order_release);
    std::lock_guard lock(g_mutex);
    return std::exchange(g_capture, std::nullopt);
}
void armCaptureAll()
{
    { std::lock_guard lock(g_mutex); g_captured.clear(); }
    g_captureThread.store(GetCurrentThreadId(), std::memory_order_release);
    g_captureAll.store(true, std::memory_order_release);
}
std::vector<std::pair<std::uint16_t, std::string>> takeCaptureAll()
{
    g_captureAll.store(false, std::memory_order_release);
    std::lock_guard lock(g_mutex);
    return std::exchange(g_captured, {});
}
void* sendInternalTarget() { return g_sendInternal; }
void hooksReady(bool receiveReady, bool sendReady)
{
    g_hooksReady.store(receiveReady && sendReady, std::memory_order_release);
    if (!receiveReady || !sendReady)
        notice::failOnce("BotHooks", L"Bot: NetworkReceivePacket or PacketSend hook is unavailable", "Bot is unavailable");
}
bool available() { return g_offsetsReady.load(std::memory_order_acquire) && g_hooksReady.load(std::memory_order_acquire); }
void observeSender(void* sender)
{
    if (!g_offsetsReady.load(std::memory_order_acquire)) return;
    if (void* cns = senderCns(sender)) g_cns.store(cns, std::memory_order_release);
}
void activate(std::uint8_t sub)
{
    if (sub >= kSubCount) return;
    std::lock_guard lock(g_mutex);
    dropQueued(sub); g_perSub[sub] = 0; g_dropLogged = false;
    g_headlessMask |= subBit(sub);
    g_keepers[sub].reset();
}
void deactivate(std::uint8_t sub)
{
    if (sub >= kSubCount) return;
    std::lock_guard lock(g_mutex);
    g_headlessMask = static_cast<std::uint8_t>(g_headlessMask & ~subBit(sub));
    dropQueued(sub); g_perSub[sub] = 0;
    if (sub != 0) g_keepers[sub].reset();
}
void deactivateAll()
{
    std::lock_guard lock(g_mutex);
    resetRouting();
}
int receive(ReceiveFn original, void* peer, void* out, void* context)
{
    void* const cns = g_cns.load(std::memory_order_acquire);
    void* const connection = firstConnection(cns);
    const bool client = peer && peer == peerGuarded(cns);
    if (client) {
        if (g_pumpWanted.load(std::memory_order_acquire))
            if (auto* const pump = g_pump.load(std::memory_order_acquire); pump && nowMs() - g_lastPump >= 20) { g_lastPump = nowMs(); pump(); }
        std::lock_guard lock(g_mutex);
        if (connection != g_lastConnection) {
            if (g_lastConnection) { resetRouting(); log().info(L"Bot: a new client connection; routing reset"); }
            g_mainStart.reset();
            g_lastConnection = connection;
            g_gameMisses.clear();
        }
        while (!g_timed.empty() && g_timed.front().due <= nowMs()) {
            auto timed = std::move(g_timed.front());
            g_timed.pop_front();
            if (assignGameString(out, timed.bytes)) return 0;
            notice::failCounted("BotNet.assignTimed", "Bot: a delayed packet could not be handed to the game");
            if (g_assignFailures++ < 8) (notice::failOnce("BotNet.nbD420", L"Bot: a packet could not be handed to the game", "Bot: a packet could not be handed to the game"), log().warn(L"Bot: cannot hand a {}-byte packet to the game", timed.bytes.size()));
        }

    }
    for (;;) {
        const int result = original(peer, out, context);
        if (result != 0 || !client) return result;
        char headBytes[96]{};
        std::size_t length = 0;
        if (!peekGuarded(out, headBytes, sizeof headBytes, &length)) return result;
        const std::size_t peeked = length < sizeof headBytes ? length : sizeof headBytes;
        const auto head = protocol::readHeader(protocol::bytes({headBytes, peeked}));
        if (!head) return result;
        g_lastReceivedMs.store(static_cast<std::uint64_t>(std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count()), std::memory_order_relaxed);
        std::string observed;
        if (head->id == 0x05 || head->id == 0x0b || head->id == 0x46 || head->id == 0x79) {
            observed.resize(length);
            if (!copyGuarded(out, observed.data(), length)) observed.clear();
        }
        const auto observedBody = observed.empty() ? protocol::Bytes{} : protocol::bytes(observed).subspan(head->bodyOffset);
        if (head->id == 0x05 && head->recipient == 0 && !observed.empty() && g_disconnectLogs < 16) {
            if (const auto reason = gamecodec::readDisconnectReason(observedBody)) {
                ++g_disconnectLogs;
                log().info(L"Bot: the server disconnected the game (reason {})", *reason);
            }
        }
        std::lock_guard lock(g_mutex);
        if ((head->id == 0xae && g_terrainSub > 0 && head->recipient == g_terrainSub) || (head->id == 0x88 && g_terrainMisses && head->recipient == 0)) {
            std::string whole(length, '\0');
            if (copyGuarded(out, whole.data(), length)) {
                if (g_terrain.size() >= kTerrainQueue) {
                    g_terrain.pop_front();
                    notice::failCounted("BotNet.terrainQueue", "Bot: the terrain queue overflowed; oldest packet dropped");
                }
                g_terrain.push_back(std::move(whole));
                if (head->id == 0xae) continue;
            } else {
                notice::failCounted("BotNet.copyTerrain", "Bot: an unreadable terrain packet was dropped");
                continue;
            }
        }
        if (head->id == 0x88 && head->recipient == 0 && g_view == 0 && !g_relogRouted) {
            std::string whole(length, '\0');
            if (copyGuarded(out, whole.data(), length)) {
                if (g_blobTap) {
                    if (g_blobCopies.size() >= 64) {
                        g_blobCopies.pop_front();
                        notice::failCounted("BotNet.blobQueue", "Replay: the shared blob queue overflowed; oldest copy dropped");
                        if (!g_blobDropLogged) { g_blobDropLogged = true; log().warn(L"Replay: shared blob queue overflow; oldest copy discarded"); }
                    }
                    g_blobCopies.push_back(whole.substr(head->bodyOffset));
                }
                std::string keep;
                const int kept = gameBlobsOnly(protocol::bytes(whole), head->bodyOffset, keep);
                if (g_blobTap) {
                    if (kept < 0) { notice::failCounted("BotNet.filterBlobs", "Bot: unreadable shared blobs were dropped"); continue; }
                    if (kept == 0) continue;
                    if (kept == 2) {
                        if (assignGameString(out, keep)) return 0;
                        notice::failCounted("BotNet.assignBlobs", "Bot: blobs could not be handed to the game");
                        if (g_assignFailures++ < 8) (notice::failOnce("BotNet.nbD466", L"Bot: cannot hand the game's blobs to the game; dropped", "Bot: cannot hand the game's blobs to the game; dropped"), log().warn(L"Bot: cannot hand the game's blobs to the game; dropped"));
                        continue;
                    }
                }
            } else {
                notice::failCounted("BotNet.copyBlobs", "Bot: unreadable shared blobs were dropped");
                continue;
            }
        }
        if (head->id == 0x0b && head->recipient == 0) g_mainStart.reset();
        if (head->id == 0x0b && head->recipient < kSubCount && !observed.empty()) {
            if (const auto start = possess::readStartGameHead(observedBody)) {
                auto& keeper = g_keepers[head->recipient];
                keeper.reset(); keeper.setSelf(start->runtimeId);
                if (head->recipient == 0) g_mainStart = start;
                log().info(L"Bot: StartGame for sub {} unique={} runtime={} mode={}", head->recipient, start->uniqueId, start->runtimeId, start->gameMode);
            }
            if (head->recipient == 0 && g_relogArmed) {
                g_relogArmed = false; g_relogRouted = true; g_viewStarted = false; g_heldForView.clear();
                g_queue.clear(); g_perSub = {}; g_dropped = 0;
                g_view = g_relogView; g_headlessMask = subBit(0); g_swap = {}; g_tickOffset = 0;
                if (g_relogUuids) {
                    g_swap.active = true;
                    g_swap.runtimeA = g_swap.runtimeB = ~std::uint64_t{0};
                    g_swap.uniqueA = g_swap.uniqueB = (std::numeric_limits<std::int64_t>::min)();
                    g_swap.uuidA = g_relogUuids->first; g_swap.uuidB = g_relogUuids->second; g_swap.uuids = true;
                }
                log().info(L"Bot: rejoined; the main account's StartGame goes to the headless session, the bot's packets to the game");
            }
        }
        if (head->recipient == g_view && !observed.empty()) {
            if (head->id == 0x46) {
                if (const auto radius = gamecodec::readRadius(0x46, observedBody); radius && *radius > 0) g_serverRadius = *radius;
            } else if (head->id == 0x79) {
                if (const auto publisher = gamecodec::readPublisher(observedBody); publisher && publisher->radius >= 16) {
                    g_serverRadius = static_cast<std::int32_t>(publisher->radius / 16);
                    g_publisherCenter = std::array{publisher->x, publisher->y, publisher->z};
                }
            }
        }
        const bool keep = head->recipient < kSubCount && possess::StateKeeper::wants(head->id)
            && (head->recipient == 0 || headless(head->recipient) || g_view == head->recipient);
        const bool toView = head->recipient == g_view;
        if (toView && g_view == 0 && !g_relogRouted && !g_swap.active && (g_terrainTap || (g_trackLevelChunks && head->id == 0x3a))
            && (head->id == 0x15 || head->id == 0xac || head->id == 0xae || head->id == 0x38 || head->id == 0x6e || head->id == 0x3a)) {
            std::string tapped(length, '\0');
            if (copyGuarded(out, tapped.data(), length) && length > head->bodyOffset) {
                if (g_terrainTap) g_terrainTap(head->id, reinterpret_cast<const std::uint8_t*>(tapped.data()) + head->bodyOffset, length - head->bodyOffset);
                if (head->id == 0x3a) {
                    const auto chunk = gamecodec::readChunkPosition(protocol::bytes(tapped).subspan(head->bodyOffset));
                    if (chunk && chunk->dimension && g_trackLevelChunks) {
                        if (g_levelChunks.size() >= kLevelChunksMax) { g_levelChunks.clear(); g_levelChunksFromLogin = false; }
                        g_levelChunks.insert({*chunk->dimension, chunk->x, chunk->z});
                    }
                    if (g_terrainTap && chunk && chunk->dimension) {
                        const ChunkKey key{*chunk->dimension, chunk->x, chunk->z};
                        std::erase_if(g_timed, [&](const Timed& t) { return t.chunk == key; });
                    }
                }
            }
        }
        if (toView && g_view == 0 && !g_relogRouted && !g_swap.active && g_blockEventTap && head->id == 0x1a) {
            std::string tapped(length, '\0');
            if (copyGuarded(out, tapped.data(), length) && length > head->bodyOffset)
                g_blockEventTap(reinterpret_cast<const std::uint8_t*>(tapped.data()) + head->bodyOffset, length - head->bodyOffset);
        }
        if (toView && replay::bedrock::wanted(head->id, false)) {
            std::string tapped(length, '\0');
            if (copyGuarded(out, tapped.data(), length) && length > head->bodyOffset)
                replay::PacketTap::instance().push(false, head->id, reinterpret_cast<const std::uint8_t*>(tapped.data()) + head->bodyOffset,
                                                   length - head->bodyOffset);
            else notice::failCounted("Replay.tapCopy", "Replay: an unreadable packet copy was dropped");
        }
        if (toView && head->id == 0x4f && g_commandOutputTap) {
            std::string tapped(length, '\0');
            if (copyGuarded(out, tapped.data(), length) && length > head->bodyOffset) {
                tapped.erase(0, head->bodyOffset);
                if (g_commandOutputs.size() == kCommandOutputLimit) {
                    g_commandOutputs.pop_front();
                    ++g_commandOutputsDropped;
                }
                g_commandOutputs.push_back(std::move(tapped));
            } else {
                ++g_commandOutputsDropped;
            }
        }
        const bool toHeadless = headless(head->recipient) && head->recipient != g_view;
        const bool rewriteView = toView && (g_view != 0 || g_swap.active || ((head->id == 0xa1 || head->id == 0x97) && g_tickOffset != 0));
        const bool readForHeadless = toHeadless && (protocol::isReadPacket(head->id) || ((g_recordingSubs & subBit(head->recipient)) && recordedPacket(head->id)));
        if (toView && g_relogRouted && head->id == 2 && peeked >= head->bodyOffset + 4
            && std::memcmp(headBytes + head->bodyOffset, "\0\0\0\0", 4) == 0) continue;
        if (g_relogRouted && toHeadless && head->recipient == 0 && primaryOnly(head->id)) {
            if (g_viewStarted) return result;
            if (head->id == 0x88) continue;
            std::string held(length, '\0');
            if (!copyGuarded(out, held.data(), length)) {
                notice::failOnce("BotNet.copyHeld", L"Bot: cannot copy held packet; packet dropped", "Bot: a packet could not be copied and was dropped"); continue;
            }
            g_heldForView.push_back(std::move(held));
            continue;
        }
        const bool skinPacket = (head->id == 0x3f || head->id == 0x5d) && head->recipient < kSubCount;
        std::string whole;
        if (keep || rewriteView || readForHeadless || skinPacket) {
            whole.resize(length);
            if (!copyGuarded(out, whole.data(), length)) {
                notice::failOnce("BotNet.copyPacket", L"Bot: cannot copy packet for routing; packet dropped", "Bot: a packet could not be copied for routing and was dropped"); continue;
            }
        }
        if (skinPacket && !g_skins.observe(head->id, protocol::bytes(whole).subspan(head->bodyOffset)) && g_skinReadFailures++ < 4) {
            std::wstring headHex;
            for (std::size_t i = head->bodyOffset; i < whole.size() && i < head->bodyOffset + 24; ++i)
                headHex += std::format(L"{:02x}", static_cast<unsigned char>(whole[i]));
            (notice::failOnce("BotNet.nbD572", L"Bot: the skins in a received packet could not be read", "Bot: the skins in a received packet could not be read"), log().warn(L"Bot: cannot read the skins in received id {:#x} ({} bytes, body {}...)", head->id, length, headHex));
        }
        if (keep) {
            const auto body = protocol::bytes(whole).subspan(head->bodyOffset);
            g_keepers[head->recipient].observe(head->id, body);
        }
        if (toView) {
            if (!rewriteView) {
                if (g_view == 0 && !g_relogRouted && !g_swap.active && g_radiusOverride > 0 && (head->id == 0x46 || head->id == 0x79)) {
                    if (!observed.empty()) {
                        bool failed = false;
                        if (const auto body = gamecodec::widenRadius(head->id, observedBody, g_radiusOverride, failed)) {
                            static int logs = 0;
                            if (logs++ < 16) log().info(L"TerrainCache: widened {:#x} to {} chunks", head->id, g_radiusOverride);
                            if (assignGameString(out, observed.substr(0, head->bodyOffset) + *body)) return 0;
                            failed = true;
                        }
                        if (failed) notice::failOnce("BotNet.radiusWrite", L"TerrainCache: radius rewrite failed; this radius was not widened", "TerrainCache: the server radius could not be widened");
                    } else notice::failOnce("BotNet.radiusRead", L"TerrainCache: radius packet is unreadable; this radius was not widened", "TerrainCache: the server radius could not be read");
                }
                return result;
            }
            const auto rewritten = gamecodec::rewritePossessed(whole, g_swap, 0, head->sender, -g_tickOffset);
            if (!rewritten) {
                notice::failCounted("BotNet.rewriteReceived", "Bot: a received packet could not be rewritten");
                if (g_rewriteFailures++ < 16) (notice::failOnce("BotNet.nbD593", L"Bot: a received packet could not be rewritten and was dropped", "Bot: a received packet could not be rewritten and was dropped"), log().warn(L"Bot: cannot rewrite received id {:#x} ({} bytes); dropped", head->id, length));
                continue;
            }
            if (assignGameString(out, *rewritten)) {
                if (head->id == 0x0b && g_relogRouted && !g_viewStarted) {
                    g_viewStarted = true;
                    std::map<std::uint16_t, int> heldIds;
                    for (const auto& held : g_heldForView) if (const auto h = protocol::readHeader(protocol::bytes(held))) ++heldIds[h->id];
                    std::wstring kinds;
                    for (const auto& [id, count] : heldIds) kinds += std::format(L" {:#x}x{}", id, count);
                    log().info(L"Bot: the game got the bot's StartGame; handing {} primary-only packet(s):{}", g_heldForView.size(), kinds);
                    for (auto& held : g_heldForView) g_timed.push_back({nowMs(), std::move(held)});
                    g_heldForView.clear();
                }
                return 0;
            }
            notice::failCounted("BotNet.assignReceived", "Bot: a received packet could not be handed to the game");
            if (g_assignFailures++ < 8) (notice::failOnce("BotNet.nbD610", L"Bot: a received packet could not be handed to the game and was dropped", "Bot: a received packet could not be handed to the game and was dropped"), log().warn(L"Bot: cannot hand received id {:#x} to the game; dropped", head->id));
            continue;
        }
        if (!toHeadless) return result;
        ++g_perSub[head->recipient];
        if (!readForHeadless) continue;
        whole.erase(0, head->bodyOffset);
        if (g_queue.size() == 16384) {
            g_queue.pop_front(); ++g_dropped;
            notice::failCounted("BotNet.receiveQueue", "Bot: the receive queue overflowed; oldest packet dropped");
            if (!g_dropLogged) { g_dropLogged = true; (notice::failOnce("BotNet.nbD620", L"Bot: receive queue overflow; dropping oldest packets", "Bot: receive queue overflow; dropping oldest packets"), log().warn(L"Bot: receive queue overflow; dropping oldest packets")); }
        }
        g_queue.push_back({head->id, head->recipient, std::move(whole)});
    }
}
namespace {
std::optional<std::string> onGameLogin(const std::string& data, std::size_t bodyOffset)
{
    ++g_loginCount;
    const auto body = protocol::bytes(data).subspan(bodyOffset);
    const auto login = gamecodec::readLogin(body);
    auto parts = login ? relog::splitRequest(login->request) : std::nullopt;
    if (parts) parts->protocolVersion = login->protocol;
    const auto key = parts ? relog::clientDataKey(*parts) : std::string();
    g_gameKey = key;
    if (!parts || (g_mainSwapArm.armed && !g_mainSwapArm.nonce.empty())) g_userRequest = {};
    else g_userRequest = parts->request;
    g_sentRequest = parts ? parts->request : std::string();
    g_mainSwap = {}; g_mainSwapped = false; g_swap = {};
    if (!std::exchange(g_mainSwapArm.armed, false)) return std::nullopt;
    if (key.empty() || key != g_mainSwapArm.key) {
        g_mainSwapError = "the game's login key changed";
        notice::failOnce("BotNet.loginRewrite", L"Bot: cannot replace login identity; login cancelled", "Bot account switch cancelled: login identity could not be replaced");
        return std::string{};
    }
    std::optional<std::string> replaced;
    if (const auto request = parts ? relog::replaceRequestToken(parts->request, g_mainSwapArm.token) : std::nullopt) {
        const auto packet = gamecodec::login(parts->protocolVersion, *request);
        if (const auto head = protocol::readHeader(protocol::bytes(packet)); head && head->id == 0x01) replaced = packet.substr(head->bodyOffset);
    }
    if (!replaced) {
        g_mainSwapError = "cannot rewrite the game's login";
        notice::failOnce("BotNet.loginRewrite", L"Bot: cannot replace login identity; login cancelled", "Bot account switch cancelled: login identity could not be replaced");
        return std::string{};
    }
    if (const auto sent = gamecodec::readLogin(protocol::bytes(*replaced))) g_sentRequest = sent->request;
    g_mainSwap = g_mainSwapArm.ids; g_swap = g_mainSwap; g_mainSwapped = true;
    g_mainSwapArm = {};
    log().info(L"Bot: the game logs in with the bot's token ({} -> {} bytes)", data.size(), bodyOffset + replaced->size());
    return data.substr(0, bodyOffset) + *replaced;
}
}
thread_local void* t_screenOwners[8] = {};
thread_local std::size_t t_screenDepth = 0;
std::mutex g_screenMutex;
std::vector<ScreenSend> g_screenSends;
void beginScreenSends(void* owner)
{
    if (t_screenDepth < std::size(t_screenOwners)) t_screenOwners[t_screenDepth] = owner;
    ++t_screenDepth;
}
void endScreenSends()
{
    if (t_screenDepth > 0) --t_screenDepth;
}
std::vector<ScreenSend> takeScreenSends()
{
    std::lock_guard lock(g_screenMutex);
    return std::exchange(g_screenSends, {});
}
std::vector<ScreenSend> takeScreenSendsOf(void* owner)
{
    std::lock_guard lock(g_screenMutex);
    std::vector<ScreenSend> sends;
    for (auto it = g_screenSends.begin(); it != g_screenSends.end();) {
        if (it->owner == owner) {
            sends.push_back(std::move(*it));
            it = g_screenSends.erase(it);
        } else ++it;
    }
    return sends;
}
thread_local std::uint64_t t_gameSends = 0;
std::uint64_t gameSendCount() { return t_gameSends; }
void sendInternal(SendInternalFn original, void* system, void* id, void* packet, const std::string* data)
{
    ++t_gameSends;
    void* const cns = g_cns.load(std::memory_order_acquire);
    if (!data || data->empty() || !cns || static_cast<std::byte*>(system) != static_cast<std::byte*>(cns) + kSystemFromCns)
        return original(system, id, packet, data);
    const auto head = protocol::readHeader(protocol::bytes(*data));
    if (head && t_screenDepth > 0) {
        std::lock_guard lock(g_screenMutex);
        void* const owner = t_screenOwners[std::min(t_screenDepth, std::size(t_screenOwners)) - 1];
        if (g_screenSends.size() < 256) g_screenSends.push_back(ScreenSend{owner, static_cast<std::uint16_t>(head->id), data->substr(head->bodyOffset)});
        else notice::failCounted("BotNet.screenQueue", "Bot: the inventory screen send queue overflowed");
        return;
    }
    const bool capturingThread = g_captureThread.load(std::memory_order_acquire) == GetCurrentThreadId();
    if (head && capturingThread && g_captureAll.load(std::memory_order_acquire)) {
        std::lock_guard lock(g_mutex);
        if (g_captured.size() < 64) g_captured.emplace_back(head->id, data->substr(head->bodyOffset));
        else notice::failCounted("BotNet.captureQueue", "Bot: the packet capture queue overflowed");
        return;
    }
    if (head && capturingThread && g_captureId.load(std::memory_order_acquire) == head->id) {
        int expected = head->id;
        if (g_captureId.compare_exchange_strong(expected, -1, std::memory_order_acq_rel)) {
            std::lock_guard lock(g_mutex);
            g_capture = data->substr(head->bodyOffset);
            return;
        }
    }
    if (!head || head->sender != 0) return original(system, id, packet, data);
    if (head->id == 0x4d && g_commandCaptureArmed.exchange(false, std::memory_order_acq_rel)) {
        std::lock_guard lock(g_mutex);
        g_commandCapture = data->substr(head->bodyOffset);
        return;
    }
    if (const auto filter = g_sendFilter.load(std::memory_order_acquire);
        filter && filter(head->id, protocol::bytes(*data).subspan(head->bodyOffset))) return;
    std::optional<std::string> rewritten;
    {
        std::lock_guard lock(g_mutex);
        const auto body = protocol::bytes(*data).subspan(head->bodyOffset);
        if (g_view == 0 && replay::bedrock::wanted(head->id, true) && !body.empty())
            replay::PacketTap::instance().push(true, head->id, reinterpret_cast<const std::uint8_t*>(body.data()), body.size());
        if (head->id == 0xc1 || head->id == 0x01) {
            if (head->id == 0xc1) { g_mainStart.reset(); g_mainSwap = {}; g_mainSwapped = false; g_swap = {}; }
            if (g_view != 0 || g_headlessMask) { resetRouting(); log().info(L"Bot: the game started a new connection; routing reset"); }
            if (head->id == 0x01) {
                g_publisherCenter.reset();
                g_levelChunks.clear(); g_levelChunksFromLogin = g_trackLevelChunks;
                std::erase_if(g_timed, [](const Timed& t) {
                    const auto h = protocol::readHeader(protocol::bytes(t.bytes));
                    return h && (h->id == 0x3a || h->id == 0xae || h->id == 0x46 || h->id == 0x79);
                });
                const auto login = gamecodec::readLogin(body);
                if (auto address = login ? relog::readRequestServerAddress(login->request) : std::nullopt) {
                    log().info(L"Bot: server address {}:{}", std::wstring(address->host.begin(), address->host.end()), address->port);
                    g_serverAddress = std::move(address);
                } else {
                    g_serverAddress.reset();
                    if (login && relog::readRequestServerAddressText(login->request)) {
                        static int told = 0;
                        if (told++ < 4) log().info(L"Bot: this connection has no host:port server address (friend's world, Xbox session or local world)");
                    } else if (!std::exchange(g_loginUnreadableLogged, true)) {
                        notice::failOnce("BotNet.serverAddress",
                                         std::format(L"Bot: ServerAddress is unreadable ({}); previous address cleared",
                                                     login ? L"no ServerAddress in the client data" : L"the game's Login could not be read"),
                                         "Bot: the server address could not be read");
                    }
                }
                rewritten = onGameLogin(*data, head->bodyOffset);
            }
        }
        if (head->id == 0x90) if (const auto input = possess::readAuthInputHead(body)) g_lastInput = input;
        if (head->id == 0x87) rememberGameHits(body);
        if (head->id == 0x45 && g_view == 0) if (const auto radius = gamecodec::readRadius(0x45, body)) { g_gameRadius = *radius; g_gameRadiusPacket = *data; }
        const bool plain = g_view == 0 && !g_swap.active && (g_tickOffset == 0 || head->id != 0x90);
        if (!plain && head->id != 0x01) {
            rewritten = gamecodec::rewritePossessed(*data, g_swap, head->recipient, g_view, g_tickOffset);
            if (!rewritten) {
                notice::failCounted("BotNet.rewriteSent", "Bot: a sent packet could not be rewritten");
                if (g_rewriteFailures++ < 16) (notice::failOnce("BotNet.nbD757", L"Bot: a sent packet could not be rewritten and was dropped", "Bot: a sent packet could not be rewritten and was dropped"), log().warn(L"Bot: cannot rewrite sent id {:#x} ({} bytes); dropped", head->id, data->size()));
                return;
            }
        }
    }
    if (rewritten && rewritten->empty()) return;
    original(system, id, packet, rewritten ? &*rewritten : data);
}
Incoming takeIncoming()
{
    std::lock_guard lock(g_mutex);
    Incoming result;
    result.perSub = g_perSub; result.dropped = g_dropped;
    g_perSub = {}; g_dropped = 0;
    result.packets.reserve(g_queue.size());
    while (!g_queue.empty()) { result.packets.push_back(std::move(g_queue.front())); g_queue.pop_front(); }
    return result;
}
bool connected() { return available() && firstConnection(g_cns.load(std::memory_order_acquire)) != nullptr; }
std::uint64_t lastReceivedMs() { return g_lastReceivedMs.load(std::memory_order_relaxed); }
bool sendRaw(const std::string& bytes) { return available() && !bytes.empty() && sendGuarded(g_cns.load(std::memory_order_acquire), &bytes); }
std::optional<possess::StartGameHead> mainStartGame() { std::lock_guard lock(g_mutex); return g_mainStart; }
std::optional<possess::AuthInputHead> lastGameInput() { std::lock_guard lock(g_mutex); return g_lastInput; }
std::int32_t gameRadius() { std::lock_guard lock(g_mutex); return g_gameRadius > 0 ? g_gameRadius : g_serverRadius; }
std::int32_t requestedRadius() { std::lock_guard lock(g_mutex); return g_gameRadius; }
std::string gameRadiusRequest() { std::lock_guard lock(g_mutex); return g_gameRadiusPacket; }
void setRadiusOverride(std::int32_t chunks) { std::lock_guard lock(g_mutex); g_radiusOverride = (std::max)(0, chunks); }
std::int32_t serverRadius() { std::lock_guard lock(g_mutex); return g_serverRadius; }
bool mainViewPlain() { std::lock_guard lock(g_mutex); return g_view == 0 && !g_relogRouted && !g_swap.active; }
void setTerrainTap(TerrainTapFn fn) { std::lock_guard lock(g_mutex); g_terrainTap = fn; }
void setBlockEventTap(BlockEventTapFn fn) { std::lock_guard lock(g_mutex); g_blockEventTap = fn; }
void setCommandOutputTap(bool on)
{
    std::lock_guard lock(g_mutex);
    g_commandOutputTap = on;
    g_commandOutputs.clear();
    g_commandOutputsDropped = 0;
}

std::vector<std::string> takeCommandOutputs()
{
    std::lock_guard lock(g_mutex);
    std::vector<std::string> outputs(std::make_move_iterator(g_commandOutputs.begin()),
                                     std::make_move_iterator(g_commandOutputs.end()));
    g_commandOutputs.clear();
    return outputs;
}

bool commandOutputTapActive()
{
    std::lock_guard lock(g_mutex);
    return g_commandOutputTap;
}

bool commandOutputTapDropped()
{
    std::lock_guard lock(g_mutex);
    return g_commandOutputsDropped != 0;
}
void trackLevelChunks(bool on)
{
    std::lock_guard lock(g_mutex);
    if (on == g_trackLevelChunks) return;
    g_trackLevelChunks = on; g_levelChunks.clear(); g_levelChunksFromLogin = false;
}
void dropArrivedLevelChunks(std::vector<std::tuple<int, int, int>>& keys)
{
    std::lock_guard lock(g_mutex);
    if (!g_levelChunksFromLogin) { keys.clear(); return; }
    auto arrived = g_levelChunks.begin();
    std::size_t kept = 0;
    for (std::size_t i = 0; i < keys.size(); ++i) {
        while (arrived != g_levelChunks.end() && *arrived < keys[i]) ++arrived;
        if (arrived != g_levelChunks.end() && *arrived == keys[i]) continue;
        keys[kept++] = keys[i];
    }
    keys.resize(kept);
}
void forgetLevelChunks(const std::vector<std::tuple<int, int, int>>& keys)
{
    std::lock_guard lock(g_mutex);
    for (const auto& key : keys) g_levelChunks.erase(key);
}
void forgeRadius(std::int32_t chunks)
{
    std::lock_guard lock(g_mutex);
    if (chunks <= 0 || g_view != 0 || g_relogRouted || g_swap.active) return;
    auto radius = gamecodec::chunkRadiusToGame(chunks);
    if (!radius.empty()) g_timed.push_back({nowMs(), std::move(radius)});
    else notice::failOnce("BotNet.radius", L"TerrainCache: chunk radius packet could not be built; radius update skipped", "TerrainCache: chunk radius could not be updated");
    if (!g_publisherCenter) return;
    const auto blocks = static_cast<std::uint64_t>(chunks) * 16;
    if (blocks > UINT32_MAX) return;
    const auto& center = *g_publisherCenter;
    auto publisher = gamecodec::publisherToGame(center[0], center[1], center[2], static_cast<std::uint32_t>(blocks));
    if (!publisher.empty()) g_timed.push_back({nowMs(), std::move(publisher)});
    else notice::failOnce("BotNet.publisher", L"TerrainCache: publisher packet could not be built; publisher update skipped", "TerrainCache: publisher radius could not be updated");
}
void schedule(std::string bytes, std::uint64_t delayMs)
{
    if (bytes.empty()) return;
    std::lock_guard lock(g_mutex);
    g_timed.push_back({nowMs() + delayMs, std::move(bytes)});
}
void setKeeperSelf(std::uint8_t sub, std::uint64_t runtimeId)
{
    std::lock_guard lock(g_mutex);
    if (sub < kSubCount) g_keepers[sub].setSelf(runtimeId);
}
std::optional<possess::Uuid> playerUuid(std::uint8_t sub, std::uint64_t runtimeId)
{
    std::lock_guard lock(g_mutex);
    return sub >= kSubCount ? std::nullopt : g_keepers[sub].playerUuid(runtimeId);
}
std::optional<std::string> playerName(std::uint8_t sub, std::uint64_t runtimeId)
{
    std::lock_guard lock(g_mutex);
    return sub >= kSubCount ? std::nullopt : g_keepers[sub].playerName(runtimeId);
}
std::optional<possess::Uuid> listedUuid(std::int64_t uniqueId) { std::lock_guard lock(g_mutex); return g_keepers[0].listedUuid(uniqueId); }
std::optional<skin::ListedPlayer> listedSkin(const std::string& name) { std::lock_guard lock(g_mutex); return g_skins.find(name); }
std::vector<std::string> listedSkinNames() { std::lock_guard lock(g_mutex); return g_skins.names(); }
std::vector<std::string> keeperChunksOf(std::uint8_t sub, std::int32_t chunkX, std::int32_t chunkZ, std::int32_t dimension, std::int32_t radius)
{
    std::lock_guard lock(g_mutex);
    return sub < kSubCount ? g_keepers[sub].chunksNear(chunkX, chunkZ, dimension, radius) : std::vector<std::string>{};
}
possess::Ids currentIds() { std::lock_guard lock(g_mutex); return g_swap; }
std::optional<relog::ServerAddress> serverAddress() { std::lock_guard lock(g_mutex); return g_serverAddress; }
std::string gameLoginKey() { std::lock_guard lock(g_mutex); return g_gameKey; }
std::string userRequest() { std::lock_guard lock(g_mutex); return g_userRequest; }
std::string sentRequest() { std::lock_guard lock(g_mutex); return g_sentRequest; }
std::uint64_t loginCount() { std::lock_guard lock(g_mutex); return g_loginCount; }
std::uint64_t playerWorld()
{
    static std::mutex mutex;
    static unsigned long long seenSerial = ~0ull;
    static void* seenPlayer = nullptr;
    static std::uint64_t seenLogin = ~0ull, world = 0;
    const auto serial = GameData::instance().playerSerial();
    void* const player = GameData::instance().player();
    const auto login = loginCount();
    std::lock_guard lock(mutex);
    if (serial != seenSerial) {
        if (player != seenPlayer || login != seenLogin) ++world;
        seenSerial = serial; seenPlayer = player; seenLogin = login;
    }
    return world;
}
void armMainSwap(std::string token, std::string key, const possess::Uuid& user, const possess::Uuid& bot, std::string nonce)
{
    std::lock_guard lock(g_mutex);
    g_mainSwapArm = {true, std::move(token), std::move(key), {}, std::move(nonce)};
    auto& ids = g_mainSwapArm.ids;
    ids.active = true;
    ids.runtimeA = ids.runtimeB = ~std::uint64_t{0};
    ids.uniqueA = ids.uniqueB = (std::numeric_limits<std::int64_t>::min)();
    ids.uuidA = user; ids.uuidB = bot; ids.uuids = true;
    g_mainSwapError.clear();
}
void disarmMainSwap() { std::lock_guard lock(g_mutex); g_mainSwapArm = {}; }
std::optional<std::string> armedLoginNonce()
{
    std::lock_guard lock(g_mutex);
    if (!g_mainSwapArm.armed || g_mainSwapArm.nonce.empty()) return std::nullopt;
    return g_mainSwapArm.nonce;
}
bool mainSwapped() { std::lock_guard lock(g_mutex); return g_mainSwapped; }
std::string takeMainSwapError() { std::lock_guard lock(g_mutex); return std::exchange(g_mainSwapError, {}); }
void clearRouting()
{
    std::lock_guard lock(g_mutex);
    if (g_view == 0 && !g_headlessMask && !g_swap.active) return;
    log().info(L"Bot: routing cleared before the game leaves (view {}, headless {:#x})", g_view, g_headlessMask);
    resetRouting();
}
void armRelog(bool toBot, std::optional<std::pair<possess::Uuid, possess::Uuid>> uuids, std::uint8_t view)
{
    std::lock_guard lock(g_mutex);
    g_relogArmed = toBot; g_relogUuids = uuids;
    g_relogView = view >= 1 && view < kSubCount ? view : std::uint8_t{1};
}
bool relogRouted() { std::lock_guard lock(g_mutex); return g_relogRouted; }
void setPump(void (*pump)()) { g_pump.store(pump, std::memory_order_release); }
void setPumpWanted(bool wanted) { g_pumpWanted.store(wanted, std::memory_order_release); }
bool timedPending() { std::lock_guard lock(g_mutex); return !g_timed.empty(); }
namespace {
std::atomic<ReceiveFn> g_receiveOriginal{nullptr};
void* connectionGuarded(void* cns)
{
    __try {
        auto* const conn = static_cast<const std::uint8_t*>(firstConnection(cns));
        return conn && conn[g_offsets.disconnect] == 0 ? const_cast<std::uint8_t*>(conn) : nullptr;
    } __except (memoryException(GetExceptionCode())) { return nullptr; }
}
}
void* mainConnection() { return available() ? connectionGuarded(g_cns.load(std::memory_order_acquire)) : nullptr; }
void* networkSystem()
{
    void* const cns = g_cns.load(std::memory_order_acquire);
    return available() && cns ? static_cast<std::byte*>(cns) + kSystemFromCns : nullptr;
}
std::uint32_t connectionPeerOffset() { return g_offsets.peer; }
std::uint32_t peerSendSlot() { return g_offsets.sendSlot; }
std::uint32_t peerReceiveSlot() { return g_offsets.receiveSlot; }
void setReceiveOriginal(ReceiveFn original) { g_receiveOriginal.store(original, std::memory_order_release); }
ReceiveFn receiveOriginal() { return g_receiveOriginal.load(std::memory_order_acquire); }
bool assignToGameString(void* out, const std::string& bytes) { return assignGameString(out, bytes); }
void setTerrainRoute(int sub, bool copyMisses)
{
    std::lock_guard lock(g_mutex);
    g_terrainSub = sub; g_terrainMisses = copyMisses;
    if (sub < 0 && !copyMisses) g_terrain.clear();
}
std::vector<std::string> takeTerrainPackets()
{
    std::lock_guard lock(g_mutex);
    std::vector<std::string> out(std::make_move_iterator(g_terrain.begin()), std::make_move_iterator(g_terrain.end()));
    g_terrain.clear();
    return out;
}
std::vector<std::uint64_t> gameCachedBlobs() { std::lock_guard lock(g_mutex); return {g_gameBlobs.begin(), g_gameBlobs.end()}; }
}

namespace tsukuyomi::bot::net {
void setRecordingSubs(std::uint8_t mask)
{
    std::lock_guard lock(g_mutex);
    g_recordingSubs = mask;
}
void setBlobTap(bool value)
{
    std::lock_guard lock(g_mutex);
    g_blobTap = value;
    if (!value) g_blobCopies.clear();
}
std::vector<std::string> takeBlobCopies()
{
    std::lock_guard lock(g_mutex);
    std::vector<std::string> out(std::make_move_iterator(g_blobCopies.begin()), std::make_move_iterator(g_blobCopies.end()));
    g_blobCopies.clear();
    return out;
}
}
