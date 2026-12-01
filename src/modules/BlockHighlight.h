#pragma once

#include <atomic>
#include "game/ModText.h"
#include <cstdint>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include "core/Json.h"
#include "game/BlockHighlightLogic.h"
#include "render/BlockShape.h"
#include "modules/Module.h"

namespace tsukuyomi {

class BlockHighlight : public Module {
public:
    static BlockHighlight& instance();

    const wchar_t* name() const override { return L"BlockHighlight"; }
    bool available() const override;

    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;
    void saveConfig(tsukuyomi::Json& section) const override;
    void shutdown() override;

    void onPlayerViewUpdate();

    tsukuyomi::Json buildPage(bool back);
    void pageAction(std::string_view verb, std::string_view arg);
    void onEnterPage();

protected:
    void onEnabledChanged(bool enabled) override;

private:
    BlockHighlight() = default;

    static constexpr std::uint32_t kDefaultRgb = 0x00FFFF;
    static constexpr std::uint64_t kStatusMs = 6000;
    static constexpr int kDefaultRainbowSpeed = 4;
    static constexpr int kDefaultOpacity = 50;
    static constexpr int kDefaultRange = 16;
    static constexpr int kMinRange = 4;
    static constexpr int kMaxRange = 32;
    static constexpr int kDefaultVertical = 16;
    static constexpr int kMinVertical = 2;
    static constexpr int kMaxVertical = 32;
    static constexpr std::uint64_t kScanIntervalMs = 250;
    static constexpr std::uint64_t kRainbowIntervalMs = 30;

    void listChangedLocked();
    void setStatusLocked(std::vector<modtext::Text> text);
    void addLookedAtBlock();
    void scan(int feetX, int feetY, int feetZ);
    void publish(std::uint64_t now);
    bool solid(const void* block);
    void clearBoxes();
    const void* standIn();
    std::uint8_t entryOf(const void* block);
    void colorOf(std::uint8_t entry, std::uint64_t now, float rgb[3]) const;

    std::atomic<int> m_rainbowSpeed{kDefaultRainbowSpeed};
    std::atomic<int> m_opacity{kDefaultOpacity};
    std::atomic<int> m_range{kDefaultRange};
    std::atomic<int> m_vertical{kDefaultVertical};

    mutable std::mutex m_lock;
    std::vector<highlight::Entry> m_entries;
    std::string m_draftText;
    bool m_draftRainbow = false;
    std::uint32_t m_draftRgb = kDefaultRgb;
    std::string m_editing;
    std::vector<modtext::Text> m_status;
    std::uint64_t m_statusAt = 0;
    std::atomic<std::uint64_t> m_listVersion{1};
    std::atomic<bool> m_lookRequested{false};

    std::vector<highlight::Entry> m_active;
    std::uint64_t m_activeVersion = 0;
    std::unordered_map<const void*, std::uint8_t> m_entryOf;
    std::unordered_map<const void*, bool> m_solid;
    const void* m_standIn = nullptr;
    bool m_standInTried = false;
    int m_column = 0;
    int m_scanX{}, m_scanY{}, m_scanZ{}, m_scanRange{}, m_scanVertical{};
    blockshape::RequestBuilder m_builder;
    blockshape::Request m_lastSent;
    std::uint64_t m_sendVersion = 0;
    std::uint64_t m_shownVersion = 0;
    std::size_t m_cellCount = 0;
    std::vector<shapegeom::Quad> m_faces;
    std::vector<shapegeom::Edge> m_lines;
    std::uint64_t m_lastScan = 0;
    std::uint64_t m_lastPublish = 0;
    std::uint64_t m_generation = ~0ULL;
    int m_drawnOpacity = -1;
    bool m_drawn = false;
    bool m_sent = false;
    bool m_summaryDone = false;
    int m_summaryLogs = 0;
    static constexpr int kMaxSummaryLogs = 5;
};

}
