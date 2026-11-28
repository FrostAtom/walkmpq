#include "MpqCore/SpellText.h"
#include "MpqCore/SpellEnums.h"
#include "MpqCore/Strings.h"

#include "SpellClient.h"

#include <tuple>

namespace mpq
{
    namespace
    {
        constexpr int kMaxDepth = 48;   // $<mult> chains ($arctic5 -> $arctic4 -> ...) nest ${} and $<> several levels deep
        constexpr int kMaxExprDepth = 256;
        constexpr uint32_t kFixedPeriodProc = 0x1;   // of the proc flags

        // The rounding of the $s, $m and $o branch of SpellParserReplaceText (3.3.5a @ 0x579E50, 5.4.8 @ 0x1409722C0).
        WholeValue WholeOf(float v)
        {
            const float above = std::ceil(v);
            int32_t number = TruncatedInt(v);
            const bool isWhole = v - std::floor(v) < 0.001f || above - v < 0.001f;
            if (isWhole && number != TruncatedInt(above) && above - v < 0.001f)
                ++number;
            return { number, isWhole };
        }

        constexpr std::string_view kMathDelimiters = "()[]^*/%+-#,> ";

        // The first twelve of s_mathFunctions (3.3.5a @ 0xACE898, 5.4.8 @ 0x141239AC0), the same in both;
        // MathState::ExecuteFunction 3.3.5a @ 0x577900, 5.4.8 @ 0x14096E980.
        constexpr MathFunction kMathFunctions[] = {
            { "abs", 1, [](DbcSet&, const float* a) { return std::fabs(a[0]); } },
            { "ceil", 1, [](DbcSet&, const float* a) { return std::ceil(a[0]); } },
            { "floor", 1, [](DbcSet&, const float* a) { return std::floor(a[0]); } },
            { "min", 2, [](DbcSet&, const float* a) { return a[0] < a[1] ? a[0] : a[1]; } },
            { "max", 2, [](DbcSet&, const float* a) { return a[0] > a[1] ? a[0] : a[1]; } },
            { "gt", 2, [](DbcSet&, const float* a) { return a[1] >= a[0] ? 0.0f : 1.0f; } },
            { "lt", 2, [](DbcSet&, const float* a) { return a[1] <= a[0] ? 0.0f : 1.0f; } },
            { "gte", 2, [](DbcSet&, const float* a) { return a[1] > a[0] ? 0.0f : 1.0f; } },
            { "lte", 2, [](DbcSet&, const float* a) { return a[1] < a[0] ? 0.0f : 1.0f; } },
            { "eq", 2, [](DbcSet&, const float* a) { return std::fabs(a[0] - a[1]) >= 0.0001f ? 0.0f : 1.0f; } },
            { "cond", 3, [](DbcSet&, const float* a) { return a[0] == 0.0f ? a[2] : a[1]; } },
            { "clamp", 3, [](DbcSet&, const float* a) {
                const float upper = a[1] <= a[0] ? a[0] : a[1];
                return a[2] <= upper ? a[2] : a[1] > a[0] ? a[1] : a[0];
            } },
        };

        const MathFunction* FindFunction(std::span<const MathFunction> functions, std::string_view name)
        {
            for (const MathFunction& function : functions)
                if (EqualsI(function.name, name))
                    return &function;
            return nullptr;
        }

        // Which body the conditions pick: the first that holds, or the else when none does; a condition that reads the character
        // leaves it open from there on.
        struct Decision
        {
            size_t first;   // bodies.size() is the else
            bool decided;
        };

        Decision Decide(const SpellClient& client, const ConditionalParts& parts, const std::optional<SpellValues>& spell)
        {
            for (size_t i = 0; i < parts.bodies.size(); ++i)
            {
                const Truth truth = client.Condition(parts.conditions[i], spell ? &*spell : nullptr);
                if (truth != Truth::False)
                    return { i, truth == Truth::True };
            }
            return { parts.bodies.size(), true };
        }
    }

    int32_t TruncatedInt(float v)
    {
        return v > -2147483648.0f && v < 2147483648.0f ? (int32_t)v : 0;
    }

    std::string Seconds(int32_t ms)
    {
        return FormatNumber(ms / 1000.0) + " sec";
    }

