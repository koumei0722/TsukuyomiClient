#pragma once

#include <array>
#include "game/ModText.h"
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>
#include <utility>
#include <unordered_map>
#include <vector>

#include "game/ContainerUi.h"
#include "input/Hotkey.h"
#include "game/JeiData.h"
#include "game/JeiLayout.h"
#include "game/UiProbe.h"
#include "modules/Module.h"

namespace tsukuyomi {

class HookManager;

class JEI : public Module, public containerui::Listener {
public:
    static JEI& instance();

    const wchar_t* name() const override { return L"JEI"; }
    bool available() const override { return m_hooked.load(std::memory_order_acquire); }

    void installHooks(HookManager& hooks);
    void onScansReady() override;
    MenuItem buildMenu() override;
    void loadConfig(const tsukuyomi::Json& section) override;
    void saveConfig(tsukuyomi::Json& section) const override;
    void shutdown() override;

    int onTabFilter(void* self, const void* item, const std::uint8_t* flag);
    int onSearchFilter(void* self, const void* item, const std::uint8_t* flag);

    bool onSlotButton(std::uint32_t, int, const std::string&, int) override { return false; }
    void onScreenTick() override;
    void onScreenLost() override;
    void onScreenCreated(void* ctrl) override;

    static const void* stackFor(const void* collectionName, int index);
    void onPlayerViewUpdate();

protected:
    void onEnabledChanged(bool enabled) override;

private:
    JEI() = default;

    static void* modelOf(void* self);
    bool isCreative(void* model) const;

    static bool interceptSlot(std::uint32_t id, int state, const std::string& coll, int index);
    static bool viewBool(std::uintptr_t arg);
    static void viewText(std::uintptr_t arg, char* out, std::size_t cap);
    static void viewLongText(std::uintptr_t arg, std::string& out);
    static void viewButton(std::uintptr_t arg);
    static int cellIcon(void* ctrl, const std::string& coll, int index, std::uintptr_t arg);
    static void marksButton(std::uintptr_t arg);

    void refreshFit();

    bool ensureData(bool recipes = true);
    void resolveListSearch();
    void tickList();
    void filterList();
    void layoutList();
    bool bindList(void* ctrl);
    static bool listBool(std::uintptr_t arg);
    static void listText(std::uintptr_t arg, char* out, std::size_t cap);
    static void listButton(std::uintptr_t arg);
    static int listIcon(void* ctrl, const std::string& coll, int index, std::uintptr_t arg);
    const void* gridStack(int index) const;

    struct StackBuf {
        alignas(16) std::byte bytes[0xC0];
    };
    struct Query {
        bool uses = false;
        int page = 0;
    };

    bool ensureStacks();
    void releaseStacks();
    void openFromBook(const std::string& coll, int index, bool uses);
    void openFromCell(int index, bool uses);
    void openQuery(const void* source, bool uses, bool pushHistory);
    void closeView();
    void goBack();
    void turnPage(int delta);
    void layoutPage();
    void assignCells();
    const std::vector<const void*>& alternativesOf(const void* ingredient);
    std::string displayName(const void* stack) const;
    void placeRecipe(int slot, bool max);
    void openFromHovered(bool uses);
    const void* hoveredStack();
    void toggleBookmark();
    void openMarks();
    void layoutMarks();
    void openFromMark(int index, bool uses);
    void queueGive(const void* stack, bool stack64);
    bool findBookPosition(const void* item, std::string& coll, int& index) const;

    Hotkey m_recipeKey;
    Hotkey m_usageKey;
    struct KeyWatch {
        int vk = -1;
        int slot = -1;
        std::uint64_t seen = 0;
    };
    KeyWatch m_recipeWatch;
    KeyWatch m_usageWatch;
    Hotkey m_bookmarkKey;
    KeyWatch m_bookmarkWatch;
    mutable std::mutex m_marksLock;
    std::vector<std::pair<std::string, int>> m_bookmarks;
    bool m_marksMode = false;
    int m_marksPage = 0;
    std::array<StackBuf, jei::kMarkCells> m_markStacks{};
    std::array<bool, jei::kMarkCells> m_markLive{};
    static bool pressedEdge(KeyWatch& watch, Hotkey& key);
    static void resyncWatch(KeyWatch& watch);
    bool m_keysPrimed = false;
    std::atomic<bool> m_cheat{false};
    std::vector<std::string> m_pendingGive;

    jei::PanelFit m_fit{};
    std::atomic<float> m_screenW{0.0f};
    std::atomic<float> m_screenH{0.0f};
    std::uint64_t m_screenReadAt = 0;

    std::array<StackBuf, jei::kListCells> m_listStacks{};
    std::array<bool, jei::kListCells> m_listLive{};
    std::vector<int> m_listItems;
    int m_listPage = 0;
    std::string m_listPageText;
    bool m_listReady = false;
    std::atomic<std::uintptr_t> m_searchControl{0};
    uiprobe::EditTextState m_searchState;
    std::string m_searchText;
    std::uint64_t m_searchChangedAt = 0;
    bool m_searchDirty = false;
    bool m_searchEditing = false;
    int m_searchStringOffset = -1;
    int m_searchPlayerOffset = -1;
    bool m_listSearchDisabled = false;

    std::atomic<bool> m_hooked{false};
    std::atomic<bool> m_stopped{false};
    int m_creativeSlot = -1;
    void* m_searchMatch = nullptr;
    void* m_recipeBookEntry = nullptr;
    void* m_hoverName = nullptr;
    void* m_placeFn = nullptr;
    int m_placeFlag = -1;

    void* m_craftingModel = nullptr;

    bool m_viewOpen = false;
    static constexpr int kHistory = 16;
    std::array<StackBuf, kHistory> m_targets{};
    std::array<bool, kHistory> m_targetMade{};
    std::array<Query, kHistory> m_queries{};
    int m_depth = 0;
    std::vector<int> m_matches;
    modtext::Text m_title;
    std::array<std::string, jei::kRecipesPerPage> m_recipeTags{};
    std::array<bool, jei::kRecipesPerPage> m_slotOn{};
    std::array<bool, jei::kRecipesPerPage> m_plusOn{};
    std::array<int, jei::kRecipesPerPage> m_slotRecipe{};
    std::string m_page;

    std::vector<jei::RecipeInfo> m_recipes;
    bool m_recipesLoaded = false;
    std::vector<const void*> m_creative;
    bool m_creativeLoaded = false;
    std::unordered_map<const void*, std::vector<const void*>> m_altCache;

    std::array<StackBuf, jei::kCells> m_stacks{};
    bool m_stacksMade = false;
    std::array<bool, jei::kCells> m_cellLive{};
    std::array<std::vector<const void*>, jei::kCells> m_cellAlts{};
    std::uint64_t m_lastCycleMs = 0;
    unsigned m_cycle = 0;
};

}
