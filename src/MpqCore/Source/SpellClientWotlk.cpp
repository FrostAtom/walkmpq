#include "SpellClient.h"

#include "MpqCore/SpellEnums.h"
#include "MpqCore/Strings.h"

#include <compare>

namespace mpq
{
    namespace
    {
        constexpr int32_t kDefaultPeriodMs = 5000;
        constexpr uint32_t kFixedPeriodProc = 0x1;
        constexpr uint32_t kStartPeriodicAtApply = 0x200;   // attributesExE

        constexpr SpellListing kLearnedFrom[] = { { "SkillLineAbility", "spell" } };
        constexpr SpellColumns kColumns{ "name", "nameSubtext", "description", "auraDescription", "descriptionVariablesId", kLearnedFrom };

        class Col
        {
        public:
            Col(std::string_view stem, int index)
            {
                const size_t n = stem.copy(m_text, sizeof(m_text) - kIndexRoom);
                m_text[n] = '_';
                m_size = std::to_chars(m_text + n + 1, m_text + sizeof(m_text), index).ptr - m_text;
            }

            operator std::string_view() const { return std::string_view(m_text, m_size); }

        private:
            static constexpr size_t kIndexRoom = 8;

            char m_text[48];
            size_t m_size;
        };

        // Spell_C_GetMinMaxPoints @ 0x7FF770 at the spell's base level, without the character's modifiers: int32 wrap as in the client.
        void EffectRange(const DbcSet::Table& t, uint32_t row, int e, int32_t& lo, int32_t& hi)
        {
            const uint32_t bp = (uint32_t)t.Int(row, Col("effectBasePoints", e));
            lo = (int32_t)(bp + 1u);
            hi = (int32_t)(bp + (uint32_t)t.Int(row, Col("effectDieSides", e)));
        }

        // What the effect itself applies, as opposed to what the tooltip prints: a die without sides adds nothing.
        void AppliedRange(const DbcSet::Table& t, uint32_t row, int e, int32_t& lo, int32_t& hi)
        {
            const uint32_t bp = (uint32_t)t.Int(row, Col("effectBasePoints", e));
            const int32_t dieSides = t.Int(row, Col("effectDieSides", e));
            lo = (int32_t)(bp + (dieSides >= 1 ? 1u : 0u));
            hi = (int32_t)(bp + (uint32_t)std::max(dieSides, 0));
        }

        // Spell_C_GetDuration @ 0x800A70 at the spell's base level.
        int32_t DurationMs(DbcSet& set, const DbcSet::Table& spell, uint32_t row)
        {
            const auto* dur = set.Get("SpellDuration");
            auto drow = dur ? dur->Row(spell.Int(row, "durationIndex")) : std::nullopt;
            return drow ? std::min(dur->Int(*drow, "duration"), dur->Int(*drow, "maxDuration")) : 0;
        }

        float Radius(DbcSet& set, int32_t index)
        {
            const auto* radius = set.Get("SpellRadius");
            const auto row = radius ? radius->Row(index) : std::nullopt;
            return row ? radius->Float(*row, "radius") : 0.0f;
        }

        // The part of s_mathVariables @ 0xACE8F8 that MathState::GetVariableValue @ 0x5782D0 reads from the active player.
        constexpr std::string_view kCharacterVariables[] = {
            "STR", "AGI", "STA", "INT", "SPI", "str", "agi", "sta", "int", "spi", "ap", "AP", "rap", "RAP",
            "mwb", "MWB", "owb", "OWB", "rwb", "RWB", "mw", "MW", "ow", "OW", "rw", "RW", "ar", "AR",
            "mws", "MWS", "ows", "OWS", "rws", "RWS", "pl", "PL", "hnd", "HND",
            "sp", "SP", "sph", "spfi", "spn", "spfr", "sps", "spa", "SPH", "SPFI", "SPN", "SPFR", "SPS", "SPA",
            "bh", "BH", "ph", "pfi", "pn", "pfr", "ps", "pa", "PH", "PFI", "PN", "PFR", "PS", "PA", "pbh", "pBH", "pbhd", "pBHD",
        };

