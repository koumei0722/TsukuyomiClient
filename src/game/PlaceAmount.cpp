#include "core/Notice.h"
#include "game/PlaceAmount.h"

#include "core/Logger.h"

#include <Windows.h>

#include <atomic>
#include <cstdint>

namespace tsukuyomi::placeamount {
namespace {

struct Amount {
    std::int32_t kind;
    std::int32_t value;
    std::uint8_t clampToStack;
};

std::atomic<int> g_next{0};
thread_local bool t_failed = false;
std::atomic<bool> g_available{false};

bool rewriteRaw(Amount* a, int items)
{
    __try {
        if (a->kind != 1 || a->value != 2) {
            return false;
        }
        a->kind = 0;
        a->value = items;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

}

void setNext(int items)
{
    t_failed = false;
    g_next.store(items, std::memory_order_relaxed);
}

void clear()
{
    g_next.store(0, std::memory_order_relaxed);
}

bool available()
{
    return g_available.load(std::memory_order_relaxed);
}

void markAvailable()
{
    g_available.store(true, std::memory_order_relaxed);
}

bool failed() { return t_failed; }

bool apply(void* amount)
{
    const int items = g_next.exchange(0, std::memory_order_relaxed);
    if (items <= 0) return true;
    if (amount == nullptr || !rewriteRaw(static_cast<Amount*>(amount), items)) {
        t_failed = true;
        do {
            static std::atomic_bool nbFixedTold{false};
            if (!nbFixedTold.exchange(true)) {
                notice::failOnce("PlaceAmount.rewrite", L"ItemScroller: the requested placement amount could not be written.", "ItemScroller: the requested placement amount could not be written.");
            }
        } while (false);
        return false;
    }
    return true;
}

}
