#include "MpqCore/Strings.h"

#include <fstream>

#include <rapidfuzz/fuzz.hpp>

#include <boost/unordered/unordered_flat_map.hpp>

namespace mpq
{
    namespace
    {
        constexpr double kMinimalSimilarity = 50.0;
        constexpr double kMinimalSimilarityOfTheCloserPart = 70.0;
        constexpr double kCloseToTheBest = 15.0;

        // Token-set similarity alone gives 100 to any name whose words are a subset of the other's, so "effect" would beat "effectAura".
        // Both ratios also count letters wherever they stand, so "id" gets 57 against "field": the partial token ratio wants a shared word or a run of letters.
        double Similarity(const std::string& a, const std::string& b)
        {
            if (rapidfuzz::fuzz::partial_token_ratio(a, b) < kMinimalSimilarityOfTheCloserPart)
                return 0.0;
            return (rapidfuzz::fuzz::token_set_ratio(a, b) + rapidfuzz::fuzz::ratio(a, b)) / 2.0;
        }

        std::string_view WithoutArrayIndex(std::string_view name)
        {
            const size_t underscore = name.find_last_of('_');
            if (underscore == std::string_view::npos || underscore + 1 == name.size())
                return name;
            const bool digits = std::all_of(name.begin() + underscore + 1, name.end(), [](char c) { return std::isdigit((unsigned char)c); });
            return digits ? name.substr(0, underscore) : name;
        }

        std::string WordsOf(std::string_view name)
        {
            std::string words;
            for (size_t i = 0; i < name.size(); ++i)
            {
                const unsigned char c = (unsigned char)name[i];
                if (c == '_')
                    words += ' ';
                else
                {
                    if (i && std::isupper(c) && std::islower((unsigned char)name[i - 1]))
                        words += ' ';
                    words += AsciiLower(name[i]);
                }
            }
            return words;
        }

        char FoldNameChar(char c)
        {
            return c == '/' ? '\\' : AsciiLower(c);
        }

        struct NameCharEquals
        {
            bool operator()(char a, char b) const { return FoldNameChar(a) == FoldNameChar(b); }
        };

        size_t NextUtf8Char(std::string_view text, size_t position)
        {
            ++position;
            while (position < text.size() && ((unsigned char)text[position] & 0xC0) == 0x80)
                ++position;
            return position;
        }
    }

    // Windows takes a path past MAX_PATH only in this form, whatever spelling it came in.
    std::filesystem::path ExtendedPath(const std::filesystem::path& path)
    {
        constexpr std::wstring_view kExtended = LR"(\\?\)";
        constexpr std::wstring_view kDevice = LR"(\\.\)";
        constexpr std::wstring_view kNetwork = LR"(\\)";
        constexpr std::wstring_view kExtendedNetwork = LR"(\\?\UNC\)";
        if (path.empty() || path.native().starts_with(kExtended) || path.native().starts_with(kDevice))
            return path;
        std::error_code ec;
        const std::filesystem::path absolute = std::filesystem::absolute(path, ec);
        if (ec)
            return path;
        const std::wstring_view full = absolute.native();
        if (full.starts_with(kNetwork))
            return std::wstring(kExtendedNetwork) + std::wstring(full.substr(kNetwork.size()));
        return std::wstring(kExtended) + std::wstring(full);
    }

    std::optional<std::vector<uint8_t>> ReadDiskFile(const std::filesystem::path& file)
    {
        std::ifstream f(ExtendedPath(file), std::ios::binary);
        if (!f)
            return std::nullopt;
        std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
        if (f.bad())
            return std::nullopt;
        return bytes;
    }

    bool WriteDiskFile(const std::filesystem::path& file, std::span<const uint8_t> bytes)
    {
        std::error_code ec;
        const std::filesystem::path extended = ExtendedPath(file);
        std::filesystem::create_directories(extended.parent_path(), ec);
        std::ofstream f(extended, std::ios::binary | std::ios::trunc);
        f.write((const char*)bytes.data(), (std::streamsize)bytes.size());
        f.close();
        return !f.fail();
    }

    bool WildcardMatch(std::string_view pattern, std::string_view text)
    {
        size_t p = 0, t = 0, starP = std::string_view::npos, starT = 0;
        while (t < text.size())
        {
            if (p < pattern.size() && pattern[p] == '*')
            {
                starP = p++;
                starT = t;
            }
            else if (p < pattern.size() && pattern[p] == '?')
            {
                ++p;
                t = NextUtf8Char(text, t);
            }
            else if (p < pattern.size() && FoldNameChar(pattern[p]) == FoldNameChar(text[t]))
            {
                ++p;
                ++t;
            }
            else if (starP != std::string_view::npos)
            {
                p = starP + 1;
                starT = NextUtf8Char(text, starT);
                t = starT;
            }
            else
                return false;
        }
        while (p < pattern.size() && pattern[p] == '*')
            ++p;
        return p == pattern.size();
    }

    bool NameMatches(std::string_view pattern, std::string_view name)
    {
        if (pattern.empty())
            return true;
        if (pattern.find_first_of("*?") != std::string_view::npos)
            return WildcardMatch(pattern, name) || WildcardMatch(pattern, Leaf(name));
        return boost::algorithm::contains(name, pattern, NameCharEquals{});
    }

    bool MaskMatches(std::string_view mask, std::string_view name)
    {
        bool matched = false;
        ForEachPart(mask, ";", [&](std::string_view part) {
            const bool folder = part.back() == '\\' || part.back() == '/';
            matched = matched || (folder ? WildcardMatch(std::string(part) + '*', name) : WildcardMatch(part, name));
        });
        return matched;
    }

    bool NameLess(std::string_view a, std::string_view b)
    {
        return std::lexicographical_compare(a.begin(), a.end(), b.begin(), b.end(), [](char x, char y) { return (unsigned char)FoldNameChar(x) < (unsigned char)FoldNameChar(y); });
    }

    std::vector<std::string> ClosestNames(std::string_view wanted, const std::vector<std::string>& names, size_t limit)
    {
        const std::string_view wantedStem = WithoutArrayIndex(wanted);
        const std::string wantedWords = WordsOf(wantedStem);

        struct Candidate
        {
            std::string_view shown;
            double score;
        };
        boost::unordered_flat_map<std::string_view, Candidate> byStem;
        for (const std::string& name : names)
        {
            const std::string_view stem = WithoutArrayIndex(name);
            const auto [it, inserted] = byStem.try_emplace(stem, Candidate{ name, 0.0 });
            if (inserted)
                it->second.score = Similarity(wantedWords, WordsOf(stem));
            else if (std::string_view(name).substr(stem.size()) == wanted.substr(wantedStem.size()))
                it->second.shown = name;
        }

        std::vector<Candidate> ranked;
        for (const auto& [stem, candidate] : byStem)
            if (candidate.score >= kMinimalSimilarity)
                ranked.push_back(candidate);
        std::sort(ranked.begin(), ranked.end(), [](const Candidate& a, const Candidate& b) {
            return a.score != b.score ? a.score > b.score : a.shown.size() != b.shown.size() ? a.shown.size() < b.shown.size() : a.shown < b.shown;
        });

        std::vector<std::string> out;
        for (size_t i = 0; i < ranked.size() && i < limit && ranked[i].score >= ranked[0].score - kCloseToTheBest; ++i)
            out.emplace_back(ranked[i].shown);
        return out;
    }

    std::string DidYouMean(const std::vector<std::string>& suggestions)
    {
        return suggestions.empty() ? std::string() : fmt::format(" (did you mean: {}?)", boost::algorithm::join(suggestions, ", "));
    }
}