        // The part of s_mathVariables that reads the spell record.
        std::optional<float> RecordVariable(DbcSet& set, const DbcSet::Table& t, uint32_t r, std::string_view name)
        {
            const char last = name.empty() ? '\0' : name.back();
            const bool hasIndex = last >= '1' && last <= '3';
            const int e = hasIndex ? last - '1' : 0;
            const std::string_view letters = hasIndex ? name.substr(0, name.size() - 1) : name;
            const auto indexed = [&](const char* stem, bool isFloat) -> std::optional<float> {
                if (!hasIndex)
                    return std::nullopt;
                return isFloat ? t.Float(r, Col(stem, e)) : (float)t.Int(r, Col(stem, e));
            };
            const auto single = [&](const char* column) -> std::optional<float> {
                if (hasIndex)
                    return std::nullopt;
                return (float)t.Int(r, column);
            };
            if (letters == "m" || letters == "M")
            {
                if (!hasIndex)
                    return std::nullopt;
                int32_t lo, hi;
                EffectRange(t, r, e, lo, hi);
                return (float)(letters == "m" ? lo : hi);
            }
            if (EqualsI(letters, "a"))
                return hasIndex ? std::optional<float>(Radius(set, t.Int(r, Col("effectRadiusIndex", e)))) : std::nullopt;
            if (EqualsI(letters, "d"))
                return hasIndex ? std::nullopt : std::optional<float>(DurationMs(set, t, r) * 0.001f);
            if (EqualsI(letters, "t"))
            {
                if (!hasIndex)
                    return std::nullopt;
                return t.UInt(r, "procTypeMask") & kFixedPeriodProc ? (float)kDefaultPeriodMs : (float)t.Int(r, Col("effectAuraPeriod", e));
            }
            if (EqualsI(letters, "c"))
                return single("manaCost");
            if (EqualsI(letters, "p"))
                return single("manaPerSecond");
            if (EqualsI(letters, "h"))
                return single("procChance");
            if (EqualsI(letters, "n"))
                return single("procCharges");
            if (EqualsI(letters, "u"))
                return single("cumulativeAura");
            if (EqualsI(letters, "v"))
                return single("maxTargetLevel");
            if (EqualsI(letters, "i"))
                return single("maxTargets");
            if (EqualsI(letters, "x"))
                return indexed("effectChainTargets", false);
            if (EqualsI(letters, "q"))
                return indexed("effectMiscValue", false);
            if (EqualsI(letters, "b"))
                return indexed("effectPointsPerCombo", true);
            if (EqualsI(letters, "e"))
                return indexed("effectAmplitude", true);
            if (EqualsI(letters, "f"))
                return indexed("effectChainAmplitude", true);
            if (EqualsI(letters, "bc"))
                return indexed("effectBonusCoefficient", true);
            return std::nullopt;
        }

        // Index of the matching close bracket for the open bracket at pos.
        size_t MatchBracket(std::string_view s, size_t pos, char open, char close)
        {
            int depth = 0;
            for (size_t i = pos; i < s.size(); ++i)
            {
                if (s[i] == open)
                    ++depth;
                else if (s[i] == close && --depth == 0)
                    return i;
            }
            return std::string_view::npos;
        }

        struct RowHit
        {
            uint32_t row;
            int column;

            auto operator<=>(const RowHit&) const = default;
        };

        using RowHits = boost::container::small_vector<RowHit, 16>;

        RowHits RowsHoldingInAnyColumn(const DbcSet::Table& t, const char* stem, int columnCount, int32_t value)
        {
            RowHits hits;
            for (int column = 0; column < columnCount; ++column)
                for (uint32_t row : t.RowsWhere(t.Column(Col(stem, column)), value))
                    hits.push_back(RowHit{ row, column });
            std::sort(hits.begin(), hits.end());
            return hits;
        }

        // Wow.exe 3.3.5a (12340): a Spell row holds the whole spell, three effects in columns.
        class Wotlk final : public SpellClient
        {
        public:
            explicit Wotlk(DbcSet& set) : SpellClient(set, kColumns, kDefaultPeriodMs, {}) {}

