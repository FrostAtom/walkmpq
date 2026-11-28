#include "SpellClient.h"

#include "MpqCore/SpellEnums.h"
#include "MpqCore/Strings.h"

namespace mpq
{
    namespace
    {
        constexpr int32_t kDefaultPeriodMs = 5200;   // 0x14057B360: an effect without a period, or a missing one
        constexpr int32_t kScalingLevel = 90;        // the caster a spell scaling with SpellScaling shows for: level 90, its class
        constexpr int32_t kGameTableLevels = 100;    // rows a gt table has per column
        constexpr int32_t kNoScalingClass = 1000;
        constexpr int32_t kNoAuraOptionsProcChance = 101;
        constexpr int kMaxEffects = 32;
        constexpr float kEpsilon = 0.00000023841858f;
        constexpr uint32_t kFixedPeriodProc = 0x1;          // SpellAuraOptions.procFlags
        constexpr uint32_t kStartPeriodicAtApply = 0x200;   // AttributesEx5
        constexpr uint32_t kScalesFromBaseLevel = 0x1000;   // AttributesEx10
        constexpr uint32_t kScalesLikeAnItem = 0x4;         // AttributesEx11: RandPropPoints at the caster's level

        // A specialization's core abilities (Frostbolt, Mortal Strike) and the talents are not on a skill line.
        constexpr SpellListing kLearnedFrom[] = { { "SkillLineAbility", "spellId" }, { "SpecializationSpells", "SpellId" }, { "Talent", "SpellId" } };
        constexpr SpellColumns kColumns{ "SpellName", "Rank", "Description", "ToolTip", "spellDescriptionVariableID", kLearnedFrom };

        // SpellMisc's attribute words; Spell__GetAttributeBits takes their number.
        constexpr std::string_view kAttributeColumns[] = {
            "Attributes", "AttributesEx", "AttributesEx2", "AttributesEx3", "AttributesEx4", "AttributesEx5", "AttributesEx6",
            "AttributesEx7", "AttributesEx8", "AttributesEx9", "AttributesEx10", "AttributesEx11", "AttributesEx12", "AttributesEx13",
        };
        constexpr std::string_view kAttributeSets[] = {
            "attributes", "attributesEx", "attributesExB", "attributesExC", "attributesExD", "attributesExE", "attributesExF", "attributesExG",
            "attributesExH", "attributesExI", "attributesExJ",
        };

        // One row of a table, or none.
        struct Record
        {
            const DbcSet::Table* table = nullptr;
            uint32_t row = 0;

            explicit operator bool() const { return table != nullptr; }
            int32_t Int(std::string_view column) const { return table ? table->Int(row, column) : 0; }
            uint32_t UInt(std::string_view column) const { return (uint32_t)Int(column); }
            float Float(std::string_view column) const { return table ? table->Float(row, column) : 0.0f; }
            std::string Text(std::string_view column) const { return table ? table->Text(row, column) : std::string(); }
        };

        Record RecordOf(DbcSet& set, std::string_view table, int32_t id)
        {
            const auto* t = set.Get(table);
            const auto row = t ? t->Row(id) : std::nullopt;
            return row ? Record{ t, *row } : Record{};
        }

        // Spell keeps the ids of its rows in the other tables; a zero id is no row.
        Record Linked(DbcSet& set, const Record& spell, std::string_view column, std::string_view table)
        {
            const int32_t id = spell.Int(column);
            return id ? RecordOf(set, table, id) : Record{};
        }

        Record FirstWhere(DbcSet& set, std::string_view table, std::string_view column, int32_t value)
        {
            const auto* t = set.Get(table);
            const std::span<const uint32_t> rows = t ? t->RowsWhere(t->Column(column), value) : std::span<const uint32_t>();
            return rows.empty() ? Record{} : Record{ t, rows.front() };
        }

        // The rows of a spell at difficulty 0, as the client takes them outside an instance.
        struct Records
        {
            uint32_t id = 0;
            Record spell;
            Record misc;
            Record auraOptions;
            Record targetRestrictions;
            Record levels;
            Record scaling;
            boost::container::small_vector<Record, 3> effects;   // SpellEffect by EffectIndex, gaps empty, at least one slot

            uint32_t Attribute(size_t word) const { return misc.UInt(kAttributeColumns[word]); }
            bool Scales() const { return scaling && scaling.Int("ScalingClass") != kNoScalingClass; }
        };

        // sub_14039D120: the value of a gt table at a level (from 1) in a column; the value is the second column of every gt table.
        float GameTableValue(DbcSet& set, std::string_view table, int32_t level, int32_t column)
        {
            const auto* gt = set.Get(table);
            const int64_t index = (int64_t)level - 1 + (int64_t)column * kGameTableLevels;
            if (!gt || gt->columns.size() < 2 || index < 0 || index >= gt->file.RecordCount())
                return 0.0f;
            return gt->Float((uint32_t)index, gt->columns[1].name);
        }

        // sub_1408ADC70: the gt column of a scaling class; the negative ones follow the player classes.
        int32_t ClassColumn(DbcSet& set, int32_t scalingClass)
        {
            if (scalingClass >= 0)
                return scalingClass - 1;
            int32_t maxId = 0;
            if (const auto* classes = set.Get("ChrClasses"))
                for (uint32_t r = 0; r < classes->file.RecordCount(); ++r)
                    maxId = std::max(maxId, classes->Int(r, 0));
            return maxId - scalingClass - 1;
        }

        // sub_1408ADD40(level, 3, 5): the points of a rare chest piece at an item level.
        float RarePropertyPoints(DbcSet& set, int32_t itemLevel)
        {
            return (float)RecordOf(set, "RandPropPoints", itemLevel).UInt("RarePropertiesPoints_0");
        }

        // sub_140577F50(caster, scaling, 0) at the caster's level: a short cast time and a low level lower the points.
        float ScalingCoefficient(const Record& scaling)
        {
            float coefficient = 1.0f;
            const int32_t castMin = scaling.Int("CastTimeMin"), castMax = scaling.Int("CastTimeMax"), castMaxLevel = scaling.Int("CastTimeMaxLevel");
            if (kScalingLevel < castMaxLevel && castMax != 0)
                coefficient = (float)(castMin + (kScalingLevel - 1) * (castMax - castMin) / (castMaxLevel - 1)) / (float)castMax;
            const int32_t nerfLevel = scaling.Int("CoefLevelBase");
            if (kScalingLevel < nerfLevel)
            {
                const float base = scaling.Float("CoefBase");
                coefficient *= (1.0f - base) * (float)(kScalingLevel - 1) / (float)(nerfLevel - 1) + base;
            }
            return coefficient;
        }

        // 0x140577010: the effects whose points the client keeps whole.
        bool KeepsWholePoints(int32_t effect, int32_t aura)
        {
            constexpr int32_t kWholeEffects[] = { 2, 8, 9, 10, 17, 30, 31, 58, 62, 67, 75, 121, 146 };
            constexpr int32_t kAuraEffects[] = { 6, 27, 35, 65, 119, 128, 129, 143, 174, 202 };
            constexpr int32_t kWholeAuras[] = { 3, 8, 15, 20, 21, 24, 43, 53, 62, 63, 64, 89, 162 };
            const auto has = [](std::span<const int32_t> values, int32_t v) { return std::find(values.begin(), values.end(), v) != values.end(); };
            return has(kWholeEffects, effect) || (has(kAuraEffects, effect) && has(kWholeAuras, aura));
        }

