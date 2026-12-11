#pragma once

#include "game/DebugScreenText.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>

namespace tsukuyomi::dbgscreen {

enum class ElementState : int { Off = 0, InOverlay = 1, Always = 2 };
enum class Column { Left, Right };
enum class SlotText { Title, Names, Values, Lines, Count };
enum class SlotFlag { Visible, Title, Facts, Gap, Lines, Accent0 };

struct Element {
    const char* id;
    const wchar_t* label;
    ElementState defaultState;
    ElementState performanceState;
};

inline constexpr int kElementCount = 28;
inline constexpr int kSlotsPerColumn = 8;
inline constexpr int kAccentCount = 10;
inline constexpr int kTextsPerSlot = static_cast<int>(SlotText::Count);
inline constexpr int kBoolsPerSlot = static_cast<int>(SlotFlag::Accent0) + kAccentCount;
inline constexpr int kTextSlotCount = 2 * kSlotsPerColumn * kTextsPerSlot;
inline constexpr int kBoolSlotCount = 2 * kSlotsPerColumn * kBoolsPerSlot;

inline constexpr Element kElements[kElementCount] = {
    {"biome", L"Biome", ElementState::Off, ElementState::Off},
    {"chunk_generation_stats", L"Chunk generation stats", ElementState::Off, ElementState::Off},
    {"chunk_render_stats", L"Chunk render stats", ElementState::Off, ElementState::Off},
    {"chunk_source_stats", L"Chunk source stats", ElementState::Off, ElementState::Off},
    {"day_count", L"Day count", ElementState::Off, ElementState::Off},
    {"entity_render_stats", L"Entity render stats", ElementState::Off, ElementState::Off},
    {"food_stats", L"Food stats (AppleSkin)", ElementState::Off, ElementState::Off},
    {"fps", L"FPS", ElementState::InOverlay, ElementState::Always},
    {"game_version", L"Game version", ElementState::InOverlay, ElementState::Off},
    {"gpu_utilization", L"GPU utilization", ElementState::Off, ElementState::InOverlay},
    {"light_levels", L"Light levels", ElementState::Off, ElementState::Off},
    {"local_difficulty", L"Local difficulty", ElementState::Off, ElementState::Off},
    {"looking_at_block_state", L"Looking at block state", ElementState::Off, ElementState::Off},
    {"looking_at_block_tags", L"Looking at block tags", ElementState::Off, ElementState::Off},
    {"looking_at_entity", L"Looking at entity", ElementState::Off, ElementState::Off},
    {"looking_at_entity_tags", L"Looking at entity tags", ElementState::Off, ElementState::Off},
    {"looking_at_fluid_state", L"Looking at fluid state", ElementState::Off, ElementState::Off},
    {"looking_at_fluid_tags", L"Looking at fluid tags", ElementState::Off, ElementState::Off},
    {"memory", L"Memory", ElementState::InOverlay, ElementState::InOverlay},
    {"particle_render_stats", L"Particle render stats", ElementState::Off, ElementState::Off},
    {"player_position", L"Player position", ElementState::InOverlay, ElementState::Off},
    {"player_section_position", L"Player section position", ElementState::InOverlay, ElementState::Off},
    {"player_speed", L"Player speed", ElementState::Off, ElementState::Off},
    {"simple_performance_impactors", L"Simple performance impactors", ElementState::InOverlay, ElementState::InOverlay},
    {"sound_cache", L"Sound cache", ElementState::Off, ElementState::Off},
    {"sound_mood", L"Sound mood", ElementState::Off, ElementState::Off},
    {"system_specs", L"System specs", ElementState::InOverlay, ElementState::Off},
    {"tps", L"TPS", ElementState::InOverlay, ElementState::InOverlay},
};

namespace detail {
constexpr bool sameId(const char* a, const char* b)
{
    while (*a != '\0' && *a == *b) { ++a; ++b; }
    return *a == '\0' && *b == '\0';
}
constexpr bool lessId(const char* a, const char* b)
{
    while (*a != '\0' && *b != '\0' && *a == *b) { ++a; ++b; }
    return static_cast<unsigned char>(*a) < static_cast<unsigned char>(*b);
}
}

constexpr bool elementsSorted()
{
    for (int i = 0; i + 1 < kElementCount; ++i) {
        if (!detail::lessId(kElements[i].id, kElements[i + 1].id)) return false;
    }
    return true;
}
static_assert(elementsSorted());

constexpr int indexOfElement(const char* id)
{
    if (id == nullptr) return -1;
    for (int i = 0; i < kElementCount; ++i) {
        if (detail::sameId(kElements[i].id, id)) return i;
    }
    return -1;
}

constexpr int slotIndex(Column column, int slot)
{
    return slot + (column == Column::Right ? kSlotsPerColumn : 0);
}

constexpr int textSlotOf(Column column, int slot, SlotText text)
{
    return slotIndex(column, slot) * kTextsPerSlot + static_cast<int>(text);
}

constexpr int boolSlotOf(Column column, int slot, SlotFlag flag)
{
    const int index = slotIndex(column, slot) * kBoolsPerSlot + static_cast<int>(flag);
    return index < 192 ? 16 + index : 688 + (index - 192);
}

constexpr SlotFlag accentFlag(int accent)
{
    return static_cast<SlotFlag>(static_cast<int>(SlotFlag::Accent0) + accent);
}

std::string textBindName(Column column, int slot, SlotText text);
std::string boolBindName(Column column, int slot, SlotFlag flag);

struct Slot {
    dbgtext::Group group{};
    std::array<std::string, kTextsPerSlot> text;
};
struct Arranged {
    std::array<std::array<Slot, kSlotsPerColumn>, 2> slots;
    std::array<int, 2> counts{};
    int dropped = 0;
};
struct ColumnState {
    std::array<std::array<dbgtext::Group, kSlotsPerColumn>, 2> previous{};
    std::array<int, 2> counts{};

    void reset() { counts = {}; }
};

Arranged arrange(const dbgtext::Collector& contents, ColumnState& state, int maxHeight,
                 displaytext::Translate translate = nullptr);
std::string layoutJson();
std::size_t escapeLabel(std::string_view text, char* out, std::size_t capacity);

inline constexpr int kHideCoordsSlot = 208;
inline constexpr int kHideDaysSlot = kHideCoordsSlot + 1;
inline constexpr int kChatBottomSlot = kHideCoordsSlot + 2;
inline constexpr const char* kBindHideCoords = "#tk_f3_hide_coords";
inline constexpr const char* kBindHideDays = "#tk_f3_hide_days";
inline constexpr const char* kBindChatBottom = "#tk_f3_chat_bottom";
inline constexpr int kChatBottomOffsetY = -48;

std::string hideBindingJson(const char* vanillaVisible, const char* hideBind);
inline constexpr int kVanillaChatSlot = kHideCoordsSlot + 5;
inline constexpr const char* kBindVanillaChat = "#tk_f3_vanilla_chat";
inline constexpr const char* kChatRowsVariable = "$tk_chat_rows_visible";
std::string chatPanelControlsJson();
std::string chatRowsDefaultJson();
std::string chatJson();

inline constexpr int kGamePausedSlot = kHideCoordsSlot + 3;
inline constexpr const char* kBindGamePaused = "#tk_f3_paused";
inline constexpr int kGamePausedOffsetY = 10;
std::string pausedJson();

inline constexpr int kPauseWheelSlot = kHideCoordsSlot + 4;
inline constexpr const char* kBindPauseWheel = "#tk_f3_pause_wheel";
std::string pauseWheelHideJson();

}
