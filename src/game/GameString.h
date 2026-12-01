#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace tsukuyomi::gamestring {

using DeleteFn = void(__fastcall*)(void* ptr, std::size_t size);

void configure(void** allocatorAt, DeleteFn gameDelete);
bool available();
bool read(void* str, std::string& text);
bool readUpTo(void* str, std::string& text, std::uint64_t maxCap, std::uint64_t* size = nullptr, std::uint64_t* cap = nullptr);
bool assign(void* str, std::string_view text);
bool release(void* str);
bool releaseVector(void* vec);

}
