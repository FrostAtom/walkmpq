#include "MpqCore/CommandLine.h"
#include "MpqCore/ArchiveFormat.h"
#include "MpqCore/Strings.h"

#include <charconv>
#include <stdexcept>

namespace mpq
{
    namespace
    {
        constexpr std::string_view kLongOption = "--";

        bool IsAsciiLetter(char c)
        {
            return AsciiLower(c) >= 'a' && AsciiLower(c) <= 'z';
        }

        bool IsOption(std::string_view arg)
        {
            if (arg.size() == 2 && arg[0] == '-' && IsAsciiLetter(arg[1]))
                return true;
            if (!arg.starts_with(kLongOption) || arg.size() == kLongOption.size() || !IsAsciiLetter(arg[kLongOption.size()]))
                return false;
            return std::all_of(arg.begin(), arg.end(), [](char c) { return IsAsciiLetter(c) || (c >= '0' && c <= '9') || c == '-'; });
        }

        SpellText::Branch BranchFromText(const std::string& value)
        {
            if (value == "both")
                return SpellText::Branch::Both;
            if (value == "true")
                return SpellText::Branch::True;
            if (value == "false")
                return SpellText::Branch::False;
            throw std::invalid_argument(fmt::format("--cond must be both, true or false, not '{}'", value));
        }

        std::optional<std::string> TakeFirstValue(std::vector<std::string>& args, const char* name)
        {
            auto it = std::find(args.begin(), args.end(), name);
            if (it == args.end())
                return std::nullopt;
            if (it + 1 == args.end())
                throw std::invalid_argument(fmt::format("{} needs a value", name));
            std::string value = std::move(*(it + 1));
            args.erase(it, it + 2);
            return value;
        }
    }

    std::vector<std::string> TakeOptions(std::vector<std::string>& args, std::span<const std::string_view> optionsWithValue)
    {
        std::vector<std::string> options;
        std::vector<std::string> positional;
        for (size_t i = 0; i < args.size(); ++i)
        {
            if (!IsOption(args[i]))
            {
                positional.push_back(std::move(args[i]));
                continue;
            }
            const bool hasValue = std::find(optionsWithValue.begin(), optionsWithValue.end(), args[i]) != optionsWithValue.end();
            options.push_back(std::move(args[i]));
            if (hasValue && i + 1 < args.size())
                options.push_back(std::move(args[++i]));
        }
        args = std::move(positional);
        return options;
    }

    bool TakeFlag(std::vector<std::string>& args, const char* name)
    {
        auto it = std::find(args.begin(), args.end(), name);
        if (it == args.end())
            return false;
        args.erase(it);
        return true;
    }

    std::optional<std::string> TakeValue(std::vector<std::string>& args, const char* name)
    {
        std::optional<std::string> value = TakeFirstValue(args, name);
        if (value && std::find(args.begin(), args.end(), name) != args.end())
            throw std::invalid_argument(fmt::format("{} is given more than once", name));
        return value;
    }

    std::vector<std::string> TakeValues(std::vector<std::string>& args, const char* name)
    {
        std::vector<std::string> values;
        while (std::optional<std::string> value = TakeFirstValue(args, name))
            values.push_back(std::move(*value));
        return values;
    }

    std::vector<std::string> TakeOpenFlags(std::vector<std::string>& args)
    {
        std::vector<std::string> tokens;
        std::erase_if(args, [&](const std::string& arg) {
            if (!arg.starts_with(kLongOption) || !IsOpenFlagToken(std::string_view(arg).substr(kLongOption.size())))
                return false;
            tokens.push_back(arg.substr(kLongOption.size()));
            return true;
        });
        return tokens;
    }

    void RequireNoOptionsLeft(std::string_view command, const std::vector<std::string>& options)
    {
        if (!options.empty())
            throw std::invalid_argument(fmt::format("{}: unexpected option {}", command, options.front()));
    }

    uint32_t ParseCount(std::string_view name, std::string_view text)
    {
        uint32_t value = 0;
        const char* const end = text.data() + text.size();
        const auto [parsedTo, error] = std::from_chars(text.data(), end, value);
        if (error != std::errc() || parsedTo != end)
            throw std::invalid_argument(fmt::format("{} must be a whole number, not '{}'", name, text));
        return value;
    }

    std::string CommandLineName(std::string_view name)
    {
        std::string option = fmt::format("{}{}", kLongOption, name);
        std::replace(option.begin(), option.end(), '_', '-');
        return option;
    }

    std::string CommandLineOptions::RequireText(std::string_view name)
    {
        std::optional<std::string> value = Text(name);
        if (!value)
            throw std::invalid_argument(fmt::format("{} is missing", Shown(name)));
        return std::move(*value);
    }

    std::optional<std::string> CommandLineOptions::Text(std::string_view name)
    {
        return TakeValue(m_options, Shown(name).c_str());
    }

    std::optional<uint32_t> CommandLineOptions::Count(std::string_view name)
    {
        const std::string option = Shown(name);
        const std::optional<std::string> value = TakeValue(m_options, option.c_str());
        return value ? std::optional(ParseCount(option, *value)) : std::nullopt;
    }

    std::vector<uint32_t> CommandLineOptions::Counts(std::string_view name)
    {
        const std::string option = Shown(name);
        std::vector<uint32_t> counts;
        if (const std::optional<std::string> list = TakeValue(m_options, option.c_str()))
        {
            std::vector<std::string> items;
            boost::algorithm::split(items, *list, boost::algorithm::is_any_of(","));
            for (const std::string& item : items)
                counts.push_back(ParseCount(option, item));
        }
        return counts;
    }

    bool CommandLineOptions::Flag(std::string_view name)
    {
        return TakeFlag(m_options, Shown(name).c_str());
    }

    ArchiveLayout ReadArchiveLayout(OptionReader& options)
    {
        ArchiveLayout layout;
        layout.format = (int)options.Count("format").value_or((uint32_t)layout.format);
        layout.sectorSize = options.Count("sector").value_or(layout.sectorSize);
        layout.maxFiles = options.Count("max_files").value_or(layout.maxFiles);
        layout.rawChunk = options.Count("raw_chunk").value_or(layout.rawChunk);
        if (const std::optional<std::string> columns = options.Text("attributes"))
            layout.attributeColumns = ParseAttributeColumns(*columns);
        layout.listfile = !options.Flag("no_listfile");
        return layout;
    }

    ClientOptions TakeClientOptions(std::vector<std::string>& args)
    {
        ClientOptions options;
        if (auto value = TakeValue(args, "--locale"))
            options.locale = *value;
        if (auto value = TakeValue(args, "--wdb"))
            options.wdbFolder = PathFromUtf8(*value);
        if (auto value = TakeValue(args, "--cond"))
            options.branch = BranchFromText(*value);
        return options;
    }
}
