#pragma once
#include "BotCodec.h"
#include "Relog.h"
#include "Possess.h"
#include "Skin.h"
#include "ChatPacket.h"
#include <cstddef>
#include <functional>

namespace tsukuyomi::bot::gamecodec {

bool initialize();
BotCodec* instance();

bool inventoryViewAvailable();
std::string containerCloseToGame(std::uint8_t window, std::uint8_t type, bool serverInitiated);
std::string inventorySlotToGame(std::uint8_t window, std::uint32_t slot, const Item& item);
Item itemFromStack(const void* stack);
std::string stackFailureToGame(std::span<const std::int32_t> ids);
using SlotMap = std::function<bool(std::uint8_t& container, std::uint8_t& slot)>;
std::optional<std::string> translateStackRequest(protocol::Bytes body, std::uint8_t sub, const SlotMap& map,
                                               std::vector<std::int32_t>& ids);

std::optional<std::string> rewritePossessed(std::string_view packet, const possess::Ids& ids, std::uint8_t recipient,
                                          std::uint8_t sender, std::int64_t tickDelta);

struct BlobStatus { std::vector<std::uint64_t> missing, found; };
std::optional<BlobStatus> readBlobStatus(protocol::Bytes body);
int filterBlobs(protocol::Bytes body, const std::function<bool(std::uint64_t)>& keep, std::string& written);
struct Publisher { std::int32_t x, y, z; std::uint32_t radius; };
struct ChunkPosition { std::int32_t x, z; std::optional<std::int32_t> dimension; };
std::optional<Publisher> readPublisher(protocol::Bytes body);
std::optional<ChunkPosition> readChunkPosition(protocol::Bytes body);
std::optional<std::int32_t> readRadius(std::uint16_t id, protocol::Bytes body);
std::optional<std::int32_t> readDisconnectReason(protocol::Bytes body);
std::optional<std::string> widenRadius(std::uint16_t id, protocol::Bytes body, std::int32_t chunks, bool& failed);
std::string chunkRadiusToGame(std::int32_t chunks);
std::string publisherToGame(std::int32_t x, std::int32_t y, std::int32_t z, std::uint32_t radius);
std::optional<possess::AuthInputHead> readAuthInputHead(protocol::Bytes body);
std::optional<possess::StartGameHead> readStartGameHead(protocol::Bytes body);
struct ActorIdentity {
    std::int64_t unique; std::uint64_t runtime;
    possess::Uuid uuid{}; std::string name;
};
std::optional<ActorIdentity> readActorIdentity(std::uint16_t id, protocol::Bytes body);
std::optional<std::int64_t> readRemovedActor(protocol::Bytes body);
struct ListedIdentity { bool add; possess::Uuid uuid; std::int64_t unique; };
std::optional<std::vector<ListedIdentity>> readListedIdentities(protocol::Bytes body);
std::optional<std::pair<std::uint64_t, std::uint64_t>> readTakeItem(protocol::Bytes body);
std::optional<chat::Output> readCommandOutput(protocol::Bytes body);
std::optional<std::string> readHandshake(protocol::Bytes body);
struct Violation { std::int32_t type, severity, id; std::string context; };
std::optional<Violation> readViolation(protocol::Bytes body);

std::optional<skin::Skin> skinFromShared(const std::byte* sharedAt);
std::optional<std::vector<skin::PlayerListRow>> readPlayerListRows(protocol::Bytes body, std::size_t* skippedRows = nullptr);
std::optional<skin::PlayerSkin> readPlayerSkinPacket(protocol::Bytes body);

std::string transferToGame(const relog::ServerAddress& address, bool reloadWorld);
std::string playerSkinPacket(std::uint8_t sub, const possess::Uuid& uuid, const skin::Skin& skin);
struct GameLogin { std::int32_t protocol = 0; std::string request; };
std::optional<GameLogin> readLogin(protocol::Bytes body);
std::string disconnectToGame(const std::string& message);
std::string updateSoftEnumToGame(const std::string& name, const std::vector<std::string>& values, std::uint8_t action);
std::string levelChunkToProxy(protocol::Bytes body, std::optional<std::uint64_t> blob);
std::uint32_t blockNetworkId(const void* block);
bool blockNetworkIdAvailable();
bool roundTrips(std::uint16_t id, protocol::Bytes body);

std::string requestNetworkSettings(std::int32_t protocol);
std::string login(std::int32_t protocol, std::string_view request);
std::string clientToServerHandshake();
std::string resourcePackResponse(std::uint8_t response);
struct NetworkSettings { std::uint16_t threshold = 0, algorithm = 0; };
std::optional<NetworkSettings> readNetworkSettings(protocol::Bytes body);

}
