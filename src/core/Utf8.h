#pragma once
#include <string>
#include <string_view>
#include <cstdint>
#include <cstring>

namespace ft {

std::wstring Utf8ToWide(std::string_view s);
std::string  WideToUtf8(std::wstring_view s);

// Her karede karsilastirilan buyuk metinler icin: MSVC'nin wstring karsilastirmasi harf harf ilerler.
inline bool SameText(std::wstring_view a, std::wstring_view b) {
    return a.size() == b.size() && (a.data() == b.data() || std::memcmp(a.data(), b.data(), a.size() * sizeof(wchar_t)) == 0);
}

// Bir kod noktasini UTF-8 olarak ekler.
void AppendUtf8(std::string& out, char32_t cp);

// Terminal hucre genisligi: 0 (birlesen), 1 (dar) veya 2 (genis).
int CharWidth(char32_t cp);

} // namespace ft
