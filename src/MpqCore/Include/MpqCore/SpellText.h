#pragma once

#include "MpqCore/DbcSet.h"
#include "MpqCore/LoadOrder.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace mpq
{
    class SpellClient;

    // Expands the client's $-tokens in spell descriptions as SpellParserParseText (Wow.exe 3.3.5a @ 0x57ABC0, Wow-64.exe 5.4.8
    // @ 0x140972140) does, without a character: a ${...} that reads the character ($AP, $mwb, $SPH, ...) stays a formula over
    // those variables. A 3.3.5a spell shows at its base level; a 5.4.8 spell that scales with SpellScaling at level 90.
    // Also prints a spell row decoded with the release's enums.
    class SpellText
    {
    public:
        enum class Branch { Both, True, False };   // how $?cond[a][b] is rendered when the condition reads the character

        SpellText(DbcSet& set, ClientRelease release);
        ~SpellText();
        SpellText(const SpellText&) = delete;
        SpellText& operator=(const SpellText&) = delete;

        std::string Format(uint32_t spellId, std::string_view text, Branch branch = Branch::Both);
        // The spell's description, or with aura its aura description, expanded; nothing for a missing spell.
        std::optional<std::string> DescriptionText(uint32_t spellId, bool aura, Branch branch = Branch::Both);
        std::string Describe(uint32_t spellId, Branch branch = Branch::Both, std::string* error = nullptr);

        struct Match
        {
            uint32_t id;
            std::string name;
            std::string rank;
            bool playerSpell;
        };
        std::vector<Match> FindByName(std::string_view needle, size_t limit = 50);

    private:
        class MathParser;
        struct MathValue
        {
            float number = 0.0f;
            std::string formula;
        };

        std::string Expand(uint32_t spellId, std::string_view text, int depth);
        bool ReplaceToken(uint32_t spellId, std::string_view text, size_t& pos, int depth, std::string& out);
        void Expression(uint32_t spellId, std::string_view text, size_t& pos, size_t close, int depth, std::string& out);
        std::optional<size_t> Conditional(uint32_t spellId, std::string_view text, size_t pos, int depth, std::string& out);
        std::string ExpandOther(uint32_t spellId, bool aura, int depth);
        std::string VariableDefinition(uint32_t spellId, std::string_view name);
        MathValue VariableValue(uint32_t spellId, std::string_view name, int depth);

        DbcSet& m_set;
        std::unique_ptr<SpellClient> m_client;
        Branch m_branch = Branch::Both;
        int32_t m_lastNumber = 1;
        bool m_variablesDropped = false;
    };
}