        struct Points
        {
            float min = 0.0f;
            float max = 0.0f;
        };

        // The end of Spell_C_GetMinMaxPoints: points kept to 1/128, and whole for the effects that keep them so.
        Points Rounded(const Record& effect, float lo, float hi, bool single)
        {
            const auto quantized = [](float v) { return std::floor(v * 128.0f + 0.5f) / 128.0f; };
            lo = quantized(lo);
            hi = quantized(hi);
            if (!KeepsWholePoints(effect.Int("Effect"), effect.Int("EffectApplyAuraName")))
                return { lo, hi };
            if (single)
                return { std::floor(hi + 0.5f), std::floor(hi + 0.5f) };
            return { std::floor(lo), std::ceil(hi) };
        }

        // FormatLargeNumber @ 0x1406D7690 with breakUpLargeNumbers on and the enUS LARGE_NUMBER_SEPERATOR: below 1000 a fraction
        // shows two digits, from 1000 on it is cut.
        std::string LargeNumber(float v)
        {
            if (v >= 1000000.0f)
            {
                const int32_t millions = (int32_t)(v * 0.000001f);
                const float rest = v + (float)(-1000000 * millions);
                const int32_t thousands = rest >= 1000.0f ? (int32_t)(rest * 0.001f) : 0;
                return fmt::format("{},{:03},{:03}", millions, thousands, (int32_t)(rest - (float)(1000 * thousands)));
            }
            if (v >= 1000.0f)
            {
                const int32_t thousands = (int32_t)(v * 0.001f);
                return fmt::format("{},{:03}", thousands, (int32_t)(v - (float)(1000 * thousands)));
            }
            if (v - std::floor(v) > 0.0f)
                return fmt::format("{:.2f}", v);
            return fmt::to_string(TruncatedInt(v));
        }

        // The STRING_SCHOOL_* key of a school mask (sub_1405780B0 over the table @ 0x1412183E0) with its enUS GlobalStrings text.
        struct SchoolName
        {
            uint32_t mask;
            std::string_view text;
        };

        constexpr SchoolName kSchoolNames[] = {
            { 0x01, "Physical" }, { 0x02, "Holy" }, { 0x04, "Fire" }, { 0x08, "Nature" }, { 0x10, "Frost" }, { 0x20, "Shadow" }, { 0x40, "Arcane" },
            { 0x05, "Flamestrike" }, { 0x11, "Froststrike" }, { 0x41, "Spellstrike" }, { 0x21, "Shadowstrike" }, { 0x09, "Stormstrike" },
            { 0x03, "Holystrike" }, { 0x14, "Frostfire" }, { 0x44, "Spellfire" }, { 0x0C, "Firestorm" }, { 0x24, "Shadowflame" }, { 0x06, "Holyfire" },
            { 0x50, "Spellfrost" }, { 0x18, "Froststorm" }, { 0x30, "Shadowfrost" }, { 0x12, "Holyfrost" }, { 0x48, "Spellstorm" },
            { 0x60, "Spellshadow" }, { 0x42, "Divine" }, { 0x28, "Plague" }, { 0x0A, "Holystorm" }, { 0x22, "Twilight" }, { 0x1C, "Elemental" },
            { 0x3E, "Chromatic" }, { 0x7E, "Magic" }, { 0x7F, "Chaos" },
        };

        std::string_view SchoolText(uint32_t mask)
        {
            for (const SchoolName& school : kSchoolNames)
                if (school.mask == mask)
                    return school.text;
            return "Unknown";
        }

        // What MathState::GetVariableValue @ 0x1409704B0 reads for a name of s_mathVariables @ 0x141239BA0.
        enum class Variable : uint8_t
        {
            Character,
            Min,
            Max,
            Radius,
            RadiusMax,
            OverTime,
            Duration,
            Cost,
            CostPerSecond,
            ChainTargets,
            Period,
            ProcChance,
            ProcCharges,
            ComboPoints,
            StackAmount,
            MaxTargetLevel,
            ValueMultiplier,
            MaxTargets,
            DamageMultiplier,
            MiscValue,
            BonusCoefficient,
            AttackPowerCoefficient,
            ProcCooldown,
        };

        struct NamedVariable
        {
            std::string_view name;
            Variable kind;
        };

        constexpr Variable kChar = Variable::Character;
        constexpr NamedVariable kVariables[] = {
            { "STR", kChar }, { "AGI", kChar }, { "STA", kChar }, { "INT", kChar }, { "SPI", kChar },
            { "str", kChar }, { "agi", kChar }, { "sta", kChar }, { "int", kChar }, { "spi", kChar },
            { "m", Variable::Min }, { "M", Variable::Max }, { "a", Variable::Radius }, { "A", Variable::RadiusMax },
            { "o", Variable::OverTime }, { "O", Variable::OverTime }, { "d", Variable::Duration }, { "D", Variable::Duration },
            { "c", Variable::Cost }, { "C", Variable::Cost }, { "p", Variable::CostPerSecond }, { "P", Variable::CostPerSecond },
            { "x", Variable::ChainTargets }, { "X", Variable::ChainTargets }, { "t", Variable::Period }, { "T", Variable::Period },
            { "h", Variable::ProcChance }, { "H", Variable::ProcChance }, { "n", Variable::ProcCharges }, { "N", Variable::ProcCharges },
            { "b", Variable::ComboPoints }, { "B", Variable::ComboPoints }, { "u", Variable::StackAmount }, { "U", Variable::StackAmount },
            { "v", Variable::MaxTargetLevel }, { "V", Variable::MaxTargetLevel }, { "e", Variable::ValueMultiplier }, { "E", Variable::ValueMultiplier },
            { "i", Variable::MaxTargets }, { "I", Variable::MaxTargets }, { "f", Variable::DamageMultiplier }, { "F", Variable::DamageMultiplier },
            { "q", Variable::MiscValue }, { "Q", Variable::MiscValue },
            { "ap", kChar }, { "AP", kChar }, { "rap", kChar }, { "RAP", kChar }, { "mwb", kChar }, { "MWB", kChar }, { "owb", kChar }, { "OWB", kChar },
            { "rwb", kChar }, { "RWB", kChar }, { "mw", kChar }, { "MW", kChar }, { "ow", kChar }, { "OW", kChar }, { "rw", kChar }, { "RW", kChar },
            { "ar", kChar }, { "AR", kChar }, { "mws", kChar }, { "MWS", kChar }, { "ows", kChar }, { "OWS", kChar }, { "rws", kChar }, { "RWS", kChar },
            { "pl", kChar }, { "PL", kChar }, { "hnd", kChar }, { "HND", kChar }, { "sp", kChar }, { "SP", kChar },
            { "sph", kChar }, { "spfi", kChar }, { "spn", kChar }, { "spfr", kChar }, { "sps", kChar }, { "spa", kChar },
            { "SPH", kChar }, { "SPFI", kChar }, { "SPN", kChar }, { "SPFR", kChar }, { "SPS", kChar }, { "SPA", kChar }, { "bh", kChar }, { "BH", kChar },
            { "ph", kChar }, { "pfi", kChar }, { "pn", kChar }, { "pfr", kChar }, { "ps", kChar }, { "pa", kChar },
            { "PH", kChar }, { "PFI", kChar }, { "PN", kChar }, { "PFR", kChar }, { "PS", kChar }, { "PA", kChar },
            { "pbh", kChar }, { "pBH", kChar }, { "pbhd", kChar }, { "pBHD", kChar },
            { "bc", Variable::BonusCoefficient }, { "BC", Variable::BonusCoefficient }, { "bap", Variable::AttackPowerCoefficient },
            { "BAP", Variable::AttackPowerCoefficient }, { "mhp", kChar }, { "MHP", kChar }, { "wdpa", kChar }, { "WDPA", kChar },
            { "spec", kChar }, { "pctH", kChar }, { "pctD", kChar }, { "pctPH", kChar }, { "pctPD", kChar },
            { "proccooldown", Variable::ProcCooldown }, { "procrppm", kChar },
        };