            std::optional<SpellValues> Values(uint32_t spellId) override
            {
                const auto* spell = set.Get("Spell");
                const auto row = spell ? spell->Row((int32_t)spellId) : std::nullopt;
                if (!row)
                    return std::nullopt;
                const auto& t = *spell;
                const uint32_t r = *row;
                SpellValues v;
                v.durationMs = DurationMs(set, t, r);
                v.procChance = t.Int(r, "procChance");
                v.procCharges = t.Int(r, "procCharges");
                v.stackAmount = t.Int(r, "cumulativeAura");
                v.maxTargets = t.Int(r, "maxTargets");
                v.maxTargetLevel = t.Int(r, "maxTargetLevel");
                v.procFlags = t.UInt(r, "procTypeMask");
                const auto* range = set.Get("SpellRange");
                const auto rangeRow = range ? range->Row(std::max(t.Int(r, "rangeIndex"), 1)) : std::nullopt;
                v.rangeMax = rangeRow ? range->Float(*rangeRow, "rangeMax_0") : 0.0f;
                v.cost = t.Int(r, "manaCost");
                v.costPerSecond = t.Int(r, "manaPerSecond");
                v.startsPeriodicAtApply = (t.UInt(r, "attributesExE") & kStartPeriodicAtApply) != 0;
                for (int e = 0; e < 3; ++e)
                {
                    SpellEffectValues& effect = v.effects.emplace_back();
                    int32_t lo, hi;
                    EffectRange(t, r, e, lo, hi);
                    effect.minPoints = (float)lo;
                    effect.maxPoints = (float)hi;
                    effect.periodMs = t.Int(r, Col("effectAuraPeriod", e));
                    effect.comboPoints = t.Float(r, Col("effectPointsPerCombo", e));
                    effect.valueMultiplier = t.Float(r, Col("effectAmplitude", e));
                    effect.damageMultiplier = t.Float(r, Col("effectChainAmplitude", e));
                    effect.chainTargets = t.Int(r, Col("effectChainTargets", e));
                    effect.miscValue = t.Int(r, Col("effectMiscValue", e));
                    effect.radius = effect.radiusMax = Radius(set, t.Int(r, Col("effectRadiusIndex", e)));
                }
                return v;
            }

            // One digit; 4 to 9 are an index all the same and read effect 0.
            EffectIndex ParseEffectIndex(std::string_view text, size_t pos, const SpellValues&) const override
            {
                const char next = pos + 1 < text.size() ? text[pos + 1] : '\0';
                const bool hasIndex = next >= '1' && next <= '9';
                return { hasIndex && next <= '3' ? next - '1' : 0, hasIndex ? 1u : 0u };
            }

            void OverTime(float& minPoints, float& maxPoints, int32_t durationMs, int32_t periodMs, bool startsAtApply) const override
            {
                const int32_t total = durationMs + (startsAtApply ? periodMs : 0);
                minPoints = minPoints * total / periodMs;
                maxPoints = total * maxPoints / periodMs;
            }

            void WritePoints(const PointsShown& p, std::string& out) const override
            {
                const auto shown = [&](const WholeValue& whole, float v) { return whole.isWhole ? fmt::to_string(whole.number) : fmt::format("{:.1f}", v); };
                if (p.letter == 'm')
                    out += shown(p.low, p.minValue);
                else if (p.letter == 'M')
                    out += shown(p.high, p.maxValue);
                else if (p.single)
                    out += p.low.isWhole || p.letter != 'S' ? fmt::to_string(p.low.number) : fmt::format("{:.1f}", p.minValue);
                else if (p.low.isWhole && p.high.isWhole)
                    fmt::format_to(std::back_inserter(out), "{} to {}", p.low.number, p.high.number);
                else if (p.letter == 'S')
                    fmt::format_to(std::back_inserter(out), "{:.1f} to {:.1f}", p.minValue, p.maxValue);
                else
                    fmt::format_to(std::back_inserter(out), "{} to {}", TruncatedInt(p.minValue), p.high.isWhole ? p.high.number : TruncatedInt(p.maxValue) + 1);
            }

