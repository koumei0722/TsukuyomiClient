#include "core/Notice.h"
#include "GameReplayCodec.h"
#include "GameCodecFields.h"
#include "GamePacket.h"
#include "GameString.h"
#include "BotNet.h"
#include "core/Logger.h"
#include "game/GameData.h"
#include "game/GameString.h"
#include "hooks/Detours.h"
#include <Windows.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <limits>

namespace tsukuyomi::bot::gameplayer { void* clientLocalPlayer(void* client); }

namespace tsukuyomi::bot::gamereplay {
namespace {
using namespace replay;
using namespace replay::bedrock;
using gamecodec::detail::fields;
using gamecodec::detail::have;
using gamecodec::detail::kMissing;
struct Unreadable {};
struct NothingToRecord {};
void require(bool ok) { if (!ok) throw Unreadable{}; }
thread_local std::uint64_t t_bytesSize = 0, t_bytesCap = 0;
thread_local bool t_nothingToRecord = false;
constexpr std::uint64_t kMaxPayloadBytes = 64ULL << 20;
std::uint32_t sum(std::uint32_t a, std::uint32_t b)
{
    require(have(a, b) && a <= UINT32_MAX - b);
    return a + b;
}
std::uint32_t relative(std::uint32_t field, std::uint32_t base)
{
    require(have(field, base) && field >= base);
    return field - base;
}
struct View {
    const std::byte* data;
    View at(std::uint32_t offset) const { require(data && have(offset)); return {data + offset}; }
    template<class T> T value(std::uint32_t offset) const {
        const auto out = gamecodec::detail::get<T>(at(offset).data);
        require(out.has_value()); return *out;
    }
    std::string string(std::uint32_t offset) const {
        std::string out;
        require(tsukuyomi::gamestring::read(const_cast<std::byte*>(at(offset).data), out));
        return out;
    }
    Bytes bytes(std::uint32_t offset) const {
        std::string s;
        if (!tsukuyomi::gamestring::readUpTo(const_cast<std::byte*>(at(offset).data), s, kMaxPayloadBytes, &t_bytesSize, &t_bytesCap))
            throw Unreadable{};
        return Bytes(s.begin(), s.end());
    }
    Vec3 vec(std::uint32_t offset) const { return value<Vec3>(offset); }
    Vec3 vec(std::uint32_t x, std::uint32_t y, std::uint32_t z) const { return {value<float>(x), value<float>(y), value<float>(z)}; }
    BlockPos pos(std::uint32_t x, std::uint32_t y, std::uint32_t z) const { return {value<int>(x), value<int>(y), value<int>(z)}; }
    Uuid uuid(std::uint32_t offset) const {
        auto out = value<Uuid>(offset);
        std::reverse(out.begin(), out.begin() + 8); std::reverse(out.begin() + 8, out.end()); return out;
    }
    std::vector<View> rows(std::uint32_t offset, std::uint32_t stride) const {
        require(have(stride) && stride != 0);
        const auto range = value<std::array<std::uintptr_t, 3>>(offset);
        require(range[1] >= range[0] && range[2] >= range[1] && (range[1] - range[0]) % stride == 0);
        require(range[0] || (!range[1] && !range[2]));
        std::vector<View> out;
        for (auto p = range[0]; p < range[1]; p += stride) out.push_back({reinterpret_cast<const std::byte*>(p)});
        return out;
    }
};
void warn(std::uint16_t id, const wchar_t* stage = L"", std::size_t size = 0)
{
    notice::failCounted("Replay.packetRead", "Replay: an unreadable packet or item was omitted");
    static std::atomic<unsigned> logs{0};
    if (logs.fetch_add(1, std::memory_order_relaxed) < 32)
        log().warn(L"Replay: cannot read packet {:#x}{}{} ({} bytes); the replay / terrain cache ignores that packet", id,
                   *stage ? L": " : L"", stage, size);
}
using gamecodec::detail::functionStart;
void* callTarget(Site id, std::uint32_t offset)
{
    auto* site = net::site(id); std::int32_t delta = 0;
    return site && memory::copyGuarded(site + offset, &delta, sizeof delta) ? site + offset + 4 + delta : nullptr;
}
bool tagStringGuarded(void* fn, void* out, const void* tag)
{
    __try { reinterpret_cast<void*(__fastcall*)(void*, const void*)>(fn)(out, tag); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
struct TagString {
    alignas(8) std::byte bytes[32]{};
    bool constructed = false;
    ~TagString() {
        if (constructed && !tsukuyomi::gamestring::release(bytes)) gamestring::destroy(bytes);
    }
};
std::optional<Bytes> tagBytes(const void* tag)
{
    auto* fn = functionStart(net::site(Site::FieldRpNbtStringFn));
    require(fn != nullptr);
    TagString out;
    require(tagStringGuarded(fn, out.bytes, tag));
    out.constructed = true;
    std::string bytes;
    const bool copied = tsukuyomi::gamestring::read(out.bytes, bytes);
    if (!copied) {
        static std::atomic_flag told = ATOMIC_FLAG_INIT;
        if (!told.test_and_set()) log().warn(L"Replay: cannot copy NBT (limit 0x100000); that item is omitted");
        notice::failOnce("Replay.itemNbt", L"Replay: item NBT could not be copied; item omitted", "Replay: an item was omitted because its NBT could not be read");
        throw Unreadable{};
    }
    return Bytes(bytes.begin(), bytes.end());
}
std::optional<Nbt> tagNbt(const void* tag)
{
    const auto bytes = tagBytes(tag); if (!bytes) return std::nullopt;
    std::size_t used = 0; auto nbt = readNetworkNbt(*bytes, used);
    require(nbt.has_value() && used == bytes->size()); return nbt;
}
bool virtualValueGuarded(const void* object, std::uint32_t slot, std::uint16_t* out)
{
    __try {
        auto* fn = *reinterpret_cast<void* const*>(*static_cast<const std::byte* const*>(object) + slot);
        *out = reinterpret_cast<std::uint16_t(__fastcall*)(const void*)>(fn)(object); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool registryGuarded(void* player, std::uint32_t slot, void** out)
{
    __try {
        auto* fn = *reinterpret_cast<void**>(*static_cast<std::byte**>(player) + slot);
        *out = reinterpret_cast<void*(__fastcall*)(void*)>(fn)(player); return *out != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool restoreGuarded(void* fn, void* descriptor, void* stack, void* registry)
{
    __try { reinterpret_cast<void*(__fastcall*)(void*, void*, void*)>(fn)(descriptor, stack, registry); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool destroyStackGuarded(void* stack)
{
    __try {
        auto* fn = (*static_cast<void***>(stack))[0];
        reinterpret_cast<void*(__fastcall*)(void*, unsigned)>(fn)(stack, 0); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
ItemInstance stackItem(const void* stack)
{
    const auto& f = fields(); View v{static_cast<const std::byte*>(stack)};
    ItemInstance out; out.count = v.value<std::uint8_t>(f.rpItemCount);
    if (!out.count) return out;
    const auto weak = v.value<const std::byte*>(f.rpItemWeak);
    require(weak != nullptr);
    const auto item = View{weak}.value<const std::byte*>(0);
    require(item != nullptr);
    out.networkId = View{item}.value<std::int16_t>(f.rpItemId);
    out.metadata = v.value<std::uint16_t>(f.rpItemAux);
    if (const auto* tag = v.value<const void*>(f.rpItemTag)) out.userData = tagNbt(tag);
    return out;
}
void* localPlayer()
{
    auto& data = GameData::instance();
    if (void* player = data.player()) return player;
    data.adoptLocalPlayer(gameplayer::clientLocalPlayer(hooks::gameClientInstance()));
    return data.player();
}
ItemInstance descriptorItem(View descriptor)
{
    void* player = localPlayer();
    require(player != nullptr);
    const auto& f = fields();
    require(have(f.rpItemRegslot, f.rpItemLevel, f.rpItemSize) && f.rpItemSize != 0 && f.rpItemRegslot % 8 == 0);
    void* level = View{static_cast<const std::byte*>(player)}.value<void*>(f.rpItemLevel); require(level != nullptr);
    void* registry = nullptr; require(registryGuarded(level, f.rpItemRegslot, &registry));
    auto* fn = callTarget(Site::FieldRpItemRestoreFn, 0x10);
    require(fn != nullptr);
    std::vector<std::max_align_t> storage((f.rpItemSize + sizeof(std::max_align_t) - 1) / sizeof(std::max_align_t));
    require(restoreGuarded(fn, const_cast<std::byte*>(descriptor.data), storage.data(), registry));
    struct StackOwner { void* stack; ~StackOwner() { destroyStackGuarded(stack); } } owner{storage.data()};
    auto out = stackItem(storage.data());
    out.blockRuntimeId = descriptor.value<std::uint32_t>(f.rpDescBlock);
    return out;
}
Metadata metadata(View packet, std::uint32_t offset)
{
    const auto& f = fields();
    require(have(f.rpDiIdSlot, f.rpDiTypeSlot));
    Metadata out;
    for (auto row : packet.rows(offset, sizeof(void*))) {
        View item{row.value<const std::byte*>(0)};
        std::uint16_t id = 0, type = 0;
        require(item.data && virtualValueGuarded(item.data, f.rpDiIdSlot, &id) && virtualValueGuarded(item.data, f.rpDiTypeSlot, &type));
        switch (static_cast<std::uint8_t>(type)) {
        case 0: out[id] = item.value<std::uint8_t>(f.rpDiByte); break;
        case 1: out[id] = item.value<std::int16_t>(f.rpDiShort); break;
        case 2: out[id] = item.value<std::int32_t>(f.rpDiInt); break;
        case 3: out[id] = item.value<float>(f.rpDiFloat); break;
        case 4: out[id] = item.string(f.rpDiString); break;
        case 5: if (auto nbt = tagNbt(item.at(f.rpDiTag).data)) out[id] = std::move(*nbt); break;
        case 6: out[id] = item.value<BlockPos>(f.rpDiPos); break;
        case 7: out[id] = item.value<std::int64_t>(f.rpDiInt64); break;
        case 8: out[id] = item.vec(f.rpDiVec3); break;
        default: throw Unreadable{};
        }
    }
    return out;
}
EntityLink link(View row)
{
    const auto& f = fields();
    return {row.value<std::int64_t>(relative(f.rpLk1, f.rpLkBase)), row.value<std::int64_t>(relative(f.rpLk2, f.rpLkBase)),
        row.value<std::uint8_t>(relative(f.rpLkT, f.rpLkBase)), row.value<bool>(relative(f.rpLkI, f.rpLkBase)),
        row.value<bool>(relative(f.rpLkR, f.rpLkBase)), row.value<float>(relative(f.rpLkV, f.rpLkBase))};
}
std::vector<EntityLink> links(View packet, std::uint32_t offset)
{
    const auto& f = fields();
    std::vector<EntityLink> out;
    for (auto row : packet.rows(offset, f.rpLkStride)) out.push_back(link(row));
    return out;
}
ContainerName container(View v)
{
    const auto& f = fields(); ContainerName out; out.id = v.value<std::uint8_t>(0);
    if (v.value<bool>(relative(f.rpIcDhas, f.rpIcCid))) out.dynamicId = v.value<std::uint32_t>(relative(f.rpIcDid, f.rpIcCid));
    return out;
}
bool soundNodeGuarded(std::int32_t id, const void** out)
{
    __try {
        auto* const mask = static_cast<const std::uint64_t*>(callTarget(Site::FieldRpSndMap, 3));
        auto* const buckets = static_cast<const std::byte* const*>(callTarget(Site::FieldRpSndMap, 0xd));
        auto* const end = static_cast<const void* const*>(callTarget(Site::FieldRpSndMapHead, 0x1d));
        if (!mask || !buckets || !end || !*buckets || !*end) return false;
        std::uint64_t hash = 0xcbf29ce484222325ull;
        for (int i = 0; i < 4; ++i) hash = (hash ^ ((static_cast<std::uint32_t>(id) >> (8 * i)) & 0xff)) * 0x100000001b3ull;
        const auto* const bucket = *buckets + (hash & *mask) * 16;
        const void* const first = *reinterpret_cast<const void* const*>(bucket);
        const auto* node = *reinterpret_cast<const std::byte* const*>(bucket + 8);
        *out = nullptr;
        for (int guard = 0; node && node != *end && guard < 4096; ++guard) {
            if (*reinterpret_cast<const std::int32_t*>(node + 0x10) == id) { *out = node + 0x18; return true; }
            if (node == first) break;
            node = *reinterpret_cast<const std::byte* const*>(node + 8);
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
std::string soundName(std::int32_t id)
{
    require(have(fields().rpSndUndefined) && static_cast<std::uint32_t>(id) != fields().rpSndUndefined);
    const void* name = nullptr;
    require(soundNodeGuarded(id, &name) && name != nullptr);
    std::string out; require(tsukuyomi::gamestring::read(const_cast<void*>(name), out) && !out.empty());
    return out;
}
float angle(View v, std::uint32_t offset) { return v.value<std::uint8_t>(offset) * (360.0f / 256.0f); }
gamepacket::Packet read(std::uint16_t id, std::span<const std::uint8_t> body)
{
    (void)fields();
    auto packet = gamepacket::create(id);
    require(packet && gamepacket::read(packet, body)); return packet;
}
Packet packetValue(std::uint16_t id, View p)
{
    const auto& f = fields();
    switch (id) {
    case 0x09: {
        Text x; x.needsTranslation = p.value<bool>(f.rpTxL);
        const auto body = p.at(sum(f.rpTxB, f.rpTxV)); x.type = body.value<std::uint8_t>(f.rpTxItype);
        require(x.type <= 11);
        switch (p.value<std::uint8_t>(f.rpTxK)) {
        case 0: x.message = body.string(f.rpTxM0); break;
        case 1: x.source = body.string(f.rpTxA); x.message = body.string(f.rpTxM1); break;
        case 2: x.message = body.string(f.rpTxM2); for (auto row : body.rows(f.rpTxParam, 32)) x.parameters.push_back(row.string(0)); break;
        default: throw Unreadable{};
        } return x;
    }
    case 0x0a: return SetTime{p.value<int>(f.rpTime)};
    case 0x0b: return StartGameHead{p.value<std::int64_t>(sum(f.startPayload, f.startUnique)), p.value<std::uint64_t>(sum(f.startPayload, f.startRuntime)), p.value<int>(f.scSgM)};
    case 0x0c: {
        AddPlayer x; x.uuid = p.uuid(f.possessCB); x.name = p.string(f.scApN); x.runtimeId = p.value<std::uint64_t>(f.addPlayerRuntime); x.uniqueId = p.value<std::int64_t>(f.addPlayerAbility);
        x.position = p.vec(f.rpApPos); x.velocity = p.vec(f.rpApVel); const auto rot = sum(f.possessCB, f.rpApRot);
        x.pitch = p.value<float>(rot); x.yaw = p.value<float>(sum(rot, 4)); x.headYaw = p.value<float>(sum(f.possessCB, f.rpApHead));
        x.heldItem = descriptorItem(p.at(f.rpApItem)); x.gameMode = p.value<int>(sum(f.possessCB, f.rpApMode));
        x.metadata = metadata(p, sum(f.possessCB, f.rpApMeta)); x.links = links(p, f.rpApLinks); return x;
    }
    case 0x0d: {
        AddActor x; x.uniqueId = p.value<std::int64_t>(f.possessDB); x.runtimeId = p.value<std::uint64_t>(f.addActorRuntime); x.type = p.string(sum(f.possessDB, f.rpAaT));
        x.position = p.vec(f.rpAaP2); x.velocity = p.vec(f.rpAaV2); x.pitch = p.value<float>(f.rpAaRot2); x.yaw = p.value<float>(sum(f.rpAaRot2, 4));
        x.headYaw = p.value<float>(f.rpAaH2); x.bodyYaw = p.value<float>(f.rpAaBy2);
        for (auto row : p.rows(sum(f.possessDB, f.rpAaA), f.rpAtSt)) x.attributes.push_back({row.string(f.rpAtN),row.value<float>(f.rpAtVal),row.value<float>(f.rpAtMin),row.value<float>(f.rpAtMax),0});
        x.metadata = metadata(p, sum(f.possessDB, f.rpAaM)); x.links = links(p, sum(f.possessDB, f.rpAaL)); return x;
    }
    case 0x0e: return RemoveActor{p.value<std::int64_t>(f.possessEH)};
    case 0x0f: return AddItemActor{p.value<std::int64_t>(f.possessFU),p.value<std::uint64_t>(f.possessFR),descriptorItem(p.at(f.rpAiItem)),p.vec(f.rpAiPos),p.vec(f.rpAiVel),metadata(p,f.rpAiMeta),p.value<bool>(f.rpAiFish)};
    case 0x11: return TakeItemActor{p.value<std::uint64_t>(f.possess11H1),p.value<std::uint64_t>(f.possess11H2)};
    case 0x12: return MoveActorAbsolute{p.value<std::uint64_t>(f.possess12ID),p.value<std::uint8_t>(f.rpMaF),p.vec(f.rpMaP,f.rpMaY,f.rpMaZ),angle(p,f.rpMaRx),angle(p,f.rpMaRy),angle(p,f.rpMaRh)};
    case 0x13: return MovePlayer{p.value<std::uint64_t>(f.moveRuntime),p.vec(f.movePosition),p.value<float>(f.moveRotation),p.value<float>(sum(f.moveRotation,4)),p.value<float>(sum(f.moveRuntime,f.rpMpH)),p.value<std::uint8_t>(f.moveMode),p.value<bool>(f.moveOnGround),p.value<std::uint64_t>(f.rpMpR),p.value<std::uint64_t>(sum(f.moveRuntime,f.rpMpT))};
    case 0x19: return LevelEvent{p.value<int>(f.rpLeT),p.vec(f.rpLeX,f.rpLeY,f.rpLeZ),p.value<int>(f.rpLeD)};
    case 0x1a: return BlockEvent{p.pos(f.rpBeX,f.rpBeY,f.rpBeZ),p.value<int>(f.rpBeType),p.value<int>(f.rpBeData)};
    case 0x1b: {
        ActorEvent x{p.value<std::uint64_t>(f.possess1BH),p.value<std::uint8_t>(f.rpAeType),p.value<int>(f.rpAeData),{}};
        if (p.value<bool>(f.rpAeHas)) x.fireAt = p.vec(f.rpAeFx,f.rpAeFy,f.rpAeFz); return x;
    }
    case 0x1c: {
        MobEffect x{p.value<std::uint64_t>(f.possess1CH),p.value<std::uint8_t>(f.rpMeOp),p.value<int>(f.rpMeId),p.value<int>(f.rpMeAmp),p.value<bool>(f.rpMePart),p.value<int>(f.rpMeDuration),p.value<std::uint64_t>(f.rpMeTick),p.value<bool>(f.rpMeAmbient)};
        require(x.operation <= 3); return x;
    }
    case 0x1d: {
        UpdateAttributes x; x.runtimeId = p.value<std::uint64_t>(f.possess1DID); x.tick = p.value<std::uint64_t>(f.rpUaTick);
        for (auto row : p.rows(f.rpUaVec,f.rpUalStride)) {
            require(row.value<std::uint8_t>(sum(f.rpUalName, 0x20)) == 0);
            x.attributes.push_back({row.string(f.rpUalName),row.value<float>(f.rpUalValue),row.value<float>(f.rpUalMin),row.value<float>(f.rpUalMax),row.value<float>(f.rpUalDefault)});
        }
        return x;
    }
    case 0x1f: return MobEquipment{p.value<std::uint64_t>(f.mobRuntime),descriptorItem(p.at(sum(f.mobRuntime,f.rpEqItem))),p.value<std::uint8_t>(f.mobSlot),p.value<std::uint8_t>(f.mobHotbar),p.value<std::uint8_t>(f.mobWindow)};
    case 0x20: return MobArmourEquipment{p.value<std::uint64_t>(f.possess20ID),descriptorItem(p.at(f.rpArmHelmet)),descriptorItem(p.at(f.rpArmChest)),descriptorItem(p.at(f.rpArmLegs)),descriptorItem(p.at(f.rpArmBoots)),descriptorItem(p.at(f.rpArmBody))};
    case 0x27: return SetActorData{p.value<std::uint64_t>(f.possess27B),metadata(p,f.rpAdM),p.value<std::uint64_t>(sum(f.possess27B,f.rpAdT))};
    case 0x29: return SetActorLink{link(p.at(f.rpLkBase))};
    case 0x2a: return SetHealth{p.value<int>(f.rpHealth)};
    case 0x2c: {
        Animate x; x.runtimeId = p.value<std::uint64_t>(f.possess2CB); x.action = p.value<std::uint8_t>(f.rpAnAction); x.data = p.value<float>(sum(f.possess2CB,f.rpAnData)); x.hand = p.value<std::uint8_t>(f.rpAnHand);
        require(x.action == 0 || x.action == 1 || x.action == 3 || x.action == 4 || x.action == 5);
        constexpr const char* sources[] = {"none","build","mine","interact","attack","useitem","throwitem","dropitem","event"};
        if (p.value<bool>(f.rpAnSourceHas)) { const auto source = p.value<std::uint8_t>(f.rpAnSource); require(source < std::size(sources)); x.source = sources[source]; } return x;
    }
    case 0x30: return PlayerHotBar{p.value<std::uint32_t>(f.hotbarSlot),p.value<std::uint8_t>(f.hotbarWindow),p.value<bool>(f.hotbarSelect)};
    case 0x31: {
        InventoryContent x; x.window = static_cast<std::uint32_t>(p.value<std::int8_t>(f.rpIcWindow)); x.container = container(p.at(f.rpIcCid)); x.storage = descriptorItem(p.at(f.rpIcStorage));
        for (auto row : p.rows(f.rpIcVec,f.rpIcStride)) x.items.push_back(descriptorItem(row)); return x;
    }
    case 0x32: {
        InventorySlot x; x.window = static_cast<std::uint32_t>(p.value<std::int8_t>(f.slotWindow)); x.slot = p.value<std::uint32_t>(f.slotIndex);
        if (p.value<bool>(f.rpIsChas)) x.container = container(p.at(sum(f.slotWindow,f.rpIsContainer)));
        const auto storage = p.at(sum(f.slotWindow,f.rpIsStorage)); if (storage.value<bool>(f.rpIsShas)) x.storage = descriptorItem(storage);
        x.item = descriptorItem(p.at(f.slotDescriptor)); return x;
    }
    case 0x38: {
        auto nbt = tagNbt(p.at(f.tcBaN).data); require(nbt.has_value()); return BlockActorData{p.pos(f.tcBaX,f.tcBaY,f.tcBaZ),std::move(*nbt)};
    }
    case 0x3d: {
        ChangeDimension x{p.value<int>(f.dimensionId),p.vec(f.dimensionPosition),p.value<bool>(f.dimensionRespawn),{}};
        if (p.value<bool>(f.dimensionHasScreen)) x.loadingScreen = p.value<std::uint32_t>(f.dimensionScreen); return x;
    }
    case 0x3e: return SetPlayerGameType{p.value<int>(f.rpGamemode)};
    case 0x3f: {
        PlayerList x;
        for (auto row : p.rows(f.possess3FB,f.possessPLStride)) {
            const auto kind = row.value<std::uint8_t>(f.possessPLKind); require(kind <= 1);
            PlayerListEntry entry; entry.add = kind == 1; entry.uuid = row.uuid(entry.add ? f.possessPLAUUID : f.possessPLRUUID);
            if (entry.add) { entry.uniqueId = row.value<std::int64_t>(f.scPlA); entry.name = row.string(f.scPlN); entry.xuid = row.string(f.scPlX); entry.buildPlatform = row.value<int>(f.scPlP); }
            x.entries.push_back(std::move(entry));
        } return x;
    }
    case 0x4a: {
        BossEvent x; x.uniqueId = p.value<std::int64_t>(f.possess4AB); x.type = p.value<std::uint8_t>(sum(f.possess4AB,f.rpBossType));
        const auto name = p.at(f.rpBossName); x.title = name.string(0); if (name.value<bool>(f.rpFnameHas)) x.filteredTitle = name.string(f.rpFnameValue);
        x.health = p.value<float>(sum(f.possess4AB,f.rpBossHealth)); x.colour = p.value<std::uint8_t>(sum(f.possess4AB,f.rpBossColour)); x.overlay = p.value<std::uint8_t>(sum(f.possess4AB,f.rpBossOverlay)); return x;
    }
    case 0x56: {
        const auto pos = p.pos(f.rpPsX,f.rpPsY,f.rpPsZ); return PlaySound{p.string(f.rpPsName),{pos.x/8.0f,pos.y/8.0f,pos.z/8.0f},p.value<float>(f.rpPsVolume),p.value<float>(f.rpPsPitch)};
    }
    case 0x58: return SetTitle{p.value<int>(f.rpStAction),p.string(f.rpStText),p.value<int>(f.rpStIn),p.value<int>(f.rpStStay),p.value<int>(f.rpStOut)};
    case 0x6f: {
        MoveActorDelta x; x.runtimeId = p.value<std::uint64_t>(f.possess6FH); x.tick = p.value<std::uint64_t>(f.rpMdT);
        const unsigned flags = p.value<std::uint8_t>(f.rpMdF0) | (unsigned(p.value<std::uint8_t>(f.rpMdF1)) << 8);
        const auto base = p.at(f.possess6FH);
        require(have(f.rpMdBitX,f.rpMdBitY,f.rpMdBitZ,f.rpMdBitPitch,f.rpMdBitYaw,f.rpMdBitHead,f.rpMdGround,f.rpMdGshift) && f.rpMdGshift < 16);
        if (flags & f.rpMdBitX) x.x = base.value<float>(f.rpMdX); if (flags & f.rpMdBitY) x.y = base.value<float>(f.rpMdY); if (flags & f.rpMdBitZ) x.z = base.value<float>(f.rpMdZ);
        if (flags & f.rpMdBitPitch) x.pitch = angle(base,f.rpMdP); if (flags & f.rpMdBitYaw) x.yaw = angle(base,f.rpMdR); if (flags & f.rpMdBitHead) x.headYaw = angle(base,f.rpMdH);
        x.onGround = (flags & (f.rpMdGround << f.rpMdGshift)) != 0; return x;
    }
    case 0x76: return SpawnParticleEffect{p.value<std::uint8_t>(f.rpSpDim),p.value<std::int64_t>(f.rpSpUid),p.vec(f.rpSpX,f.rpSpY,f.rpSpZ),p.string(f.rpSpName)};
    case 0x7b: {
        const auto kind = p.value<std::uint8_t>(f.rpLsKind);
        std::string sound;
        if (kind == 0) throw NothingToRecord{};
        if (have(f.rpSndNameKind) && kind == f.rpSndNameKind) sound = p.string(f.rpLsSound);
        else if (have(f.rpSndIdKind) && kind == f.rpSndIdKind) {
            const auto id = p.value<std::int32_t>(f.rpLsSound);
            if (have(f.rpSndUndefined) && static_cast<std::uint32_t>(id) == f.rpSndUndefined) throw NothingToRecord{};
            sound = soundName(id);
        }
        else throw Unreadable{};
        LevelSoundEvent x{std::move(sound),p.vec(f.rpLsX,f.rpLsY,f.rpLsZ),p.value<int>(f.rpLsData),p.string(f.rpLsEntity),p.value<bool>(f.rpLsBaby),p.value<bool>(f.rpLsGlobal),p.value<std::int64_t>(f.rpLsUid),{}};
        if (p.value<bool>(f.rpLsHas)) x.fireAt = p.vec(f.rpLsFx,f.rpLsFy,f.rpLsFz); return x;
    }
    case 0x90: {
        const auto base = p.at(f.possess90B); PlayerAuthInputHead x{base.value<float>(f.scPaPitch0),base.value<float>(f.scPaY),base.vec(f.scPaP),base.value<float>(f.rpPaHead),{}};
        const auto bits = base.value<std::array<std::uint64_t,2>>(f.rpPaFlags);
        for (int i = 0; i < 66; ++i) if (bits[i >> 6] & (std::uint64_t{1} << (i & 63))) x.flags.push_back(i); return x;
    }
    case 0x97: return UpdatePlayerGameType{p.value<int>(f.rpUgMode),p.value<std::int64_t>(f.possess97U),p.value<std::uint64_t>(f.possess97T)};
    case 0xa2: {
        ItemRegistry x; for (auto row : p.rows(f.rpRegVec,sum(f.rpRegStride,f.rpRegStrideHead))) x.items.emplace_back(row.value<std::int16_t>(f.rpRegId),row.string(sum(f.rpRegRow0,f.rpRegName))); return x;
    }
    default: throw Unreadable{};
    }
}
template<class F> auto terrain(std::uint16_t id, std::span<const std::uint8_t> body, F convert) -> std::optional<decltype(convert(View{}))>
{
    gamepacket::Packet p;
    try { p = read(id,body); }
    catch (...) { warn(id, L"the game's read refused it", body.size()); return std::nullopt; }
    t_bytesSize = t_bytesCap = 0;
    try { return convert(View{p.object()}); }
    catch (const NothingToRecord&) { t_nothingToRecord = true; return std::nullopt; }
    catch (...) {
        if (t_bytesCap > kMaxPayloadBytes || t_bytesSize > t_bytesCap) {
            static std::atomic<unsigned> said{0};
            if (said.fetch_add(1, std::memory_order_relaxed) < 8)
                log().warn(L"Replay: packet {:#x} has a payload of {} bytes (capacity {}) that was not read", id, t_bytesSize, t_bytesCap);
        }
        warn(id, L"a field of the read packet was unreadable", body.size()); return std::nullopt;
    }
}
}
std::optional<replay::bedrock::Packet> parse(std::uint16_t id, std::span<const std::uint8_t> body, bool sent, bool* nothing)
{
    if (nothing) *nothing = false;
    if (!replay::bedrock::wanted(id,sent)) return std::nullopt;
    t_nothingToRecord = false;
    auto packet = terrain(id,body,[id](View p) { return packetValue(id,p); });
    if (nothing) *nothing = !packet && t_nothingToRecord;
    return packet;
}
StackKey stackKey(const void* stack)
{
    try {
        if (!stack) return {};
        const auto& f = fields(); View v{static_cast<const std::byte*>(stack)};
        StackKey key; key.valid = true; key.count = v.value<std::uint8_t>(f.rpItemCount);
        if (!key.count) return key;
        const auto weak = v.value<const std::byte*>(f.rpItemWeak); require(weak != nullptr);
        key.item = View{weak}.value<const void*>(0); key.aux = v.value<std::uint16_t>(f.rpItemAux); key.tag = v.value<const void*>(f.rpItemTag);
        return key;
    } catch (...) { return {}; }
}
std::optional<ItemInstance> itemFromStack(const void* stack)
{
    try { require(stack != nullptr); return stackItem(stack); } catch (...) { warn(0x32); return std::nullopt; }
}
std::optional<LevelChunkData> readLevelChunk(std::span<const std::uint8_t> body)
{
    return terrain(0x3a,body,[](View p) {
        const auto& f = fields(); const auto base = p.at(f.scLcB); LevelChunkData x;
        x.x = base.value<int>(0); x.z = base.value<int>(f.scLcZ); x.dim = base.value<int>(f.scLcD); x.count = base.value<std::uint32_t>(f.tcLcN);
        if (p.value<bool>(f.chunkHasLimit)) x.limit = p.value<int>(f.chunkLimit);
        x.cache = p.value<bool>(f.tcLcC2); x.biomeUpdate = p.value<bool>(f.tcLcU2);
        require(have(f.chunkBlobShift) && f.chunkBlobShift < 31);
        const auto stride = 1u << f.chunkBlobShift; require(stride >= sizeof(std::uint64_t));
        for (auto row : p.rows(f.chunkBlobs,stride)) x.blobs.push_back(row.value<std::uint64_t>(0));
        x.payload = base.bytes(f.tcLcS); return x;
    });
}
std::optional<SubChunkData> readSubChunk(std::span<const std::uint8_t> body)
{
    return terrain(0xae,body,[](View p) {
        const auto& f = fields(); SubChunkData x; x.cache = p.value<bool>(f.tcScC); x.dim = p.value<int>(sum(f.tcScB,f.tcScD));
        x.x = p.value<int>(f.tcScX); x.y = p.value<int>(f.tcScY); x.z = p.value<int>(f.tcScZ);
        for (auto row : p.rows(sum(f.tcScB,f.tcScV),f.tcScSt)) {
            SubChunkEntry e; e.dx = row.value<std::int8_t>(f.tcScDx); e.dy = row.value<std::int8_t>(f.tcScDy); e.dz = row.value<std::int8_t>(f.tcScDz); e.result = row.value<std::uint8_t>(f.tcScR);
            e.hasPayload = row.value<bool>(f.tcScShas2);
            if (e.hasPayload) e.payload = row.bytes(f.tcScS);
            if (row.value<bool>(f.tcScIh)) e.blob = row.value<std::uint64_t>(f.tcScId);
            x.entries.push_back(std::move(e));
        } return x;
    });
}
std::optional<std::vector<TerrainBlob>> readBlobs(std::span<const std::uint8_t> body)
{
    return terrain(0x88,body,[](View p) {
        const auto& f = fields(); std::vector<TerrainBlob> out;
        require(have(f.scBmB,f.scBmE) && f.scBmE == sum(f.scBmB,8));
        for (auto row : p.rows(f.scBmB,f.scBmSt)) out.push_back({row.value<std::uint64_t>(f.scBmId0),row.bytes(f.scBmS)}); return out;
    });
}
std::optional<TerrainUpdate> readUpdateBlock(std::span<const std::uint8_t> body)
{
    return terrain(0x15,body,[](View p) { const auto& f = fields(); const auto pos = p.pos(f.tcUbX,f.tcUbY,f.tcUbZ); return TerrainUpdate{pos.x,pos.y,pos.z,p.value<std::uint32_t>(f.tcUbR),p.value<std::uint32_t>(f.tcUbL)}; });
}
std::optional<std::vector<TerrainUpdate>> readUpdateSubChunkBlocks(std::span<const std::uint8_t> body)
{
    return terrain(0xac,body,[](View p) {
        const auto& f = fields(); std::vector<TerrainUpdate> out;
        const std::uint32_t vectors[] = {f.tcUsV0,f.tcUsV1};
        for (std::uint32_t layer = 0; layer < 2; ++layer) for (auto row : p.rows(vectors[layer],f.tcUsSt)) {
            const auto pos = row.pos(f.tcUsRx,f.tcUsRy,f.tcUsRz); out.push_back({pos.x,pos.y,pos.z,row.value<std::uint32_t>(f.tcUsRi),layer});
        } return out;
    });
}
std::optional<PublisherData> readPublisher(std::span<const std::uint8_t> body)
{
    return terrain(0x79,body,[](View p) { const auto& f = fields(); return PublisherData{p.value<int>(f.scNpX),p.value<int>(f.scNpZ),p.value<std::uint32_t>(f.scNpR)}; });
}
std::optional<BlockActor> readBlockActorData(std::span<const std::uint8_t> body)
{
    return terrain(0x38,body,[](View p) { const auto& f = fields(); auto bytes = tagBytes(p.at(f.tcBaN).data); require(bytes.has_value()); return BlockActor{p.pos(f.tcBaX,f.tcBaY,f.tcBaZ),std::move(*bytes)}; });
}
std::optional<BlockPos> readUpdateBlockSynced(std::span<const std::uint8_t> body)
{
    return terrain(0x6e,body,[](View p) { const auto& f = fields(); return p.pos(f.tcSyX,f.tcSyY,f.tcSyZ); });
}
std::optional<BlockEvent> readBlockEvent(std::span<const std::uint8_t> body)
{
    return terrain(0x1a,body,[](View p) { const auto& f = fields(); return BlockEvent{p.pos(f.rpBeX,f.rpBeY,f.rpBeZ),p.value<int>(f.rpBeType),p.value<int>(f.rpBeData)}; });
}
std::size_t subChunkToGame(std::span<const std::uint8_t> sample, int dimension, int x, int z, std::span<const SubChunkSection> sections, std::string& out)
{
    const wchar_t* stage = L"the sample";
    try {
        require(!sections.empty());
        const auto& f = fields(); auto p = read(0xae, sample); View v{p.object()};
        stage = L"the sample rows";
        const auto rows = v.rows(sum(f.tcScB, f.tcScV), f.tcScSt);
        if (rows.empty()) return 0;
        for (const auto& row : rows)
            if (!row.value<bool>(f.tcScShas2) || row.value<std::uint8_t>(f.tcScR) != rows[0].value<std::uint8_t>(f.tcScR)) return 0;
        const auto put = [](std::byte* at, auto value) { require(memory::writeGuarded(at, &value, sizeof value)); };
        auto* const o = p.object();
        stage = L"filling the saved sections";
        const int y = sections[0].y;
        put(o + f.tcScC, false); put(o + sum(f.tcScB, f.tcScD), dimension);
        put(o + f.tcScX, x); put(o + f.tcScY, y); put(o + f.tcScZ, z);
        const std::size_t used = (std::min)(rows.size(), sections.size());
        for (std::size_t i = 0; i < rows.size(); ++i) {
            const auto& section = sections[i % used];
            const int dy = section.y - y; require(dy >= -128 && dy <= 127);
            auto* const r = const_cast<std::byte*>(rows[i].data);
            put(r + f.tcScDx, std::int8_t{0}); put(r + f.tcScDy, static_cast<std::int8_t>(dy)); put(r + f.tcScDz, std::int8_t{0});
            require(tsukuyomi::gamestring::assign(r + f.tcScS, section.payload));
            put(r + f.tcScIh, false);
        }
        stage = L"the game's write";
        const auto body = gamepacket::write(p); require(body.has_value());
        out.clear(); protocol::writeVarUInt32(out, protocol::header(0xae, 0, 0)); out += *body;
        return used;
    } catch (...) { warn(0xae, stage, sample.size()); return 0; }
}
std::string levelChunkToGame(int x, int z, int dimension, std::uint32_t count, std::string_view payload)
{
    try {
        const auto& f = fields(); auto p = gamepacket::create(0x3a); require(bool(p));
        const auto put = [&](std::uint32_t offset, auto value) { require(have(offset) && memory::writeGuarded(p.object() + offset,&value,sizeof value)); };
        put(f.scLcB,x); put(sum(f.scLcB,f.scLcZ),z); put(sum(f.scLcB,f.scLcD),dimension); put(sum(f.scLcB,f.tcLcN),count);
        require(tsukuyomi::gamestring::assign(p.object() + sum(f.scLcB,f.tcLcS),payload));
        const auto body = gamepacket::write(p); require(body.has_value()); std::string out;
        protocol::writeVarUInt32(out,protocol::header(0x3a,0,0)); out += *body; return out;
    } catch (...) { warn(0x3a); return {}; }
}
}