    std::string PointRange(int32_t lo, int32_t hi)
    {
        const std::string low = FormatNumber(std::fabs((double)lo));
        return lo == hi ? low : low + " to " + FormatNumber(std::fabs((double)hi));
    }

    // TimeFractionBelow 3.3.5a @ 0x61A960, 5.4.8 @ 0x14077FC60.
    bool IsWholeTimeUnit(float ms)
    {
        const double value = ms >= 86400000.0f ? ms * 1.1574074e-8f : ms >= 3600000.0f ? ms * 2.7777779e-7f : ms >= 60000.0f ? ms * 1.6666667e-5f : ms * 0.001f;
        return (float)value - std::floor(value) < 0.01f;
    }

    // CGTooltip::GetDurationString @ 0x61A9E0 and GetFloatDurationString @ 0x61AEE0 (5.4.8 @ 0x14077FCF0, 0x14077FEB0) with the
    // enUS GlobalStrings templates, the same in both releases.
    std::string DurationText(int32_t ms)
    {
        if (ms <= 0)
            return "until cancelled";
        constexpr int32_t kMinute = 60000, kHour = 60 * kMinute, kDay = 24 * kHour;
        const int32_t unit = ms >= kDay ? kDay : ms >= kHour ? kHour : ms >= kMinute ? kMinute : 1000;
        const std::string_view label = unit == kMinute ? "min" : "sec";
        if (IsWholeTimeUnit((float)ms))
        {
            const int32_t count = ms / unit;
            if (unit == kDay)
                return fmt::format("{} {}", count, count == 1 ? "day" : "days");
            if (unit == kHour)
                return fmt::format("{} {}", count, count == 1 ? "hour" : "hrs");
            return fmt::format("{} {}", count, label);
        }
        const float count = (float)ms / (float)unit;
        if (unit == kDay)
            return fmt::format("{:.2f} days", count);
        if (unit == kHour)
            return fmt::format("{:.2f} hrs", count);
        return fmt::format("{:.2f} {}", count, label);
    }

    void SpellReport::Field(std::string_view label, std::string_view value)
    {
        fmt::format_to(std::back_inserter(m_line), "{}{}: {}", m_line.empty() ? indent : std::string_view("   "), label, value);
    }

    void SpellReport::NonZero(std::string_view label, double value)
    {
        if (value != 0)
            Field(label, FormatNumber(value));
    }

    void SpellReport::EndLine()
    {
        if (m_line.empty())
            return;
        m_out += m_line;
        m_out += '\n';
        m_line.clear();
    }

    void SpellReport::FlagsLine(std::string_view label, std::string_view setName, uint32_t value)
    {
        if (!value)
            return;
        const EnumSet* set = FindEnumSet(m_release, setName);
        fmt::format_to(std::back_inserter(m_out), "  {}: 0x{:08X}{}{}\n", label, value, set ? "  " : "", set ? FlagNames(*set, value) : std::string());
    }

    std::string SpellReport::Named(std::string_view setName, int32_t value) const
    {
        const EnumSet* set = FindEnumSet(m_release, setName);
        return fmt::format("{} ({})", set ? EnumNameOr(*set, value) : fmt::to_string(value), value);
    }

    std::string SpellReport::Flags(std::string_view setName, uint32_t value) const
    {
        const EnumSet* set = FindEnumSet(m_release, setName);
        return set ? FlagNames(*set, value) : fmt::format("0x{:X}", value);
    }

    std::string SpellReport::Lookup(std::string_view table, int32_t id, std::string_view column) const
    {
        const auto* t = m_set.Get(table);
        return t ? Lookup(table, id, t->Column(column)) : std::string();
    }

    std::string SpellReport::Lookup(std::string_view table, int32_t id, int column) const
    {
        const auto* t = m_set.Get(table);
        const auto row = t ? t->Row(id) : std::nullopt;
        return row ? t->Text(*row, column) : std::string();
    }

    std::string SpellReport::SpellName(int32_t id) const
    {
        const auto* t = m_set.Get("Spell");
        const auto row = t ? t->Row(id) : std::nullopt;
        if (!row)
            return fmt::to_string(id) + " (missing)";
        const std::string rank = t->Text(*row, m_columns.rank);
        return fmt::to_string(id) + " \"" + t->Text(*row, m_columns.name) + (rank.empty() ? "" : " (" + rank + ")") + "\"";
    }