        // sub_14096E760: the letters before the first digit name the variable, case counts.
        const NamedVariable* FindVariable(std::string_view name)
        {
            const std::string_view letters = name.substr(0, name.find_first_of("0123456789"));
            for (const NamedVariable& variable : kVariables)
                if (variable.name == letters)
                    return &variable;
            return nullptr;
        }

        // basehp(class, level) and basemp(class, level), the last two of s_mathFunctions @ 0x141239AC0.
        float BaseStat(DbcSet& set, std::string_view table, const float* args)
        {
            const int32_t playerClass = TruncatedInt(args[0]), level = TruncatedInt(args[1]);
            if ((uint32_t)(playerClass - 1) > 10 || (uint32_t)(level - 1) > 99)
                return 0.0f;
            return GameTableValue(set, table, level, playerClass - 1);
        }

        constexpr MathFunction kOwnFunctions[] = {
            { "basehp", 2, [](DbcSet& set, const float* a) { return BaseStat(set, "gtOCTBaseHPByClass", a); } },
            { "basemp", 2, [](DbcSet& set, const float* a) { return BaseStat(set, "gtOCTBaseMPByClass", a); } },
        };

        // sub_14096EEB0: a number of one to seven digits; anything else is none and leaves pos.
        std::optional<uint32_t> NumberAt(std::string_view text, size_t& pos)
        {
            const size_t end = std::min(text.find_first_not_of("0123456789", pos), text.size());
            if (end == pos || end - pos >= 8)
                return std::nullopt;
            uint32_t value = 0;
            std::from_chars(text.data() + pos, text.data() + end, value);
            pos = end;
            return value;
        }

        // sub_1409701E0 over a $? condition. s, a, p and c read the character and stay Unknown; j reads aura values a spell tooltip
        // does not have: false. A comparison (sub_140970030) of numbers and $w / $W, the aura's amounts, holds or not.
        class ConditionReader
        {
        public:
            ConditionReader(std::string_view text, const SpellValues* spell) : m_text(text), m_spell(spell) {}

            Truth Run() { return Sequence(); }

        private:
            static bool IsDigit(char c) { return c >= '0' && c <= '9'; }

            char Current() const { return m_pos < m_text.size() ? m_text[m_pos] : '\0'; }

            // & and | bind to everything after them; a false left side ends an &, a true one a |.
            Truth Sequence()
            {
                Truth value = Truth::False;
                while (m_pos < m_text.size())
                {
                    const char c = m_text[m_pos];
                    if (c == '$' || IsDigit(c))
                    {
                        value = Comparison();
                        continue;
                    }
                    switch (c)
                    {
                    case '!':
                        ++m_pos;
                        while (m_pos < m_text.size())
                        {
                            if (IsAtom(Current()))
                            {
                                value = Not(Atom());
                                break;
                            }
                            if (Current() == '(')
                            {
                                value = Not(Sequence());
                                SkipGroup();
                                break;
                            }
                            ++m_pos;
                        }
                        break;
                    case '&':
                        if (value == Truth::False)
                            return Truth::False;
                        ++m_pos;
                        value = And(value, Sequence());
                        break;
                    case '|':
                        if (value == Truth::True)
                            return Truth::True;
                        ++m_pos;
                        value = Or(value, Sequence());
                        break;
                    case '(':
                        ++m_pos;
                        value = Sequence();
                        SkipGroup();
                        break;
                    case ')':
                        return value;
                    default:
                        if (IsAtom(c))
                            value = Atom();
                        else
                            ++m_pos;
                    }
                }
                return value;
            }

            static bool IsAtom(char c) { return std::string_view("sSaAjJpPcC").find(c) != std::string_view::npos; }

            static Truth Not(Truth v) { return v == Truth::Unknown ? v : v == Truth::True ? Truth::False : Truth::True; }

            static Truth And(Truth left, Truth right)
            {
                return right == Truth::False ? Truth::False : left == Truth::True ? right : Truth::Unknown;
            }

            static Truth Or(Truth left, Truth right)
            {
                return right == Truth::True ? Truth::True : left == Truth::False ? right : Truth::Unknown;
            }

            // sub_14096FDF0: a letter and a spell or spec number.
            Truth Atom()
            {
                const char letter = m_text[m_pos++];
                if (!NumberAt(m_text, m_pos))
                    return Truth::False;
                if (letter != 'j' && letter != 'J')
                    return Truth::Unknown;
                ++m_pos;   // f, g or s
                return Truth::False;
            }

            // sub_14096F120: past the ) that closes the group.
            void SkipGroup()
            {
                for (int depth = 1; m_pos < m_text.size(); ++m_pos)
                {
                    if (m_text[m_pos] == '(')
                        ++depth;
                    else if (m_text[m_pos] == ')' && --depth == 0)
                    {
                        ++m_pos;
                        return;
                    }
                }
            }

            // sub_14096FF60: a number, or $w<n> / $W<n>, the n-th amount of the applied aura as a signed int, 0 past the last. Shown
            // without an aura, the aura is the one the spell applies, with its effects' points; a spell without values has none.
            std::optional<int32_t> Operand()
            {
                if (Current() != '$')
                {
                    const std::optional<uint32_t> number = NumberAt(m_text, m_pos);
                    return number ? std::optional<int32_t>((int32_t)*number) : std::nullopt;
                }
                const char letter = m_pos + 1 < m_text.size() ? m_text[m_pos + 1] : '\0';
                m_pos += 2;
                size_t index = 0;
                if (m_pos < m_text.size() && m_text[m_pos] >= '1' && m_text[m_pos] <= '9')
                {
                    const bool twoDigits = m_pos + 1 < m_text.size() && IsDigit(m_text[m_pos + 1]);
                    index = twoDigits ? (size_t)((m_text[m_pos] - '0') * 10 + (m_text[m_pos + 1] - '0') - 1) : (size_t)(m_text[m_pos] - '1');
                    m_pos += twoDigits ? 2 : 1;
                }
                if ((letter != 'w' && letter != 'W') || !m_spell)
                    return std::nullopt;
                return index < m_spell->effects.size() ? TruncatedInt(m_spell->effects[index].minPoints) : 0;
            }

