#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace tsukuyomi::bot::botscreen {

inline constexpr std::size_t kMaxScreens = 8;

bool available();
void expect(void* player, bool hidden = false);
void cancel();
bool expecting();
bool expectingFor(void* player);
bool expectingHidden();
void onConstructed(void* controller);
bool adopt(void* player);
class DestroyScope {
public:
    explicit DestroyScope(void* controller);
    ~DestroyScope();
    DestroyScope(const DestroyScope&) = delete;
    DestroyScope& operator=(const DestroyScope&) = delete;
private:
    void* controller_ = nullptr;
    void* previous_ = nullptr;
    bool active_ = false;
};
bool hidden(void* player);
void* controller(void* player);
bool isHiddenController(void* controller);
bool wrapsController(void* controller);
void* claimsScene(const void* sceneObject);
void setHanding(void* player);
void setHeld(void* player, bool held);
bool held(void* player);
bool tickHidden(void* player, std::uint32_t& result);
bool alive(void* player);
bool holds(void* player);
bool anyBotPlayerScreen();
bool anyWrappedAlive();
void* visiblePlayer();
bool hasFreeScreen();
std::vector<void*> heldPlayers();
void tick();
bool worldEnded(void* player);
void dropEnded();
bool localScreenOpen();

}
