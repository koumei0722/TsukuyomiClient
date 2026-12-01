#include "core/Strings.h"
#include <set>
#include "GameCodec.h"
#include "GameCodecFields.h"
#include "BotNet.h"
#include "ChatPacket.h"
#include "GamePacket.h"
#include "GamePlayer.h"
#include "GamePath.h"
#include "GameString.h"
#include "LoginRequest.h"
#include "Crypto.h"
#include "core/Logger.h"
#include "core/Notice.h"
#include "game/BlockWrite.h"
#include "memory/Memory.h"
#include "memory/Scanner.h"
#include <Windows.h>
#include <atomic>
#include <cstddef>
#include <cmath>
#include <cstring>
#include <limits>
#include <format>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace tsukuyomi::bot::gamecodec {
namespace {
using gamepacket::Packet;

using namespace detail;
Fields g_f{};
void readFieldSites()
{
    std::memset(&g_f, 0xff, sizeof g_f);
    for (const auto& f : kFieldSites) {
        std::uint32_t value = kMissing;
        if (auto* site = net::site(f.site)) {
            if (f.width == 0) value = 0;
            else if (f.width == 1) { std::uint8_t b = 0; if (memory::copyGuarded(site + f.at, &b, 1)) value = b; }
            else { std::int32_t d = 0; if (memory::copyGuarded(site + f.at, &d, 4) && d >= 0) value = static_cast<std::uint32_t>(d); }
        }
        if (value != kMissing && !plausibleField(value, f.inner)) value = kMissing;
        g_f.*f.field = value;
        if (value != kMissing) continue;
        const wchar_t* name = L"?";
        for (const auto& info : kSites) if (info.site == f.site) name = info.name;
        if (f.site >= Site::FieldTcLcN)
            log().warn(L"Replay: cannot read a packet field position ({}); the replay / terrain cache ignores that packet", name);
        else log().warn(L"Bot: cannot read a packet field position ({}); the bot ignores that packet", name);
    }
    g_f.possess27B = fieldSum(g_f.possess27B, g_f.possessZ27);
    g_f.possess4AB = fieldSum(g_f.possess4AB, g_f.possessZ4A);
    g_f.possess145B = fieldSum(g_f.possess145B, g_f.possessZ145);
    g_f.possess146B = fieldSum(g_f.possess146B, g_f.possessZ146);
    g_f.possessCB = fieldSum(g_f.possessCB, g_f.possessZC);
    g_f.possessDB = fieldSum(g_f.possessDB, g_f.possessZD);
    g_f.possess2CB = fieldSum(g_f.possess2CB, g_f.possessZ2C);
    g_f.possess49B = fieldSum(g_f.possess49B, g_f.possessZ49);
    g_f.possess4FB = fieldSum(g_f.possess4FB, g_f.possessZ4F);
    g_f.possess3FB = fieldSum(g_f.possess3FB, g_f.possessZPL);
    g_f.possessBBH = fieldSum(g_f.possessBBH, g_f.possessZAbility);
    g_f.addPlayerRuntime = fieldSum(g_f.possessCB, g_f.possessCR);
    g_f.addPlayerAbility = fieldSum(g_f.possessCB, g_f.possessCA);
    g_f.addActorRuntime = fieldSum(g_f.possessDB, g_f.possessDR);
    g_f.interactRuntime = fieldSum(g_f.possess21B, g_f.possess21R);
    g_f.cameraTarget = fieldSum(g_f.possess49B, g_f.possess49U2);
    g_f.authInputTick = fieldSum(g_f.possess90B, g_f.possess90T);
    g_f.commandRequestUuid = fieldSum(g_f.possess4DB, g_f.possess4DO);
    g_f.commandOutputUuid = fieldSum(g_f.possess4FB, g_f.possessOUUID);
    g_f.playerListEnd = fieldSum(g_f.possess3FB, g_f.possessPLEnd);
    g_f.addPlayerAbility = fieldSum(g_f.addPlayerAbility, g_f.possessZAbility);
    g_f.commandRequestUuid = fieldSum(g_f.commandRequestUuid, g_f.possessOUUID);
    if (g_f.possess71R != kMissing && g_f.possess71V != kMissing && g_f.possess71R >= g_f.possess71V) {
        const auto value = g_f.possess71R - g_f.possess71V;
        if (plausibleField(value, false)) g_f.initializedRuntime = value;
    }
}

using DestroyFn = void*(__fastcall*)(void* self, unsigned flags);
using CopyFn = void*(__fastcall*)(void* self, const void* source);
using StackDescriptorFn = void*(__fastcall*)(void* self, const void* stack);
using FromTypeFn = void*(__fastcall*)(void** out, int type, const void* transaction);
void* g_copyDescriptor = nullptr;
void* g_stackDescriptor = nullptr;
using DisconnectCtorFn = void*(__fastcall*)(void* self, const std::int32_t* reason, const char* message, const char* filtered);
DisconnectCtorFn g_disconnectCtor = nullptr;
const char* g_disconnectMessage = nullptr;
const char* g_disconnectFiltered = nullptr;
using BlobStatusCtorFn = void*(__fastcall*)(void* self, void* payload);
BlobStatusCtorFn g_blobStatusCtor = nullptr;
using PackResponseCtorFn = void*(__fastcall*)(void* self, void* response);
PackResponseCtorFn g_packResponseCtor = nullptr;
using SoftEnumCtorFn = void*(__fastcall*)(void* self, const std::uint8_t* action, const std::string* name, const std::vector<std::string>* values);
SoftEnumCtorFn g_softEnumCtor = nullptr;
using SharedSkinFn = void*(__fastcall*)(void* outShared, const void* request);
using PlayerSkinCtorFn = void*(__fastcall*)(void* out, const std::uint8_t* uuid, const void* shared, const std::string* name1, const std::string* name2);
using PlayerSkinDestroyFn = void(__fastcall*)(void* payload);
SharedSkinFn g_sharedSkin = nullptr;
PlayerSkinCtorFn g_playerSkinCtor = nullptr;
PlayerSkinDestroyFn g_playerSkinDestroy = nullptr;
CopyFn g_playerSkinCopy = nullptr;
bool g_playerSkin = false;
std::uint32_t g_packResponseIndex = 0;
struct BlobVector { std::uint64_t* begin = nullptr; std::uint64_t* end = nullptr; std::uint64_t* capacity = nullptr; };
struct BlobStatusPayload { BlobVector missing, have; };
static_assert(sizeof(BlobStatusPayload) == 0x30);
void* g_fromType = nullptr;
bool g_ready = false, g_transactions = false, g_inventoryView = false;
std::uint32_t g_blockNetworkIdOffset = 0;
bool g_levelChunkBlobs = false, g_levelChunkLimit = false;
int memoryException(unsigned code);
constexpr std::size_t kGetBlockSlot = 2;
using GetBlockFn = const void*(__fastcall*)(void* region, const std::int32_t* position);
bool blockIdGuarded(void* region, const std::int32_t* position, std::uint32_t* id)
{
    __try {
        auto* const vtable = *static_cast<void***>(region);
        const auto* block = static_cast<const std::byte*>(reinterpret_cast<GetBlockFn>(vtable[kGetBlockSlot])(region, position));
        if (!block) return false;
        *id = *reinterpret_cast<const std::uint32_t*>(block + g_blockNetworkIdOffset);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}

int memoryException(unsigned code)
{
    return code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR ? EXCEPTION_EXECUTE_HANDLER : EXCEPTION_CONTINUE_SEARCH;
}

template<class T> bool put(std::byte* at, T value) { return memory::writeGuarded(at, &value, sizeof value); }
std::optional<std::string> getString(const std::byte* at) { return gamestring::read(at); }

std::string encode(const Packet& packet, std::uint8_t sub)
{
    const auto body = gamepacket::write(packet);
    if (!body) return {};
    std::string out;
    protocol::writeVarUInt32(out, protocol::header(packet.id(), 0, sub));
    out += *body;
    return out;
}
Packet parse(std::uint16_t id, protocol::Bytes body)
{
    Packet packet = gamepacket::create(id);
    if (!packet || !gamepacket::read(packet, body)) return {};
    return packet;
}

struct DescriptorRef { std::shared_ptr<Packet> owner; std::byte* at = nullptr; };
Item itemFrom(const std::shared_ptr<Packet>& owner, std::byte* descriptor)
{
    Item item;
    if (!have(g_f.descImpl, g_f.descCount, g_f.descHasNetId, g_f.descNetIdIndex, g_f.descNetId)) return item;
    const auto impl = get<std::uintptr_t>(descriptor + g_f.descImpl);
    const auto count = get<std::uint16_t>(descriptor + g_f.descCount);
    if (!impl || !count) return item;
    item.count = *count;
    item.id = *impl && *count ? 1 : 0;
    if (!get<std::uint8_t>(descriptor + g_f.descHasNetId) || !get<std::uint8_t>(descriptor + g_f.descNetIdIndex)
        || !get<std::int32_t>(descriptor + g_f.descNetId))
        notice::failCounted("GameCodec.itemNetId", "Bot: an item network id could not be read");
    if (get<std::uint8_t>(descriptor + g_f.descHasNetId).value_or(0) && get<std::uint8_t>(descriptor + g_f.descNetIdIndex).value_or(0xff) == 0)
        item.netId = get<std::int32_t>(descriptor + g_f.descNetId).value_or(0);
    item.handle = std::make_shared<DescriptorRef>(DescriptorRef{owner, descriptor});
    return item;
}
bool destroyDescriptorGuarded(void* descriptor)
{
    __try {
        auto* const vtable = *static_cast<void***>(descriptor);
        reinterpret_cast<DestroyFn>(vtable[0])(descriptor, 0);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
bool copyDescriptorGuarded(void* target, const void* source)
{
    __try { reinterpret_cast<CopyFn>(g_copyDescriptor)(target, source); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool stackDescriptorGuarded(void* target, const void* stack)
{
    __try { reinterpret_cast<StackDescriptorFn>(g_stackDescriptor)(target, stack); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool putItem(std::byte* target, const Item& item)
{
    if (item.empty() || !item.handle) return true;
    if (!have(g_f.descCount, g_f.descHasNetId, g_f.descNetIdIndex, g_f.descNetId)) return false;
    const auto ref = std::static_pointer_cast<const DescriptorRef>(item.handle);
    if (!g_copyDescriptor || !ref->at || !destroyDescriptorGuarded(target)) return false;
    if (!copyDescriptorGuarded(target, ref->at)) return false;
    put<std::uint16_t>(target + g_f.descCount, item.count);
    if (item.netId && !get<std::uint8_t>(target + g_f.descNetIdIndex))
        notice::failCounted("GameCodec.itemNetIdIndex", "Bot: an item network id index could not be read");
    if (item.netId && get<std::uint8_t>(target + g_f.descNetIdIndex).value_or(0xff) == 0) {
        put<std::uint8_t>(target + g_f.descHasNetId, 1);
        put<std::int32_t>(target + g_f.descNetId, item.netId);
    }
    return true;
}

struct EmptyTransaction {
    std::unordered_map<std::uint64_t, std::uint64_t> actions;
    std::vector<std::uint64_t> contents;
};
static_assert(sizeof(std::unordered_map<std::uint64_t, std::uint64_t>) == 0x40);
static_assert(offsetof(EmptyTransaction, contents) == 0x40 && sizeof(EmptyTransaction) == 0x58);
bool fromTypeGuarded(void** out, int type, const void* empty)
{
    __try { reinterpret_cast<FromTypeFn>(g_fromType)(out, type, empty); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}

std::optional<std::vector<std::byte*>> elements(const std::byte* vectorAt, std::size_t stride,
    std::size_t limit = std::numeric_limits<std::size_t>::max(), const std::byte* endAt = nullptr)
{
    const auto begin = get<std::uintptr_t>(vectorAt), end = get<std::uintptr_t>(endAt ? endAt : vectorAt + sizeof(void*));
    if (!stride || !begin || !end || *end < *begin || (*end - *begin) % stride) return std::nullopt;
    const auto count = (*end - *begin) / stride;
    if (count > limit || (count && (!*begin || !memory::isReadable(reinterpret_cast<void*>(*begin), *end - *begin)))) return std::nullopt;
    std::vector<std::byte*> out;
    for (auto at = *begin; at < *end; at += stride) out.push_back(reinterpret_cast<std::byte*>(at));
    return out;
}

using TextAuthoredFn = void*(__fastcall*)(void* out, int type, void* author, void* message, bool localize, void* filtered, void* xuid, void* platform);
void* g_textAuthored = nullptr;
bool g_chat = false;
constexpr std::size_t kTextPacketBytes = 0x400, kGameString = 32, kGameOptionalString = 40;
constexpr std::size_t kMaxSkinJson = std::size_t{64} << 20;
bool textAuthoredGuarded(void* out, void* author, void* message, void* filtered, void* xuid, void* platform)
{
    __try { reinterpret_cast<TextAuthoredFn>(g_textAuthored)(out, 1, author, message, false, filtered, xuid, platform); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool disconnectGuarded(void* packet, std::int32_t reason, const char* message)
{
    __try { g_disconnectCtor(packet, &reason, message, g_disconnectFiltered); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool packResponseGuarded(void* packet, void* response)
{
    __try { g_packResponseCtor(packet, response); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool softEnumGuarded(void* packet, std::uint8_t action, const std::string* name, const std::vector<std::string>* values)
{
    __try { g_softEnumCtor(packet, &action, name, values); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
using LoginFromStringFn = void*(__fastcall*)(void* out, const std::string* bytes);
LoginFromStringFn g_loginFromString = nullptr;
LoginFromStringFn g_subLoginFromString = nullptr;
using RequestToStringFn = void*(__fastcall*)(const void* request, void* out);
RequestToStringFn g_requestToString = nullptr;
bool requestToStringGuarded(const void* request, void* out)
{
    __try { g_requestToString(request, out); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool loginFromStringGuarded(LoginFromStringFn fromString, void* out, const std::string* bytes)
{
    __try { fromString(out, bytes); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool destroyRequestGuarded(void* request)
{
    __try {
        auto* const vtable = *static_cast<void***>(request);
        reinterpret_cast<DestroyFn>(vtable[0])(request, 1);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
void* makeRequest(LoginFromStringFn fromString, std::uint32_t size, std::string_view bytes)
{
    if (!fromString || size == kMissing || size < 0x20) return nullptr;
    void* const raw = gamestring::allocate(size);
    if (!raw) return nullptr;
    const std::string text(bytes);
    if (!loginFromStringGuarded(fromString, raw, &text)) { gamestring::free(raw, size); return nullptr; }
    return raw;
}
bool blobStatusGuarded(void* packet, BlobStatusPayload* payload)
{
    __try { g_blobStatusCtor(packet, payload); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool destroyPacketGuarded(void* object)
{
    __try {
        auto* const vtable = *static_cast<void***>(object);
        reinterpret_cast<DestroyFn>(vtable[0])(object, 0);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
std::optional<std::string> chatBody(const std::string& author, const std::string& message, const std::string& xuid)
{
    if (!g_textAuthored) return std::nullopt;
    alignas(16) std::byte strings[4][kGameString]{};
    alignas(16) std::byte filtered[kGameOptionalString]{};
    for (auto& string : strings) gamestring::initialize(string);
    const bool assigned = gamestring::assign(strings[0], author) && gamestring::assign(strings[1], message) && gamestring::assign(strings[2], xuid);
    std::optional<std::string> body;
    alignas(16) std::byte packet[kTextPacketBytes]{};
    if (assigned && textAuthoredGuarded(packet, strings[0], strings[1], filtered, strings[2], strings[3])) {
        body = gamepacket::writeObject(0x09, packet);
        if (!destroyPacketGuarded(packet)) log().warn(L"Bot: destroying a chat packet faulted (its strings are leaked)");
    }
    for (auto& string : strings) gamestring::destroy(string);
    return body;
}
std::string withHeader(std::uint16_t id, const std::string& body, std::uint8_t sub)
{
    std::string out;
    protocol::writeVarUInt32(out, protocol::header(id, 0, sub));
    return out + body;
}
void logOnce(const wchar_t* what, const std::string& why)
{
    static std::mutex mutex;
    static std::set<std::wstring> told;
    { const std::lock_guard lock(mutex); if (!told.insert(what).second) return; }
    const auto key = "GameCodec.action." + toUtf8(what);
    notice::failOnce(key, std::wstring(L"Bot: ") + what + L": " + toUtf16(why),
                     modtext::Text{"tsukuyomi.notice.botActionStopped", "Bot: %s stopped: %s", {toUtf8(what), why}});
}
std::vector<std::string> withHeaders(const gameplayer::Bodies& bodies, std::uint8_t sub, const wchar_t* what, const std::string& why,
                                     bool warnEmpty = true)
{
    std::vector<std::string> out;
    for (const auto& [id, body] : bodies) out.push_back(withHeader(id, body, sub));
    if (out.empty() && what && warnEmpty) logOnce(what, why.empty() ? std::string("the game sent nothing") : why);
    static int logged = 0;
    if (what && !bodies.empty() && logged++ < 16) {
        std::wstring list;
        for (const auto& [id, body] : bodies) list += std::format(L" {:#x} ({} bytes)", id, body.size());
        log().info(L"Bot: {}: the game built{}", what, list);
    }
    return out;
}
std::string last(std::vector<std::string> packets) { return packets.empty() ? std::string() : std::move(packets.back()); }
constexpr int kMismatch = 1;
std::wstring hexOf(const std::string& bytes)
{
    std::wstring hex;
    for (const unsigned char c : bytes.substr(0, 256)) hex += std::format(L"{:02x}", c);
    return hex;
}
class GameCodec final : public BotCodec {
public:
    std::string subClientLogin(std::uint8_t sub, const guest::Login& login) override
    {
        auto raw = makeRequest(g_subLoginFromString, g_f.subRequestSize, login.bytes());
        if (!raw || !have(g_f.subRequest)) { if (raw) destroyRequestGuarded(raw); return {}; }
        Packet p = gamepacket::create(0x5e);
        const auto current = p ? get<std::uintptr_t>(p.object() + g_f.subRequest) : std::nullopt;
        if (!current || *current != 0 || !put(p.object() + g_f.subRequest, reinterpret_cast<std::uintptr_t>(raw))) { destroyRequestGuarded(raw); return {}; }
        return encode(p, sub);
    }
    std::string requestChunkRadius(std::uint8_t sub, std::int32_t radius, std::uint8_t) override
    {
        std::string why;
        auto bodies = gameplayer::chunkRadiusBodies(radius, why);
        std::erase_if(bodies, [](const auto& b) { return b.first != 0x45; });
        return last(withHeaders(bodies, sub, L"asking for the chunk radius", why));
    }
    std::string savedChunkRadiusRequest(std::uint8_t sub) override { return sub == 0 ? net::gameRadiusRequest() : std::string(); }
    std::string setLocalPlayerAsInitialized(std::uint8_t sub, std::uint64_t) override
    {
        std::string why;
        auto bodies = gameplayer::tickOnceBodies(why);
        static std::atomic<int> dropped{0};
        for (const auto& [id, body] : bodies)
            if (id != 0x71 && dropped.fetch_add(1) < 8) log().info(L"Bot: ticking the bot's player once also built {:#x} ({} bytes); not sent", id, body.size());
        std::erase_if(bodies, [](const auto& b) { return b.first != 0x71; });
        return last(withHeaders(bodies, sub, L"telling the server the bot is initialized", why));
    }
    std::vector<std::string> networkStackLatencyReplies(std::uint8_t sub, protocol::Bytes request) override
    {
        std::string why;
        auto bodies = gameplayer::handToGame(0x73, request, why);
        std::erase_if(bodies, [](const auto& b) { return b.first != 0x73; });
        if (!why.empty()) logOnce(L"answering a NetworkStackLatency", why);
        return withHeaders(bodies, sub, L"answering a NetworkStackLatency", why, false);
    }
    std::string disconnect(std::uint8_t sub) override
    {
        if (!g_disconnectCtor) return {};
        alignas(16) std::byte packet[0x200]{};
        if (!disconnectGuarded(packet, 0x1e, g_disconnectMessage)) return {};
        auto body = gamepacket::writeObject(0x05, packet);
        if (!destroyPacketGuarded(packet)) log().warn(L"Bot: destroying a Disconnect packet faulted (its strings are leaked)");
        return body ? withHeader(0x05, *body, sub) : std::string();
    }
    std::string subChunkRequest(std::uint8_t sub, std::int32_t dimension, std::int32_t x, std::int32_t y, std::int32_t z,
                                std::span<const std::array<std::int8_t, 3>> offsets) override
    {
        std::string why;
        auto bodies = gameplayer::subChunkRequestBodies(dimension, x, y, z, offsets, why);
        std::erase_if(bodies, [](const auto& b) { return b.first != 0xaf; });
        return last(withHeaders(bodies, sub, L"asking for sub-chunks", why));
    }
    std::string clientCacheBlobStatus(std::uint8_t sub, std::span<const std::uint64_t> misses, std::span<const std::uint64_t> hits) override
    {
        if (!g_blobStatusCtor || misses.size() + hits.size() == 0 || misses.size() + hits.size() > protocol::kMaxBlobStatusHashes) return {};
        BlobStatusPayload payload;
        const auto fill = [](BlobVector& v, std::span<const std::uint64_t> values) {
            if (values.empty()) return true;
            auto* const data = static_cast<std::uint64_t*>(gamestring::allocate(values.size_bytes()));
            if (!data) return false;
            std::memcpy(data, values.data(), values.size_bytes());
            v = {data, data + values.size(), data + values.size()};
            return true;
        };
        if (!fill(payload.missing, misses)) return {};
        if (!fill(payload.have, hits)) {
            if (payload.missing.begin && !gamestring::free(payload.missing.begin, misses.size_bytes()))
                notice::failOnce("GameCodec.blobFree", L"Bot: cannot release the blob array", "Bot: cannot release the blob array");
            return {};
        }
        alignas(16) std::byte packet[0x200]{};
        if (!blobStatusGuarded(packet, &payload)) return {};
        auto body = gamepacket::writeObject(0x87, packet);
        if (!destroyPacketGuarded(packet)) log().warn(L"Bot: destroying a ClientCacheBlobStatus packet faulted (its hashes are leaked)");
        return body ? withHeader(0x87, *body, sub) : std::string();
    }
    std::string clientCacheBlobHits(std::uint8_t sub, std::span<const std::uint64_t> hits) override
    {
        if (hits.empty()) return {};
        return clientCacheBlobStatus(sub, {}, hits);
    }
    std::string playerAuthInput(std::uint8_t sub, const protocol::AuthInput& input) override
    {
        const auto body = gameplayer::authInputBody(input);
        return body.empty() ? std::string() : withHeader(0x90, body, sub);
    }
    std::vector<std::string> dimensionChangePackets(std::uint8_t sub, protocol::Bytes body, std::uint64_t, std::optional<std::uint32_t> screenId) override
    {
        std::string why;
        auto handled = gameplayer::dimensionChangeBodies(body, why);
        for (const auto& [id, b] : handled) logOnce(L"changing the dimension", std::format("dropped {:#x} ({} bytes)", id, b.size()));
        if (!why.empty()) { logOnce(L"changing the dimension", why); return {}; }
        std::vector<std::string> out;
        const auto add = [&](gameplayer::Bodies bodies, std::uint16_t keep, const wchar_t* what, const std::string& reason) {
            std::erase_if(bodies, [&](const auto& b) { return b.first != keep; });
            auto packets = withHeaders(bodies, sub, what, reason);
            out.insert(out.end(), std::make_move_iterator(packets.begin()), std::make_move_iterator(packets.end()));
        };
        if (screenId) {
            std::string startWhy;
            add(gameplayer::loadingScreenBodies(false, startWhy), 0x138, L"starting the loading screen", startWhy);
        } else {
            dropLoadingScreen(false);
        }
        return out;
    }
    std::vector<std::string> dimensionChangeDonePackets(std::uint8_t sub, std::uint64_t, std::optional<std::uint32_t> screenId) override
    {
        std::vector<std::string> out;
        const auto add = [&](gameplayer::Bodies bodies, std::uint16_t keep, const wchar_t* what, const std::string& reason) {
            std::erase_if(bodies, [&](const auto& b) { return b.first != keep; });
            auto packets = withHeaders(bodies, sub, what, reason);
            out.insert(out.end(), std::make_move_iterator(packets.begin()), std::make_move_iterator(packets.end()));
        };
        if (screenId) {
            std::string endWhy;
            add(gameplayer::loadingScreenBodies(true, endWhy), 0x138, L"ending the loading screen", endWhy);
        } else {
            dropLoadingScreen(true);
        }
        std::string doneWhy;
        add(gameplayer::dimensionChangeDoneBodies(doneWhy), 0x24, L"changing the dimension", doneWhy);
        return out;
    }
    static void dropLoadingScreen(bool end)
    {
        std::string why;
        const auto bodies = gameplayer::loadingScreenBodies(end, why);
        if (!why.empty()) logOnce(end ? L"closing an unnumbered loading screen" : L"opening an unnumbered loading screen", why);
        static std::atomic<int> logged{0};
        for (const auto& [id, b] : bodies)
            if (logged.fetch_add(1) < 4) log().info(L"Bot: the game built {:#x} ({} bytes) for a loading screen the server did not number; not sent", id, b.size());
    }
    std::vector<std::string> loadingScreenEndPackets(std::uint8_t sub) override
    {
        std::string why;
        auto bodies = gameplayer::loadingScreenBodies(true, why);
        std::erase_if(bodies, [](const auto& b) { return b.first != 0x138; });
        return withHeaders(bodies, sub, L"ending the loading screen", why);
    }
    void containerClosed(protocol::Bytes body) override
    {
        std::string why;
        const auto bodies = gameplayer::handCurrentBodies(0x2f, body, why);
        if (!why.empty()) logOnce(L"handling a ContainerClose", why);
        for (const auto& [id, b] : bodies) logOnce(L"handling a ContainerClose", std::format("dropped {:#x} ({} bytes)", id, b.size()));
    }
    std::vector<std::string> spawnedPackets(std::uint8_t sub, protocol::Bytes body) override
    {
        std::string why;
        auto bodies = gameplayer::handCurrentBodies(0x02, body, why);
        if (!why.empty()) logOnce(L"handling the spawn", why);
        return withHeaders(bodies, sub, L"handling the spawn", why, false);
    }
    std::vector<std::string> respawnPackets(std::uint8_t sub, protocol::Bytes body, std::uint64_t, bool respawned) override
    {
        std::string why;
        auto bodies = gameplayer::handCurrentBodies(0x2d, body, why);
        if (!why.empty()) logOnce(L"handling a Respawn", why);
        return withHeaders(bodies, sub, L"handling a Respawn", why, respawned);
    }
    std::string respawn(std::uint8_t sub, protocol::Vec3, std::uint8_t state, std::uint64_t) override
    {
        if (state != protocol::kRespawnClientReady) return {};
        std::string why;
        auto bodies = gameplayer::respawnReadyBodies(why);
        std::erase_if(bodies, [](const auto& b) { return b.first != 0x2d; });
        return last(withHeaders(bodies, sub, L"pressing respawn", why));
    }
    std::string animateSwing(std::uint8_t sub, std::uint64_t) override
    {
        const auto body = gameplayer::swingBody(3);
        return body.empty() ? std::string() : withHeader(0x2c, body, sub);
    }
    std::vector<std::string> useItemPackets(std::uint8_t sub, const UseItem& v) override
    {
        std::string why;
        const auto bodies = v.action == 0 ? gameplayer::buildBlockBodies(v.x, v.y, v.z, static_cast<std::uint8_t>(v.face), why)
                                          : gameplayer::useItemBodies(static_cast<std::uint8_t>(v.hotbarSlot), why);
        return withHeaders(bodies, sub, v.action == 0 ? L"building" : L"using an item", why);
    }
    std::vector<std::string> releaseItemPackets(std::uint8_t sub, const ReleaseItem&) override
    {
        std::string why;
        return withHeaders(gameplayer::releaseBodies(why), sub, L"releasing an item", why, false);
    }
    std::vector<std::string> inventoryResyncPackets(std::uint8_t sub, const ReleaseItem&) override
    {
        if (!g_transactions) return {};
        EmptyTransaction empty;
        void* made = nullptr;
        if (!fromTypeGuarded(&made, kMismatch, &empty) || !made) return {};
        std::string why;
        return withHeaders(gameplayer::sendTransactionBodies(made, why), sub, L"asking for the inventory", why);
    }
    std::string mobEquipment(std::uint8_t sub, std::uint64_t runtimeId, const Item&, std::uint8_t slot) override
    {
        std::string why;
        const auto selected = gameplayer::selectSlotBodies(slot, why);
        if (!why.empty()) logOnce(L"selecting a slot", why);
        for (const auto& [id, body] : selected) logOnce(L"selecting a slot", std::format("the game sent {:#x} ({} bytes)", id, body.size()));
        const auto body = gameplayer::mobEquipmentBody(runtimeId, slot);
        return body.empty() ? std::string() : withHeader(0x1f, body, sub);
    }
    std::string interact(std::uint8_t sub, std::uint8_t action, std::uint64_t) override
    {
        if (action != 6) return {};
        std::string why;
        auto bodies = gameplayer::openInventoryBodies(why);
        std::erase_if(bodies, [](const auto& b) { return b.first != 0x21; });
        return last(withHeaders(bodies, sub, L"opening the inventory", why));
    }
    std::string chat(std::uint8_t sub, const std::string& source, const std::string& message, const std::string& xuid) override
    {
        if (!g_chat) return {};
        const auto body = chatBody(source, message, xuid);
        return body ? withHeader(0x09, *body, sub) : std::string();
    }
    std::string commandRequest(std::uint8_t sub, const std::string& gameBody) override
    {
        return gameBody.empty() ? std::string() : withHeader(0x4d, gameBody, sub);
    }
    std::optional<std::vector<StackResponse>> readItemStackResponse(protocol::Bytes body) override
    {
        if (!have(g_f.stackResponses, g_f.responseStride, g_f.responseId, g_f.responseContainers, g_f.containerStride, g_f.containerSlots,
                  g_f.slotStride, g_f.slotIndexInSlot, g_f.slotCount, g_f.slotNetId)) return std::nullopt;
        Packet p = parse(0x94, body);
        const auto responses = p ? elements(p.object() + g_f.stackResponses, g_f.responseStride, 4096) : std::nullopt;
        if (!responses) return std::nullopt;
        std::vector<StackResponse> out;
        for (auto* r : *responses) {
            const auto status = get<std::uint8_t>(r);
            const auto id = get<std::int32_t>(r + g_f.responseId);
            const auto containers = elements(r + g_f.responseContainers, g_f.containerStride, 4096);
            if (!status || !id || !containers) return std::nullopt;
            StackResponse response{*status, *id, {}};
            for (auto* c : *containers) {
                const auto container = get<std::uint8_t>(c);
                const auto slots = elements(c + g_f.containerSlots, g_f.slotStride, 4096);
                if (!container || !slots) return std::nullopt;
                StackContainer content{*container, {}};
                for (auto* at : *slots) {
                    const auto slot = get<std::uint8_t>(at + g_f.slotIndexInSlot), count = get<std::uint8_t>(at + g_f.slotCount);
                    const auto netId = get<std::int32_t>(at + g_f.slotNetId);
                    if (!slot || !count || !netId) return std::nullopt;
                    content.slots.push_back({*slot, *count, *netId});
                }
                response.containers.push_back(std::move(content));
            }
            out.push_back(std::move(response));
        }
        return out;
    }
    std::optional<std::int32_t> readPlayStatus(protocol::Bytes body) override
    {
        if (!have(g_f.playStatus)) return std::nullopt;
        Packet p = parse(0x02, body);
        return p ? get<std::int32_t>(p.object() + g_f.playStatus) : std::nullopt;
    }
    std::optional<protocol::StartGame> readStartGame(protocol::Bytes body) override
    {
        if (!have(g_f.startPayload, g_f.startUnique, g_f.startRuntime, g_f.startPosition, g_f.startPitch, g_f.startYaw)) return std::nullopt;
        Packet p = parse(0x0b, body);
        if (!p) return std::nullopt;
        const auto* o = p.object() + g_f.startPayload;
        const auto unique = get<std::int64_t>(o + g_f.startUnique);
        const auto runtime = get<std::uint64_t>(o + g_f.startRuntime);
        if (!unique || !runtime) return std::nullopt;
        protocol::StartGame result{*unique, *runtime, std::nullopt};
        const auto position = getVec(o + g_f.startPosition);
        const auto pitch = get<float>(o + g_f.startPitch), yaw = get<float>(o + g_f.startYaw);
        if (position && pitch && yaw) result.spawn = protocol::Spawn{*position, *pitch, *yaw};
        return result;
    }
    std::optional<std::int32_t> readChunkRadiusUpdated(protocol::Bytes body) override
    {
        if (!have(g_f.chunkRadius)) return std::nullopt;
        Packet p = parse(0x46, body);
        return p ? get<std::int32_t>(p.object() + g_f.chunkRadius) : std::nullopt;
    }
    std::optional<protocol::Disconnect> readDisconnect(protocol::Bytes body) override
    {
        if (!have(g_f.disconnectReason)) return std::nullopt;
        Packet p = parse(0x05, body);
        if (!p) return std::nullopt;
        const auto reason = get<std::int32_t>(p.object() + g_f.disconnectReason);
        if (!reason) return std::nullopt;
        if (!have(g_f.disconnectMessage, g_f.disconnectKind)) return std::nullopt;
        auto message = getString(p.object() + g_f.disconnectMessage).value_or(std::string());
        const bool skip = get<std::uint8_t>(p.object() + g_f.disconnectKind).value_or(0) != 0;
        return protocol::Disconnect{*reason, skip, skip ? std::string() : std::move(message)};
    }
    std::optional<protocol::MovePlayer> readMovePlayer(protocol::Bytes body) override
    {
        if (!have(g_f.moveRuntime, g_f.movePosition, g_f.moveRotation, g_f.moveMode, g_f.moveOnGround)) return std::nullopt;
        Packet p = parse(0x13, body);
        if (!p) return std::nullopt;
        const auto* o = p.object();
        const auto runtime = get<std::uint64_t>(o + g_f.moveRuntime);
        const auto position = getVec(o + g_f.movePosition);
        const auto pitch = get<float>(o + g_f.moveRotation), yaw = get<float>(o + g_f.moveRotation + 4);
        const auto mode = get<std::uint8_t>(o + g_f.moveMode), onGround = get<std::uint8_t>(o + g_f.moveOnGround);
        if (!runtime || !position || !pitch || !yaw || !mode || !onGround) return std::nullopt;
        return protocol::MovePlayer{*runtime, *position, *pitch, *yaw, *mode, *onGround != 0};
    }
    std::optional<protocol::Correction> readCorrectPlayerMovePrediction(protocol::Bytes body) override
    {
        if (!have(g_f.correctPosition, g_f.correctDelta, g_f.correctTick, g_f.correctOnGround, g_f.correctType)) return std::nullopt;
        Packet p = parse(0xa1, body);
        if (!p) return std::nullopt;
        const auto* o = p.object();
        const auto position = getVec(o + g_f.correctPosition), delta = getVec(o + g_f.correctDelta);
        const auto tick = get<std::uint64_t>(o + g_f.correctTick);
        const auto onGround = get<std::uint8_t>(o + g_f.correctOnGround), type = get<std::uint8_t>(o + g_f.correctType);
        if (!position || !delta || !tick || !onGround || !type) return std::nullopt;
        return protocol::Correction{*type, *position, *delta, *onGround != 0, *tick};
    }
    std::optional<protocol::Respawn> readRespawn(protocol::Bytes body) override
    {
        if (!have(g_f.respawnPosition, g_f.respawnState)) return std::nullopt;
        Packet p = parse(0x2d, body);
        if (!p) return std::nullopt;
        const auto position = getVec(p.object() + g_f.respawnPosition);
        const auto state = get<std::uint8_t>(p.object() + g_f.respawnState);
        const auto runtime = have(g_f.respawnRuntime) ? get<std::uint64_t>(p.object() + g_f.respawnRuntime) : std::nullopt;
        if (!position || !state || !runtime) return std::nullopt;
        return protocol::Respawn{*position, *state, *runtime};
    }
    std::optional<protocol::ChangeDimension> readChangeDimension(protocol::Bytes body) override
    {
        if (!have(g_f.dimensionId, g_f.dimensionPosition, g_f.dimensionRespawn, g_f.dimensionHasScreen, g_f.dimensionScreen)) return std::nullopt;
        Packet p = parse(0x3d, body);
        if (!p) return std::nullopt;
        const auto* o = p.object();
        const auto dimension = get<std::int32_t>(o + g_f.dimensionId);
        const auto position = getVec(o + g_f.dimensionPosition);
        const auto respawn = get<std::uint8_t>(o + g_f.dimensionRespawn), has = get<std::uint8_t>(o + g_f.dimensionHasScreen);
        const auto id = get<std::uint32_t>(o + g_f.dimensionScreen);
        if (!dimension || !position || !respawn || !has || !id) return std::nullopt;
        return protocol::ChangeDimension{*dimension, *position, *respawn != 0, *has ? std::optional<std::uint32_t>(*id) : std::nullopt};
    }
    std::optional<std::vector<std::uint64_t>> readLevelChunkBlobs(protocol::Bytes body) override
    {
        if (!have(g_f.chunkBlobs, g_f.chunkBlobShift) || g_f.chunkBlobShift != 3) return std::nullopt;
        Packet p = parse(0x3a, body);
        if (!p) return std::nullopt;
        const auto list = elements(p.object() + g_f.chunkBlobs, sizeof(std::uint64_t), 0x10000);
        if (!list) return std::nullopt;
        std::vector<std::uint64_t> hashes;
        for (auto* at : *list) if (const auto v = get<std::uint64_t>(at)) hashes.push_back(*v);
        return hashes;
    }
    std::optional<MobEquipment> readMobEquipment(protocol::Bytes body) override
    {
        if (!have(g_f.mobRuntime, g_f.mobSlot, g_f.mobHotbar, g_f.mobWindow)) return std::nullopt;
        Packet p = parse(0x1f, body);
        if (!p) return std::nullopt;
        const auto runtime = get<std::uint64_t>(p.object() + g_f.mobRuntime);
        const auto slot = get<std::uint8_t>(p.object() + g_f.mobSlot), hotbar = get<std::uint8_t>(p.object() + g_f.mobHotbar);
        const auto window = get<std::uint8_t>(p.object() + g_f.mobWindow);
        if (!runtime || !slot || !hotbar || !window) return std::nullopt;
        return MobEquipment{*runtime, *slot, *hotbar, *window};
    }
    std::optional<PlayerHotbar> readPlayerHotbar(protocol::Bytes body) override
    {
        if (!have(g_f.hotbarSlot, g_f.hotbarSelect, g_f.hotbarWindow)) return std::nullopt;
        Packet p = parse(0x30, body);
        if (!p) return std::nullopt;
        const auto slot = get<std::uint32_t>(p.object() + g_f.hotbarSlot);
        const auto select = get<std::uint8_t>(p.object() + g_f.hotbarSelect), window = get<std::uint8_t>(p.object() + g_f.hotbarWindow);
        if (!slot || !select || !window) return std::nullopt;
        return PlayerHotbar{*slot, *window, *select == 1};
    }
    std::uint32_t blockRuntimeId(std::int32_t x, std::int32_t y, std::int32_t z) override
    {
        if (!g_blockNetworkIdOffset) return 0;
        void* const region = gamepath::clientRegion();
        if (!region) return 0;
        const std::int32_t position[3] = {x, y, z};
        std::uint32_t id = 0;
        return blockIdGuarded(region, position, &id) ? id : 0;
    }
};
GameCodec g_codec;

struct Check { const char* name; bool ok; };
std::vector<Check> g_checks;
void checkChat()
{
    g_textAuthored = functionStart(net::site(Site::TextPacketAuthoredCtor));
    g_chat = false;
    std::optional<std::string> body;
    if (g_textAuthored) {
        static const std::string kAuthor = "TkCheckAuthor", kMessage = "TkCheckMessage", kXuid = "2535000011112222";
        body = chatBody(kAuthor, kMessage, kXuid);
        g_chat = body && body->find(kAuthor) != std::string::npos && body->find(kMessage) != std::string::npos
            && body->find(kXuid) != std::string::npos && roundTrips(0x09, protocol::bytes(*body));
    }
    if (!g_chat) log().warn(L"Bot: the game's chat packet did not keep the expected text ({})", body ? hexOf(*body) : std::wstring(L"not built"));
    g_checks.push_back({"Chat", g_chat});
}

Packet reread(const std::string& packet, std::uint16_t id)
{
    if (packet.empty()) return {};
    const auto head = protocol::readHeader(protocol::bytes(packet));
    if (!head || head->id != id) return {};
    return parse(id, protocol::bytes(packet).subspan(head->bodyOffset));
}
template<class T> bool same(const Packet& p, std::size_t at, T expected)
{
    const auto value = get<T>(p.object() + at);
    return value && std::memcmp(&*value, &expected, sizeof(T)) == 0;
}
bool checkInventoryView()
{
    bool all = true;
    const auto record = [&](const char* name, bool ok) { g_checks.push_back({name, ok}); all = all && ok; };
    {
        const Packet r = reread(containerCloseToGame(99, 2, true), 0x2f);
        record("InventoryView ContainerClose", r && same(r, 0x30, std::uint8_t{99}) && same(r, 0x31, std::uint8_t{2})
            && same(r, 0x32, std::uint8_t{1}));
    }
    {
        const Packet r = reread(inventorySlotToGame(99, 41, {}), 0x32);
        record("InventoryView InventorySlot", r && have(g_f.slotWindow, g_f.slotIndex, g_f.slotDescriptor, g_f.descImpl)
            && same(r, g_f.slotWindow, std::uint8_t{99}) && same(r, g_f.slotIndex, std::uint32_t{41})
            && same(r, g_f.slotDescriptor + g_f.descImpl, std::uintptr_t{0}));
    }
    const auto bodyOf = [](const std::string& bytes) {
        const auto h = protocol::readHeader(protocol::bytes(bytes));
        return h ? bytes.substr(h->bodyOffset) : std::string();
    };
    {
        const std::int32_t ids[] = {-5, 7};
        std::string expected(1, 2);
        for (const auto id : ids) { expected.push_back(1); protocol::writeVarInt32(expected, id); expected.push_back(0); }
        record("InventoryView failure", bodyOf(stackFailureToGame(ids)) == expected);
    }
    for (std::uint8_t type = 0; type <= 4; ++type) {
        std::string body(1, 1); protocol::writeVarInt32(body, -7); body.push_back(1); body.push_back(static_cast<char>(type)); body.push_back(static_cast<char>(type));
        if (type != 2) body.push_back(0x11);
        const auto slot = [&](std::uint8_t c, std::uint8_t index, std::uint32_t net) {
            body.push_back(static_cast<char>(c)); body.push_back(0); body.push_back(static_cast<char>(index));
            for (unsigned i = 0; i < 4; ++i) body.push_back(static_cast<char>(net >> (8 * i)));
        };
        slot(7, 0x21, 0x1234);
        if (type <= 2) slot(59, 0, 0);
        if (type == 3) body.push_back(0);
        body.append(5, '\0');
        Packet p = parse(0x93, protocol::bytes(body));
        const auto written = p ? gamepacket::write(p) : std::nullopt;
        const auto requests = p ? elements(p.object() + 0x30, 0x48, 1) : std::nullopt;
        const auto actions = requests && requests->size() == 1 ? elements((*requests)[0] + 0x10, 0x60, 1) : std::nullopt;
        bool ok = written && *written == body && actions && actions->size() == 1;
        if (ok) {
            const auto* a = (*actions)[0]; const auto* from = a + (type == 2 ? 0 : 8);
            ok = get<std::int32_t>((*requests)[0] + 8) == -7 && get<std::uint8_t>(a + 0x58) == type
                && get<std::uint8_t>(from) == 7 && get<std::uint8_t>(from + 8) == 0
                && get<std::uint8_t>(from + 0xc) == 0x21 && get<std::int32_t>(from + 0x10) == 0x1234;
            if (type != 2) ok = ok && get<std::uint8_t>(a) == 0x11;
            if (type <= 2) {
                const auto* to = a + (type == 2 ? 0x28 : 0x30);
                ok = ok && get<std::uint8_t>(to) == 59 && get<std::uint8_t>(to + 8) == 0
                    && get<std::uint8_t>(to + 0xc) == 0 && get<std::int32_t>(to + 0x10) == 0;
            }
            if (type == 3) ok = ok && get<std::uint8_t>(a + 0x30) == 0;
        }
        static constexpr const char* names[] = {"InventoryView Take", "InventoryView Place", "InventoryView Swap", "InventoryView Drop", "InventoryView Destroy"};
        record(names[type], ok);
    }
    {
        static constexpr unsigned char bytes[] = {1, 0, 9, 1, 1, 28, 0, 1, 5, 5, 7, 1, 0xaa, 0x91, 2, 0, 0, 0};
        const protocol::Bytes body(reinterpret_cast<const std::uint8_t*>(bytes), sizeof bytes);
        Packet p = parse(0x94, body);
        const auto written = p ? gamepacket::write(p) : std::nullopt;
        const auto responses = g_codec.readItemStackResponse(body);
        bool ok = written && *written == std::string(reinterpret_cast<const char*>(bytes), sizeof bytes)
            && responses && responses->size() == 1 && (*responses)[0].status == 0 && (*responses)[0].requestId == -5
            && (*responses)[0].containers.size() == 1;
        if (ok) {
            const auto& c = (*responses)[0].containers[0];
            ok = c.container == 28 && c.slots.size() == 1 && c.slots[0].slot == 5 && c.slots[0].count == 7 && c.slots[0].netId == 0x4455;
        }
        record("InventoryView ItemStackResponse", ok);
    }
    return all;
}

}

namespace {
std::mutex g_layerMutex;
std::atomic<bool> g_fieldLayer{false}, g_loginLayer{false};
bool g_fieldTried = false, g_loginTried = false;
using SkinBorrowFn = void*(__fastcall*)(void* out, void* context, void* mutableRef, const void* constRef);
using SkinGetterFn = void*(__fastcall*)(void* out, void* borrowed);
using SkinExportFn = void(__fastcall*)(void* value, const void* bundle);
using JsonCtorFn = void*(__fastcall*)(void* out, int type);
using JsonDestroyFn = void(__fastcall*)(void* value);
using JsonWriteFn = void*(__fastcall*)(const void* value, void* outString);
struct SkinReadFunctions {
    SkinBorrowFn borrow = nullptr;
    SkinGetterFn id = nullptr, image = nullptr, capeId = nullptr, capeImage = nullptr;
    SkinExportFn exportJson = nullptr;
    JsonCtorFn constructJson = nullptr;
    JsonDestroyFn destroyJson = nullptr;
    JsonWriteFn writeJson = nullptr;
    bool ready = false;
} g_skinRead;

void readSkinFunctions()
{
    const auto target = [](Site which, std::size_t pick) -> void* {
        auto* at = net::site(which);
        if (!at || !memory::isReadable(at + pick, sizeof(std::int32_t))) return nullptr;
        auto* fn = memory::ripTarget(at, pick);
        return memory::inGameModule(fn) && memory::isExecutable(fn, 1) ? fn : nullptr;
    };
    g_skinRead.id = reinterpret_cast<SkinGetterFn>(target(Site::SkinReadId, 0x3b));
    g_skinRead.image = reinterpret_cast<SkinGetterFn>(target(Site::SkinReadImage, 0x1f));
    g_skinRead.capeId = reinterpret_cast<SkinGetterFn>(target(Site::SkinReadCapeId, 0xcb));
    g_skinRead.capeImage = reinterpret_cast<SkinGetterFn>(target(Site::SkinReadCapeImage, 0x31));
    g_skinRead.exportJson = reinterpret_cast<SkinExportFn>(target(Site::SkinReadExport, 0xc));
    g_skinRead.constructJson = reinterpret_cast<JsonCtorFn>(target(Site::SkinReadJsonCtor, 0x13));
    g_skinRead.destroyJson = reinterpret_cast<JsonDestroyFn>(target(Site::SkinReadJsonDestroy, 0x13));
    g_skinRead.writeJson = reinterpret_cast<JsonWriteFn>(target(Site::SkinReadJsonWrite, 0xe));
    auto* type = static_cast<std::byte*>(target(Site::SkinReadType, 8));
    const auto size = type ? memory::functionSize(type) : 0;
    if (size && memory::isReadable(type, size)) {
        const auto hit = scanRange({type, size}, "48 8D 0D ? ? ? ? 48 89 48 ? 0F 57 C0");
        if (hit.count == 1) {
            auto* fn = memory::ripTarget(hit.address, 3);
            if (memory::inGameModule(fn) && memory::isExecutable(fn, 1)) g_skinRead.borrow = reinterpret_cast<SkinBorrowFn>(fn);
        }
    }
    g_skinRead.ready = g_skinRead.borrow && g_skinRead.id && g_skinRead.image && g_skinRead.capeId && g_skinRead.capeImage
        && g_skinRead.exportJson && g_skinRead.constructJson && g_skinRead.destroyJson && g_skinRead.writeJson;
    if (!g_skinRead.ready) (notice::failOnce("GameCodec.nbD1015", L"Bot: the game's skin JSON functions are unavailable; received skins cannot be read", "Bot: the game's skin JSON functions are unavailable; received skins cannot be read"), log().warn(L"Bot: the game's skin JSON functions are unavailable; received skins cannot be read"));
}

bool fieldLayer(bool retry = false)
{
    if (g_fieldLayer.load(std::memory_order_acquire)) return true;
    std::lock_guard lock(g_layerMutex);
    if (g_fieldLayer.load(std::memory_order_relaxed)) return true;
    if (std::exchange(g_fieldTried, true) && !retry) return false;
    if (!gamepacket::available() && !gamepacket::initialize()) return false;
    readFieldSites();
    readSkinFunctions();
    g_fieldLayer.store(true, std::memory_order_release);
    return true;
}
bool loginLayer(bool retry = false)
{
    if (g_loginLayer.load(std::memory_order_acquire)) return true;
    if (!fieldLayer(retry)) return false;
    std::lock_guard lock(g_layerMutex);
    if (g_loginLayer.load(std::memory_order_relaxed)) return true;
    if (std::exchange(g_loginTried, true) && !retry) return false;
    const auto target = [](Site which, std::size_t at) -> std::byte* {
        auto* const site = net::site(which);
        std::int32_t d = 0;
        return site && memory::copyGuarded(site + at, &d, sizeof d) ? site + at + 4 + d : nullptr;
    };
    g_loginFromString = reinterpret_cast<LoginFromStringFn>(target(Site::GameLoginFromStringSite, 0x1e));
    g_requestToString = reinterpret_cast<RequestToStringFn>(target(Site::GameLoginToStringSite, 0x18));
    const bool ok = g_loginFromString && g_requestToString && have(g_f.loginVersion, g_f.loginRequest, g_f.loginRequestSize);
    if (!ok) (notice::failOnce("GameCodec.nbD1045", L"Bot: the game's Login functions are unavailable; switching accounts and your account's extra connection do not work", "Bot: the game's Login functions are unavailable; switching accounts and your account's extra connection do not work"), log().warn(L"Bot: the game's Login functions are unavailable; switching accounts and your account's extra connection do not work"));
    g_loginLayer.store(ok, std::memory_order_release);
    return ok;
}
}

bool initialize()
{
    if (g_ready) return true;
    if (!gamepacket::available()) return false;
    if (!fieldLayer(true)) return false;
    g_copyDescriptor = functionStart(net::site(Site::DescriptorCopyCtor));
    g_stackDescriptor = functionStart(net::site(Site::StackDescriptorCtorSite));
    if (auto* site = net::site(Site::GameDisconnectSite)) {
        const auto at = [](std::byte* p) { std::int32_t d = 0; std::memcpy(&d, p, 4); return p + 4 + d; };
        g_disconnectCtor = reinterpret_cast<DisconnectCtorFn>(at(site + 0x27));
        g_disconnectMessage = reinterpret_cast<const char*>(at(site + 13));
        g_disconnectFiltered = reinterpret_cast<const char*>(at(site + 20));
    }
    if (auto* site = net::site(Site::GameBlobStatusSite)) {
        std::int32_t d = 0; std::memcpy(&d, site + 0x1b, 4);
        g_blobStatusCtor = reinterpret_cast<BlobStatusCtorFn>(site + 0x1f + d);
    }
    if (auto* site = net::site(Site::GamePackResponseSite)) {
        std::int32_t index = 0, variant = 0, d = 0;
        std::memcpy(&index, site + 2, 4); std::memcpy(&variant, site + 0x11, 4); std::memcpy(&d, site + 0x16, 4);
        if (index > variant && index - variant < 0x40) {
            g_packResponseIndex = static_cast<std::uint32_t>(index - variant);
            g_packResponseCtor = reinterpret_cast<PackResponseCtorFn>(site + 0x1a + d);
        }
    }
    if (auto* site = net::site(Site::GameSoftEnumSite)) {
        std::int32_t d = 0; std::memcpy(&d, site + 0x13, 4);
        g_softEnumCtor = reinterpret_cast<SoftEnumCtorFn>(site + 0x17 + d);
    }
    loginLayer(true);
    if (auto* site = net::site(Site::GameSubLoginFromStringSite)) {
        std::int32_t d = 0; std::memcpy(&d, site + 0x1e, 4);
        g_subLoginFromString = reinterpret_cast<LoginFromStringFn>(site + 0x22 + d);
    }
    if (!g_loginFromString) (notice::failOnce("GameCodec.nbD1085", L"Bot: the game's connection request reader is unavailable; bots cannot connect on their own", "Bot: the game's connection request reader is unavailable; bots cannot connect on their own"), log().warn(L"Bot: the game's connection request reader is unavailable; bots cannot connect on their own"));
    const auto skinTarget = [](Site which, std::size_t at) -> std::byte* {
        auto* const site = net::site(which);
        std::int32_t d = 0;
        return site && memory::copyGuarded(site + at, &d, sizeof d) ? site + at + 4 + d : nullptr;
    };
    g_sharedSkin = reinterpret_cast<SharedSkinFn>(skinTarget(Site::GameSharedSkinSite, 0xb));
    g_playerSkinCtor = reinterpret_cast<PlayerSkinCtorFn>(skinTarget(Site::GamePlayerSkinCtorSite, 0x2b));
    g_playerSkinDestroy = reinterpret_cast<PlayerSkinDestroyFn>(skinTarget(Site::GamePlayerSkinDestroySite, 0xf));
    g_playerSkinCopy = reinterpret_cast<CopyFn>(skinTarget(Site::GamePlayerSkinCopySite, 0x8));
    g_playerSkin = g_loginFromString && have(g_f.loginRequestSize, g_f.playerSkinPayload, g_f.playerSkinSize)
        && g_f.playerSkinSize > 0 && g_f.playerSkinSize <= 0x200
        && g_sharedSkin && g_playerSkinCtor && g_playerSkinDestroy && g_playerSkinCopy;
    if (!g_playerSkin) (notice::failOnce("GameCodec.nbD1099", L"Bot: the game's PlayerSkin functions or payload fields are unavailable; bots cannot change skins", "Bot: the game's PlayerSkin functions or payload fields are unavailable; bots cannot change skins"), log().warn(L"Bot: the game's PlayerSkin functions or payload fields are unavailable; bots cannot change skins"));
    if (!g_softEnumCtor) (notice::failOnce("GameCodec.nbD1100", L"Bot: the game's UpdateSoftEnum constructor is unavailable; account names are not suggested in commands", "Bot: the game's UpdateSoftEnum constructor is unavailable; account names are not suggested in commands"), log().warn(L"Bot: the game's UpdateSoftEnum constructor is unavailable; account names are not suggested in commands"));
    if (!g_packResponseCtor) (notice::failOnce("GameCodec.nbD1101", L"Bot: the game's ResourcePackClientResponse constructor is unavailable; bots cannot connect on their own", "Bot: the game's ResourcePackClientResponse constructor is unavailable; bots cannot connect on their own"), log().warn(L"Bot: the game's ResourcePackClientResponse constructor is unavailable; bots cannot connect on their own"));
    if (!g_blobStatusCtor) (notice::failOnce("GameCodec.nbD1102", L"Bot: the game's ClientCacheBlobStatus constructor is unavailable; bots cannot answer chunk blobs", "Bot: the game's ClientCacheBlobStatus constructor is unavailable; bots cannot answer chunk blobs"), log().warn(L"Bot: the game's ClientCacheBlobStatus constructor is unavailable; bots cannot answer chunk blobs"));
    if (!g_disconnectCtor) (notice::failOnce("GameCodec.nbD1103", L"Bot: the game's Disconnect constructor is unavailable; bots cannot say goodbye (the server drops them later)", "Bot: the game's Disconnect constructor is unavailable; bots cannot say goodbye (the server drops them later)"), log().warn(L"Bot: the game's Disconnect constructor is unavailable; bots cannot say goodbye (the server drops them later)"));
    if (!g_stackDescriptor) (notice::failOnce("GameCodec.nbD1104", L"Bot: the game's item descriptor constructor is unavailable; other players' inventories cannot be shown", "Bot: the game's item descriptor constructor is unavailable; other players' inventories cannot be shown"), log().warn(L"Bot: the game's item descriptor constructor is unavailable; other players' inventories cannot be shown"));
    g_fromType = functionStart(net::site(Site::TransactionFromType));
    if (auto* site = net::site(Site::BlockNetworkIdSite)) memory::copyGuarded(site + 11, &g_blockNetworkIdOffset, 4);
    if (!g_blockNetworkIdOffset || g_blockNetworkIdOffset > 0x1000) {
        g_blockNetworkIdOffset = 0;
        (notice::failOnce("GameCodec.nbD1109", L"Bot: cannot read the block network id field used by TerrainCache and EditorMinimap", "Bot: cannot read the block network id field used by TerrainCache and EditorMinimap"), log().warn(L"Bot: cannot read the block network id field used by TerrainCache and EditorMinimap"));
    }
    g_transactions = g_copyDescriptor && g_fromType;
    if (!g_transactions) (notice::failOnce("GameCodec.nbD1113", L"Bot: the game's inventory transaction functions are unavailable; bot actions that use items are unavailable", "Bot: the game's inventory transaction functions are unavailable; bot actions that use items are unavailable"), log().warn(L"Bot: the game's inventory transaction functions are unavailable; bot actions that use items are unavailable"));
    g_ready = true;
    {
        static constexpr unsigned char kChunk[] = {4, 3, 0, 0, 1, 1, 1, 1, 9, 9, 9, 9, 9, 9, 9, 9, 1, 0, 0};
        std::string body(reinterpret_cast<const char*>(kChunk), sizeof kChunk), expected = body;
        for (int i = 0; i < 8; ++i) expected[8 + i] = static_cast<char>(0x11 * (i + 1));
        g_levelChunkBlobs = true; g_levelChunkLimit = true;
        auto packet = levelChunkToProxy(protocol::bytes(body), 0x8877665544332211ull);
        auto head = packet.empty() ? std::nullopt : protocol::readHeader(protocol::bytes(packet));
        g_levelChunkBlobs = head && head->id == 0x3a && head->sender == 0 && head->recipient == 0 && packet.substr(head->bodyOffset) == expected;
        g_checks.push_back({"LevelChunkBlob", g_levelChunkBlobs});
        if (!g_levelChunkBlobs) (notice::failOnce("GameCodec.nbD1129", L"Bot: the game's LevelChunk blob self-check failed; terrain proxy is unavailable", "Bot: the game's LevelChunk blob self-check failed; terrain proxy is unavailable"), log().warn(L"Bot: the game's LevelChunk blob self-check failed; terrain proxy is unavailable"));
        body[5] = 0x1a; expected = body; expected[5] = 0x01;
        const bool checkedBlobs = g_levelChunkBlobs;
        g_levelChunkBlobs = true; g_levelChunkLimit = true;
        packet = levelChunkToProxy(protocol::bytes(body), std::nullopt);
        head = packet.empty() ? std::nullopt : protocol::readHeader(protocol::bytes(packet));
        g_levelChunkLimit = head && head->id == 0x3a && packet.substr(head->bodyOffset) == expected;
        g_levelChunkBlobs = checkedBlobs;
        g_checks.push_back({"LevelChunkLimit", g_levelChunkLimit});
        if (!g_levelChunkLimit) (notice::failOnce("GameCodec.nbD1137", L"Bot: the game's LevelChunk limit self-check failed; terrain proxy is unavailable", "Bot: the game's LevelChunk limit self-check failed; terrain proxy is unavailable"), log().warn(L"Bot: the game's LevelChunk limit self-check failed; terrain proxy is unavailable"));
    }
    checkChat();
    g_inventoryView = true;
    g_inventoryView = g_copyDescriptor && checkInventoryView();
    std::wstring failed;
    for (const auto& check : g_checks) if (!check.ok) failed += L" " + std::wstring(check.name, check.name + std::strlen(check.name));
    if (!g_inventoryView)
        notice::failOnce("BotInventoryView", L"Bot: the game's inventory view packets did not keep the expected fields:" + failed,
                         "Bot inventory view is unavailable: the game's packets changed (see the log)");
    if (!g_chat)
        notice::failOnce("BotChat", L"Bot: the game's chat packet changed:" + failed,
                         "Bot chat from ClickGUI is unavailable: the game's chat packet changed (see the log)");
    log().info(L"Bot: game packet codec ready ({} checks{})", g_checks.size(),
        g_transactions ? L"" : L"; item actions off");
    return true;
}
BotCodec* instance() { return g_ready ? &g_codec : nullptr; }

bool inventoryViewAvailable() { return g_ready && g_inventoryView; }
std::string containerCloseToGame(std::uint8_t window, std::uint8_t type, bool serverInitiated)
{
    if (!g_ready) return {};
    Packet p = gamepacket::create(0x2f);
    if (!p || !put(p.object() + 0x30, window) || !put(p.object() + 0x31, type) || !put<std::uint8_t>(p.object() + 0x32, serverInitiated ? 1 : 0)) return {};
    return encode(p, 0);
}
std::string inventorySlotToGame(std::uint8_t window, std::uint32_t slot, const Item& item)
{
    if (!g_ready || (!item.empty() && !item.handle)) return {};
    if (!have(g_f.slotWindow, g_f.slotIndex, g_f.slotDescriptor)) return {};
    Packet p = gamepacket::create(0x32);
    if (!p || !put(p.object() + g_f.slotWindow, window) || !put(p.object() + g_f.slotIndex, slot)) return {};
    if (!putItem(p.object() + g_f.slotDescriptor, item)) { p.abandon(); return {}; }
    return encode(p, 0);
}
Item itemFromStack(const void* stack)
{
    if (!g_ready || !g_stackDescriptor || !stack || !have(g_f.slotDescriptor)) return {};
    auto packet = std::make_shared<Packet>(gamepacket::create(0x32));
    if (!*packet) return {};
    auto* const at = packet->object() + g_f.slotDescriptor;
    if (!destroyDescriptorGuarded(at) || !stackDescriptorGuarded(at, stack)) { packet->abandon(); return {}; }
    return itemFrom(packet, at);
}
std::string stackFailureToGame(std::span<const std::int32_t> ids)
{
    if (!g_ready) return {};
    std::string body; protocol::writeVarUInt32(body, static_cast<std::uint32_t>(ids.size()));
    for (const auto id : ids) { body.push_back(1); protocol::writeVarInt32(body, id); body.push_back(0); }
    Packet p = parse(0x94, protocol::bytes(body));
    return p ? encode(p, 0) : std::string();
}
std::optional<std::string> translateStackRequest(protocol::Bytes body, std::uint8_t sub, const SlotMap& map,
                                               std::vector<std::int32_t>& ids)
{
    ids.clear();
    if (!inventoryViewAvailable()) return std::nullopt;
    Packet p = parse(0x93, body);
    const auto requests = p ? elements(p.object() + 0x30, 0x48, 4096) : std::nullopt;
    if (!requests) return std::nullopt;
    for (auto* r : *requests) {
        const auto id = get<std::int32_t>(r + 8);
        if (!id) return std::nullopt;
        ids.push_back(*id);
    }
    const auto translate = [&](std::byte* slotInfo) {
        auto c = get<std::uint8_t>(slotInfo), slot = get<std::uint8_t>(slotInfo + 0xc);
        if (!c || !slot || !map(*c, *slot)) return false;
        return put(slotInfo, *c) && put(slotInfo + 0xc, *slot);
    };
    for (auto* r : *requests) {
        const auto actions = elements(r + 0x10, 0x60, 4096);
        if (!actions) return std::nullopt;
        for (auto* a : *actions) {
            const auto type = get<std::uint8_t>(a + 0x58);
            if (!type || *type > 4) return std::nullopt;
            if (*type == 2) {
                if (!translate(a) || !translate(a + 0x28)) return std::nullopt;
            } else {
                if (!translate(a + 8)) return std::nullopt;
                if (*type < 2 && !translate(a + 0x30)) return std::nullopt;
            }
        }
    }
    auto encoded = encode(p, sub);
    return encoded.empty() ? std::nullopt : std::optional<std::string>(std::move(encoded));
}

std::string updateSoftEnumToGame(const std::string& name, const std::vector<std::string>& values, std::uint8_t action)
{
    if (!g_ready || !g_softEnumCtor || values.size() > 4096) return {};
    alignas(16) std::byte packet[0x200]{};
    if (!softEnumGuarded(packet, action, &name, &values)) return {};
    auto body = gamepacket::writeObject(0x72, packet);
    if (!destroyPacketGuarded(packet)) log().warn(L"Bot: destroying an UpdateSoftEnum packet faulted (its strings are leaked)");
    return body ? withHeader(0x72, *body, 0) : std::string();
}
std::uint32_t blockNetworkId(const void* block)
{
    std::uint32_t id = 0;
    if (g_blockNetworkIdOffset) memory::copyGuarded(static_cast<const std::byte*>(block) + g_blockNetworkIdOffset, &id, sizeof id);
    return id;
}
bool blockNetworkIdAvailable() { return g_blockNetworkIdOffset != 0; }
bool roundTrips(std::uint16_t id, protocol::Bytes body)
{
    Packet packet = gamepacket::create(id);
    std::size_t used = 0;
    if (!packet || !gamepacket::read(packet, body, &used) || used != body.size()) return false;
    const auto written = gamepacket::write(packet);
    return written && protocol::bytes(*written).size() == body.size() && std::equal(body.begin(), body.end(), protocol::bytes(*written).begin());
}
std::string levelChunkToProxy(protocol::Bytes body, std::optional<std::uint64_t> blob)
{
    if (!g_ready || !g_levelChunkBlobs || !g_levelChunkLimit) {
        notice::failOnce("GameCodec.proxy", L"Bot: proxy chunk self-check failed; proxy conversion refused", "Bot terrain proxy is unavailable: chunk self-check failed");
        return {};
    }
    if (!have(g_f.chunkBlobs, g_f.chunkBlobShift, g_f.chunkHasLimit, g_f.chunkLimit) || g_f.chunkBlobShift != 3) return {};
    Packet p = parse(0x3a, body);
    if (!p) return {};
    if (blob) {
        const auto list = elements(p.object() + g_f.chunkBlobs, std::size_t{1} << g_f.chunkBlobShift, 2);
        if (!list || list->size() != 1 || !put((*list)[0], *blob)) return {};
    }
    if (g_levelChunkLimit) {
        const auto has = get<std::uint8_t>(p.object() + g_f.chunkHasLimit);
        if (has && *has == 1 && !put(p.object() + g_f.chunkLimit, std::int32_t{-1})) return {};
    }
    return encode(p, 0);
}
std::string requestNetworkSettings(std::int32_t)
{
    if (!g_ready) return {};
    const auto body = gameplayer::networkSettingsRequestBody();
    return body.empty() ? std::string() : withHeader(0xc1, body, 0);
}
std::string login(std::int32_t protocol, std::string_view request)
{
    if (!loginLayer()) return {};
    Packet p = gamepacket::create(0x01);
    if (!p) return {};
    const auto current = get<std::uintptr_t>(p.object() + g_f.loginRequest);
    if (!current || *current != 0) return {};
    void* const raw = makeRequest(g_loginFromString, g_f.loginRequestSize, request);
    if (!raw) return {};
    if (!put(p.object() + g_f.loginVersion, protocol) || !put(p.object() + g_f.loginRequest, reinterpret_cast<std::uintptr_t>(raw))) {
        destroyRequestGuarded(raw);
        return {};
    }
    return encode(p, 0);
}
std::string clientToServerHandshake()
{
    if (!g_ready) return {};
    Packet p = gamepacket::create(0x04);
    return p ? encode(p, 0) : std::string();
}
std::string resourcePackResponse(std::uint8_t response)
{
    if (!g_ready || !g_packResponseCtor || (response != 2 && response != 3)) return {};
    alignas(16) std::byte variant[0x40]{};
    variant[g_packResponseIndex] = static_cast<std::byte>(response);
    alignas(16) std::byte packet[0x200]{};
    if (!packResponseGuarded(packet, variant)) return {};
    auto body = gamepacket::writeObject(0x08, packet);
    if (!destroyPacketGuarded(packet)) log().warn(L"Bot: destroying a ResourcePackClientResponse packet faulted");
    return body ? withHeader(0x08, *body, 0) : std::string();
}
std::optional<NetworkSettings> readNetworkSettings(protocol::Bytes body)
{
    if (!g_ready || !have(g_f.networkThreshold, g_f.networkAlgorithm)) return std::nullopt;
    Packet p = parse(0x8f, body);
    if (!p) return std::nullopt;
    const auto threshold = get<std::uint16_t>(p.object() + g_f.networkThreshold), algorithm = get<std::uint16_t>(p.object() + g_f.networkAlgorithm);
    if (!threshold || !algorithm) return std::nullopt;
    return NetworkSettings{*threshold, *algorithm};
}
namespace {
enum class PossessFieldKind { Runtime, Unique, Uuid, Tick, PlayerList };
struct PossessField { std::uint16_t id; PossessFieldKind kind; std::uint32_t Fields::* offset; };
constexpr PossessField kPossessFields[] = {
    {0x12, PossessFieldKind::Runtime, &Fields::possess12ID},
    {0x13, PossessFieldKind::Runtime, &Fields::moveRuntime},
    {0x1b, PossessFieldKind::Runtime, &Fields::possess1BH},
    {0x1c, PossessFieldKind::Runtime, &Fields::possess1CH},
    {0x1d, PossessFieldKind::Runtime, &Fields::possess1DID},
    {0x1f, PossessFieldKind::Runtime, &Fields::mobRuntime},
    {0x20, PossessFieldKind::Runtime, &Fields::possess20ID},
    {0x24, PossessFieldKind::Runtime, &Fields::possess24ID},
    {0x27, PossessFieldKind::Runtime, &Fields::possess27B},
    {0x28, PossessFieldKind::Runtime, &Fields::possess28H},
    {0x4b, PossessFieldKind::Runtime, &Fields::possess4BID},
    {0x62, PossessFieldKind::Runtime, &Fields::possess62ID},
    {0x6f, PossessFieldKind::Runtime, &Fields::possess6FH},
    {0x71, PossessFieldKind::Runtime, &Fields::initializedRuntime},
    {0x8a, PossessFieldKind::Runtime, &Fields::possess8AID},
    {0x98, PossessFieldKind::Runtime, &Fields::possess98ID},
    {0x9d, PossessFieldKind::Runtime, &Fields::possess9DH},
    {0x13e, PossessFieldKind::Runtime, &Fields::possess13EID},
    {0x0e, PossessFieldKind::Unique, &Fields::possessEH},
    {0x4a, PossessFieldKind::Unique, &Fields::possess4AB},
    {0x9b, PossessFieldKind::Unique, &Fields::possess9BID},
    {0xb6, PossessFieldKind::Unique, &Fields::possessB6ID},
    {0x145, PossessFieldKind::Unique, &Fields::possess145B},
    {0x146, PossessFieldKind::Unique, &Fields::possess146B},
    {0x0c, PossessFieldKind::Uuid, &Fields::possessCB},
    {0x0c, PossessFieldKind::Runtime, &Fields::addPlayerRuntime},
    {0x0c, PossessFieldKind::Unique, &Fields::addPlayerAbility},
    {0x0d, PossessFieldKind::Unique, &Fields::possessDB},
    {0x0d, PossessFieldKind::Runtime, &Fields::addActorRuntime},
    {0x0f, PossessFieldKind::Unique, &Fields::possessFU},
    {0x0f, PossessFieldKind::Runtime, &Fields::possessFR},
    {0x16, PossessFieldKind::Unique, &Fields::possess16U},
    {0x16, PossessFieldKind::Runtime, &Fields::possess16R},
    {0x11, PossessFieldKind::Runtime, &Fields::possess11H1},
    {0x11, PossessFieldKind::Runtime, &Fields::possess11H2},
    {0x21, PossessFieldKind::Runtime, &Fields::interactRuntime},
    {0x23, PossessFieldKind::Unique, &Fields::possess23ID},
    {0x2c, PossessFieldKind::Runtime, &Fields::possess2CB},
    {0x2d, PossessFieldKind::Runtime, &Fields::respawnRuntime},
    {0x49, PossessFieldKind::Unique, &Fields::possess49B},
    {0x49, PossessFieldKind::Unique, &Fields::cameraTarget},
    {0x97, PossessFieldKind::Unique, &Fields::possess97U},
    {0x97, PossessFieldKind::Tick, &Fields::possess97T},
    {0xbb, PossessFieldKind::Unique, &Fields::possessBBH},
    {0x90, PossessFieldKind::Tick, &Fields::authInputTick},
    {0xa1, PossessFieldKind::Tick, &Fields::correctTick},
    {0x3f, PossessFieldKind::PlayerList, &Fields::possess3FB},
    {0x5d, PossessFieldKind::Uuid, &Fields::playerSkinPayload},
    {0x4d, PossessFieldKind::Uuid, &Fields::commandRequestUuid},
    {0x4f, PossessFieldKind::Uuid, &Fields::commandOutputUuid},
};
template<class T> bool swapPossessId(std::byte* at, T a, T b, bool active)
{
    const auto value = get<T>(at);
    if (!value) return false;
    const auto replacement = active ? (*value == a ? b : *value == b ? a : *value) : *value;
    return replacement == *value || put(at, replacement);
}
bool swapPossessUuid(std::byte* at, const possess::Ids& ids)
{
    return swapPossessId(at, ids.uuidA, ids.uuidB, ids.active && ids.uuids);
}
bool rewritePossessList(std::byte* object, const possess::Ids& ids)
{
    if (!have(g_f.possess3FB, g_f.playerListEnd, g_f.possessPLStride, g_f.possessPLKind,
              g_f.possessPLAUUID, g_f.possessPLRUUID)) return false;
    const auto stride = g_f.possessPLStride;
    if (stride < sizeof(possess::Uuid) || g_f.possessPLKind >= stride
        || g_f.possessPLAUUID > stride - sizeof(possess::Uuid)
        || g_f.possessPLRUUID > stride - sizeof(possess::Uuid)) return false;
    const auto begin = get<std::uintptr_t>(object + g_f.possess3FB), end = get<std::uintptr_t>(object + g_f.playerListEnd);
    if (!begin || !end || *begin > *end || (*end - *begin) % stride != 0) return false;
    const auto count = (*end - *begin) / stride;
    if (count > 4096 || (count != 0 && *begin == 0)) return false;
    for (std::uintptr_t i = 0; i < count; ++i) {
        auto* row = reinterpret_cast<std::byte*>(*begin + i * stride);
        const auto kind = get<std::uint8_t>(row + g_f.possessPLKind);
        if (!kind) return false;
        if (*kind == 0 && !swapPossessUuid(row + g_f.possessPLRUUID, ids)) return false;
        if (*kind == 1 && !swapPossessUuid(row + g_f.possessPLAUUID, ids)) return false;
    }
    return true;
}
}
std::optional<std::string> rewritePossessed(std::string_view packet, const possess::Ids& ids, std::uint8_t recipient,
                                          std::uint8_t sender, std::int64_t tickDelta)
{
    if (!g_ready) return std::nullopt;
    const auto data = protocol::bytes(packet);
    const auto head = protocol::readHeader(data);
    if (!head) return std::nullopt;
    bool listed = false;
    for (const auto& field : kPossessFields) {
        if (field.id != head->id) continue;
        listed = true;
        if (!have(g_f.*field.offset)) return std::nullopt;
    }
    std::string out;
    protocol::writeVarUInt32(out, protocol::header(head->id, recipient, sender));
    if (!listed) {
        out.append(packet.substr(head->bodyOffset));
        return out;
    }
    Packet p = parse(head->id, data.subspan(head->bodyOffset));
    if (!p) return std::nullopt;
    for (const auto& field : kPossessFields) {
        if (field.id != head->id) continue;
        auto* at = p.object() + g_f.*field.offset;
        bool ok = false;
        switch (field.kind) {
        case PossessFieldKind::Runtime:
            ok = swapPossessId(at, ids.runtimeA, ids.runtimeB, ids.active);
            break;
        case PossessFieldKind::Unique:
            ok = swapPossessId(at, ids.uniqueA, ids.uniqueB, ids.active);
            break;
        case PossessFieldKind::Uuid:
            ok = swapPossessUuid(at, ids);
            break;
        case PossessFieldKind::Tick: {
            const auto tick = get<std::uint64_t>(at);
            ok = tick && put(at, static_cast<std::uint64_t>(static_cast<std::int64_t>(*tick) + tickDelta));
            break;
        }
        case PossessFieldKind::PlayerList:
            ok = rewritePossessList(p.object(), ids);
            break;
        }
        if (!ok) return std::nullopt;
    }
    const auto body = gamepacket::write(p);
    if (!body) return std::nullopt;
    out += *body;
    return out;
}

namespace {
std::size_t shiftedStride(std::uint32_t shift)
{
    return shift < std::numeric_limits<std::size_t>::digits ? std::size_t{1} << shift : 0;
}
bool compactBlobsGuarded(std::byte* object, const std::vector<std::byte*>& rows, const std::vector<bool>& selected)
{
    __try {
        std::size_t kept = 0;
        for (std::size_t i = 0; i < rows.size(); ++i) {
            if (!selected[i]) {
                if (!gamestring::destroy(rows[i] + g_f.scBmS)) return false;
            } else {
                if (kept != i) {
                    std::memmove(rows[kept], rows[i], g_f.scBmSt);
                    gamestring::initialize(rows[i] + g_f.scBmS);
                }
                ++kept;
            }
        }
        auto* end = rows.front() + kept * g_f.scBmSt;
        return put(object + g_f.scBmE, end);
    } __except (memoryException(GetExceptionCode())) { return false; }
}
using DatasetFn = void*(__fastcall*)(void* out, const void* output);
bool datasetGuarded(void* out, const void* output)
{
    auto* site = net::site(Site::ScCommandDataset);
    std::int32_t relative = 0;
    if (!site || !memory::copyGuarded(site + 0x2a, &relative, sizeof relative)) return false;
    __try {
        reinterpret_cast<DatasetFn>(site + 0x2a + 4 + relative)(out, output);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
}

std::optional<BlobStatus> readBlobStatus(protocol::Bytes body)
{
    if (!fieldLayer() || !have(g_f.scBsM, g_f.scBsH, g_f.scBsSh)) return std::nullopt;
    const auto stride = shiftedStride(g_f.scBsSh);
    if (stride < sizeof(std::uint64_t)) return std::nullopt;
    Packet p = parse(0x87, body);
    if (!p) return std::nullopt;
    const auto missing = elements(p.object() + g_f.scBsM, stride, protocol::kMaxBlobStatusHashes), found = elements(p.object() + g_f.scBsH, stride, protocol::kMaxBlobStatusHashes);
    if (!missing || !found) return std::nullopt;
    BlobStatus result;
    for (auto* at : *missing) { const auto hash = get<std::uint64_t>(at); if (!hash) return std::nullopt; result.missing.push_back(*hash); }
    for (auto* at : *found) { const auto hash = get<std::uint64_t>(at); if (!hash) return std::nullopt; result.found.push_back(*hash); }
    return result;
}
int filterBlobs(protocol::Bytes body, const std::function<bool(std::uint64_t)>& keep, std::string& written)
{
    if (!fieldLayer() || !have(g_f.scBmB, g_f.scBmE, g_f.scBmSt, g_f.scBmS, g_f.scBmId0)
        || g_f.scBmSt < sizeof(std::uint64_t) || g_f.scBmS > g_f.scBmSt || kGameString > g_f.scBmSt - g_f.scBmS) return -1;
    Packet p = parse(0x88, body);
    if (!p) return -1;
    const auto rows = elements(p.object() + g_f.scBmB, g_f.scBmSt, std::numeric_limits<std::size_t>::max(), p.object() + g_f.scBmE);
    if (!rows) return -1;
    std::vector<std::uint64_t> hashes;
    for (auto* at : *rows) { const auto hash = get<std::uint64_t>(at + g_f.scBmId0); if (!hash) return -1; hashes.push_back(*hash); }
    std::vector<bool> selected;
    std::size_t count = 0;
    for (auto hash : hashes) { const bool mine = keep(hash); selected.push_back(mine); count += mine; }
    if (count == rows->size()) return 1;
    if (count == 0) return 0;
    if (!memory::isWritable(p.object() + g_f.scBmE, sizeof(void*))
        || !memory::isWritable(rows->front(), rows->size() * g_f.scBmSt)) return -1;
    if (!compactBlobsGuarded(p.object(), *rows, selected)) { p.abandon(); return -1; }
    const auto encoded = gamepacket::write(p);
    if (!encoded) return -1;
    written = *encoded;
    return 2;
}
std::optional<Publisher> readPublisher(protocol::Bytes body)
{
    if (!fieldLayer() || !have(g_f.scNpX, g_f.scNpY, g_f.scNpZ, g_f.scNpR)) return std::nullopt;
    Packet p = parse(0x79, body);
    if (!p) return std::nullopt;
    const auto x = get<std::int32_t>(p.object() + g_f.scNpX), y = get<std::int32_t>(p.object() + g_f.scNpY), z = get<std::int32_t>(p.object() + g_f.scNpZ);
    const auto radius = get<std::uint32_t>(p.object() + g_f.scNpR);
    if (!x || !y || !z || !radius) return std::nullopt;
    return Publisher{*x, *y, *z, *radius};
}
std::optional<ChunkPosition> readChunkPosition(protocol::Bytes body)
{
    if (!fieldLayer() || !have(g_f.scLcB, g_f.scLcZ)) return std::nullopt;
    Packet p = parse(0x3a, body);
    if (!p) return std::nullopt;
    const auto x = get<std::int32_t>(p.object() + g_f.scLcB), z = get<std::int32_t>(p.object() + fieldSum(g_f.scLcB, g_f.scLcZ));
    if (!x || !z) return std::nullopt;
    const auto dimension = have(g_f.scLcD) ? get<std::int32_t>(p.object() + fieldSum(g_f.scLcB, g_f.scLcD)) : std::nullopt;
    return ChunkPosition{*x, *z, dimension};
}
std::optional<std::int32_t> readRadius(std::uint16_t id, protocol::Bytes body)
{
    if (!fieldLayer() || (id != 0x45 && id != 0x46)) return std::nullopt;
    const auto field = id == 0x45 ? g_f.scRqR : g_f.chunkRadius;
    if (!have(field)) return std::nullopt;
    Packet p = parse(id, body);
    return p ? get<std::int32_t>(p.object() + field) : std::nullopt;
}
std::optional<std::int32_t> readDisconnectReason(protocol::Bytes body)
{
    if (!fieldLayer() || !have(g_f.disconnectReason)) return std::nullopt;
    Packet p = parse(0x05, body);
    return p ? get<std::int32_t>(p.object() + g_f.disconnectReason) : std::nullopt;
}
std::optional<std::string> widenRadius(std::uint16_t id, protocol::Bytes body, std::int32_t chunks, bool& failed)
{
    failed = false;
    if (chunks <= 0 || (id != 0x46 && id != 0x79)) return std::nullopt;
    failed = true;
    if (!fieldLayer()) return std::nullopt;
    const auto field = id == 0x46 ? g_f.chunkRadius : g_f.scNpR;
    if (!have(field)) return std::nullopt;
    Packet p = parse(id, body);
    if (!p) return std::nullopt;
    auto* at = p.object() + field;
    if (id == 0x46) {
        const auto radius = get<std::int32_t>(at);
        if (!radius) return std::nullopt;
        if (chunks <= *radius) { failed = false; return std::nullopt; }
        if (!put(at, chunks)) return std::nullopt;
    } else {
        const auto radius = get<std::uint32_t>(at);
        const auto wanted = std::uint64_t{static_cast<std::uint32_t>(chunks)} * 16;
        if (!radius || wanted > UINT32_MAX) return std::nullopt;
        if (wanted <= *radius) { failed = false; return std::nullopt; }
        if (!put(at, static_cast<std::uint32_t>(wanted))) return std::nullopt;
    }
    auto result = gamepacket::write(p);
    failed = !result.has_value();
    return result;
}
std::optional<possess::AuthInputHead> readAuthInputHead(protocol::Bytes body)
{
    if (!fieldLayer() || !have(g_f.possess90B, g_f.scPaPitch0, g_f.scPaY, g_f.scPaP, g_f.authInputTick)) return std::nullopt;
    Packet p = parse(0x90, body);
    if (!p) return std::nullopt;
    const auto* o = p.object();
    const auto pitch = get<float>(o + fieldSum(g_f.possess90B, g_f.scPaPitch0)), yaw = get<float>(o + fieldSum(g_f.possess90B, g_f.scPaY));
    const auto position = getVec(o + fieldSum(g_f.possess90B, g_f.scPaP));
    const auto tick = get<std::uint64_t>(o + g_f.authInputTick);
    if (!pitch || !yaw || !position || !tick) return std::nullopt;
    return possess::AuthInputHead{*pitch, *yaw, *position, *tick};
}
std::string chunkRadiusToGame(std::int32_t chunks)
{
    if (!fieldLayer() || !have(g_f.chunkRadius)) return {};
    Packet p = gamepacket::create(0x46);
    if (!p || !put(p.object() + g_f.chunkRadius, chunks)) return {};
    return encode(p, 0);
}
std::string publisherToGame(std::int32_t x, std::int32_t y, std::int32_t z, std::uint32_t radius)
{
    if (!fieldLayer() || !have(g_f.scNpX, g_f.scNpY, g_f.scNpZ, g_f.scNpR)) return {};
    Packet p = gamepacket::create(0x79);
    if (!p || !put(p.object() + g_f.scNpX, x) || !put(p.object() + g_f.scNpY, y)
        || !put(p.object() + g_f.scNpZ, z) || !put(p.object() + g_f.scNpR, radius)) return {};
    return encode(p, 0);
}
std::optional<possess::StartGameHead> readStartGameHead(protocol::Bytes body)
{
    if (!fieldLayer() || !have(g_f.startPayload, g_f.startUnique, g_f.startRuntime, g_f.startPosition, g_f.startPitch, g_f.startYaw, g_f.scSgM)) return std::nullopt;
    Packet p = parse(0x0b, body);
    if (!p) return std::nullopt;
    const auto* o = p.object() + g_f.startPayload;
    const auto unique = get<std::int64_t>(o + g_f.startUnique);
    const auto runtime = get<std::uint64_t>(o + g_f.startRuntime);
    const auto mode = get<std::int32_t>(p.object() + g_f.scSgM);
    const auto position = getVec(o + g_f.startPosition);
    const auto pitch = get<float>(o + g_f.startPitch), yaw = get<float>(o + g_f.startYaw);
    if (!unique || !runtime || !mode || !position || !pitch || !yaw) return std::nullopt;
    possess::StartGameHead result{*unique, *runtime, *mode, *position, *pitch, *yaw, std::nullopt};
    if (have(g_f.scSgD, g_f.scSgS)) result.dimension = get<std::int32_t>(o + g_f.scSgS + g_f.scSgD);
    if (have(g_f.scSgSeed0)) result.seed = get<std::uint64_t>(o + g_f.scSgSeed0).value_or(0);
    if (*mode == 5 && have(g_f.scSgW)) result.gameMode = get<std::int32_t>(o + g_f.scSgW).value_or(5);
    return result;
}
std::optional<ActorIdentity> readActorIdentity(std::uint16_t id, protocol::Bytes body)
{
    if (!fieldLayer()) return std::nullopt;
    std::uint32_t uniqueAt = kMissing, runtimeAt = kMissing;
    switch (id) {
    case 0x0c: uniqueAt = g_f.addPlayerAbility; runtimeAt = g_f.addPlayerRuntime; break;
    case 0x0d: uniqueAt = g_f.possessDB; runtimeAt = g_f.addActorRuntime; break;
    case 0x0f: uniqueAt = g_f.possessFU; runtimeAt = g_f.possessFR; break;
    case 0x16: uniqueAt = g_f.possess16U; runtimeAt = g_f.possess16R; break;
    default: return std::nullopt;
    }
    if (!have(uniqueAt, runtimeAt) || (id == 0x0c && !have(g_f.possessCB, g_f.scApN))) return std::nullopt;
    Packet p = parse(id, body);
    if (!p) return std::nullopt;
    const auto unique = get<std::int64_t>(p.object() + uniqueAt);
    const auto runtime = get<std::uint64_t>(p.object() + runtimeAt);
    if (!unique || !runtime) return std::nullopt;
    ActorIdentity result{*unique, *runtime, {}, {}};
    if (id == 0x0c) {
        const auto uuid = get<possess::Uuid>(p.object() + g_f.possessCB);
        const auto name = getString(p.object() + g_f.scApN);
        if (!uuid || !name) return std::nullopt;
        result.uuid = *uuid; result.name = *name;
    }
    return result;
}
std::optional<std::int64_t> readRemovedActor(protocol::Bytes body)
{
    if (!fieldLayer() || !have(g_f.possessEH)) return std::nullopt;
    Packet p = parse(0x0e, body);
    return p ? get<std::int64_t>(p.object() + g_f.possessEH) : std::nullopt;
}
std::optional<std::vector<ListedIdentity>> readListedIdentities(protocol::Bytes body)
{
    if (!fieldLayer() || !have(g_f.possess3FB, g_f.playerListEnd, g_f.possessPLStride, g_f.possessPLKind, g_f.possessPLAUUID, g_f.possessPLRUUID, g_f.scPlA)) return std::nullopt;
    const auto stride = g_f.possessPLStride;
    if (stride < sizeof(possess::Uuid) || g_f.possessPLKind >= stride || g_f.possessPLAUUID > stride - sizeof(possess::Uuid)
        || g_f.possessPLRUUID > stride - sizeof(possess::Uuid) || g_f.scPlA > stride || sizeof(std::int64_t) > stride - g_f.scPlA) return std::nullopt;
    Packet p = parse(0x3f, body);
    if (!p) return std::nullopt;
    const auto rows = elements(p.object() + g_f.possess3FB, stride, std::numeric_limits<std::size_t>::max(), p.object() + g_f.playerListEnd);
    if (!rows) return std::nullopt;
    std::vector<ListedIdentity> result;
    for (auto* row : *rows) {
        const auto kind = get<std::uint8_t>(row + g_f.possessPLKind);
        if (!kind || *kind > 1) return std::nullopt;
        const bool add = *kind == 1;
        const auto uuid = get<possess::Uuid>(row + (add ? g_f.possessPLAUUID : g_f.possessPLRUUID));
        const auto unique = add ? get<std::int64_t>(row + g_f.scPlA) : std::optional<std::int64_t>{0};
        if (!uuid || !unique) return std::nullopt;
        result.push_back({add, *uuid, *unique});
    }
    return result;
}
std::optional<std::pair<std::uint64_t, std::uint64_t>> readTakeItem(protocol::Bytes body)
{
    if (!fieldLayer() || !have(g_f.possess11H1, g_f.possess11H2)) return std::nullopt;
    Packet p = parse(0x11, body);
    if (!p) return std::nullopt;
    const auto item = get<std::uint64_t>(p.object() + g_f.possess11H1), taker = get<std::uint64_t>(p.object() + g_f.possess11H2);
    if (!item || !taker) return std::nullopt;
    return std::pair{*item, *taker};
}
std::optional<chat::Output> readCommandOutput(protocol::Bytes body)
{
    if (!fieldLayer() || !have(g_f.possess4FB, g_f.scCoO, g_f.scCoType0, g_f.scCoC, g_f.scCoL, g_f.scCoSt,
        g_f.scCoLine0, g_f.scCoFalse, g_f.scCoK, g_f.scCoP, g_f.scCoPsh2)) return std::nullopt;
    const auto stride = shiftedStride(g_f.scCoSt), paramStride = shiftedStride(g_f.scCoPsh2);
    if (stride < sizeof(std::int32_t) || g_f.scCoK > stride || kGameString > stride - g_f.scCoK
        || g_f.scCoP > stride || 3 * sizeof(void*) > stride - g_f.scCoP || paramStride < kGameString) return std::nullopt;
    Packet p = parse(0x4f, body);
    if (!p) return std::nullopt;
    const auto* output = p.object() + fieldSum(g_f.possess4FB, g_f.scCoO);
    const auto type = get<std::int32_t>(output + g_f.scCoType0);
    const auto count = get<std::uint32_t>(output + g_f.scCoC);
    const auto rows = elements(output + g_f.scCoL, stride, 4096);
    if (!type || !count || !rows) return std::nullopt;
    chat::Output result; result.type = *type; result.successCount = *count;
    for (auto* row : *rows) {
        const auto kind = get<std::int32_t>(row + g_f.scCoLine0);
        const auto key = getString(row + g_f.scCoK);
        const auto params = elements(row + g_f.scCoP, paramStride, 256);
        if (!kind || !key || !params) return std::nullopt;
        chat::OutputLine line{*key, *kind != static_cast<std::int32_t>(g_f.scCoFalse), {}};
        for (auto* at : *params) { auto text = getString(at); if (!text) return std::nullopt; line.params.push_back(std::move(*text)); }
        result.lines.push_back(std::move(line));
    }
    alignas(8) std::byte data[kGameOptionalString]{};
    if (!datasetGuarded(data, output)) return std::nullopt;
    if (data[kGameString] != std::byte{}) {
        result.dataset = gamestring::read(data);
        const bool destroyed = gamestring::destroy(data);
        if (!result.dataset || !destroyed) return std::nullopt;
    }
    return result;
}
std::optional<std::string> readHandshake(protocol::Bytes body)
{
    if (!fieldLayer() || !have(g_f.scHsH, g_f.scHsP, g_f.scHsS)) return std::nullopt;
    Packet p = parse(0x03, body);
    if (!p) return std::nullopt;
    const auto header = getString(p.object() + g_f.scHsH), payload = getString(p.object() + g_f.scHsP), signature = getString(p.object() + g_f.scHsS);
    if (!header || !payload || !signature) return std::nullopt;
    return *header + "." + *payload + "." + *signature;
}
std::optional<Violation> readViolation(protocol::Bytes body)
{
    if (!fieldLayer() || !have(g_f.scVwT, g_f.scVwS, g_f.scVwI, g_f.scVwC)) return std::nullopt;
    Packet p = parse(0x9c, body);
    if (!p) return std::nullopt;
    const auto type = get<std::int32_t>(p.object() + g_f.scVwT), severity = get<std::int32_t>(p.object() + g_f.scVwS), id = get<std::int32_t>(p.object() + g_f.scVwI);
    auto context = getString(p.object() + g_f.scVwC);
    if (!type || !severity || !id || !context) return std::nullopt;
    return Violation{*type, *severity, *id, std::move(*context)};
}

namespace {
bool skinReferenceGuarded(SkinGetterFn getter, const void* shared, const void** reference)
{
    alignas(8) std::byte input[64]{};
    alignas(8) std::byte output[64]{};
    __try {
        g_skinRead.borrow(input, nullptr, nullptr, shared);
        getter(output, input);
        if (*reinterpret_cast<void**>(output + 0x18) || *reinterpret_cast<std::uint8_t*>(output + 0x24) != 4) return false;
        *reference = *reinterpret_cast<const void**>(output);
        return *reference != nullptr;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
bool skinJsonConstructGuarded(void* value)
{
    __try { g_skinRead.constructJson(value, 0); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool skinJsonExportGuarded(void* value, const void* bundle)
{
    __try { g_skinRead.exportJson(value, bundle); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool skinJsonWriteGuarded(const void* value, void* string)
{
    __try { g_skinRead.writeJson(value, string); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
void skinJsonDestroyGuarded(void* value)
{
    __try { g_skinRead.destroyJson(value); }
    __except (memoryException(GetExceptionCode())) {}
}
struct SkinJson {
    alignas(8) std::byte value[16]{};
    alignas(8) std::byte string[32]{};
    bool hasValue = false, hasString = false;
    ~SkinJson()
    {
        if (hasString) gamestring::destroy(string);
        if (hasValue) skinJsonDestroyGuarded(value);
    }
};
bool skinRowField(std::uint32_t field, std::size_t size, std::uint32_t stride)
{
    return field != kMissing && field <= stride && size <= stride - field;
}
}

namespace {
thread_local const wchar_t* t_skinStage = L"";
thread_local std::uint64_t t_skinJsonBytes = 0;
}
std::optional<skin::Skin> skinFromShared(const std::byte* sharedAt)
{
    t_skinStage = L"layout"; t_skinJsonBytes = 0;
    if (!fieldLayer() || !g_skinRead.ready || !memory::isReadable(sharedAt, 2 * sizeof(void*))) return std::nullopt;
    t_skinStage = L"shared skin";
    const auto skin = get<const void*>(sharedAt);
    if (!skin || !*skin || !memory::isReadable(*skin, 1)) return std::nullopt;
    t_skinStage = L"getters";
    const void* bundle[5]{nullptr, nullptr, nullptr, nullptr, sharedAt};
    if (!skinReferenceGuarded(g_skinRead.id, sharedAt, &bundle[0])
        || !skinReferenceGuarded(g_skinRead.image, sharedAt, &bundle[1])
        || !skinReferenceGuarded(g_skinRead.capeId, sharedAt, &bundle[2])
        || !skinReferenceGuarded(g_skinRead.capeImage, sharedAt, &bundle[3])) return std::nullopt;
    for (std::size_t i = 0; i < 4; ++i) if (!memory::isReadable(bundle[i], 1)) return std::nullopt;
    SkinJson json;
    t_skinStage = L"export";
    json.hasValue = skinJsonConstructGuarded(json.value);
    if (!json.hasValue || !skinJsonExportGuarded(json.value, bundle)) return std::nullopt;
    json.hasString = skinJsonWriteGuarded(json.value, json.string);
    if (!json.hasString) return std::nullopt;
    t_skinStage = L"json copy";
    memory::copyGuarded(json.string + 0x10, &t_skinJsonBytes, sizeof t_skinJsonBytes);
    const auto text = gamestring::read(json.string, kMaxSkinJson);
    if (!text) return std::nullopt;
    t_skinStage = L"json parse";
    const auto data = tsukuyomi::Json::parse(*text, nullptr, false);
    if (data.is_discarded()) return std::nullopt;
    t_skinStage = L"skin fields";
    auto out = skin::fromClientData(data);
    if (out) t_skinStage = L"";
    else {
        thread_local std::wstring field;
        field = L"skin fields, " + toUtf16(std::string(skin::clientDataFailure().substr(0, 160)));
        t_skinStage = field.c_str();
    }
    return out;
}

std::optional<std::vector<skin::PlayerListRow>> readPlayerListRows(protocol::Bytes body, std::size_t* skippedRows)
{
    if (skippedRows) *skippedRows = 0;
    if (!fieldLayer() || !have(g_f.possess3FB, g_f.playerListEnd, g_f.possessPLStride, g_f.possessPLKind,
        g_f.possessPLAUUID, g_f.possessPLRUUID, g_f.scPlA, g_f.scPlN, g_f.scPlX, g_f.scPlF, g_f.scPlP, g_f.scPlS)) return std::nullopt;
    const auto stride = g_f.possessPLStride;
    if (!skinRowField(g_f.possessPLKind, 1, stride) || !skinRowField(g_f.possessPLAUUID, sizeof(possess::Uuid), stride)
        || !skinRowField(g_f.possessPLRUUID, sizeof(possess::Uuid), stride) || !skinRowField(g_f.scPlA, sizeof(std::int64_t), stride)
        || !skinRowField(g_f.scPlN, kGameString, stride) || !skinRowField(g_f.scPlX, kGameString, stride)
        || !skinRowField(g_f.scPlF, kGameString, stride) || !skinRowField(g_f.scPlP, sizeof(std::int32_t), stride)
        || !skinRowField(g_f.scPlS, 2 * sizeof(void*), stride)) return std::nullopt;
    Packet packet = parse(0x3f, body);
    if (!packet) return std::nullopt;
    const auto rows = elements(packet.object() + g_f.possess3FB, stride, 4096, packet.object() + g_f.playerListEnd);
    if (!rows) return std::nullopt;
    std::vector<skin::PlayerListRow> result;
    result.reserve(rows->size());
    for (const auto* at : *rows) {
        const auto kind = get<std::uint8_t>(at + g_f.possessPLKind);
        if (!kind || *kind > 1) return std::nullopt;
        skin::PlayerListRow row;
        row.add = *kind == 1;
        const auto uuid = get<possess::Uuid>(at + (row.add ? g_f.possessPLAUUID : g_f.possessPLRUUID));
        if (!uuid) return std::nullopt;
        row.uuid = *uuid;
        if (row.add) {
            const auto unique = get<std::int64_t>(at + g_f.scPlA);
            auto name = getString(at + g_f.scPlN), xuid = getString(at + g_f.scPlX);
            const auto playFab = getString(at + g_f.scPlF);
            const auto platform = get<std::int32_t>(at + g_f.scPlP);
            if (!unique || !name || !xuid || !playFab || !platform) return std::nullopt;
            auto skin = skinFromShared(at + g_f.scPlS);
            if (!skin) {
                if (skippedRows) ++*skippedRows;
                static std::atomic<unsigned> logged{0};
                if (logged.fetch_add(1, std::memory_order_relaxed) < 8)
                    log().warn(L"Bot: cannot read the skin of {} in a player list (stage: {}, json {} bytes); skipped that row",
                               toUtf16(*name), t_skinStage, t_skinJsonBytes);
                continue;
            }
            row.uniqueId = *unique; row.name = std::move(*name); row.xuid = std::move(*xuid); row.skin = std::move(*skin);
        }
        result.push_back(std::move(row));
    }
    return result;
}

std::optional<skin::PlayerSkin> readPlayerSkinPacket(protocol::Bytes body)
{
    if (!fieldLayer() || !have(g_f.scPsB, g_f.scPsS, g_f.scPsN, g_f.scPsO)) return std::nullopt;
    Packet packet = parse(0x5d, body);
    if (!packet) return std::nullopt;
    const auto* payload = packet.object() + g_f.scPsB;
    const auto uuid = get<possess::Uuid>(payload);
    auto skin = skinFromShared(payload + g_f.scPsS);
    auto newName = getString(payload + g_f.scPsN), oldName = getString(payload + g_f.scPsO);
    if (!uuid || !skin || !newName || !oldName) return std::nullopt;
    return skin::PlayerSkin{*uuid, std::move(*skin), std::move(*newName), std::move(*oldName)};
}

std::string transferToGame(const relog::ServerAddress& address, bool reloadWorld)
{
    if (!g_ready || !have(g_f.transferAddress, g_f.transferPort, g_f.transferReload, g_f.transferExtra)) return {};
    Packet p = gamepacket::create(0x55);
    if (!p) return {};
    const auto extra = get<std::uint8_t>(p.object() + g_f.transferExtra);
    if (!extra || *extra != 0) return {};
    if (!net::assignToGameString(p.object() + g_f.transferAddress, address.host) || !put(p.object() + g_f.transferPort, address.port)
        || !put<std::uint8_t>(p.object() + g_f.transferReload, reloadWorld ? 1 : 0)) return {};
    return encode(p, 0);
}
namespace {
bool sharedSkinGuarded(void* out, const void* request)
{
    __try { g_sharedSkin(out, request); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool playerSkinCtorGuarded(void* out, const std::uint8_t* uuid, const void* shared, const std::string* empty)
{
    __try { g_playerSkinCtor(out, uuid, shared, empty, empty); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool releaseSkinGuarded(void* control)
{
    __try {
        auto* const base = static_cast<std::byte*>(control);
        if (_InterlockedDecrement(reinterpret_cast<volatile long*>(base + 8)) != 0) return true;
        auto* const vtable = *static_cast<void***>(control);
        using ReleaseFn = void(__fastcall*)(void*);
        reinterpret_cast<ReleaseFn>(vtable[0])(control);
        if (_InterlockedDecrement(reinterpret_cast<volatile long*>(base + 0xc)) == 0) reinterpret_cast<ReleaseFn>(vtable[1])(control);
        return true;
    } __except (memoryException(GetExceptionCode())) { return false; }
}
bool playerSkinReplaceGuarded(void* out, const void* source)
{
    __try { g_playerSkinDestroy(out); g_playerSkinCopy(out, source); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
bool playerSkinDestroyGuarded(void* payload)
{
    __try { g_playerSkinDestroy(payload); return true; }
    __except (memoryException(GetExceptionCode())) { return false; }
}
void playerSkinFault()
{
    static std::atomic_flag warned = ATOMIC_FLAG_INIT;
    if (!warned.test_and_set()) log().warn(L"Bot: a PlayerSkin game function faulted; incomplete objects are abandoned");
}
}
std::string playerSkinPacket(std::uint8_t sub, const possess::Uuid& uuid, const skin::Skin& skin)
{
    if (!g_ready || !g_playerSkin) return {};
    std::vector<std::uint8_t> request;
    static const auto key = crypto::EcKey::generate(crypto::Curve::P384);
    if (!key) return {};
    try { request = connectionRequest(loginJson(""), clientDataJwt(*key, skin::toClientData(skin))); }
    catch (const std::exception&) { return {}; }
    if (request.empty()) return {};
    void* const raw = makeRequest(g_loginFromString, g_f.loginRequestSize,
        {reinterpret_cast<const char*>(request.data()), request.size()});
    if (!raw) return {};
    void* shared[2]{};
    const bool madeSkin = sharedSkinGuarded(shared, raw);
    const bool destroyedRequest = destroyRequestGuarded(raw);
    if (!madeSkin) { playerSkinFault(); return {}; }
    if (!shared[0] || !shared[1] || !destroyedRequest) {
        if (shared[1] && !releaseSkinGuarded(shared[1])) playerSkinFault();
        if (!destroyedRequest) playerSkinFault();
        return {};
    }
    alignas(16) std::byte payload[0x200]{};
    const std::string empty;
    const bool madePayload = playerSkinCtorGuarded(payload, uuid.data(), shared, &empty);
    const bool released = releaseSkinGuarded(shared[1]);
    if (!madePayload) { playerSkinFault(); return {}; }
    Packet p;
    if (released) p = gamepacket::create(0x5d);
    const bool hadPacket = static_cast<bool>(p);
    bool replaced = false;
    if (p) {
        replaced = playerSkinReplaceGuarded(p.object() + g_f.playerSkinPayload, payload);
        if (!replaced) p.abandon();
    }
    const bool destroyedPayload = playerSkinDestroyGuarded(payload);
    if (!released || !destroyedPayload || (hadPacket && !replaced)) { playerSkinFault(); return {}; }
    if (!replaced) return {};
    return encode(p, sub);
}
std::optional<GameLogin> readLogin(protocol::Bytes body)
{
    if (!loginLayer()) return std::nullopt;
    Packet p = parse(0x01, body);
    if (!p) return std::nullopt;
    const auto version = get<std::int32_t>(p.object() + g_f.loginVersion);
    const auto request = get<std::uintptr_t>(p.object() + g_f.loginRequest);
    if (!version || !request || !*request) return std::nullopt;
    alignas(16) std::byte text[kGameString]{};
    if (!requestToStringGuarded(reinterpret_cast<const void*>(*request), text)) return std::nullopt;
    auto bytes = gamestring::read(text);
    gamestring::destroy(text);
    if (!bytes) return std::nullopt;
    return GameLogin{*version, std::move(*bytes)};
}
std::string disconnectToGame(const std::string& message)
{
    if (!g_ready || !g_disconnectCtor) return {};
    alignas(16) std::byte packet[0x200]{};
    if (!disconnectGuarded(packet, 0, message.c_str())) return {};
    auto body = gamepacket::writeObject(0x05, packet);
    if (!destroyPacketGuarded(packet)) log().warn(L"Bot: destroying a Disconnect packet faulted (its strings are leaked)");
    return body ? withHeader(0x05, *body, 0) : std::string();
}

}

namespace tsukuyomi::bot::gamecodec::detail {
const Fields& fields()
{
    if (fieldLayer()) return g_f;
    static const Fields missing = [] { Fields f; std::memset(&f, 0xff, sizeof f); return f; }();
    return missing;
}
}