            void WriteWhole(int32_t value, std::string& out) const override
            {
                fmt::format_to(std::back_inserter(out), "{}", value);
            }

            void WriteExpression(float value, int decimals, std::string& out) const override
            {
                fmt::format_to(std::back_inserter(out), "{:.{}f}", value, decimals);
            }

            // Bodies nest; the else must follow at once and may be missing.
            ConditionalParts ParseConditional(std::string_view text, size_t pos) const override
            {
                ConditionalParts parts;
                for (;;)
                {
                    const size_t open = text.find('[', pos);
                    const size_t close = open == std::string_view::npos ? open : MatchBracket(text, open, '[', ']');
                    if (close == std::string_view::npos)
                        return parts;
                    parts.conditions.push_back(text.substr(pos, open - pos));
                    parts.bodies.push_back(text.substr(open + 1, close - open - 1));
                    pos = close + 1;
                    if (pos < text.size() && text[pos] == '[')
                    {
                        const size_t end = MatchBracket(text, pos, '[', ']');
                        if (end == std::string_view::npos)
                            return parts;
                        parts.elseBody = text.substr(pos + 1, end - pos - 1);
                        parts.hasElse = true;
                        pos = end + 1;
                        break;
                    }
                    if (pos >= text.size() || text[pos] != '?')
                        break;
                    ++pos;
                }
                parts.end = pos;
                parts.valid = true;
                return parts;
            }

            // Every condition of 3.3.5a reads the character.
            Truth Condition(std::string_view, const SpellValues*) const override
            {
                return Truth::Unknown;
            }

            std::optional<float> Quotient(float dividend, float divisor) const override
            {
                return dividend / divisor;
            }

            bool IsCharacterVariable(std::string_view name) const override
            {
                return std::find(std::begin(kCharacterVariables), std::end(kCharacterVariables), name) != std::end(kCharacterVariables);
            }

            std::optional<float> SpellVariable(uint32_t spellId, std::string_view name) override
            {
                const auto* spell = set.Get("Spell");
                const auto row = spell ? spell->Row((int32_t)spellId) : std::nullopt;
                return row ? RecordVariable(set, *spell, *row, name) : std::nullopt;
            }

            std::optional<size_t> WriteOwnToken(const OwnToken&) override
            {
                return std::nullopt;
            }

