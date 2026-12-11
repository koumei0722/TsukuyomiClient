#pragma once

#include "game/EasyPlaceLogic.h"
#include "game/FlexibleLogic.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>

namespace tsukuyomi::lookplace {
namespace direction {
constexpr std::uint64_t kUp = 1ULL << 10, kDown = 1ULL << 11, kLeft = 1ULL << 12, kRight = 1ULL << 13;
constexpr std::uint64_t kUpLeft = 1ULL << 14, kUpRight = 1ULL << 15;
constexpr std::uint64_t kDownLeft = 1ULL << 51, kDownRight = 1ULL << 52;
constexpr std::uint64_t kAll = kUp | kDown | kLeft | kRight | kUpLeft | kUpRight | kDownLeft | kDownRight;

constexpr std::uint64_t rotated(std::uint64_t flags, float x, float y)
{
    constexpr float kPressed = 0.3F;
    const bool up = y > kPressed, down = y < -kPressed;
    const bool left = x > kPressed, right = x < -kPressed;
    flags &= ~kAll;
    if (up) flags |= kUp;
    if (down) flags |= kDown;
    if (left) flags |= kLeft;
    if (right) flags |= kRight;
    if (up && left) flags |= kUpLeft;
    if (up && right) flags |= kUpRight;
    if (down && left) flags |= kDownLeft;
    if (down && right) flags |= kDownRight;
    return flags;
}
}

bool readLook(flexible::Look& out);
class ScopedLook {
public:
    explicit ScopedLook(flexible::Look look);
    ~ScopedLook();
    ScopedLook(const ScopedLook&) = delete;
    ScopedLook& operator=(const ScopedLook&) = delete;
    bool ok() const { return m_ok; }
    const wchar_t* failure() const { return m_failure; }
private:
    const wchar_t* m_failure = L"";
    void* m_player = nullptr;
    void* m_rotation = nullptr;
    flexible::Look m_saved;
    void* m_head = nullptr;
    float m_savedHead[2]{};
    bool m_ok = false;
};
class ScopedPosition {
public:
    explicit ScopedPosition(const float eye[3]);
    ~ScopedPosition();
    ScopedPosition(const ScopedPosition&) = delete;
    ScopedPosition& operator=(const ScopedPosition&) = delete;
    bool ok() const { return m_ok; }
    const wchar_t* failure() const { return m_failure; }
private:
    const wchar_t* m_failure = L"";
    void* m_player = nullptr;
    float* m_position = nullptr;
    float* m_box = nullptr;
    float m_savedPosition[6]{};
    float m_savedBox[6]{};
    bool m_ok = false;
};
struct Request {
    void* gameMode = nullptr;
    std::int32_t pos[3]{};
    std::uint8_t face = 1;
    float click[3]{};
    flexible::Look look;
    std::function<bool()> stillValid;
    std::function<void(bool attempted, bool placed)> done;
    const char* owner = "";
};
bool busy();
bool lastSentLook(flexible::Look& out);
std::uint64_t inputsSent();

class InputStamp {
public:
    InputStamp() = default;
    InputStamp(const InputStamp& other) { *this = other; }
    InputStamp& operator=(const InputStamp& other)
    {
        m_input.store(other.m_input.load(std::memory_order_relaxed), std::memory_order_relaxed);
        m_ms.store(other.m_ms.load(std::memory_order_relaxed), std::memory_order_relaxed);
        return *this;
    }
    void mark();
    void clear() { m_input.store(0, std::memory_order_relaxed); }
    bool marked() const { return m_input.load(std::memory_order_relaxed) != 0; }
    bool within(std::uint64_t inputs, unsigned long long capMs) const;
    bool advanced(unsigned long long capMs) const;
private:
    std::atomic<std::uint64_t> m_input{0};
    std::atomic<unsigned long long> m_ms{0};
};
bool readMotion(easyplace::Motion& out);
std::wstring motionFailure();
bool schedule(Request request);
void onPacketSend(void* packet);
void pump();
void cancel();
}
