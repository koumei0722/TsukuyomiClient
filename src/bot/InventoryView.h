#pragma once
#include "BotSession.h"
#include "InventoryLayout.h"
#include "game/ChatCommand.h"
#include <array>
#include <vector>

namespace tsukuyomi::bot {
class InventoryView {
public:
    static constexpr std::uint8_t kWindow = inventorylayout::kWindow;
    static constexpr std::uint8_t kChestContainer = inventorylayout::kChestContainer;
    chatcommand::TextReply openSnapshot(const std::string& name, BotSession::InventorySnapshot snapshot, std::uint64_t now);
    void close(bool serverInitiated);
    void tick(std::uint64_t now, void (*show)(const modtext::Text&) = nullptr);
    void abandon();
    bool isOpen() const { return state_ != State::Closed; }
    const std::string& name() const { return name_; }
    static bool filterSend(std::uint16_t id, protocol::Bytes body);
private:
    enum class State { Closed, Opening, Assigning, Open };
    struct Shown {
        bool empty = true;
        std::int32_t netId = 0;
        std::uint16_t count = 0;
        bool operator==(const Shown&) const = default;
    };
    static Shown shown(const Item& item);
    void updateShown(bool initial);
    void forgetShown();
    std::optional<modtext::Text> prepare(const std::string& name);
    BotSession::InventorySnapshot snapshot_;
    State state_ = State::Closed;
    bool closeServerInitiated_ = false;
    std::string name_;
    std::array<std::int32_t, 3> position_{};
    std::array<Shown, 54> shown_{};
    std::uint64_t openAt_ = 0;
};
}