            void Describe(uint32_t spellId, std::string& o) override
            {
                const auto& t = *set.Get("Spell");
                const uint32_t r = *t.Row((int32_t)spellId);
                SpellReport report(set, ClientRelease::Wotlk, kColumns, o);
                const auto flagsLine = [&](const char* column, const char* setName) { report.FlagsLine(column, setName, t.UInt(r, column)); };

                report.Field("schoolMask", report.Flags("schoolMask", t.UInt(r, "schoolMask")));
                report.Field("dispelType", report.Named("dispel", t.Int(r, "dispelType")));
                report.Field("mechanic", report.Named("mechanic", t.Int(r, "mechanic")));
                report.EndLine();
                report.Field("spellClassSet", report.Named("family", t.Int(r, "spellClassSet")));
                report.Field("spellClassMask", fmt::format("0x{:08X} 0x{:08X} 0x{:08X}", t.UInt(r, "spellClassMask_0"), t.UInt(r, "spellClassMask_1"), t.UInt(r, "spellClassMask_2")));
                report.EndLine();
                for (const char* column : { "baseLevel", "spellLevel", "maxLevel", "maxTargetLevel" })
                    report.NonZero(column, t.Int(r, column));
                report.EndLine();

                const EnumSet* powers = FindEnumSet(ClientRelease::Wotlk, "power");
                report.Field("powerType", EnumNameOr(*powers, t.Int(r, "powerType")));
                for (const char* column : { "manaCost", "manaCostPct", "manaPerSecond" })
                    report.NonZero(column, t.Int(r, column));
                report.EndLine();
                const int32_t castIdx = t.Int(r, "castingTimeIndex");
                const auto* cast = set.Get("SpellCastTimes");
                auto crow = cast ? cast->Row(castIdx) : std::nullopt;
                report.Field("castingTimeIndex", fmt::format("{} ({})", castIdx, crow ? Seconds(cast->Int(*crow, "base")) : "instant"));
                for (const char* column : { "recoveryTime", "categoryRecoveryTime", "startRecoveryTime" })
                    if (const int32_t ms = t.Int(r, column))
                        report.Field(column, Seconds(ms));
                report.NonZero("category", t.Int(r, "category"));
                report.EndLine();

                const int32_t rangeIdx = t.Int(r, "rangeIndex");
                const auto* rng = set.Get("SpellRange");
                auto rrow = rng ? rng->Row(rangeIdx) : std::nullopt;
                report.Field("rangeIndex", rrow ? fmt::format("{} \"{}\" {}-{} yd hostile, {}-{} friend", rangeIdx, rng->Text(*rrow, "displayName"),
                                                              FormatNumber(rng->Float(*rrow, "rangeMin_0")), FormatNumber(rng->Float(*rrow, "rangeMax_0")),
                                                              FormatNumber(rng->Float(*rrow, "rangeMin_1")), FormatNumber(rng->Float(*rrow, "rangeMax_1")))
                                                : fmt::to_string(rangeIdx));
                report.Field("durationIndex", fmt::format("{} ({})", t.Int(r, "durationIndex"), DurationText(DurationMs(set, t, r))));
                report.NonZero("speed", t.Float(r, "speed"));
                report.EndLine();

                if (const int32_t icon = t.Int(r, "spellIconId"))
                    report.Field("spellIconId", fmt::format("{} {}", icon, report.Lookup("SpellIcon", icon, "textureFilename")));
                report.NonZero("spellVisualId_0", t.Int(r, "spellVisualId_0"));
                report.NonZero("spellVisualId_1", t.Int(r, "spellVisualId_1"));
                report.NonZero("cumulativeAura", t.Int(r, "cumulativeAura"));
                report.EndLine();
                if (const int32_t defense = t.Int(r, "defenseType"))
                    report.Field("defenseType", report.Named("defense", defense));
                if (const int32_t prevention = t.Int(r, "preventionType"))
                    report.Field("preventionType", report.Named("prevention", prevention));
                report.EndLine();
                o += "\n";

                for (const char* a : { "attributes", "attributesEx", "attributesExB", "attributesExC", "attributesExD", "attributesExE", "attributesExF", "attributesExG" })
                    flagsLine(a, a);
                flagsLine("procTypeMask", "procTypeMask");
                report.NonZero("procChance", t.Int(r, "procChance"));
                report.NonZero("procCharges", t.Int(r, "procCharges"));
                report.EndLine();
                for (const char* a : { "targets", "interruptFlags", "auraInterruptFlags", "channelInterruptFlags" })
                    flagsLine(a, a);
                flagsLine("shapeshiftMask_0", "shapeshiftMask");
                flagsLine("shapeshiftExclude_0", "shapeshiftMask");
                flagsLine("targetCreatureType", "creatureTypeMask");
                for (const char* c : { "casterAuraState", "excludeCasterAuraState", "targetAuraState", "excludeTargetAuraState" })
                    if (const int32_t v = t.Int(r, c))
                        report.Field(c, report.Named("auraState", v));
                report.EndLine();
                for (const char* c : { "casterAuraSpell", "targetAuraSpell", "excludeCasterAuraSpell", "excludeTargetAuraSpell" })
                    if (int32_t v = t.Int(r, c))
                        report.Field(c, report.SpellName(v));
                report.EndLine();
                if (t.Int(r, "equippedItemClass") >= 0)
                {
                    report.Field("equippedItemClass", report.Named("itemClass", t.Int(r, "equippedItemClass")));
                    report.Field("equippedItemSubclass", fmt::format("0x{:X}", t.UInt(r, "equippedItemSubclass")));
                    report.Field("equippedItemInvTypes", fmt::format("0x{:X}", t.UInt(r, "equippedItemInvTypes")));
                    report.EndLine();
                }
                for (int i = 0; i < 8; ++i)
                    if (int32_t item = t.Int(r, Col("reagent", i)))
                        report.Field(Col("reagent", i), fmt::format("item {} x{}", item, t.Int(r, Col("reagentCount", i))));
                report.EndLine();
                if (int32_t v = t.Int(r, "descriptionVariablesId"))
                {
                    std::string vars = report.Lookup("SpellDescriptionVariables", v, "variables");
                    boost::algorithm::replace_all(vars, "\r", "");
                    boost::algorithm::replace_all(vars, "\n", "\n    ");
                    fmt::format_to(std::back_inserter(o), "  descriptionVariablesId: {}\n    {}\n", v, vars);
                }
                o += "\n";

                for (int e = 0; e < 3; ++e)
                {
                    const int32_t effect = t.Int(r, Col("effect", e));
                    if (!effect)
                        continue;
                    int32_t lo, hi;
                    AppliedRange(t, r, e, lo, hi);
                    const int32_t aura = t.Int(r, Col("effectAura", e));
                    report.indent = "  ";
                    report.Field(Col("effect", e), report.Named("effect", effect));
                    if (aura)
                        report.Field(Col("effectAura", e), report.Named("aura", aura));
                    report.EndLine();

                    report.indent = "    ";
                    report.Field("value", PointRange(lo, hi));
                    report.Field(Col("effectBasePoints", e), fmt::to_string(t.Int(r, Col("effectBasePoints", e))));
                    report.Field(Col("effectDieSides", e), fmt::to_string(t.Int(r, Col("effectDieSides", e))));
                    for (const char* stem : { "effectRealPointsPerLevel", "effectPointsPerCombo", "effectBonusCoefficient" })
                        report.NonZero(Col(stem, e), t.Float(r, Col(stem, e)));
                    report.EndLine();
                    for (const char* stem : { "implicitTargetA", "implicitTargetB" })
                        if (const int32_t target = t.Int(r, Col(stem, e)))
                            report.Field(Col(stem, e), report.Named("target", target));
                    report.EndLine();

                    const int32_t miscA = t.Int(r, Col("effectMiscValue", e));
                    const std::string miscNote = report.MiscValueNote(effect, aura, miscA);
                    if (miscA || !miscNote.empty())
                        report.Field(Col("effectMiscValue", e), fmt::to_string(miscA) + miscNote);
                    report.NonZero(Col("effectMiscValueB", e), t.Int(r, Col("effectMiscValueB", e)));
                    if (const int32_t mechanic = t.Int(r, Col("effectMechanic", e)))
                        report.Field(Col("effectMechanic", e), report.Named("mechanic", mechanic));
                    if (const int32_t period = t.Int(r, Col("effectAuraPeriod", e)))
                        report.Field(Col("effectAuraPeriod", e), Seconds(period));
                    report.NonZero(Col("effectAmplitude", e), t.Float(r, Col("effectAmplitude", e)));
                    report.NonZero(Col("effectChainTargets", e), t.Int(r, Col("effectChainTargets", e)));
                    report.NonZero(Col("effectChainAmplitude", e), t.Float(r, Col("effectChainAmplitude", e)));
                    report.NonZero(Col("effectItemType", e), t.Int(r, Col("effectItemType", e)));
                    report.EndLine();
                    if (int32_t radius = t.Int(r, Col("effectRadiusIndex", e)))
                    {
                        const auto* rad = set.Get("SpellRadius");
                        auto rr = rad ? rad->Row(radius) : std::nullopt;
                        report.Field(Col("effectRadiusIndex", e), fmt::format("{} ({} yd)", radius, rr ? FormatNumber(rad->Float(*rr, "radius")) : "?"));
                        report.EndLine();
                    }
                    if (int32_t trig = t.Int(r, Col("effectTriggerSpell", e)))
                    {
                        report.Field(Col("effectTriggerSpell", e), report.SpellName(trig));
                        report.EndLine();
                    }
                    const std::string maskStem = std::string("effectSpellClassMask") + (char)('A' + e);
                    const uint32_t m0 = t.UInt(r, Col(maskStem.c_str(), 0)), m1 = t.UInt(r, Col(maskStem.c_str(), 1)), m2 = t.UInt(r, Col(maskStem.c_str(), 2));
                    if (m0 | m1 | m2)
                    {
                        report.Field(maskStem, fmt::format("0x{:08X} 0x{:08X} 0x{:08X}", m0, m1, m2));
                        report.EndLine();
                        const int familyCol = t.Column("spellClassSet"), mask0 = t.Column("spellClassMask_0"), mask1 = t.Column("spellClassMask_1"), mask2 = t.Column("spellClassMask_2");
                        const int32_t family = t.Int(r, familyCol);
                        std::string affected;
                        int count = 0;
                        for (uint32_t k : t.RowsWhere(familyCol, family))
                        {
                            if (!((t.UInt(k, mask0) & m0) || (t.UInt(k, mask1) & m1) || (t.UInt(k, mask2) & m2)))
                                continue;
                            if (count++ < 12)
                                affected += fmt::format("{}{} {}", affected.empty() ? "" : ", ", t.Int(k, "id"), t.Text(k, "name"));
                        }
                        if (count)
                            fmt::format_to(std::back_inserter(o), "    affects: {} spell(s): {}{}\n", count, affected, count > 12 ? ", ..." : "");
                    }
                }
                report.indent = "  ";

                std::string triggeredBy;
                const RowHits triggers = RowsHoldingInAnyColumn(t, "effectTriggerSpell", 3, (int32_t)spellId);
                for (size_t i = 0; i < triggers.size() && i < 12; ++i)
                {
                    const auto& [k, e] = triggers[i];
                    triggeredBy += fmt::format("{}{} {} (effect_{})", i ? ", " : "", t.Int(k, "id"), t.Text(k, "name"), e);
                }
                if (!triggers.empty())
                    fmt::format_to(std::back_inserter(o), "\n  triggered by: {}{}\n", triggeredBy, triggers.size() > 12 ? ", ..." : "");

                if (const auto* sla = set.Get("SkillLineAbility"))
                {
                    for (uint32_t k : sla->RowsWhere(sla->Column("spell"), (int32_t)spellId))
                    {
                        const int32_t skill = sla->Int(k, "skillLine");
                        fmt::format_to(std::back_inserter(o), "  SkillLineAbility: skillLine {} {}   classMask {}   raceMask 0x{:X}   minSkillLineRank {}   supercededBySpell {}\n", skill,
                                       report.Lookup("SkillLine", skill, "displayName"), report.Flags("classMask", sla->UInt(k, "classMask")),
                                       sla->UInt(k, "raceMask"), sla->Int(k, "minSkillLineRank"), sla->Int(k, "supercededBySpell"));
                    }
                }
                if (const auto* talent = set.Get("Talent"))
                {
                    for (const auto& [k, rk] : RowsHoldingInAnyColumn(*talent, "spellRank", 9, (int32_t)spellId))
                        fmt::format_to(std::back_inserter(o), "  Talent: id {} tabId {} ({})  tierId {}  columnIndex {}  spellRank_{}\n", talent->Int(k, "id"), talent->Int(k, "tabId"),
                                       report.Lookup("TalentTab", talent->Int(k, "tabId"), "name"), talent->Int(k, "tierId"), talent->Int(k, "columnIndex"), rk);
                }
                if (const auto* glyph = set.Get("GlyphProperties"))
                {
                    for (uint32_t k : glyph->RowsWhere(glyph->Column("spellId"), (int32_t)spellId))
                        fmt::format_to(std::back_inserter(o), "  GlyphProperties: id {}  glyphSlotFlags {}\n", glyph->Int(k, "id"), glyph->Int(k, "glyphSlotFlags"));
                }
            }
        };
    }

    std::unique_ptr<SpellClient> WotlkSpellClient(DbcSet& set)
    {
        return std::make_unique<Wotlk>(set);
    }
}