            Truth Comparison()
            {
                const size_t start = m_pos;
                const std::optional<int32_t> left = Operand();
                if (!left)
                {
                    m_pos = std::max(m_pos, start + 1);
                    return Truth::False;
                }
                enum class Op { None, Less, LessEqual, Equal, GreaterEqual, Greater, NotEqual } op = Op::None;
                const char first = Current();
                const char second = m_pos + 1 < m_text.size() ? m_text[m_pos + 1] : '\0';
                switch (first)
                {
                case '!': op = second == '=' ? Op::NotEqual : Op::None; m_pos += second == '=' ? 2 : 1; break;
                case '<': op = second == '=' ? Op::LessEqual : second == '>' ? Op::NotEqual : Op::Less; m_pos += second == '=' || second == '>' ? 2 : 1; break;
                case '=': op = Op::Equal; m_pos += second == '=' ? 2 : 1; break;
                case '>': op = second == '=' ? Op::GreaterEqual : Op::Greater; m_pos += second == '=' ? 2 : 1; break;
                default: return Truth::False;
                }
                const std::optional<int32_t> right = Operand();
                if (!right)
                    return Truth::False;
                const int32_t a = *left, b = *right;
                switch (op)
                {
                case Op::Less: return a < b ? Truth::True : Truth::False;
                case Op::LessEqual: return a <= b ? Truth::True : Truth::False;
                case Op::Equal: return a == b ? Truth::True : Truth::False;
                case Op::GreaterEqual: return a >= b ? Truth::True : Truth::False;
                case Op::Greater: return a > b ? Truth::True : Truth::False;
                case Op::NotEqual: return a != b ? Truth::True : Truth::False;
                default: return Truth::False;
                }
            }

            std::string_view m_text;
            const SpellValues* m_spell;
            size_t m_pos = 0;
        };

        // $@<word>: a link to another spell, or the character's class and specs.
        enum class Link : uint8_t { Name, Icon, Description, AuraDescription, Tooltip, Spec, Class, LootSpec };

        struct LinkWord
        {
            std::string_view word;
            Link link;
        };

        // In the order SpellParserReplaceText tries them: classspec before class.
        constexpr LinkWord kLinkWords[] = {
            { "spellname", Link::Name }, { "spellicon", Link::Icon }, { "spelldesc", Link::Description }, { "spellaura", Link::AuraDescription },
            { "spelltooltip", Link::Tooltip }, { "classspec", Link::Spec }, { "class", Link::Class }, { "lootspec", Link::LootSpec },
        };

        // Wow-64.exe 5.4.8 (18414): Spell links SpellMisc, SpellAuraOptions, SpellLevels and the rest by id, SpellEffect rows name
        // their spell and index.
        class Mop final : public SpellClient
        {
        public:
            explicit Mop(DbcSet& set) : SpellClient(set, kColumns, kDefaultPeriodMs, kOwnFunctions) {}

            std::optional<SpellValues> Values(uint32_t spellId) override
            {
                const std::optional<Records> s = Find(spellId);
                if (!s)
                    return std::nullopt;
                SpellValues v;
                v.durationMs = DurationMs(*s);
                v.procChance = s->auraOptions ? s->auraOptions.Int("procChance") : kNoAuraOptionsProcChance;
                v.procCharges = s->auraOptions.Int("procCharges");
                v.stackAmount = s->auraOptions.Int("StackAmount");
                v.procFlags = s->auraOptions.UInt("procFlags");
                v.maxTargets = s->targetRestrictions.Int("MaxAffectedTargets");
                v.maxTargetLevel = s->targetRestrictions.Int("MaxTargetLevel");
                v.rangeMax = RecordOf(set, "SpellRange", std::max(s->misc.Int("rangeIndex"), 1)).Float("maxRangeHostile");
                const Record power = Power(*s);
                v.cost = power.Int("manaCost");
                v.costPerSecond = power.Int("manaPerSecond");
                v.startsPeriodicAtApply = (s->Attribute(5) & kStartPeriodicAtApply) != 0;
                for (size_t i = 0; i < s->effects.size(); ++i)
                {
                    const Record& e = s->effects[i];
                    SpellEffectValues& effect = v.effects.emplace_back();
                    const Points points = MinMax(*s, i);
                    effect.minPoints = points.min;
                    effect.maxPoints = points.max;
                    effect.periodMs = PeriodMs(e);
                    effect.comboPoints = ComboPoints(*s, e);
                    effect.valueMultiplier = e.Float("EffectValueMultiplier");
                    effect.damageMultiplier = e ? e.Float("EffectDamageMultiplier") : 1.0f;
                    effect.chainTargets = e.Int("EffectChainTarget");
                    effect.miscValue = e.Int("EffectMiscValue");
                    effect.radius = Radius(e, false);
                    effect.radiusMax = Radius(e, true);
                }
                return v;
            }

            // One or two digits ($s10 is the tenth effect); an index the spell has no effect at reads effect 0.
            EffectIndex ParseEffectIndex(std::string_view text, size_t pos, const SpellValues& spell) const override
            {
                const auto digit = [&](size_t at) { return at < text.size() && text[at] >= '0' && text[at] <= '9' ? text[at] - '0' : -1; };
                const int first = digit(pos + 1);
                if (first < 1)
                    return {};
                const int second = digit(pos + 2);
                const int index = second < 0 ? first - 1 : first * 10 + second - 1;
                return { index < (int)spell.effects.size() ? index : 0, second < 0 ? 1u : 2u };
            }

            // Whole ticks over the duration without haste, one more when the aura ticks at once.
            void OverTime(float& minPoints, float& maxPoints, int32_t durationMs, int32_t periodMs, bool startsAtApply) const override
            {
                const int32_t ticks = (int32_t)((float)durationMs / (float)periodMs) + (startsAtApply ? 1 : 0);
                minPoints *= (float)ticks;
                maxPoints *= (float)ticks;
            }

            // A range shows its average, as SpellTooltip_DisplayAvgValues does by default.
            void WritePoints(const PointsShown& p, std::string& out) const override
            {
                const auto exact = [&](const WholeValue& whole, float v) { out += whole.isWhole ? LargeNumber((float)whole.number) : fmt::format("{:.1f}", v); };
                if (p.letter == 'm')
                    exact(p.low, p.minValue);
                else if (p.letter == 'M')
                    exact(p.high, p.maxValue);
                else if (p.single)
                    out += p.low.isWhole || p.letter != 'S' ? LargeNumber((float)p.low.number) : fmt::format("{:.1f}", p.minValue);
                else if (p.low.isWhole && p.high.isWhole)
                    out += LargeNumber((float)((double)(p.high.number + p.low.number) * 0.5));
                else if (p.letter != 'S')
                    out += LargeNumber(((float)(p.high.isWhole ? p.high.number : TruncatedInt(p.maxValue) + 1) + p.minValue) * 0.5f);
                else
                    fmt::format_to(std::back_inserter(out), "{:.1f}", (p.maxValue + p.minValue) * 0.5f);
            }

            void WriteWhole(int32_t value, std::string& out) const override
            {
                out += LargeNumber((float)value);
            }

            void WriteExpression(float value, int decimals, std::string& out) const override
            {
                if (value < 1000.0f)
                    fmt::format_to(std::back_inserter(out), "{:.{}f}", value, decimals);
                else
                    out += LargeNumber(value);
            }

            // sub_140971C00 and sub_14096F170: a body ends at the first ], the else is the next [...] and must be there. A malformed
            // one loses its "$?" and the text goes on after it.
            ConditionalParts ParseConditional(std::string_view text, size_t pos) const override
            {
                pos = std::min(text.find_first_not_of(' ', pos), text.size());
                ConditionalParts parts;
                parts.valid = true;
                parts.end = pos;
                ConditionalParts chain = parts;
                for (size_t cur = pos;;)
                {
                    const size_t open = text.find('[', cur);
                    const size_t close = open == std::string_view::npos ? open : text.find(']', open + 1);
                    if (close == std::string_view::npos)
                        return parts;
                    chain.conditions.push_back(text.substr(cur, open - cur));
                    chain.bodies.push_back(text.substr(open + 1, close - open - 1));
                    if (close + 1 < text.size() && text[close + 1] == '?')
                    {
                        cur = std::min(text.find_first_not_of(' ', close + 2), text.size());
                        continue;
                    }
                    const size_t elseOpen = text.find('[', close + 1);
                    const size_t elseClose = elseOpen == std::string_view::npos ? elseOpen : text.find(']', elseOpen + 1);
                    if (elseClose == std::string_view::npos)
                        return parts;
                    chain.elseBody = text.substr(elseOpen + 1, elseClose - elseOpen - 1);
                    chain.hasElse = true;
                    chain.end = elseClose + 1;
                    return chain;
                }
            }

