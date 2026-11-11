#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <glm/vec3.hpp>
#include <lattice-tools/Exception.hpp>
#include <lattice-tools/Value.hpp>

namespace Lattice {

/// "#rrggbb" or "#rrggbbaa", any case, → 0xRRGGBBAA (alpha ff when absent); nullopt for anything else.
constexpr std::optional<uint32_t> parseHexColor(std::string_view text) noexcept {
    if (!text.starts_with('#') || (text.size() != 7 && text.size() != 9)) return std::nullopt;
    uint32_t result = 0;
    for (const char c : text.substr(1)) {
        const int digit = c >= '0' && c <= '9'   ? c - '0'
                          : c >= 'a' && c <= 'f' ? c - 'a' + 10
                          : c >= 'A' && c <= 'F' ? c - 'A' + 10
                                                 : -1;
        if (digit < 0) return std::nullopt;
        result = result << 4 | static_cast<uint32_t>(digit);
    }
    return text.size() == 7 ? result << 8 | 0xffu : result;
}

/// 0xRRGGBB → "#rrggbb".
inline std::string hexColor(uint32_t rgb) { return std::format("#{:06x}", rgb & 0xffffffu); }

/// A color of a param: floats in 0..1 the GPU takes as they are, written as "#rrggbb". The text is parsed once, when
/// the param is set; a vec3 in place (sizeof and layout of glm::vec3) for structs WGSL mirrors.
struct Rgb : glm::vec3 {
    using glm::vec3::vec3;

    static constexpr Rgb hex(uint32_t rgb) noexcept {
        return {((rgb >> 16) & 0xffu) / 255.0f, ((rgb >> 8) & 0xffu) / 255.0f, (rgb & 0xffu) / 255.0f};
    }

    uint32_t hex() const noexcept {
        const auto channel = [](float value) {
            return static_cast<uint32_t>(std::lround(std::clamp(value, 0.0f, 1.0f) * 255.0f));
        };
        return channel(x) << 16 | channel(y) << 8 | channel(z);
    }
};

static_assert(sizeof(Rgb) == sizeof(glm::vec3));

template<>
struct ParamAdapter<Rgb> {
    static Value get(const Rgb& color) { return Value{hexColor(color.hex())}; }

    static void set(Rgb& target, const Value& value) {
        const auto& text = value.get<std::string>();
        const auto parsed = text.size() == 7 ? parseHexColor(text) : std::nullopt;
        if (!parsed) throw Exception<Rgb>("'{}' is not a color: expected #rrggbb", text);
        target = Rgb::hex(*parsed >> 8);
    }
};

}