    // The aura and effect numbers are the same in both releases.
    std::string SpellReport::MiscValueNote(int32_t effect, int32_t aura, int32_t miscValue) const
    {
        if (aura == 107 || aura == 108)
            return " (modOp " + Named("modOp", miscValue) + ")";
        if (aura == 22 || aura == 39 || aura == 13 || aura == 14 || aura == 79 || aura == 87 || aura == 101 || aura == 142 || aura == 143)
            return " (schoolMask " + Flags("schoolMask", (uint32_t)miscValue) + ")";
        if (aura == 77 || effect == 108)
            return " (mechanic " + Named("mechanic", miscValue) + ")";
        if (aura == 29 || aura == 80)
            return miscValue < 0 ? " (all stats)" : fmt::format(" (stat {})", miscValue);
        return {};
    }

    // MathState::CompileSum (3.3.5a @ 0x5778B0, 5.4.8 @ 0x14096FBA0) and its callees, evaluating while parsing. Values the tool
    // cannot know keep the expression as text.
    class SpellText::MathParser
    {
    public:
        MathParser(SpellText& owner, uint32_t spellId, std::string_view text, int depth) : m_owner(owner), m_spellId(spellId), m_text(text), m_depth(depth) {}

        bool Run(MathValue& out)
        {
            out = Sum(0);
            while (Current() == ' ')
                ++m_pos;
            return m_ok && m_pos == m_text.size();
        }

    private:
        static std::string Text(const MathValue& v)
        {
            return v.formula.empty() ? FormatFloat(v.number) : v.formula;
        }

        static bool Known(const MathValue& v)
        {
            return v.formula.empty();
        }

        MathValue Fail()
        {
            m_ok = false;
            return {};
        }

        char Current() const
        {
            return m_pos < m_text.size() ? m_text[m_pos] : '\0';
        }

        std::string_view NextWord()
        {
            while (Current() == ' ')
                ++m_pos;
            const size_t start = m_pos;
            while (m_pos < m_text.size() && kMathDelimiters.find(m_text[m_pos]) == std::string_view::npos)
                ++m_pos;
            return m_text.substr(start, m_pos - start);
        }

        bool Expect(char c)
        {
            while (Current() == ' ')
                ++m_pos;
            if (Current() != c)
            {
                m_ok = false;
                return false;
            }
            ++m_pos;
            return true;
        }

        MathValue Binary(const MathValue& a, char op, const MathValue& b, float (*known)(float, float))
        {
            if (Known(a) && Known(b))
                return { known(a.number, b.number), {} };
            return { 0.0f, Text(a) + op + Text(b) };
        }

        MathValue Quotient(const MathValue& a, const MathValue& b)
        {
            if (!Known(a) || !Known(b))
                return { 0.0f, Text(a) + '/' + Text(b) };
            const std::optional<float> quotient = m_owner.m_client->Quotient(a.number, b.number);
            return quotient ? MathValue{ *quotient, {} } : Fail();
        }

        MathValue Sum(int depth)
        {
            MathValue v = Product(depth);
            while (m_ok && (Current() == '+' || Current() == '-'))
            {
                const char op = m_text[m_pos++];
                const MathValue b = Product(depth);
                v = op == '+' ? Binary(v, op, b, [](float x, float y) { return x + y; }) : Binary(v, op, b, [](float x, float y) { return x - y; });
            }
            return v;
        }

        MathValue Product(int depth)
        {
            MathValue v = Power(depth);
            while (m_ok && (Current() == '*' || Current() == '/' || Current() == '%'))
            {
                const char op = m_text[m_pos++];
                const MathValue b = Power(depth);
                if (op == '*')
                    v = Binary(v, op, b, [](float x, float y) { return x * y; });
                else if (op == '/')
                    v = Quotient(v, b);
                else
                    v = Binary(v, op, b, [](float x, float y) {
                        const double quotient = x / y;
                        return (float)(x - ((float)quotient - std::floor(quotient)) * y);
                    });
            }
            return v;
        }

