#pragma once

namespace tsukuyomi::spectatorview {

enum class User : unsigned { CreativeNoClip = 0, FreeCamera = 1 };

using Wants = bool (*)(const void* entityContext);

bool prepare();
bool ready();

bool acquire(User user, Wants wants);
void release(User user);

}
