#include "core/Notice.h"
#include "ExtraConnection.h"
#include "BotProtocol.h"
#include "GameCodec.h"
#include "core/Logger.h"

namespace tsukuyomi::bot {

bool ExtraConnection::start(void* mainPeer, std::int32_t protocol, std::string request, std::string token,
                            std::shared_ptr<crypto::EcKey> key, std::uint64_t nowMs, std::string& error)
{
    if (phase_ != Phase::Idle) { error = "already started"; return false; }
    if (!gameconn::available()) { error = "the game's connection functions were not found"; return false; }
    if (protocol <= 0 || request.empty()) { error = "no protocol version or login request"; return false; }
    if (!key && !token.empty()) { error = "no login key"; return false; }
    protocol_ = protocol;
    request_ = std::move(request);
    if (!nether_.open(mainPeer, std::move(token), std::move(key), error)) {
        phase_ = Phase::Closed;
        reason_ = error;
        return false;
    }
    phase_ = Phase::Opening; since_ = nowMs;
    return true;
}

bool ExtraConnection::send(const std::vector<std::string>& packets)
{
    if (packets.empty()) return true;
    if (phase_ == Phase::Closed || phase_ == Phase::Idle || !game_.isOpen()) return false;
    for (const auto& packet : packets) {
        if (packet.empty()) { fail("cannot build a packet with the game's functions"); return false; }
        if (!game_.send(packet)) { fail("send failed"); return false; }
    }
    return true;
}

void ExtraConnection::flush() {
    if (game_.isOpen()) game_.flush();
    if (phase_ != Phase::Idle && phase_ != Phase::Opening && phase_ != Phase::Closed && !game_.isOpen()) fail("game connection closed after a batch failure");
}

std::vector<std::string> ExtraConnection::pump(std::uint64_t nowMs)
{
    std::vector<std::string> upward;
    if (phase_ == Phase::Idle || phase_ == Phase::Closed) return upward;
    if (phase_ == Phase::Opening) {
        nether_.tick();
        if (nether_.state() == nethernet::Link::State::Closed) { fail(nether_.closeReason()); return upward; }
        if (nether_.state() != nethernet::Link::State::Open) {
            if (nowMs - since_ > kOpenTimeoutMs) fail("the NetherNet session did not open");
            return upward;
        }
        std::string error;
        if (!game_.open(nether_, error)) { fail("cannot build the game's connection (" + error + ")"); return upward; }
        if (!send({gamecodec::requestNetworkSettings()})) return upward;
        game_.flush();
        phase_ = Phase::Settings; since_ = nowMs;
        log().info(L"Bot: extra connection sent RequestNetworkSettings (protocol {})", protocol_);
    }
    if (phase_ == Phase::Settings && nowMs - since_ > kSettingsTimeoutMs) { fail("no NetworkSettings"); return upward; }
    if (nether_.state() == nethernet::Link::State::Closed) { fail(nether_.closeReason()); return upward; }
    for (int count = 0; count < 4096 && phase_ != Phase::Closed; ++count) {
        const auto packet = game_.receive();
        if (!packet) break;
        const auto header = protocol::readHeader(protocol::bytes(*packet));
        if (!header) {
            notice::failCounted("ExtraConnection.header", "Bot: an extra-connection packet has an invalid header and was dropped");
            continue;
        }
        const auto body = protocol::bytes(*packet).subspan(header->bodyOffset);
        switch (header->id) {
        case 0x8f:
            if (const auto settings = gamecodec::readNetworkSettings(body)) {
                if (!game_.enableCompression(settings->threshold, settings->algorithm)) { fail("cannot set compression"); return upward; }
                if (!send({gamecodec::login(protocol_, request_)})) return upward;
                request_.clear();
                phase_ = Phase::LoggingIn;
                log().info(L"Bot: extra connection got NetworkSettings (threshold {}, algorithm {}); sent Login", settings->threshold, settings->algorithm);
            }
            continue;
        case 0x03:
            if (!send({gamecodec::clientToServerHandshake()})) return upward;
            continue;
        case 0x9c: {
            const auto warning = gamecodec::readViolation(body);
            const std::string text = warning ? warning->context : std::string("?");
            static unsigned logs = 0;
            if (logs < 16) {
                ++logs;
                log().warn(L"Bot: extra connection got PacketViolationWarning (type {}, severity {}, packet {}): {}", warning ? warning->type : -1,
                    warning ? warning->severity : -1, warning ? warning->id : -1, std::wstring(text.begin(), text.end()));
            }
            continue;
        }
        case 0x06:
            if (!send({gamecodec::resourcePackResponse(2)})) return upward;
            continue;
        case 0x07:
            if (!send({gamecodec::resourcePackResponse(3)})) return upward;
            phase_ = Phase::Ready;
            continue;
        default:
            upward.push_back(*packet);
        }
    }
    if (phase_ != Phase::Closed) flush();
    return upward;
}

void ExtraConnection::fail(std::string reason)
{
    if (phase_ == Phase::Closed) return;
    log().warn(L"Bot: extra connection closed: {}", std::wstring(reason.begin(), reason.end()));
    close(std::move(reason));
}

void ExtraConnection::close(std::string reason)
{
    if (game_.isOpen()) game_.flush();
    game_.close();
    nether_.close();
    if (reason_.empty()) reason_ = reason.empty() ? std::string("closed") : std::move(reason);
    phase_ = Phase::Closed;
}

}