        MathValue Power(int depth)
        {
            MathValue v = Primary(depth);
            while (m_ok && Current() == '^')
            {
                ++m_pos;
                v = Binary(v, '^', Primary(depth), [](float x, float y) { return (float)std::pow(x, y); });
            }
            return v;
        }

        MathValue Primary(int depth)
        {
            if (depth > kMaxExprDepth)
                return Fail();
            while (Current() == ' ')
                ++m_pos;
            if (Current() == '(')
            {
                ++m_pos;
                MathValue v = Sum(depth + 1);
                if (!Expect(')'))
                    return {};
                return Known(v) ? v : MathValue{ 0.0f, "(" + v.formula + ")" };
            }
            if (Current() == '-')
            {
                ++m_pos;
                MathValue v = Primary(depth + 1);
                return Known(v) ? MathValue{ -v.number, {} } : MathValue{ 0.0f, "-" + v.formula };
            }
            const std::string_view word = NextWord();
            if (word.empty())
                return Fail();
            if (word[0] == '$')
                return Variable(word.substr(1), depth);
            if (!std::isdigit((unsigned char)word[0]) && word[0] != '.')
                return Fail();
            return { std::strtof(std::string(word).c_str(), nullptr), {} };
        }

        MathValue Variable(std::string_view name, int depth)
        {
            SpellClient& client = *m_owner.m_client;
            if (!name.empty() && name[0] == '<')
            {
                if (!Expect('>'))
                    return {};
                return m_owner.VariableValue(m_spellId, name.substr(1), m_depth + 1);
            }
            const MathFunction* function = FindFunction(kMathFunctions, name);
            if (!function)
                function = FindFunction(client.ownFunctions, name);
            if (function)
                return Call(*function, name, depth);

            const size_t digits = std::min(name.find_first_not_of("0123456789"), name.size());
            uint32_t spellId = m_spellId;
            if (digits)
                std::from_chars(name.data(), name.data() + digits, spellId);
            const std::string_view variable = name.substr(digits);
            if (client.IsCharacterVariable(variable))
                return { 0.0f, "$" + std::string(name) };
            const std::optional<float> value = client.SpellVariable(spellId, variable);
            return value ? MathValue{ *value, {} } : Fail();
        }

        MathValue Call(const MathFunction& function, std::string_view name, int depth)
        {
            if (!Expect('('))
                return {};
            float numbers[3] = {};
            std::string text;
            bool known = true;
            for (int i = 0; i < function.argCount; ++i)
            {
                if (i && !Expect(','))
                    return {};
                const MathValue arg = Sum(depth + 1);
                numbers[i] = arg.number;
                known = known && Known(arg);
                text += (i ? "," : "") + Text(arg);
            }
            if (!Expect(')'))
                return {};
            return known ? MathValue{ function.call(m_owner.m_set, numbers), {} } : MathValue{ 0.0f, fmt::format("${}({})", name, text) };
        }

        SpellText& m_owner;
        uint32_t m_spellId;
        std::string_view m_text;
        int m_depth;
        size_t m_pos = 0;
        bool m_ok = true;
    };

    SpellText::SpellText(DbcSet& set, ClientRelease release)
        : m_set(set), m_client(release == ClientRelease::Mop ? MopSpellClient(set) : WotlkSpellClient(set))
    {
    }

    SpellText::~SpellText() = default;

    std::string SpellText::Format(uint32_t spellId, std::string_view text, Branch branch)
    {
        m_branch = branch;
        m_lastNumber = 1;
        m_variablesDropped = false;
        return Expand(spellId, text, 0);
    }

    std::optional<std::string> SpellText::DescriptionText(uint32_t spellId, bool aura, Branch branch)
    {
        const auto* spell = m_set.Get("Spell");
        const auto row = spell ? spell->Row((int32_t)spellId) : std::nullopt;
        if (!row)
            return std::nullopt;
        const SpellColumns& columns = m_client->columns;
        return Format(spellId, spell->Text(*row, aura ? columns.auraDescription : columns.description), branch);
    }

