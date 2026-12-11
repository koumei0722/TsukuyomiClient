#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_map>

#include "modules/HUDEditor.h"
#include "modules/Module.h"

namespace tsukuyomi {

class LookInfo : public Module, public HudPlaceable {
public:
    static LookInfo& instance();

    const wchar_t* name() const override { return L"LookInfo"; }
    bool available() const override;

    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;
    void saveConfig(tsukuyomi::Json& section) const override;

    void onScansReady() override;
    void shutdown() override;

    void onPlayerViewUpdate();

    bool hudShown() const override;
    hudplace::Size hudSize() const override;
    hudplace::Placement hudPlacement() const override;
    void setHudPlacement(const hudplace::Placement& placement) override;

    static void* hudManager();
    static const void* stackFor(const void* collectionName, int index);

protected:
    void onUpdate() override;
    void onEnabledChanged(bool enabled) override;

private:
    LookInfo() = default;

    struct View {
        int kind = 0;
        std::string name, id, category, health, entityId, extra;
        bool icon = false;
        int mobVariant = -1;
        bool player = false;
    };

    void publish();
    bool wanted() const;
    void writeView(const View& view);
    bool readBlock(const unsigned char* hit, View& view);
    bool readEntity(const unsigned char* hit, View& view);
    std::string translated(const std::string& key);
    std::string hoverName(const void* stack);
    void describeItem(const void* stack, View& view);
    bool showStack(const void* instance);

    static void onHudCreated(void* ctrl);

    std::atomic<int> m_anchor{1};
    std::atomic<int> m_offsetX{0};
    std::atomic<int> m_offsetY{2};
    std::atomic<bool> m_showId{true};
    std::atomic<bool> m_showCategory{true};
    std::atomic<bool> m_showHealth{true};
    std::atomic<bool> m_showPreview{true};
    std::atomic<bool> m_showStates{false};

    std::atomic<bool> m_registered{false};
    std::atomic<bool> m_stopped{false};
    std::atomic<bool> m_shuttingDown{false};
    std::atomic<bool> m_hasTarget{false};

    void* m_hoverNameFn = nullptr;
    const void* m_healthAttribute = nullptr;

    static constexpr int kStacks = 4;
    static constexpr std::size_t kStackBytes = 0xC0;
    struct alignas(16) StackBuf {
        std::byte bytes[kStackBytes];
    };
    StackBuf m_stacks[kStacks]{};
    bool m_stacksMade = false;
    int m_nextStack = 0;
    std::atomic<int> m_shownStack{-1};

    std::atomic_bool m_refreshHit{true};
    unsigned char m_lastHit[0x50]{};
    const void* m_lastBlock = nullptr;
    std::uint64_t m_lastRead = 0;
    View m_view;
    std::string m_written[6];
    bool m_textInit = false;
    std::unordered_map<std::string, std::string> m_translations;
};

}