            Truth Condition(std::string_view condition, const SpellValues* spell) const override
            {
                return ConditionReader(condition, spell).Run();
            }

            // MathState's operator @ 0x14096EC60: a division by zero fails the expression.
            std::optional<float> Quotient(float dividend, float divisor) const override
            {
                if (divisor == 0.0f)
                    return std::nullopt;
                return dividend / divisor;
            }

            bool IsCharacterVariable(std::string_view name) const override
            {
                const NamedVariable* variable = FindVariable(name);
                return variable && variable->kind == Variable::Character;
            }

            // Any number after the name is the effect (from 1), none is effect 0, an index past the effects is effect 0 too.
            std::optional<float> SpellVariable(uint32_t spellId, std::string_view name) override
            {
                const NamedVariable* variable = FindVariable(name);
                const std::optional<Records> s = variable ? Find(spellId) : std::nullopt;
                if (!s)
                    return std::nullopt;
                int index = 0;
                if (const size_t digits = name.find_first_of("0123456789"); digits != std::string_view::npos)
                {
                    int number = 0;
                    std::from_chars(name.data() + digits, name.data() + name.size(), number);
                    index = number - 1;
                }
                if (index < 0 || index >= (int)s->effects.size())
                    index = 0;
                const Record& e = s->effects[index];
                switch (variable->kind)
                {
                case Variable::Min: return MinMax(*s, index).min;
                case Variable::Max: return MinMax(*s, index).max;
                case Variable::Radius: return Radius(e, false);
                case Variable::RadiusMax: return Radius(e, true);
                case Variable::OverTime:
                {
                    Points points = MinMax(*s, index);
                    const int32_t period = PeriodMs(e), duration = DurationMs(*s);
                    if (period <= 0 || duration <= 0)
                        return 0.0f;
                    OverTime(points.min, points.max, duration, period, (s->Attribute(5) & kStartPeriodicAtApply) != 0);
                    return (points.min + points.max) * 0.5f;
                }
                case Variable::Duration: return (float)DurationMs(*s) * 0.001f;
                case Variable::Cost: return (float)Power(*s).Int("manaCost");
                case Variable::CostPerSecond: return (float)Power(*s).Int("manaPerSecond");
                case Variable::ChainTargets: return (float)e.Int("EffectChainTarget");
                case Variable::Period: return s->auraOptions.UInt("procFlags") & kFixedPeriodProc ? (float)kDefaultPeriodMs : (float)PeriodMs(e);
                case Variable::ProcChance: return (float)(s->auraOptions ? s->auraOptions.Int("procChance") : kNoAuraOptionsProcChance);
                case Variable::ProcCharges: return (float)s->auraOptions.Int("procCharges");
                case Variable::ComboPoints: return ComboPoints(*s, e);
                case Variable::StackAmount: return (float)s->auraOptions.Int("StackAmount");
                case Variable::MaxTargetLevel: return (float)s->targetRestrictions.Int("MaxTargetLevel");
                case Variable::ValueMultiplier: return e.Float("EffectValueMultiplier");
                case Variable::MaxTargets: return (float)s->targetRestrictions.Int("MaxAffectedTargets");
                case Variable::DamageMultiplier: return e.Float("EffectDamageMultiplier");   // 0 without the effect, unlike $f
                case Variable::MiscValue: return (float)e.Int("EffectMiscValue");
                case Variable::BonusCoefficient: return e.Float("EffectBonusMultiplier") * (s->Scales() ? ScalingCoefficient(s->scaling) : 1.0f);
                case Variable::AttackPowerCoefficient: return s->spell.Float("unk_f");
                case Variable::ProcCooldown: return (float)s->auraOptions.Int("unk1") * 0.001f;
                default: return std::nullopt;
                }
            }

            std::optional<size_t> WriteOwnToken(const OwnToken& token) override
            {
                switch (token.letter)
                {
                case 'K':
                case 'k':
                {
                    const std::optional<Records> s = Find(token.spellId);
                    token.out += SchoolText(s ? s->misc.UInt("SchoolMask") : 0);
                    return token.after;
                }
                case 'J':
                case 'j':
                    // Values of an applied aura: a spell tooltip has none and shows nothing; $j<n> leaves its f, g or s.
                    return token.after;
                case '@':
                    return WriteLink(token);
                default:
                    return std::nullopt;
                }
            }

            void Describe(uint32_t spellId, std::string& o) override;

        private:
            std::optional<Records> Find(uint32_t spellId)
            {
                Records s;
                s.id = spellId;
                s.spell = RecordOf(set, "Spell", (int32_t)spellId);
                if (!s.spell)
                    return std::nullopt;
                s.misc = Linked(set, s.spell, "SpellMiscId", "SpellMisc");
                s.auraOptions = Linked(set, s.spell, "SpellAuraOptionsId", "SpellAuraOptions");
                s.targetRestrictions = Linked(set, s.spell, "SpellTargetRestrictionsId", "SpellTargetRestrictions");
                s.levels = Linked(set, s.spell, "SpellLevelsId", "SpellLevels");
                s.scaling = Linked(set, s.spell, "SpellScalingId", "SpellScaling");
                if (const auto* effects = set.Get("SpellEffect"))
                {
                    for (uint32_t row : effects->RowsWhere(effects->Column("EffectSpellId"), (int32_t)spellId))
                    {
                        const int32_t index = effects->Int(row, "EffectIndex");
                        if (effects->Int(row, "EffectDifficulty") != 0 || index < 0 || index >= kMaxEffects)
                            continue;
                        if (s.effects.size() <= (size_t)index)
                            s.effects.resize(index + 1);
                        s.effects[index] = Record{ effects, row };
                    }
                }
                if (s.effects.empty())
                    s.effects.resize(1);
                return s;
            }

            Record EffectScaling(const Record& effect)
            {
                return effect ? FirstWhere(set, "SpellEffectScaling", "SpellEffectId", effect.Int("Id")) : Record{};
            }

            // sub_140341E70(spell, 0): the first power the spell costs.
            Record Power(const Records& s)
            {
                return FirstWhere(set, "SpellPower", "spellId", (int32_t)s.id);
            }

            float Radius(const Record& effect, bool upper)
            {
                const int32_t upperIndex = upper ? effect.Int("EffectRadiusMaxIndex") : 0;
                return RecordOf(set, "SpellRadius", upperIndex ? upperIndex : effect.Int("EffectRadiusIndex")).Float("RadiusMin");
            }

            // 0x14057B360 without haste; EffectAuraTickCount is the period.
            static int32_t PeriodMs(const Record& effect)
            {
                const int32_t period = effect.Int("EffectAuraTickCount");
                return period ? period : kDefaultPeriodMs;
            }

