#pragma once

#include "MpqCore/DbcSet.h"
#include "MpqCore/LoadOrder.h"

#include <boost/container/small_vector.hpp>

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace mpq
{
    // What SpellParserReplaceText reads of one effect, at the level SpellText shows the spell at.
    struct SpellEffectValues
    {
        float minPoints = 0.0f;
        float maxPoints = 0.0f;
        int32_t periodMs = 0;
        float comboPoints = 0.0f;
        float valueMultiplier = 0.0f;
        float damageMultiplier = 1.0f;   // 5.4.8 $f of an effect the spell lacks
        int32_t chainTargets = 0;
        int32_t miscValue = 0;
        float radius = 0.0f;
        float radiusMax = 0.0f;
    };

    struct SpellValues
    {
        int32_t durationMs = 0;
        int32_t procChance = 0;
        int32_t procCharges = 0;
        int32_t stackAmount = 0;
        int32_t maxTargets = 0;
        int32_t maxTargetLevel = 0;
        uint32_t procFlags = 0;
        float rangeMax = 0.0f;
        int32_t cost = 0;
        int32_t costPerSecond = 0;
        bool startsPeriodicAtApply = false;
        boost::container::small_vector<SpellEffectValues, 3> effects;   // never empty: an index past them reads effect 0
    };

    // A table listing spells a player learns, by its column holding the spell.
    struct SpellListing
    {
        std::string_view table;
        std::string_view spellColumn;
    };

    // Where a release keeps a spell's texts; SpellDescriptionVariables has its text in column 1 in both.
    struct SpellColumns
    {
        std::string_view name;
        std::string_view rank;
        std::string_view description;
        std::string_view auraDescription;
        std::string_view variablesId;
        std::span<const SpellListing> learnedFrom;
    };

    struct EffectIndex
    {
        int index = 0;
        size_t length = 0;   // the digits after the letter
    };

    struct MathFunction
    {
        std::string_view name;
        int argCount;
        float (*call)(DbcSet& set, const float* args);
    };

    enum class Truth : uint8_t { False, True, Unknown };

    // $?cond[body]?cond[body][else]; a parse with no bodies stands for nothing up to end.
    struct ConditionalParts
    {
        boost::container::small_vector<std::string_view, 4> conditions;   // one per body
        boost::container::small_vector<std::string_view, 4> bodies;
        std::string_view elseBody;
        bool hasElse = false;
        size_t end = 0;
        bool valid = false;
    };

    struct WholeValue
    {
        int32_t number;
        bool isWhole;
    };

    // A $s, $m or $o after the rounding of SpellParserReplaceText, for the release to print.
    struct PointsShown
    {
        char letter;
        float minValue;
        float maxValue;
        WholeValue low;
        WholeValue high;
        bool single;   // one value before the multiplier
    };

    // A token only one release has ($k, $w, $@spelldesc, ...).
    struct OwnToken
    {
        char letter;
        std::string_view text;
        size_t pos;     // at the letter
        size_t after;   // past the letter and its effect index
        uint32_t spellId;
        std::string& out;
        const std::function<std::string(uint32_t spellId, bool aura)>& expandOther;   // SpellParserParseText of another spell
    };

    // The part of the spell parser that differs between Wow.exe 3.3.5a and Wow-64.exe 5.4.8: where a release keeps a spell's
    // values and how it reads and prints them. SpellText runs the rest.
    class SpellClient
    {
    public:
        SpellClient(DbcSet& set, const SpellColumns& columns, int32_t defaultPeriodMs, std::span<const MathFunction> ownFunctions)
            : set(set), columns(columns), defaultPeriodMs(defaultPeriodMs), ownFunctions(ownFunctions)
        {
        }
        virtual ~SpellClient() = default;
        SpellClient(const SpellClient&) = delete;
        SpellClient& operator=(const SpellClient&) = delete;

        DbcSet& set;
        const SpellColumns& columns;
        const int32_t defaultPeriodMs;                    // $t of a fixed-period proc, $o of an effect without a period
        const std::span<const MathFunction> ownFunctions;  // besides abs .. clamp, which both have

        virtual std::optional<SpellValues> Values(uint32_t spellId) = 0;
        virtual EffectIndex ParseEffectIndex(std::string_view text, size_t pos, const SpellValues& spell) const = 0;   // pos at the letter
        virtual void OverTime(float& minPoints, float& maxPoints, int32_t durationMs, int32_t periodMs, bool startsAtApply) const = 0;
        virtual void WritePoints(const PointsShown& points, std::string& out) const = 0;
        virtual void WriteWhole(int32_t value, std::string& out) const = 0;   // $c, $p
        virtual void WriteExpression(float value, int decimals, std::string& out) const = 0;
        virtual ConditionalParts ParseConditional(std::string_view text, size_t pos) const = 0;   // pos past "$?"
        virtual Truth Condition(std::string_view condition, const SpellValues* spell) const = 0;   // spell: whose aura $w reads
        virtual std::optional<float> Quotient(float dividend, float divisor) const = 0;
        virtual bool IsCharacterVariable(std::string_view name) const = 0;
        virtual std::optional<float> SpellVariable(uint32_t spellId, std::string_view name) = 0;
        virtual std::optional<size_t> WriteOwnToken(const OwnToken& token) = 0;   // where the text goes on; nothing: not a token
        virtual void Describe(uint32_t spellId, std::string& out) = 0;            // the decoded records after the texts
    };

    std::unique_ptr<SpellClient> WotlkSpellClient(DbcSet& set);
    std::unique_ptr<SpellClient> MopSpellClient(DbcSet& set);

    int32_t TruncatedInt(float v);
    std::string Seconds(int32_t ms);
    std::string PointRange(int32_t lo, int32_t hi);
    bool IsWholeTimeUnit(float ms);
    std::string DurationText(int32_t ms);

    // Describe's lines: "label: value" fields joined on a line, values named with the release's enum sets.
    class SpellReport
    {
    public:
        SpellReport(DbcSet& set, ClientRelease release, const SpellColumns& columns, std::string& out)
            : m_set(set), m_release(release), m_columns(columns), m_out(out)
        {
        }

        std::string_view indent = "  ";

        void Field(std::string_view label, std::string_view value);
        void NonZero(std::string_view label, double value);
        void EndLine();
        void FlagsLine(std::string_view label, std::string_view setName, uint32_t value);   // written at once, on a line of its own

        std::string Named(std::string_view setName, int32_t value) const;   // "NAME (value)"
        std::string Flags(std::string_view setName, uint32_t value) const;
        std::string Lookup(std::string_view table, int32_t id, std::string_view column) const;
        std::string Lookup(std::string_view table, int32_t id, int column) const;
        std::string SpellName(int32_t id) const;   // id "name (rank)"
        std::string MiscValueNote(int32_t effect, int32_t aura, int32_t miscValue) const;   // what the misc value of the effect names

    private:
        DbcSet& m_set;
        ClientRelease m_release;
        const SpellColumns& m_columns;
        std::string& m_out;
        std::string m_line;
    };
}
