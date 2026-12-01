#pragma once

#include "core/ShutdownGate.h"
#include <map>

#include "modules/Module.h"

#include <atomic>
#include <cstdint>

namespace tsukuyomi {

class StreamerMode : public Module {
public:
    static StreamerMode& instance();

    bool available() const override;
    const wchar_t* name() const override { return L"StreamerMode"; }

    void shutdown() override;
    void onViewAdvance(void* view);
    void onScriptEvent(const char* text);

    static const void* trustMessageParams(const void* key, const void* params) noexcept;

protected:
    void onEnabledChanged(bool enabled) override;

private:
    StreamerMode() = default;

    ShutdownGate m_normalUpdates;
    std::atomic_bool m_restoreViews{false};
    std::atomic<std::size_t> m_maskedViews{0};
    struct ViewState {
        void* view = nullptr;
        void* context = nullptr;
        bool needsRestore = false;
        int state = -1;
        int tries = 0;
        std::uint64_t login = ~std::uint64_t{0};
    };
    void pushConnection(void* view, ViewState& slot);
    std::map<void*, ViewState> m_views;
    std::atomic<bool> m_failed{false};
    std::atomic<bool> m_acked{false};
};

}