    // SpellParserParseText of another spell ($@spelldesc, $@spellaura): an empty aura text falls back to the description, and
    // its end clears the description variables (the table is global), those of the text that asked as well.
    std::string SpellText::ExpandOther(uint32_t spellId, bool aura, int depth)
    {
        const auto* spell = m_set.Get("Spell");
        const auto row = spell ? spell->Row((int32_t)spellId) : std::nullopt;
        if (!row)
            return {};
        const SpellColumns& columns = m_client->columns;
        std::string text = aura ? spell->Text(*row, columns.auraDescription) : std::string();
        if (text.empty())
            text = spell->Text(*row, columns.description);
        m_variablesDropped = false;
        std::string out = Expand(spellId, text, depth + 1);
        m_variablesDropped = true;
        return out;
    }

    std::string SpellText::VariableDefinition(uint32_t spellId, std::string_view name)
    {
        if (m_variablesDropped)
            return {};
        const auto* spell = m_set.Get("Spell");
        const auto* vars = m_set.Get("SpellDescriptionVariables");
        auto row = spell ? spell->Row((int32_t)spellId) : std::nullopt;
        auto vrow = vars && row ? vars->Row(spell->Int(*row, m_client->columns.variablesId)) : std::nullopt;
        if (!vrow)
            return {};
        // SpellParserVariables (3.3.5a @ 0x579D60, 5.4.8 @ 0x140971FC0): "$name=" takes the next $-token, an expression up to the first
        // '}' or a conditional, and registers only those; the next definition is the next '$' after it, on the same line or not
        // (5.4.8's Zen Sphere has four on one line).
        const std::string text = vars->Text(*vrow, 1);
        for (size_t at = text.find('$'); at != std::string::npos;)
        {
            const size_t eq = text.find('=', at + 1);
            const size_t value = text.find('$', at + 1);
            if (eq == std::string::npos || value == std::string::npos)
                break;
            size_t end = std::string::npos;
            if (text.compare(value, 2, "$?") == 0)
            {
                if (const ConditionalParts parts = m_client->ParseConditional(text, value + 2); parts.valid && !parts.bodies.empty())
                    end = parts.end;
            }
            else if (text.compare(value, 2, "${") == 0)
            {
                if (const size_t close = text.find('}', value); close != std::string::npos)
                    end = close + 1;
            }
            if (end != std::string::npos && boost::algorithm::trim_copy(text.substr(at + 1, eq - at - 1)) == name)
                return text.substr(value, end - value);
            at = text.find('$', end == std::string::npos ? value + 1 : end);
        }
        return {};
    }

    SpellText::MathValue SpellText::VariableValue(uint32_t spellId, std::string_view name, int depth)
    {
        const std::string definition = VariableDefinition(spellId, name);
        if (definition.empty() || depth > kMaxDepth)
            return {};
        std::string_view body = definition;
        if (boost::algorithm::starts_with(body, "$?"))
        {
            const ConditionalParts parts = m_client->ParseConditional(body, 2);
            if (!parts.valid)
                return {};
            const Decision decision = Decide(*m_client, parts, m_client->Values(spellId));
            const size_t chosen = decision.decided || m_branch == Branch::True ? decision.first : parts.bodies.size();
            body = chosen < parts.bodies.size() ? parts.bodies[chosen] : parts.elseBody;
        }
        const size_t open = body.find("${");
        const size_t close = open == std::string_view::npos ? open : body.find('}', open);
        if (close == std::string_view::npos)
            return {};
        MathValue value;
        return MathParser(*this, spellId, body.substr(open + 2, close - open - 2), depth + 1).Run(value) ? value : MathValue{};
    }

    // pos is just after "$?"; returns the position after the whole construct.
    std::optional<size_t> SpellText::Conditional(uint32_t spellId, std::string_view text, size_t pos, int depth, std::string& out)
    {
        const ConditionalParts parts = m_client->ParseConditional(text, pos);
        if (!parts.valid)
            return std::nullopt;
        const auto render = [&](std::string_view body) { return Expand(spellId, body, depth + 1); };
        const Decision decision = Decide(*m_client, parts, m_client->Values(spellId));
        const auto body = [&](size_t i) { return i < parts.bodies.size() ? parts.bodies[i] : parts.elseBody; };
        if (decision.decided)
        {
            out += render(body(decision.first));
            return parts.end;
        }
        switch (m_branch)
        {
        case Branch::True:
            out += render(parts.bodies[decision.first]);
            break;
        case Branch::False:
            out += render(parts.elseBody);
            break;
        default:
            out += "[";
            for (size_t i = decision.first; i < parts.bodies.size(); ++i)
                out += (i > decision.first ? " | " : "") + render(parts.bodies[i]);
            if (parts.hasElse)
                out += " | " + render(parts.elseBody);
            out += "]";
        }
        return parts.end;
    }