            // Spell_C_GetDuration @ 0x140590CB0 without a caster: the level adds nothing.
            int32_t DurationMs(const Records& s)
            {
                const Record duration = RecordOf(set, "SpellDuration", s.misc.Int("DurationIndex"));
                return duration ? std::min(duration.Int("Duration_0"), duration.Int("Duration_2")) : 0;
            }

            // sub_14057BC40: the levels over the spell's base level, its maximum level a cap.
            static int32_t LevelsAboveBase(const Records& s, int32_t level)
            {
                if (s.levels)
                {
                    const int32_t maxLevel = s.levels.Int("maxLevel");
                    if (maxLevel > 0 && level > maxLevel)
                        level = maxLevel;
                    if (const int32_t baseLevel = s.levels.Int("baseLevel"); baseLevel > 0)
                        level -= baseLevel;
                }
                return std::max(level, 0);
            }

            // The level a scaling spell takes its points at: the caster's, or its base level with AttributesEx10 0x1000, capped by SpellScaling.MaxLevel.
            static int32_t ScalingLevel(const Records& s)
            {
                int32_t level = kScalingLevel;
                if (!(s.Attribute(11) & kScalesLikeAnItem) && s.levels && (s.Attribute(10) & kScalesFromBaseLevel))
                    level = s.levels.Int("baseLevel");
                if (const uint32_t maxLevel = s.scaling.UInt("MaxLevel"); maxLevel && (uint32_t)level > maxLevel)
                    level = (int32_t)maxLevel;
                return level;
            }

            float ScalingBase(const Records& s, int32_t level)
            {
                if (const int32_t itemLevel = s.scaling.Int("ItemLevel"); itemLevel > 0)
                    return RarePropertyPoints(set, itemLevel);
                if (s.Attribute(11) & kScalesLikeAnItem)
                    return RarePropertyPoints(set, level);
                return GameTableValue(set, "gtSpellScaling", level, ClassColumn(set, s.scaling.Int("ScalingClass")));
            }

            // Spell_C_GetMinMaxPoints @ 0x14058D660 without the character's modifiers. Without SpellScaling the spell keeps its base
            // level, as no caster passes one; with it the caster is level 90 of the scaling class.
            Points MinMax(const Records& s, size_t index)
            {
                const Record& e = s.effects[index];
                if (!e)
                    return {};
                int32_t level = 0;
                if (const Record scaled = s.Scales() ? EffectScaling(e) : Record{})
                {
                    level = ScalingLevel(s);
                    if (const float multiplier = scaled.Float("Multiplier"); std::fabs(multiplier) >= kEpsilon)
                    {
                        if (s.scaling.Int("ScalingClass") == 0)
                            return {};   // the client logs "Class not defined for Spell Scaling ID"
                        float value = ScalingBase(s, level) * ScalingCoefficient(s.scaling) * multiplier;
                        if (value > 0.0f && value < 1.0f)
                            value = 1.0f;
                        const int32_t points = TruncatedInt(value);
                        const float variance = scaled.Float("RandomPointsMultiplier");
                        if (std::fabs(variance) < kEpsilon)
                            return Rounded(e, (float)points, (float)points, true);
                        const int32_t spread = TruncatedInt((float)points * variance) / 2;
                        return Rounded(e, (float)(points - spread), (float)(points + spread), false);
                    }
                }
                const int32_t basePoints = e.Int("EffectBasePoints"), dieSides = e.Int("EffectDieSides");
                const float perLevel = e.Float("EffectRealPointsPerLevel") * (float)LevelsAboveBase(s, level);
                return Rounded(e, (float)(basePoints + (dieSides != 0 ? 1 : 0)) + perLevel, (float)(basePoints + dieSides) + perLevel, dieSides == 0);
            }

            // 0x140579FE0: per combo point; a scaling spell takes the caster's level, uncapped.
            float ComboPoints(const Records& s, const Record& e)
            {
                float scaled = 0.0f;
                if (const Record scaling = s.Scales() ? EffectScaling(e) : Record{})
                {
                    const int32_t scalingClass = s.scaling.Int("ScalingClass");
                    if (scalingClass == 0)
                        return 0.0f;
                    scaled = (float)TruncatedInt(GameTableValue(set, "gtSpellScaling", kScalingLevel, ClassColumn(set, scalingClass)) *
                                                 ScalingCoefficient(s.scaling) * scaling.Float("OtherMultiplier"));
                }
                const float perCombo = e.Float("EffectPointsPerComboPoint");
                return std::fabs(scaled) < kEpsilon && perCombo != 0.0f ? perCombo : scaled;
            }

            // SpellParserReplaceText's '@' branch: the word is case-insensitive, the id one to seven digits; a word it does not know
            // loses its "$@" and stays.
            size_t WriteLink(const OwnToken& token)
            {
                size_t pos = token.pos + 1;
                const auto* word = std::find_if(std::begin(kLinkWords), std::end(kLinkWords), [&](const LinkWord& w) { return StartsWithI(token.text.substr(pos), w.word); });
                if (word == std::end(kLinkWords))
                    return pos;
                pos += word->word.size();
                switch (word->link)
                {
                case Link::Spec: token.out += "<spec>"; return pos;
                case Link::Class: token.out += "<class>"; return pos;
                case Link::LootSpec: token.out += "<loot spec>"; return pos;
                default: break;
                }
                const std::optional<uint32_t> id = NumberAt(token.text, pos);
                const std::optional<Records> other = id ? Find(*id) : std::nullopt;
                if (!other)
                    return pos;
                switch (word->link)
                {
                case Link::Name:
                    token.out += "|cffffffff" + other->spell.Text(kColumns.name) + "|r";
                    break;
                case Link::Icon:
                    if (const Record icon = RecordOf(set, "SpellIcon", other->misc.Int("SpellIconID")))
                        token.out += "|T" + icon.table->Text(icon.row, 1) + ":24|t";
                    break;
                case Link::Description:
                case Link::AuraDescription:
                    if (*id != token.spellId)
                        token.out += token.expandOther(*id, word->link == Link::AuraDescription);
                    break;
                default:   // $@spelltooltip only calls back the tooltip
                    break;
                }
                return pos;
            }
        };

