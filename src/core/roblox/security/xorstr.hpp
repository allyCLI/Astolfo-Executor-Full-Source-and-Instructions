#pragma once

// Compile-time XOR string obfuscation.
// XORSTR("hello") returns a const char* decrypted at runtime for the full-expression lifetime.
// XORWSTR_STATIC(L"hello") returns a const wchar_t* for Windows APIs that take wide strings.

#include <cstddef>
#include <cstdint>
#include <mutex>

namespace xorstr_detail
{
template <size_t N, uint64_t Key> struct encrypted_string
{
    mutable char data[N];
    mutable bool decrypted = false;

    consteval encrypted_string(const char (&str)[N]) : data{}, decrypted(false)
    {
        for (size_t i = 0; i < N; ++i)
            data[i] = str[i] ^ static_cast<char>((Key >> ((i % 8) * 8)) & 0xFF);
    }

    const char* decrypt() const
    {
        if (!decrypted)
        {
            for (size_t i = 0; i < N; ++i)
                data[i] ^= static_cast<char>((Key >> ((i % 8) * 8)) & 0xFF);
            decrypted = true;
        }
        return data;
    }
};

// Wide variant for UTF-16 literals. wchar_t is 16 bit on Windows, so the key
// is consumed two bytes at a time and decryption is guarded by std::call_once
// because module strings are read from several threads at once.
template <size_t N, uint64_t Key> struct encrypted_wstring
{
    mutable wchar_t data[N]{};

    consteval encrypted_wstring(const wchar_t (&str)[N])
    {
        for (size_t i = 0; i < N; ++i)
            data[i] = static_cast<wchar_t>(str[i] ^ static_cast<wchar_t>((Key >> ((i % 4) * 16)) & 0xFFFF));
    }

    const wchar_t* decrypt() const
    {
        for (size_t i = 0; i < N; ++i)
            data[i] = static_cast<wchar_t>(data[i] ^ static_cast<wchar_t>((Key >> ((i % 4) * 16)) & 0xFFFF));
        return data;
    }
};

constexpr uint64_t make_key(uint64_t seed)
{
    uint64_t x = seed ^ 0x9E3779B97F4A7C15ull;
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBull;
    x ^= x >> 31;
    return x ? x : 0x5A5A5A5A5A5A5A5Aull;
}
} // namespace xorstr_detail

#define XORSTR(str)                                                                                                    \
    (xorstr_detail::encrypted_string<sizeof(str), xorstr_detail::make_key(__COUNTER__ + (__LINE__ << 16))>(str)        \
         .decrypt())

#define XORSTR_STATIC(str)                                                                                             \
    ([]() -> const char* {                                                                                             \
        static xorstr_detail::encrypted_string<sizeof(str), xorstr_detail::make_key(__COUNTER__ + (__LINE__ << 16))>   \
            enc(str);                                                                                                  \
        return enc.decrypt();                                                                                          \
    }())

#define XORWSTR_STATIC(str)                                                                                            \
    ([]() -> const wchar_t* {                                                                                          \
        static xorstr_detail::encrypted_wstring<sizeof(str) / sizeof(wchar_t),                                         \
                                                xorstr_detail::make_key(__COUNTER__ + (__LINE__ << 16))>               \
            enc(str);                                                                                                  \
        static std::once_flag once;                                                                                    \
        std::call_once(once, [] { enc.decrypt(); });                                                                   \
        return enc.data;                                                                                               \
    }())
