#pragma once
#include "BotCodec.h"
#include "BotProtocol.h"
#include <array>
#include <span>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace tsukuyomi::bot::gameplayer {

bool initialize();
bool available();
void* clientLocalPlayer(void* client);
bool handlerClientLayout(std::size_t& clientOffset, std::size_t& localPlayerSlot);
std::size_t handlerSize();
void shutdown();

class Handle {
public:
    Handle() = default;
    ~Handle() { reset(); }
    Handle(Handle&& other) noexcept { *this = std::move(other); }
    Handle& operator=(Handle&& other) noexcept;
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    void* get() const { return player_; }
    void reset();
    bool failed = false;
private:
    friend Handle create(const std::string& name, std::uint8_t sub, std::string& error);
    void* player_ = nullptr;
    unsigned long long world_ = 0;
};

Handle create(const std::string& name, std::uint8_t sub, std::string& error);
bool read(const Handle& player, GameInventory& out);
bool hand(const Handle& player, std::uint16_t id, protocol::Bytes body, std::uint64_t& sent);
std::vector<std::pair<std::uint16_t, std::string>> handToGame(std::uint16_t id, protocol::Bytes body, std::string& why);
void tick();

class CurrentScope {
public:
    explicit CurrentScope(const Handle* player);
    ~CurrentScope();
    CurrentScope(const CurrentScope&) = delete;
    CurrentScope& operator=(const CurrentScope&) = delete;
private:
    const Handle* previous_;
};
bool authInputAvailable();
std::string authInputBody(const protocol::AuthInput& input);
std::string mobEquipmentBody(std::uint64_t runtimeId, std::uint8_t slot);
std::string swingBody(std::uint8_t source);
bool setIds(const Handle& player, std::uint64_t runtimeId, std::int64_t uniqueId);

using Bodies = std::vector<std::pair<std::uint16_t, std::string>>;
Bodies buildBlockBodies(std::int32_t x, std::int32_t y, std::int32_t z, std::uint8_t face, std::string& why);
Bodies useItemBodies(std::uint8_t slot, std::string& why);
Bodies releaseBodies(std::string& why);
Bodies sendTransactionBodies(void* transaction, std::string& why);
Bodies chunkRadiusBodies(std::int32_t radius, std::string& why);
Bodies openInventoryBodies(std::string& why);
std::optional<bool> localScreenGate();
Bodies handCurrentBodies(std::uint16_t id, protocol::Bytes body, std::string& why);
Bodies tickOnceBodies(std::string& why);
Bodies subChunkRequestBodies(std::int32_t dimension, std::int32_t x, std::int32_t y, std::int32_t z,
                             std::span<const std::array<std::int8_t, 3>> offsets, std::string& why);
Bodies dimensionChangeBodies(protocol::Bytes body, std::string& why);
Bodies dimensionChangeDoneBodies(std::string& why);
Bodies loadingScreenBodies(bool pushEnd, std::string& why);
void primeNetworkSettingsRequest();
std::string networkSettingsRequestBody();
Bodies respawnReadyBodies(std::string& why);
Bodies selectSlotBodies(std::uint8_t slot, std::string& why);
void setWorld(const Handle& player, bool sameDimension);
bool setWorldTo(const Handle& player, void* dimension, void* control);

bool applyAbilities(const Handle& player, protocol::Bytes body, std::int64_t uniqueId, bool& applied);
bool isBotPlayer(const void* player);
bool setGameType(const Handle& player, std::int32_t gameType);

void* exchangeOverride(void* player);
void* overridePlayer();
bool flushStackRequests(void* player);

}
