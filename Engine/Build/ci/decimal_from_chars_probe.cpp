// Copyright (c) 2026 Westward Studio. All Rights Reserved.

#include "Core/Strings/Expose/decimal_from_chars.h"

#include <cmath>
#include <string_view>
#include <system_error>

template <typename T>
bool Check() {
    const auto parse = [](std::string_view input, T& value, std::errc ec, std::size_t consumed) {
        const auto result = AE::Core::DecimalFromChars(input.data(), input.data() + input.size(), value);
        return result.ec == ec && result.ptr == input.data() + consumed;
    };
    T value = 7;
    if (!parse("1.25!", value, {}, 4) || value != T{1.25}) return false;
    if (!parse("-0", value, {}, 2) || !std::signbit(value)) return false;
    value = 7;
    if (!parse("+1", value, std::errc::invalid_argument, 0) || value != T{7}) return false;
    if (!parse("1e999", value, std::errc::result_out_of_range, 5) || value != T{7}) return false;
    return parse("1,5", value, {}, 1) && value == T{1};
}

int main() { return Check<float>() && Check<double>() ? 0 : 1; }
