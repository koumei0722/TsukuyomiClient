#pragma once

#include <string>

#include "game/ModText.h"

namespace tsukuyomi::notice {

void failOnce(const char* key, const std::wstring& logText, const std::string& chatText);

void failOnce(const char* key, const wchar_t* logText, const char* chatText);
void failOnce(const std::string& key, const std::wstring& logText, modtext::Text chat);
void failCounted(const char* key, const char* reason);

void pump();

}
