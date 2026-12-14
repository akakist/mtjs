#pragma once
// Строгий разбор целых из JSON tx (вход от клиента/пира).
// Не бросает: плохой вход — это ошибка tx, а не падение блока.
#include <yyjson.h>
#include <charconv>
#include <cstdint>
#include <optional>
#include <string>

/// int64 в [lo, hi] из JSON-значения v (key — только для текста ошибки).
/// Принимается: целое JSON-число или каноническая десятичная строка
/// ("0" или "-?[1-9][0-9]*"). Дробные, экспонента, пробелы, "+", "-0",
/// ведущие нули и выход за int64 — ошибка.
inline std::optional<std::string> yy_parse_int64(yyjson_val* v, const char* key, int64_t& out,
                                                 int64_t lo, int64_t hi)
{
    const std::string k(key);
    if (!v)
        return "param '" + k + "' must be specified";

    int64_t x = 0;
    if (yyjson_is_sint(v))
        x = yyjson_get_sint(v);
    else if (yyjson_is_uint(v))
    {
        uint64_t u = yyjson_get_uint(v);
        if (u > (uint64_t)INT64_MAX)
            return "'" + k + "' out of int64 range";
        x = (int64_t)u;
    }
    else if (yyjson_is_str(v))
    {
        const char* s = yyjson_get_str(v);
        size_t n = yyjson_get_len(v);
        size_t i = (n && s[0] == '-') ? 1 : 0;
        bool canon = n > i && (s[i] != '0' || n == i + 1) && !(i == 1 && s[1] == '0');
        for (size_t j = i; canon && j < n; j++)
            if (s[j] < '0' || s[j] > '9') canon = false;
        if (!canon)
            return "'" + k + "' must be a decimal integer";
        auto r = std::from_chars(s, s + n, x);
        if (r.ec != std::errc() || r.ptr != s + n)
            return "'" + k + "' out of int64 range";
    }
    else
        return "'" + k + "' must be an integer (number or decimal string)";

    if (x < lo || x > hi)
        return "'" + k + "' must be in [" + std::to_string(lo) + ", " + std::to_string(hi) + "]";
    out = x;
    return std::nullopt;
}

/// hex-строка -> байты без исключений (base16::decode бросает на мусоре).
/// size > 0 — требуемая длина в байтах; size == 0 — любая (включая пустую).
inline std::optional<std::string> yy_decode_hex(const std::string& hex, const char* key, std::string& out,
                                                size_t size)
{
    const std::string k(key);
    if (hex.size() % 2)
        return "'" + k + "' must be hex (odd length)";
    auto nib = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string r;
    r.reserve(hex.size() / 2);
    for (size_t i = 0; i < hex.size(); i += 2)
    {
        int h = nib(hex[i]), l = nib(hex[i + 1]);
        if (h < 0 || l < 0)
            return "'" + k + "' must be hex";
        r.push_back((char)((h << 4) | l));
    }
    if (size && r.size() != size)
        return "'" + k + "' must be " + std::to_string(size) + " bytes hex";
    out = std::move(r);
    return std::nullopt;
}

/// hex-параметр tx: строка, разбор — yy_decode_hex.
inline std::optional<std::string> yy_get_hex(yyjson_val* params, const char* key, std::string& out, size_t size)
{
    auto v = yyjson_obj_get(params, key);
    if (!v)
        return "param '" + std::string(key) + "' must be specified";
    if (!yyjson_is_str(v))
        return "'" + std::string(key) + "' must be string";
    return yy_decode_hex(std::string(yyjson_get_str(v), yyjson_get_len(v)), key, out, size);
}