        void Mop::Describe(uint32_t spellId, std::string& o)
        {
            const Records s = *Find(spellId);
            SpellReport report(set, ClientRelease::Mop, kColumns, o);
            const auto linked = [&](std::string_view column, std::string_view table) { return Linked(set, s.spell, column, table); };
            const Record categories = linked("SpellCategoriesId", "SpellCategories");
            const Record classOptions = linked("SpellClassOptionsId", "SpellClassOptions");
            const Record cooldowns = linked("SpellCooldownsId", "SpellCooldowns");
            const Record interrupts = linked("SpellInterruptsId", "SpellInterrupts");
            const Record shapeshift = linked("SpellShapeshiftId", "SpellShapeshift");
            const Record auraRestrictions = linked("SpellAuraRestrictionsId", "SpellAuraRestrictions");
            const Record equipped = linked("SpellEquippedItemsId", "SpellEquippedItems");
            const Record reagents = linked("SpellReagentsId", "SpellReagents");
            const Record power = Power(s);
            const auto familyFlags = [](const Record& r, std::string_view stem) {
                return fmt::format("0x{:08X} 0x{:08X} 0x{:08X} 0x{:08X}", r.UInt(fmt::format("{}_0", stem)), r.UInt(fmt::format("{}_1", stem)),
                                   r.UInt(fmt::format("{}_2", stem)), r.UInt(fmt::format("{}_3", stem)));
            };

            report.Field("SchoolMask", report.Flags("schoolMask", s.misc.UInt("SchoolMask")));
            report.Field("Dispel", report.Named("dispel", categories.Int("Dispel")));
            report.Field("Mechanic", report.Named("mechanic", categories.Int("Mechanic")));
            report.EndLine();
            report.Field("SpellFamilyName", report.Named("family", classOptions.Int("SpellFamilyName")));
            report.Field("SpellFamilyFlags", familyFlags(classOptions, "SpellFamilyFlags"));
            report.EndLine();
            for (const char* column : { "baseLevel", "spellLevel", "maxLevel" })
                report.NonZero(column, s.levels.Int(column));
            report.NonZero("MaxTargetLevel", s.targetRestrictions.Int("MaxTargetLevel"));
            report.EndLine();

            if (power)
            {
                const EnumSet* powers = FindEnumSet(ClientRelease::Mop, "power");
                report.Field("powerType", EnumNameOr(*powers, power.Int("powerType")));
                for (const char* column : { "manaCost", "ManaCostPercentageFloat", "manaPerSecond", "ChannelCostPercentageFloat" })
                    report.NonZero(column, power.Float(column));
                report.EndLine();
            }
            const int32_t castIdx = s.misc.Int("CastingTimeIndex");
            const Record cast = RecordOf(set, "SpellCastTimes", castIdx);
            report.Field("CastingTimeIndex", fmt::format("{} ({})", castIdx, cast ? Seconds(cast.Int("CastTime")) : "instant"));
            for (const char* column : { "RecoveryTime", "CategoryRecoveryTime", "StartRecoveryTime" })
                if (const int32_t ms = cooldowns.Int(column))
                    report.Field(column, Seconds(ms));
            report.NonZero("Category", categories.Int("Category"));
            report.EndLine();

            const int32_t rangeIdx = s.misc.Int("rangeIndex");
            const Record range = RecordOf(set, "SpellRange", rangeIdx);
            report.Field("rangeIndex", range ? fmt::format("{} \"{}\" {}-{} yd hostile, {}-{} friend", rangeIdx, range.Text("Name"),
                                                           FormatNumber(range.Float("minRangeHostile")), FormatNumber(range.Float("maxRangeHostile")),
                                                           FormatNumber(range.Float("minRangeFriend")), FormatNumber(range.Float("maxRangeFriend")))
                                             : fmt::to_string(rangeIdx));
            report.Field("DurationIndex", fmt::format("{} ({})", s.misc.Int("DurationIndex"), DurationText(DurationMs(s))));
            report.NonZero("speed", s.misc.Float("speed"));
            report.EndLine();

            if (const int32_t icon = s.misc.Int("SpellIconID"))
                report.Field("SpellIconID", fmt::format("{} {}", icon, report.Lookup("SpellIcon", icon, 1)));
            report.NonZero("SpellVisual_0", s.misc.Int("SpellVisual_0"));
            report.NonZero("SpellVisual_1", s.misc.Int("SpellVisual_1"));
            report.NonZero("StackAmount", s.auraOptions.Int("StackAmount"));
            report.EndLine();
            if (const int32_t defense = categories.Int("DmgClass"))
                report.Field("DmgClass", report.Named("defense", defense));
            if (const int32_t prevention = categories.Int("PreventionType"))
                report.Field("PreventionType", report.Flags("prevention", (uint32_t)prevention));
            report.EndLine();
            if (s.scaling)
            {
                report.Field("SpellScalingId", fmt::to_string(s.scaling.Int("Id")));
                report.Field("ScalingClass", fmt::to_string(s.scaling.Int("ScalingClass")));
                for (const char* column : { "MaxLevel", "ItemLevel", "CastTimeMin", "CastTimeMax", "CastTimeMaxLevel", "CoefBase", "CoefLevelBase" })
                    report.NonZero(column, s.scaling.Float(column));
                if (s.Scales())
                    report.Field("shown at level", fmt::to_string(ScalingLevel(s)));
                report.EndLine();
            }
            o += "\n";

            for (size_t word = 0; word < std::size(kAttributeColumns); ++word)
                report.FlagsLine(kAttributeColumns[word], word < std::size(kAttributeSets) ? kAttributeSets[word] : std::string_view(), s.Attribute(word));
            report.FlagsLine("procFlags", "procTypeMask", s.auraOptions.UInt("procFlags"));
            report.NonZero("procChance", s.auraOptions.Int("procChance"));
            report.NonZero("procCharges", s.auraOptions.Int("procCharges"));
            report.EndLine();
            report.FlagsLine("Targets", "targets", s.targetRestrictions.UInt("Targets"));
            report.FlagsLine("InterruptFlags", "interruptFlags", interrupts.UInt("InterruptFlags"));
            report.FlagsLine("AuraInterruptFlags", "auraInterruptFlags", interrupts.UInt("AuraInterruptFlags"));
            report.FlagsLine("ChannelInterruptFlags", "channelInterruptFlags", interrupts.UInt("ChannelInterruptFlags"));
            report.FlagsLine("Stances", "shapeshiftMask", shapeshift.UInt("Stances"));
            report.FlagsLine("StancesNot", "shapeshiftMask", shapeshift.UInt("StancesNot"));
            report.FlagsLine("TargetCreatureType", "creatureTypeMask", s.targetRestrictions.UInt("TargetCreatureType"));
            for (const char* column : { "CasterAuraState", "CasterAuraStateNot", "TargetAuraState", "TargetAuraStateNot" })
                if (const int32_t v = auraRestrictions.Int(column))
                    report.Field(column, report.Named("auraState", v));
            report.EndLine();
            for (const char* column : { "casterAuraSpell", "targetAuraSpell", "excludeCasterAuraSpell", "excludeTargetAuraSpell" })
                if (const int32_t v = auraRestrictions.Int(column))
                    report.Field(column, report.SpellName(v));
            report.EndLine();
            if (equipped && equipped.Int("EquippedItemClass") >= 0)
            {
                report.Field("EquippedItemClass", report.Named("itemClass", equipped.Int("EquippedItemClass")));
                report.Field("EquippedItemSubClassMask", fmt::format("0x{:X}", equipped.UInt("EquippedItemSubClassMask")));
                report.Field("EquippedItemInventoryTypeMask", fmt::format("0x{:X}", equipped.UInt("EquippedItemInventoryTypeMask")));
                report.EndLine();
            }
            for (int i = 0; i < 8; ++i)
                if (const int32_t item = reagents.Int(fmt::format("Reagent_{}", i)))
                    report.Field(fmt::format("Reagent_{}", i), fmt::format("item {} x{}", item, reagents.Int(fmt::format("ReagentCount_{}", i))));
            report.EndLine();
            if (const int32_t v = s.spell.Int(kColumns.variablesId))
            {
                std::string vars = report.Lookup("SpellDescriptionVariables", v, 1);
                boost::algorithm::replace_all(vars, "\r", "");
                boost::algorithm::replace_all(vars, "\n", "\n    ");
                fmt::format_to(std::back_inserter(o), "  {}: {}\n    {}\n", kColumns.variablesId, v, vars);
            }
            o += "\n";

            const auto* spells = set.Get("Spell");
            for (size_t index = 0; index < s.effects.size(); ++index)
            {
                const Record& e = s.effects[index];
                if (!e)
                    continue;
                const int32_t effect = e.Int("Effect"), aura = e.Int("EffectApplyAuraName");
                report.indent = "  ";
                report.Field(fmt::format("Effect {} (SpellEffect {})", index, e.Int("Id")), report.Named("effect", effect));
                if (aura)
                    report.Field("EffectApplyAuraName", report.Named("aura", aura));
                report.EndLine();

                report.indent = "    ";
                const Points points = MinMax(s, index);
                const std::string low = FormatNumber(std::fabs(points.min));
                report.Field("value", points.min == points.max ? low : low + " to " + FormatNumber(std::fabs(points.max)));
                report.Field("EffectBasePoints", fmt::to_string(e.Int("EffectBasePoints")));
                report.Field("EffectDieSides", fmt::to_string(e.Int("EffectDieSides")));
                for (const char* column : { "EffectRealPointsPerLevel", "EffectPointsPerComboPoint", "EffectBonusMultiplier" })
                    report.NonZero(column, e.Float(column));
                report.EndLine();
                if (const Record scaled = s.Scales() ? EffectScaling(e) : Record{})
                {
                    for (const char* column : { "Multiplier", "RandomPointsMultiplier", "OtherMultiplier" })
                        report.NonZero(column, scaled.Float(column));
                    report.EndLine();
                }
                for (const char* column : { "EffectImplicitTargetA", "EffectImplicitTargetB" })
                    if (const int32_t target = e.Int(column))
                        report.Field(column, report.Named("target", target));
                report.EndLine();

                const int32_t misc = e.Int("EffectMiscValue");
                const std::string miscNote = report.MiscValueNote(effect, aura, misc);
                if (misc || !miscNote.empty())
                    report.Field("EffectMiscValue", fmt::to_string(misc) + miscNote);
                report.NonZero("EffectMiscValueB", e.Int("EffectMiscValueB"));
                if (const int32_t mechanic = e.Int("EffectMechanic"))
                    report.Field("EffectMechanic", report.Named("mechanic", mechanic));
                if (const int32_t period = e.Int("EffectAuraTickCount"))
                    report.Field("EffectAuraTickCount", Seconds(period));
                report.NonZero("EffectValueMultiplier", e.Float("EffectValueMultiplier"));
                report.NonZero("EffectChainTarget", e.Int("EffectChainTarget"));
                report.NonZero("EffectDamageMultiplier", e.Float("EffectDamageMultiplier"));
                report.NonZero("EffectItemType", e.Int("EffectItemType"));
                report.EndLine();
                for (const char* column : { "EffectRadiusIndex", "EffectRadiusMaxIndex" })
                    if (const int32_t radius = e.Int(column))
                    {
                        const Record r = RecordOf(set, "SpellRadius", radius);
                        report.Field(column, fmt::format("{} ({} yd)", radius, r ? FormatNumber(r.Float("RadiusMin")) : "?"));
                    }
                report.EndLine();
                if (const int32_t trigger = e.Int("EffectTriggerSpell"))
                {
                    report.Field("EffectTriggerSpell", report.SpellName(trigger));
                    report.EndLine();
                }
                const uint32_t masks[] = { e.UInt("EffectSpellClassMask_0"), e.UInt("EffectSpellClassMask_1"), e.UInt("EffectSpellClassMask_2"), e.UInt("EffectSpellClassMask_3") };
                if (!(masks[0] | masks[1] | masks[2] | masks[3]))
                    continue;
                report.Field("EffectSpellClassMask", familyFlags(e, "EffectSpellClassMask"));
                report.EndLine();
                const auto* options = set.Get("SpellClassOptions");
                if (!options || !spells)
                    continue;
                std::string affected;
                int count = 0;
                for (uint32_t k : options->RowsWhere(options->Column("SpellFamilyName"), classOptions.Int("SpellFamilyName")))
                {
                    bool hits = false;
                    for (int w = 0; w < 4; ++w)
                        hits |= (options->UInt(k, fmt::format("SpellFamilyFlags_{}", w)) & masks[w]) != 0;
                    if (!hits)
                        continue;
                    for (uint32_t t : spells->RowsWhere(spells->Column("SpellClassOptionsId"), options->Int(k, 0)))
                        if (count++ < 12)
                            affected += fmt::format("{}{} {}", affected.empty() ? "" : ", ", spells->Int(t, 0), spells->Text(t, kColumns.name));
                }
                if (count)
                    fmt::format_to(std::back_inserter(o), "    affects: {} spell(s): {}{}\n", count, affected, count > 12 ? ", ..." : "");
            }
            report.indent = "  ";

            if (const auto* effects = set.Get("SpellEffect"))
            {
                std::string triggeredBy;
                size_t count = 0;
                for (uint32_t k : effects->RowsWhere(effects->Column("EffectTriggerSpell"), (int32_t)spellId))
                {
                    if (effects->Int(k, "EffectDifficulty") != 0 || count++ >= 12)
                        continue;
                    const int32_t source = effects->Int(k, "EffectSpellId");
                    const Record sourceSpell = RecordOf(set, "Spell", source);
                    triggeredBy += fmt::format("{}{} {} (effect {})", triggeredBy.empty() ? "" : ", ", source, sourceSpell.Text(kColumns.name), effects->Int(k, "EffectIndex"));
                }
                if (count)
                    fmt::format_to(std::back_inserter(o), "\n  triggered by: {}{}\n", triggeredBy, count > 12 ? ", ..." : "");
            }
            if (const auto* abilities = set.Get("SkillLineAbility"))
                for (uint32_t k : abilities->RowsWhere(abilities->Column("spellId"), (int32_t)spellId))
                {
                    const int32_t skill = abilities->Int(k, "skillId");
                    fmt::format_to(std::back_inserter(o), "  SkillLineAbility: skillId {} {}   classmask {}   racemask 0x{:X}   forward_spellid {}\n", skill,
                                   report.Lookup("SkillLine", skill, "name"), report.Flags("classMask", abilities->UInt(k, "classmask")),
                                   abilities->UInt(k, "racemask"), abilities->Int(k, "forward_spellid"));
                }
            if (const auto* talents = set.Get("Talent"))
                for (uint32_t k : talents->RowsWhere(talents->Column("SpellId"), (int32_t)spellId))
                {
                    const int32_t playerClass = talents->Int(k, "playerClass");
                    fmt::format_to(std::back_inserter(o), "  Talent: TalentID {}  playerClass {} ({})  Row {}  Col {}\n", talents->Int(k, 0), playerClass,
                                   report.Lookup("ChrClasses", playerClass, "name"), talents->Int(k, "Row"), talents->Int(k, "Col"));
                }
            if (const auto* specs = set.Get("SpecializationSpells"))
                for (uint32_t k : specs->RowsWhere(specs->Column("SpellId"), (int32_t)spellId))
                {
                    const int32_t spec = specs->Int(k, "SpecializationId");
                    fmt::format_to(std::back_inserter(o), "  SpecializationSpells: SpecializationId {} ({})\n", spec, report.Lookup("ChrSpecialization", spec, "name"));
                }
            if (const auto* glyphs = set.Get("GlyphProperties"))
                for (uint32_t k : glyphs->RowsWhere(glyphs->Column("SpellId"), (int32_t)spellId))
                    fmt::format_to(std::back_inserter(o), "  GlyphProperties: Id {}  TypeFlags {}\n", glyphs->Int(k, 0), glyphs->Int(k, "TypeFlags"));
        }
    }

    std::unique_ptr<SpellClient> MopSpellClient(DbcSet& set)
    {
        return std::make_unique<Mop>(set);
    }
}
