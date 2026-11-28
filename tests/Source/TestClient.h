#pragma once

#include <MpqCore/DbcSchema.h>
#include <MpqCore/Json.h>

#include <cstdint>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

namespace test
{
    // Serializes rows of a table through its schema of a release, addressed by SQL column name.
    class DbcBuilder
    {
    public:
        explicit DbcBuilder(std::string_view table, mpq::ClientRelease release = mpq::ClientRelease::Wotlk);

        DbcBuilder& Row();
        DbcBuilder& Set(std::string_view column, int64_t value);
        DbcBuilder& SetFloat(std::string_view column, float value);
        DbcBuilder& SetText(std::string_view column, std::string_view text);

        std::vector<uint8_t> Bytes() const;

    private:
        const mpq::FlatColumn& Find(std::string_view column) const;
        void Poke(uint32_t offset, uint32_t width, uint32_t value);

        std::vector<mpq::FlatColumn> m_columns;
        uint32_t m_cell;
        uint32_t m_recordSize = 0;
        uint32_t m_fieldCount = 0;
        uint32_t m_rows = 0;
        std::vector<uint8_t> m_records;
        std::vector<char> m_strings{ '\0' };
    };

    // A tiny retail-layout client on disk, under a non-ASCII path. Layout and contents: TestClient.cpp.
    class TestClient
    {
    public:
        static const TestClient& Get();
        static void Remove();

        const std::filesystem::path& Root() const { return m_root; }
        const std::filesystem::path& Scratch() const { return m_scratch; }

    private:
        TestClient();

        std::filesystem::path m_base;
        std::filesystem::path m_root;
        std::filesystem::path m_scratch;
    };

    enum SpellId : int32_t
    {
        kFireball = 133,
        kFireballRank2 = 143,
        kTalentMod = 200,
        kGlyphMajor = 201,
        kGlyphMinor = 202,
        kSetBonus = 203,
        kProcAura = 204,
        kItemMod = 205,
        kCyrillicSpell = 300,
        kTokens = 400,
        kTokensOther = 401,
        kRendFlesh = 410,
        kHardRend = 411,
        kRendNpc = 412,
        kRendPlayer = 413,
    };

    // A tiny 5.4.8 client (world.MPQ tells the release) whose spell tables exercise the rules of Wow-64.exe's spell parser. Contents: TestClient.cpp.
    class MopTestClient
    {
    public:
        static const MopTestClient& Get();
        static void Remove();

        const std::filesystem::path& Root() const { return m_root; }

    private:
        MopTestClient();

        std::filesystem::path m_base;
        std::filesystem::path m_root;
    };

    enum MopSpellId : int32_t
    {
        kMopFireball = 5001,        // SpellScaling of class 8: 1.5 x gtSpellScaling 1000 at level 90, spread 0.24
        kMopCapped = 5002,          // SpellScaling.MaxLevel 50: 2 x 500
        kMopDot = 5003,             // 99 every 3 sec for 10 sec, and an effect without a period
        kMopDotAtApply = 5004,      // the same, ticking at once
        kMopTokens = 5005,          // eleven effects (10, 20 .. 110), every value token, description variables
        kMopNoAuraOptions = 5006,   // no SpellMisc, no SpellAuraOptions, no effect
        kMopLevelPoints = 5007,     // SpellScaling with no multiplier: 0.5 a level from its base level 10 to 90; a 10 to 20 range
        kMopClassless = 5008,       // ScalingClass -1: the gt column after the eleven classes
        kMopItemLevel = 5009,       // SpellScaling.ItemLevel 100
        kMopCombo = 5010,           // OtherMultiplier 0.1
        kMopTalentMod = 5011,       // ADD_FLAT_MODIFIER on the class mask of kMopFireball, a talent
    };

    constexpr int32_t kMopItem = 7001;
    constexpr int32_t kItemWithSet = 1000;
    constexpr int32_t kItemSetId = 77;
    constexpr int32_t kOtherItem = 1001;
    constexpr std::string_view kShadowedFile = "Interface\\FrameXML\\Shadowed.lua";
    constexpr std::string_view kLuaFile = "Interface\\FrameXML\\Fixture.lua";
    constexpr std::string_view kDeletedFile = "Interface\\FrameXML\\Removed.lua";
    constexpr std::string_view kDeletedOnlyMarker = "Interface\\FrameXML\\NeverExisted.lua";
    constexpr std::string_view kRestoredFile = "Interface\\FrameXML\\Restored.lua";
}
