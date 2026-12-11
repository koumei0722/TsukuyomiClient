#pragma once

#include <atomic>
#include "core/Json.h"

#include <utility>
#include <vector>

#include "input/Hotkey.h"
#include "ui/Menu.h"

namespace tsukuyomi {

class Module {
public:
    virtual ~Module() = default;

    Module(const Module&) = delete;
    Module& operator=(const Module&) = delete;

    virtual const wchar_t* name() const = 0;

    virtual bool available() const { return true; }

    bool enabled() const
    {
        return m_enabled.load(std::memory_order_acquire) && !m_writeBlocked
               && (m_parent == nullptr || m_parent->enabled());
    }
    bool ownEnabled() const { return m_enabled.load(std::memory_order_acquire); }
    virtual void setEnabled(bool value);
    void toggle() { setEnabled(!m_enabled.load(std::memory_order_acquire)); }
    void toggleByKey();

    virtual bool writeBlocked() const;
    virtual void applyWriteBlock();
    bool isWriteBlocked() const { return m_writeBlocked; }

    virtual MenuItem buildMenu();

    virtual void loadConfig(const tsukuyomi::Json& section);
    virtual void saveConfig(tsukuyomi::Json& section) const;

    virtual void onScansReady() {}

    void update();

    virtual void shutdown() {}

    const Hotkey& toggleKey() const { return m_toggleKey; }

    bool configUnreadable() const { return m_configUnreadable; }

    bool favorite() const { return m_favorite.load(std::memory_order_acquire); }
    void setFavorite(bool value) { m_favorite.store(value, std::memory_order_release); }

    void setParent(Module* parent) { m_parent = parent; }
    void parentEnabledChanged();

protected:
    Module() = default;
    void rejectConfig(const char* key) const;
    std::vector<int> readConfigKeys(const tsukuyomi::Json& section, const char* key, std::vector<int> fallback = {}) const;

    virtual void onEnabledChanged(bool ) {}

    virtual void onUpdate() {}

    virtual bool persistEnabled() const { return true; }

    MenuItem enabledItem();
    MenuItem toggleKeyItem();

private:
    std::atomic<bool> m_enabled{false};
    std::atomic<bool> m_favorite{false};
    mutable bool m_configUnreadable = false;
    bool m_writeBlocked = false;
    Module* m_parent = nullptr;

    Hotkey m_toggleKey;
};

}
