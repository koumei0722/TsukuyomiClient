#include "game/BlockWrite.h"
#include <format>
#include <atomic>
#include "core/Notice.h"
#include "modules/FastInventory.h"

#include <Windows.h>

#include "bot/GamePlayer.h"
#include "core/Logger.h"
#include "game/InventoryScreen.h"
#include "game/ItemStackRequest.h"
#include "hooks/Detours.h"

namespace tsukuyomi {

FastInventory& FastInventory::instance()
{
    static FastInventory module;
    return module;
}

bool FastInventory::available() const
{
    return !m_broken.load(std::memory_order_acquire) && hooks::canOpenInventoryScreen();
}

void FastInventory::onScansReady()
{
    if (!available() && enabled()) {
        do {
            static std::atomic_bool nbTold{false};
            if (!nbTold.exchange(true)) {
                notice::failOnce("FastInventory.notice28", L"FastInventory: the client-side inventory branch was not found, so the module "
                   L"cannot work", "FastInventory: the client-side inventory branch was not found, so the module cannot work");
            }
        } while (false);
    }
}

void FastInventory::onInventoryOpenSent(void* client, int which)
{
    if (!enabled() || client == nullptr || !available()) {
        return;
    }
    if (m_broken.load(std::memory_order_acquire)) {
        return;
    }
    if (bot::gameplayer::overridePlayer() != nullptr) {
        return;
    }

    if (InventoryScreen::instance().screenLooksOpen()) {
        return;
    }

    const hooks::InventoryOpenResult result = hooks::openInventoryScreen(client, which);

    switch (result) {
    case hooks::InventoryOpenResult::Opened: {
        m_notReadyCount.store(0);
        const unsigned long long now = GetTickCount64();
        {
            std::lock_guard lock(m_waitMutex);
            expireWaits(now);
            m_deadlines.push_back(now + kAwaitServerOpenMs);
        }
        if (!m_logged.exchange(true, std::memory_order_relaxed)) {
            log().info(L"FastInventory: opened the inventory without waiting for the server");
        }
        break;
    }

    case hooks::InventoryOpenResult::NotReady:
        if (m_notReadyCount.fetch_add(1) + 1 >= 10) {
            do {
                static std::atomic_bool nbFixedTold{false};
                if (!nbFixedTold.exchange(true)) {
                    notice::failOnce("FastInventory.notReady", L"FastInventory: inventory opening failed ten consecutive times; this open was skipped.", "FastInventory: inventory opening failed ten consecutive times; this open was skipped.");
                }
            } while (false);
        }
        break;

    case hooks::InventoryOpenResult::Faulted:
        if (!m_broken.exchange(true, std::memory_order_acq_rel)) {
            do {
                static std::atomic_bool nbTold{false};
                if (!nbTold.exchange(true)) {
                    notice::failOnce("FastInventory.notice85", L"FastInventory: the screen-open function faulted; it will not be "
                        L"called again; FastInventory is unavailable", "FastInventory: the screen-open function faulted; it will not be called again; FastInventory is unavailable");
                }
            } while (false);
        }
        break;
    }
}

void FastInventory::expireWaits(unsigned long long now)
{
    const auto world = blockwrite::worldGeneration();
    if (world != m_waitWorld || !enabled()) m_deadlines.clear();
    m_waitWorld = world;
    while (!m_deadlines.empty() && m_deadlines.front() < now) m_deadlines.pop_front();
}

bool FastInventory::awaitingServerOpen()
{
    std::lock_guard lock(m_waitMutex);
    expireWaits(GetTickCount64());
    return !m_deadlines.empty();
}

void FastInventory::onServerOpen(void* packet, const void* result, const std::byte* shell)
{
    int windowId = 0;
    int type = 0;
    bool isInventory = false;
    if (!ItemStackRequest::readOpenKind(packet, result, windowId, type, isInventory) || !isInventory) {
        return;
    }
    {
        std::lock_guard lock(m_waitMutex);
        expireWaits(GetTickCount64());
        if (m_deadlines.empty()) return;
        m_deadlines.pop_front();
    }
    const bool restored = ItemStackRequest::restoreOpenShell(packet, shell);
    if (!restored) {
        m_broken.store(true);
        do {
            static std::atomic_bool nbFixedTold{false};
            if (!nbFixedTold.exchange(true)) {
                notice::failOnce("FastInventory.serverOpen", L"FastInventory: stopped because the server ContainerOpen could not be swallowed.", "FastInventory: stopped because the server ContainerOpen could not be swallowed.");
            }
        } while (false);
    }
}

}
