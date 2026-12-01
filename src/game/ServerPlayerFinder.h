#pragma once

namespace tsukuyomi::serverfind {
void requestIfMissing(bool localServerRunning);
void onServerTick(void* session);
void shutdown();
}