    // SpellParserExpression (3.3.5a @ 0x579980, 5.4.8 @ 0x1409717F0); pos is at '{', close at its '}'.
    void SpellText::Expression(uint32_t spellId, std::string_view text, size_t& pos, size_t close, int depth, std::string& out)
    {
        const std::string_view expression = text.substr(pos + 1, close - pos - 1);
        pos = close + 1;
        int decimals = 0;
        if (pos + 1 < text.size() && text[pos] == '.' && text[pos + 1] >= '1' && text[pos + 1] <= '9')
        {
            decimals = text[pos + 1] - '0';
            pos += 2;
        }
        MathValue value;
        if (!MathParser(*this, spellId, expression, depth + 1).Run(value))
        {
            out += "${" + std::string(expression) + "}";
            return;
        }
        if (!value.formula.empty())
        {
            out += "${" + value.formula + "}";
            return;
        }
        m_lastNumber = TruncatedInt(value.number);
        m_client->WriteExpression(value.number, decimals, out);
    }

    // SpellParserReplaceText (3.3.5a @ 0x579E50, 5.4.8 @ 0x1409722C0); pos is just after '$'. On false the caller writes the '$'
    // and goes on from pos, as the client does.
    bool SpellText::ReplaceToken(uint32_t spellId, std::string_view text, size_t& pos, int depth, std::string& out)
    {
        if (pos >= text.size())
            return false;
        if (text[pos] == '{')
        {
            if (const size_t close = text.find('}', pos); close != std::string_view::npos)
            {
                Expression(spellId, text, pos, close, depth, out);
                return true;
            }
        }
        if (text[pos] == '<')
        {
            const size_t close = text.find('>', pos);
            const std::string definition = close == std::string_view::npos ? std::string() : VariableDefinition(spellId, text.substr(pos + 1, close - pos - 1));
            if (definition.empty() || depth > kMaxDepth)
                return false;
            out += Expand(spellId, definition, depth + 1);
            pos = close + 1;
            return true;
        }

        float multiplier = 1.0f;
        if (text[pos] == '/' || text[pos] == '*')
        {
            if (const size_t semicolon = text.find(';', pos); semicolon != std::string_view::npos)
            {
                int32_t factor = 0;
                std::from_chars(text.data() + pos + 1, text.data() + semicolon, factor);
                if (factor)
                    multiplier = text[pos] == '/' ? 1.0f / (float)factor : (float)factor;
                pos = semicolon + 1;
            }
        }

        const size_t digits = std::min(text.find_first_not_of("0123456789", pos), text.size());
        uint32_t referenced = spellId;
        if (digits > pos)
        {
            std::from_chars(text.data() + pos, text.data() + digits, referenced);
            pos = digits;
        }
        if (pos >= text.size())
            return false;

        // $w / $W: an amount of the applied aura; a tooltip without one shows the aura the spell applies, with the effect's points.
        const char letter = text[pos] == 'w' || text[pos] == 'W' ? 's' : text[pos];
        if (letter == '?')
        {
            const std::optional<size_t> end = Conditional(referenced, text, pos + 1, depth, out);
            if (!end)
                return false;
            pos = *end;
            return true;
        }
        if (letter == 'g' || letter == 'G')
        {
            // GenderConditional @ 0x576CD0: male:female[:selector]; the first form, as for a male character.
            const size_t semicolon = text.find(';', pos);
            if (semicolon == std::string_view::npos)
                return false;
            std::string_view forms = text.substr(pos + 1, semicolon - pos - 1);
            out += boost::algorithm::trim_copy(std::string(forms.substr(0, forms.find(':'))));
            pos = semicolon + 1;
            return true;
        }
        if (letter == 'l' || letter == 'L')
        {
            // SpellParserPluralConditional @ 0x576EF0 with the enUS plural rule; a missing form prints nothing.
            const size_t semicolon = text.find(';', pos);
            if (semicolon == std::string_view::npos)
                return false;
            std::string_view forms = text.substr(pos + 1, semicolon - pos - 1);
            const size_t colon = forms.find(':');
            const std::string_view form = m_lastNumber == 1 ? forms.substr(0, colon) : colon == std::string_view::npos ? std::string_view() : forms.substr(colon + 1, forms.find(':', colon + 1) - colon - 1);
            out += boost::algorithm::trim_copy(std::string(form));
            pos = semicolon + 1;
            return true;
        }

        const std::optional<SpellValues> spell = m_client->Values(referenced);
        if (!spell)
            return false;
        const EffectIndex index = m_client->ParseEffectIndex(text, pos, *spell);
        const SpellEffectValues& effect = spell->effects[index.index];
        const size_t after = pos + 1 + index.length;

        const auto integer = [&](int32_t v) {
            m_lastNumber = v;
            fmt::format_to(std::back_inserter(out), "{}", v);
            pos = after;
            return true;
        };
        const auto silentInteger = [&](int32_t v) {
            fmt::format_to(std::back_inserter(out), "{}", v);
            pos = after;
            return true;
        };
        const auto whole = [&](int32_t v) {
            m_client->WriteWhole(v, out);
            pos = after;
            return true;
        };

        switch (letter)
        {
        case 'A': return silentInteger(TruncatedInt(effect.radiusMax));
        case 'a': return silentInteger(TruncatedInt(effect.radius));
        case 'B':
        case 'b': return integer(TruncatedInt(effect.comboPoints));
        case 'C':
        case 'c': return whole(spell->cost);
        case 'D':
        case 'd':
            out += DurationText(spell->durationMs);
            pos = after;
            return true;
        case 'E':
        case 'e':
            fmt::format_to(std::back_inserter(out), "{:.1f}", effect.valueMultiplier * multiplier);
            pos = after;
            return true;
        case 'F': return silentInteger((int32_t)std::lround(effect.damageMultiplier * multiplier));
        case 'f':
            fmt::format_to(std::back_inserter(out), "{:.1f}", effect.damageMultiplier * multiplier);
            pos = after;
            return true;
        case 'H':
        case 'h': return integer(spell->procChance);
        case 'I':
        case 'i': return integer(spell->maxTargets);
        case 'N':
        case 'n': return integer(spell->procCharges);
        case 'P':
        case 'p': return whole(spell->costPerSecond);
        case 'Q':
        case 'q': return integer(effect.miscValue);
        case 'R':
        case 'r':
            m_lastNumber = TruncatedInt(std::ceil(spell->rangeMax));
            return silentInteger(TruncatedInt(spell->rangeMax));
        case 'T':
        case 't':
        {
            const int32_t period = spell->procFlags & kFixedPeriodProc ? m_client->defaultPeriodMs : effect.periodMs;
            if (IsWholeTimeUnit((float)period))
                return silentInteger(period / 1000);
            fmt::format_to(std::back_inserter(out), "{:.2f}", period * 0.001f);
            pos = after;
            return true;
        }
        case 'U':
        case 'u': return integer(spell->stackAmount);
        case 'V':
        case 'v': return integer(spell->maxTargetLevel);
        case 'X':
        case 'x': return integer(effect.chainTargets);
        case 'Z':
        case 'z':
            out += "<home>";
            pos = after;
            return true;
        case 'M':
        case 'O':
        case 'S':
        case 'm':
        case 'o':
        case 's':
            break;
        default:
        {
            const std::function<std::string(uint32_t, bool)> expandOther = [&](uint32_t other, bool aura) { return ExpandOther(other, aura, depth); };
            const std::optional<size_t> end = m_client->WriteOwnToken({ letter, text, pos, after, referenced, out, expandOther });
            if (!end)
                return false;
            pos = *end;
            return true;
        }
        }

        float minPoints = effect.minPoints, maxPoints = effect.maxPoints;
        if (letter == 'o' || letter == 'O')
        {
            const int32_t period = effect.periodMs ? effect.periodMs : m_client->defaultPeriodMs;
            if (period > 0 && spell->durationMs > 0)
                m_client->OverTime(minPoints, maxPoints, spell->durationMs, period, spell->startsPeriodicAtApply);
            else
                minPoints = maxPoints = 0.0f;
        }
        const float minValue = std::fabs(minPoints) * multiplier, maxValue = multiplier * std::fabs(maxPoints);
        const WholeValue low = WholeOf(minValue), high = WholeOf(maxValue);
        m_lastNumber = letter == 'm' ? (low.isWhole ? low.number : 2) : (high.isWhole ? high.number : 2);
        m_client->WritePoints({ letter, minValue, maxValue, low, high, maxPoints == minPoints }, out);
        pos = after;
        return true;
    }

