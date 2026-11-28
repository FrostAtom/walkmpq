#pragma once

#include "MpqCore/ArchiveFormat.h"
#include "MpqCore/SpellText.h"

#include <cstdint>
#include <filesystem>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace mpq
{
    std::vector<std::string> TakeOptions(std::vector<std::string>& args, std::span<const std::string_view> optionsWithValue);

    bool TakeFlag(std::vector<std::string>& args, const char* name);
    std::optional<std::string> TakeValue(std::vector<std::string>& args, const char* name);
    std::vector<std::string> TakeValues(std::vector<std::string>& args, const char* name);
    std::vector<std::string> TakeOpenFlags(std::vector<std::string>& args);
    void RequireNoOptionsLeft(std::string_view command, const std::vector<std::string>& options);

    uint32_t ParseCount(std::string_view name, std::string_view text);

    std::string CommandLineName(std::string_view name);

    class OptionReader
    {
    public:
        virtual ~OptionReader() = default;

        virtual std::string Shown(std::string_view name) const = 0;
        virtual std::string RequireText(std::string_view name) = 0;
        virtual std::optional<std::string> Text(std::string_view name) = 0;
        virtual std::optional<uint32_t> Count(std::string_view name) = 0;
        virtual std::vector<uint32_t> Counts(std::string_view name) = 0;
        virtual bool Flag(std::string_view name) = 0;
        virtual void RequireAllRead() = 0;
    };

    class CommandLineOptions final : public OptionReader
    {
    public:
        CommandLineOptions(std::string_view command, std::vector<std::string>& options) : m_command(command), m_options(options) {}

        std::string Shown(std::string_view name) const override { return CommandLineName(name); }
        std::string RequireText(std::string_view name) override;
        std::optional<std::string> Text(std::string_view name) override;
        std::optional<uint32_t> Count(std::string_view name) override;
        std::vector<uint32_t> Counts(std::string_view name) override;
        bool Flag(std::string_view name) override;
        void RequireAllRead() override { RequireNoOptionsLeft(m_command, m_options); }

    private:
        std::string_view m_command;
        std::vector<std::string>& m_options;
    };

    ArchiveLayout ReadArchiveLayout(OptionReader& options);

    struct ClientOptions
    {
        std::string locale;
        std::filesystem::path wdbFolder;
        SpellText::Branch branch = SpellText::Branch::Both;
    };

    ClientOptions TakeClientOptions(std::vector<std::string>& args);

    inline constexpr const char* kClientOptionsUsage =
        "  --locale xxXX        locale folder to use (default: the one the client would pick)\n"
        "  --wdb <folder>       the caches whose *.wdb files become tables such as ItemCache and QuestCache (default: Cache\\WDB\\<locale>)\n"
        "  --cond both|true|false  how $?cond[a][b] in spell texts is rendered (default: both -> [a | b])\n";
}
