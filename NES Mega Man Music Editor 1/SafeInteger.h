#pragma once
#ifndef SAFE_INTEGER_H
#define SAFE_INTEGER_H

#include <limits>
#include <string>
#include <type_traits>

// Strict decimal conversion with explicit bounds; never throws.
template <typename T>
inline bool parseSafeInteger(
    const std::string& text,
    T minimum,
    T maximum,
    T& value)
{
    static_assert(
        std::is_integral<T>::value &&
        std::numeric_limits<T>::is_signed,
        "T must be a signed integral type");
    static_assert(
        std::numeric_limits<T>::digits <=
            std::numeric_limits<long long>::digits,
        "T must not be wider than long long");

    if (text.empty() || minimum > maximum)
        return false;

    std::size_t index = 0;
    bool negative = false;

    if (text[index] == '+' || text[index] == '-')
    {
        negative = text[index] == '-';
        ++index;

        if (index == text.size())
            return false;
    }

    if (negative && minimum > 0)
        return false;

    if (!negative && maximum < 0)
        return false;

    unsigned long long magnitude = 0;
    const long long minimumValue = static_cast<long long>(minimum);

    const unsigned long long limit = negative
        ? static_cast<unsigned long long>(-(minimumValue + 1LL)) + 1ULL
        : static_cast<unsigned long long>(maximum);

    for (; index < text.size(); ++index)
    {
        const unsigned char ch =
            static_cast<unsigned char>(text[index]);

        if (ch < '0' || ch > '9')
            return false;

        const unsigned int digit = ch - '0';

        if (digit > limit ||
            magnitude > (limit - digit) / 10ULL)
            return false;

        magnitude = magnitude * 10ULL + digit;
    }

    constexpr unsigned long long signedMaximum =
        static_cast<unsigned long long>(
            std::numeric_limits<long long>::max());

    if (magnitude > signedMaximum + (negative ? 1ULL : 0ULL))
        return false;

    const long long parsed = negative
        ? (magnitude == signedMaximum + 1ULL
            ? (std::numeric_limits<long long>::min)()
            : -static_cast<long long>(magnitude))
        : static_cast<long long>(magnitude);

    if (parsed < static_cast<long long>(minimum) ||
        parsed > static_cast<long long>(maximum))
        return false;

    value = static_cast<T>(parsed);
    return true;
}

#endif