    std::string SpellText::Expand(uint32_t spellId, std::string_view text, int depth)
    {
        if (depth > kMaxDepth)
            return std::string(text);
        std::string out;
        out.reserve(text.size());
        for (size_t i = 0;;)
        {
            const size_t dollar = text.find('$', i);
            out += text.substr(i, dollar - i);
            if (dollar == std::string_view::npos)
                return out;
            i = dollar + 1;
            if (!ReplaceToken(spellId, text, i, depth, out))
                out += '$';
        }
    }

    std::vector<SpellText::Match> SpellText::FindByName(std::string_view needle, size_t limit)
    {
        std::vector<Match> out;
        const auto* spell = m_set.Get("Spell");
        if (!spell)
            return out;
        const SpellColumns& columns = m_client->columns;
        const int nameCol = spell->Column(columns.name), idCol = 0, rankCol = spell->Column(columns.rank);
        boost::container::small_vector<std::pair<const DbcSet::Table*, int>, 3> listings;
        for (const SpellListing& listing : columns.learnedFrom)
            if (const auto* table = m_set.Get(listing.table))
                listings.emplace_back(table, table->Column(listing.spellColumn));
        const auto learned = [&](int32_t spellId) {
            return std::any_of(listings.begin(), listings.end(), [&](const auto& listing) { return !listing.first->RowsWhere(listing.second, spellId).empty(); });
        };
        const std::string lowered = una::cases::to_lowercase_utf8(needle);

        struct Ranked
        {
            int closeness;
            bool notPlayerSpell;
            uint32_t row;
        };
        std::vector<Ranked> hits;
        for (uint32_t r = 0; r < spell->file.RecordCount(); ++r)
        {
            const std::string_view name = spell->StringCell(r, nameCol);
            if (!ContainsTextI(name, needle))
                continue;
            const std::string candidate = una::cases::to_lowercase_utf8(name);
            const int closeness = candidate == lowered ? 0 : boost::algorithm::starts_with(candidate, lowered) ? 1 : 2;
            hits.push_back({ closeness, !learned(spell->Int(r, idCol)), r });
        }
        std::stable_sort(hits.begin(), hits.end(), [](const Ranked& a, const Ranked& b) { return std::tie(a.closeness, a.notPlayerSpell) < std::tie(b.closeness, b.notPlayerSpell); });
        for (size_t i = 0; i < hits.size() && i < limit; ++i)
            out.push_back({ spell->UInt(hits[i].row, idCol), std::string(spell->StringCell(hits[i].row, nameCol)), spell->Text(hits[i].row, rankCol), !hits[i].notPlayerSpell });
        return out;
    }

    std::string SpellText::Describe(uint32_t spellId, Branch branch, std::string* error)
    {
        std::string err;
        const auto* spell = m_set.Get("Spell", &err);
        if (!spell)
        {
            if (error)
                *error = err;
            return {};
        }
        auto row = spell->Row((int32_t)spellId);
        if (!row)
        {
            if (error)
                *error = fmt::format("no spell {}", spellId);
            return {};
        }
        const SpellColumns& columns = m_client->columns;
        std::string o;
        const std::string rank = spell->Text(*row, columns.rank);
        fmt::format_to(std::back_inserter(o), "Spell {}  {}{}\n", spellId, spell->Text(*row, columns.name), rank.empty() ? "" : "  [" + rank + "]");
        if (std::string d = spell->Text(*row, columns.description); !d.empty())
            o += "  description: " + Format(spellId, d, branch) + "\n";
        if (std::string tt = spell->Text(*row, columns.auraDescription); !tt.empty())
            o += "  auraDescription: " + Format(spellId, tt, branch) + "\n";
        o += "\n";
        m_client->Describe(spellId, o);
        return o;
    }
}
