#pragma once
#include "GameConnection.h"
#include "NetherNetLink.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace tsukuyomi::bot {

class ExtraConnection {
public:
    enum class Phase { Idle, Opening, Settings, LoggingIn, Ready, Closed };
    static constexpr std::uint64_t kOpenTimeoutMs = 20000, kSettingsTimeoutMs = 15000;
    bool start(void* mainPeer, std::int32_t protocol, std::string request, std::string token, std::shared_ptr<crypto::EcKey> key,
               std::uint64_t nowMs, std::string& error);
    std::vector<std::string> pump(std::uint64_t nowMs);
    bool send(const std::vector<std::string>& packets);
    void flush();
    Phase phase() const { return phase_; }
    const std::string& reason() const { return reason_; }
    void close(std::string reason = {});
private:
    void fail(std::string reason);
    nethernet::Link nether_;
    gameconn::Connection game_;
    Phase phase_ = Phase::Idle;
    std::int32_t protocol_ = 0;
    std::string request_, reason_;
    std::uint64_t since_ = 0;
};

}
