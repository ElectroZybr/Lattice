#pragma once

#include <cstdint>
#include <deque>
#include <limits>
#include <string>
#include <string_view>
#include <lattice-tools/Exception.hpp>
#include <lattice-tools/NamedRegistry.hpp>
#include <lattice-tools/TextStyle.hpp>

namespace Lattice {
    
class TextTheme {
public:
    using StyleId = uint32_t;
    static constexpr StyleId InvalidTextStyleId = std::numeric_limits<StyleId>::max();

    struct Entry {
        std::string name;
        TextStyle style;
        /// The style this one takes by default (`scene` → `bg`): a tool exposing the palette links them.
        std::string follows;
    };

    StyleId add(std::string_view name, TextStyle style) {
        if (isReserved(name))
            throw Exception<TextTheme>("Style name '{}' is reserved", name);

        const StyleId id = static_cast<StyleId>(entries_.size());
        style_names_.add(name, id);
        entries_.push_back({std::string(name), style});
        return id;
    }

    /// A style a module brings into the palette: the first definition of a name wins. A module defines its colors
    /// when its library loads, so they are in the palette before anything exposes or overrides it.
    StyleId define(std::string_view name, TextStyle style) {
        const StyleId id = find(name);
        return id != InvalidTextStyleId ? id : add(name, style);
    }

    /// A style that is another one until it is given its own (`scene` follows `bg`): the same style now, and the
    /// link for whoever exposes the palette as params.
    StyleId define(std::string_view name, std::string_view follows) {
        if (const StyleId id = find(name); id != InvalidTextStyleId) return id;
        const TextStyle* followed = findStyle(follows);
        const StyleId id = add(name, followed ? *followed : TextStyle{});
        entries_[id].follows = follows;
        return id;
    }

    StyleId find(std::string_view name) const {
        return style_names_.find(name);
    }

    const TextStyle* findStyle(std::string_view name) const {
        const StyleId id = find(name);
        return id == InvalidTextStyleId ? nullptr : &entries_[id].style;
    }

    const TextStyle& style(StyleId id) const {
        return entries_.at(id).style;
    }

    TextStyle& style(StyleId id) {
        return entries_.at(id).style;
    }

    const std::deque<Entry>& entries() const noexcept {
        return entries_;
    }

    std::deque<Entry>& entries() noexcept {
        return entries_;
    }

    static TextTheme defaults() {
        TextTheme theme;
        // One palette for the console and graphical interfaces: `bg` and `acc` are theirs.
        theme.add("bg",  TextStyle::rgb(0x1b1b1f));
        theme.add("light", TextStyle::rgb(0xE6EDF3));
        theme.add("acc", TextStyle::rgb(0x42b883));
        theme.add("h",   TextStyle::Bold | TextStyle::rgb(0x7aa2f7));
        theme.add("h2",  TextStyle::Bold | TextStyle::rgb(0x4f7cff));
        theme.add("a",   TextStyle::rgb(0xbb9af7));
        theme.add("a2",  TextStyle::rgb(0x17A7CC));
        theme.add("ok",  TextStyle::rgb(0x28D08A));
        theme.add("wrn", TextStyle::rgb(0xffff55));
        theme.add("mut", TextStyle::rgb(0x999999));
        theme.add("mut2",TextStyle::Dim | TextStyle::rgb(0xbbbbbb));
        theme.add("err", TextStyle::rgb(0xe35d5d));
        return theme;
    }

    /// The process-wide theme used by Logger and formatters; mutable so that runtime
    /// overrides (params of the Theme package) recolor all output. Default visibility keeps one
    /// instance across shared libraries built with hidden symbols.
#if defined(__GNUC__)
    [[gnu::visibility("default")]]
#endif
    // Default visibility: one theme per process across libraries built with hidden symbols.
#if defined(__GNUC__)
    [[gnu::visibility("default")]]
#endif
    static TextTheme& system() {
        static TextTheme theme = defaults();
        return theme;
    }

private:
    static bool isReserved(std::string_view name) {
        if (name.empty() || name.front() == '#' || name.front() == '/')
            return true;

        TextStyle ignored;
        return parseTextStyleTag(name, ignored);
    }

    NamedRegistry<StyleId> style_names_;
    std::deque<Entry> entries_;
};

}
