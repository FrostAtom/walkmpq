#pragma once

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <boost/algorithm/string.hpp>
#include <boost/container_hash/hash.hpp>
#include <fmt/format.h>
#include <uni_algo/case.h>
#include <uni_algo/conv.h>

namespace mpq
{
    inline char AsciiLower(char c)
    {
        return c >= 'A' && c <= 'Z' ? (char)(c + ('a' - 'A')) : c;
    }

    inline std::string ToLower(std::string s)
    {
        for (char& c : s)
            c = AsciiLower(c);
        return s;
    }

    // boost's i* predicates take a lock per character in MSVC's use_facet; in the "C" locale they fold ASCII only, like this.
    struct CharEqualsI
    {
        bool operator()(char a, char b) const { return AsciiLower(a) == AsciiLower(b); }
    };

    inline bool ContainsI(std::string_view hay, std::string_view needle)
    {
        return boost::algorithm::contains(hay, needle, CharEqualsI{});
    }

    inline bool EqualsI(std::string_view a, std::string_view b)
    {
        return a.size() == b.size() && boost::algorithm::equals(a, b, CharEqualsI{});
    }

    inline bool EndsWithI(std::string_view s, std::string_view suffix)
    {
        return boost::algorithm::ends_with(s, suffix, CharEqualsI{});
    }

    inline bool StartsWithI(std::string_view s, std::string_view prefix)
    {
        return boost::algorithm::starts_with(s, prefix, CharEqualsI{});
    }

    // Game text in any locale: a needle without non-ASCII letters cannot differ from the text by anything but ASCII case.
    inline bool ContainsTextI(std::string_view hay, std::string_view needle)
    {
        const bool ascii = std::all_of(needle.begin(), needle.end(), [](char c) { return (unsigned char)c < 0x80; });
        return ascii ? ContainsI(hay, needle) : (bool)una::caseless::find_utf8(hay, needle);
    }

    struct HashI
    {
        using is_transparent = void;

        size_t operator()(std::string_view s) const
        {
            size_t h = 0;
            for (char c : s)
                boost::hash_combine(h, AsciiLower(c));
            return h;
        }
    };

    struct EqualToI
    {
        using is_transparent = void;

        bool operator()(std::string_view a, std::string_view b) const { return EqualsI(a, b); }
    };

    inline std::string PathToUtf8(const std::filesystem::path& path)
    {
        return una::utf16to8<wchar_t, char>(path.native());
    }

    inline std::filesystem::path PathFromUtf8(std::string_view utf8)
    {
        return una::utf8to16<char, wchar_t>(utf8);
    }

    std::filesystem::path ExtendedPath(const std::filesystem::path& path);

    std::optional<std::vector<uint8_t>> ReadDiskFile(const std::filesystem::path& file);
    bool WriteDiskFile(const std::filesystem::path& file, std::span<const uint8_t> bytes);

    inline std::string DisplayText(std::string_view text)
    {
        return una::utf16to8<wchar_t, char>(una::utf8to16<char, wchar_t>(text));
    }

    inline std::string_view Leaf(std::string_view path)
    {
        size_t slash = path.find_last_of("\\/");
        return slash == std::string_view::npos ? path : path.substr(slash + 1);
    }

    inline std::string_view Extension(std::string_view path)
    {
        std::string_view leaf = Leaf(path);
        size_t dot = leaf.find_last_of('.');
        return dot == std::string_view::npos ? std::string_view() : leaf.substr(dot + 1);
    }

    inline std::string_view StripExtension(std::string_view name)
    {
        std::string_view ext = Extension(name);
        return ext.empty() ? name : name.substr(0, name.size() - ext.size() - 1);
    }

    inline constexpr std::string_view kDbcDir = "DBFilesClient\\";

    inline bool IsTableFileName(std::string_view name)
    {
        return EndsWithI(name, ".dbc") || EndsWithI(name, ".db2");
    }

    inline std::string DbcPath(std::string name)
    {
        if (name.find_first_of("\\/") != std::string::npos)
            return name;
        if (!IsTableFileName(name))
            name += ".dbc";
        return std::string(kDbcDir) + name;
    }

    inline std::string SqlQuoted(std::string_view s)
    {
        std::string out = "'";
        for (char c : s)
        {
            if (c == '\'')
                out += '\'';
            out += c;
        }
        return out + "'";
    }

    // Shortest text that reads back as the same float ("3.8", not "3.79999995").
    inline std::string FormatFloat(float f)
    {
        char buf[32];
        auto r = std::to_chars(buf, buf + sizeof(buf), f);
        return std::string(buf, r.ptr);
    }

    inline double WidenFloat(float f)
    {
        return std::strtod(FormatFloat(f).c_str(), nullptr);
    }

    inline std::string FormatNumber(double v)
    {
        if (v == std::floor(v) && std::fabs(v) < 1e15)
            return fmt::to_string((long long)v);
        std::string s = fmt::format("{:.2f}", v);
        while (s.back() == '0')
            s.pop_back();
        if (s.back() == '.')
            s.pop_back();
        return s;
    }

    bool WildcardMatch(std::string_view pattern, std::string_view text);
    bool NameMatches(std::string_view pattern, std::string_view name);
    bool MaskMatches(std::string_view mask, std::string_view name);
    bool NameLess(std::string_view a, std::string_view b);

    std::vector<std::string> ClosestNames(std::string_view wanted, const std::vector<std::string>& names, size_t limit = 5);
    std::string DidYouMean(const std::vector<std::string>& suggestions);

    inline std::string WithThousands(uint64_t v)
    {
        std::string s = fmt::to_string(v);
        for (int i = (int)s.size() - 3; i > 0; i -= 3)
            s.insert(i, ",");
        return s;
    }

    inline std::string HumanSize(uint64_t bytes)
    {
        if (bytes < 1024)
            return fmt::format("{} B", bytes);
        if (bytes < 1024 * 1024)
            return fmt::format("{:.1f} KB", bytes / 1024.0);
        return fmt::format("{:.2f} MB", bytes / (1024.0 * 1024.0));
    }

    template <class Visit>
    void ForEachPart(std::string_view text, std::string_view separators, Visit&& visit)
    {
        while (!text.empty())
        {
            const size_t end = text.find_first_of(separators);
            if (end != 0)
                visit(text.substr(0, end));
            text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        }
    }
}
