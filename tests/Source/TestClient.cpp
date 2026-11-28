#include "TestClient.h"

#include <MpqCore/Image.h>
#include <MpqCore/MpqArchive.h>
#include <MpqCore/Strings.h>

#include <boost/container/flat_map.hpp>
#include <boost/test/unit_test.hpp>

#include <memory>
#include <stdexcept>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>

namespace fs = std::filesystem;

namespace test
{
    namespace
    {
        constexpr uint32_t kLocSpan = 17;

        using Files = boost::container::flat_map<std::string, std::vector<uint8_t>>;

        std::vector<uint8_t> Bytes(std::string_view text)
        {
            return std::vector<uint8_t>(text.begin(), text.end());
        }

        void WriteArchive(const fs::path& path, const Files& files, std::initializer_list<std::string_view> deleted = {})
        {
            fs::create_directories(path.parent_path());
            mpq::ArchiveLayout layout;
            layout.format = 1;
            layout.maxFiles = (uint32_t)(files.size() + deleted.size()) + 16;
            mpq::MpqArchive archive = mpq::MpqArchive::Create(path, layout);
            for (std::string_view name : deleted)
                archive.AddMarker({ name });
            const mpq::FileMethod method = mpq::ParseMethod("zlib-nocrc");
            for (const auto& [name, data] : files)
                archive.AddFile({ name }, mpq::MemoryContent(data), method, 0);
            archive.Finish();
        }

        std::vector<uint8_t> SpellDbc()
        {
            DbcBuilder b("Spell");
            b.Row().Set("id", kFireball).SetText("name", "Fireball").SetText("nameSubtext", "Rank 1")
                .SetText("description", "Hurls a fiery ball that causes $s1 Fire damage over $d.")
                .SetText("auraDescription", "Burning for $o1.")
                .Set("effect_0", 2).Set("effectBasePoints_0", 13).Set("effectDieSides_0", 1).Set("implicitTargetA_0", 6)
                .Set("schoolMask", 4).Set("spellClassSet", 3).Set("spellClassMask_0", 1).Set("durationIndex", 21).Set("castingTimeIndex", 1)
                .Set("rangeIndex", 4).Set("powerType", 0).Set("manaCost", 30).SetFloat("speed", 24.5f).Set("attributes", 0x10000).Set("spellIconId", 185);
            b.Row().Set("id", kFireballRank2).SetText("name", "Fireball").SetText("nameSubtext", "Rank 2")
                .SetText("description", "Hurls a fiery ball that causes $s1 Fire damage over $d.")
                .Set("effect_0", 2).Set("effectBasePoints_0", 30).Set("effectDieSides_0", 5).Set("implicitTargetA_0", 6)
                .Set("schoolMask", 4).Set("spellClassSet", 3).Set("spellClassMask_0", 1).Set("durationIndex", 21).Set("castingTimeIndex", 1)
                .Set("rangeIndex", 4).Set("powerType", 0).Set("manaCost", 45).SetFloat("speed", 24.5f).Set("attributes", 0x10000).Set("spellIconId", 185);
            b.Row().Set("id", kTalentMod).SetText("name", "Improved Fire").SetText("nameSubtext", "Rank 1")
                .Set("effect_0", 6).Set("effectAura_0", 107).Set("effectMiscValue_0", 10).Set("effectBasePoints_0", -11).Set("effectDieSides_0", 1)
                .Set("effectSpellClassMaskA_0", 1).Set("spellClassSet", 3);
            b.Row().Set("id", kGlyphMajor).SetText("name", "Glyph of Fire").SetText("description", "Your Fireball is better by ${$m1*2}.")
                .Set("effect_0", 6).Set("effectAura_0", 108).Set("effectMiscValue_0", 0).Set("effectBasePoints_0", 4).Set("effectDieSides_0", 1)
                .Set("effectSpellClassMaskA_0", 1).Set("spellClassSet", 3);
            b.Row().Set("id", kGlyphMinor).SetText("name", "Glyph of Smoke")
                .Set("effect_0", 6).Set("effectAura_0", 108).Set("effectMiscValue_0", 14).Set("effectBasePoints_0", 9).Set("effectDieSides_0", 1)
                .Set("effectSpellClassMaskA_0", 1).Set("spellClassSet", 3);
            b.Row().Set("id", kSetBonus).SetText("name", "Set Bonus")
                .Set("effect_0", 6).Set("effectAura_0", 107).Set("effectMiscValue_0", 1).Set("effectBasePoints_0", -501).Set("effectDieSides_0", 1)
                .Set("effectSpellClassMaskA_0", 1).Set("spellClassSet", 3);
            b.Row().Set("id", kProcAura).SetText("name", "Proc Aura").SetText("description", "Chance to cast $?s133[Fireball][nothing].")
                .Set("effect_0", 6).Set("effectAura_0", 42).Set("effectTriggerSpell_0", kFireball).Set("procChance", 15).Set("procTypeMask", 4);
            b.Row().Set("id", kItemMod).SetText("name", "Item Effect")
                .Set("effect_0", 6).Set("effectAura_0", 107).Set("effectMiscValue_0", 11).Set("effectBasePoints_0", 2).Set("effectDieSides_0", 1)
                .Set("effectSpellClassMaskA_0", 1).Set("spellClassSet", 3);
            b.Row().Set("id", kCyrillicSpell).SetText("name", "Огненный шар").Set("durationIndex", 26);
            b.Row().Set("id", kTokens).SetText("name", "Token Sheet")
                .Set("effect_0", 6).Set("effectBasePoints_0", 1499).Set("effectDieSides_0", 1).Set("effectAuraPeriod_0", 3000).Set("effectRadiusIndex_0", 7)
                .SetFloat("effectAmplitude_0", 2.5f).SetFloat("effectChainAmplitude_0", 0.5f).SetFloat("effectPointsPerCombo_0", 3.0f).Set("effectChainTargets_0", 4).Set("effectMiscValue_0", 77)
                .SetFloat("effectBonusCoefficient_0", 0.25f)
                .Set("effect_1", 6).Set("effectBasePoints_1", 9).Set("effectDieSides_1", 11).Set("effectAuraPeriod_1", 1500)
                .Set("effect_2", 6).Set("effectBasePoints_2", -11).Set("effectDieSides_2", 1)
                .Set("durationIndex", 21).Set("rangeIndex", 4).Set("procChance", 15).Set("procCharges", 3).Set("maxTargets", 5).Set("cumulativeAura", 2).Set("maxTargetLevel", 60)
                .Set("manaCost", 30).Set("manaPerSecond", 6).Set("descriptionVariablesId", 5);
            b.Row().Set("id", kTokensOther).SetText("name", "Token Reference").Set("effect_0", 6).Set("effectBasePoints_0", 41).Set("effectDieSides_0", 1).Set("durationIndex", 21).Set("attributesExE", 0x200)
                .Set("effect_1", 6).Set("effectBasePoints_1", 9).Set("effectDieSides_1", 1).Set("effectAuraPeriod_1", 2000);
            b.Row().Set("id", kRendFlesh).SetText("name", "Rend Flesh").Set("durationIndex", 22);
            b.Row().Set("id", kHardRend).SetText("name", "Hard Rend").Set("durationIndex", 23);
            b.Row().Set("id", kRendNpc).SetText("name", "Rend").Set("durationIndex", 24);
            b.Row().Set("id", kRendPlayer).SetText("name", "Rend").SetText("nameSubtext", "Rank 1").Set("durationIndex", 25);
            return b.Bytes();
        }

        struct WdbItem
        {
            int32_t entry;
            std::string name;
            int32_t itemSet;
            int32_t spell;
        };

        void PutU32(std::vector<uint8_t>& out, uint32_t v)
        {
            const auto* p = (const uint8_t*)&v;
            out.insert(out.end(), p, p + 4);
        }

        void PutFloat(std::vector<uint8_t>& out, float v)
        {
            uint32_t bits;
            std::memcpy(&bits, &v, 4);
            PutU32(out, bits);
        }

        void PutText(std::vector<uint8_t>& out, std::string_view text)
        {
            out.insert(out.end(), text.begin(), text.end());
            out.push_back(0);
        }

        // ItemStats_C::Unpack order
        std::vector<uint8_t> WdbPayload(const WdbItem& item)
        {
            std::vector<uint8_t> p;
            PutU32(p, 2);   // class: weapon
            PutU32(p, 7);   // subClass
            PutU32(p, (uint32_t)-1);
            PutText(p, item.name);
            PutText(p, "");
            PutText(p, "");
            PutText(p, "");
            PutU32(p, 30606);   // displayId
            PutU32(p, 5);       // quality
            PutU32(p, 0x40);
            PutU32(p, 0x2000);
            for (uint32_t v : { 100u, 50u, 21u, 0xFFFFFFFFu, 0xFFFFFFFFu, 80u, 60u, 0u, 0u, 0u, 0u, 0u, 0u, 0u, 1u, 1u, 0u })
                PutU32(p, v);   // buyPrice .. containerSlots
            PutU32(p, 2);       // statsCount
            PutU32(p, 3);
            PutU32(p, 15);
            PutU32(p, 7);
            PutU32(p, 20);
            PutU32(p, 0);
            PutU32(p, 0);
            PutFloat(p, 44.0f);
            PutFloat(p, 84.0f);
            PutU32(p, 0);
            PutFloat(p, 0.0f);
            PutFloat(p, 0.0f);
            PutU32(p, 0);
            for (uint32_t v : { 120u, 0u, 5u, 0u, 0u, 0u, 7u })
                PutU32(p, v);   // resistances
            PutU32(p, 1900);
            PutU32(p, 0);
            PutFloat(p, 0.0f);
            for (int i = 0; i < 5; ++i)
            {
                PutU32(p, i == 0 ? item.spell : 0);
                PutU32(p, i == 0 ? 1 : 0);
                PutU32(p, 0);
                PutU32(p, (uint32_t)-1);
                PutU32(p, 0);
                PutU32(p, (uint32_t)-1);
            }
            PutU32(p, 2);   // bonding
            PutText(p, "An item for tests.");
            for (uint32_t v : { 0u, 0u, 0u, 0u, 0u, 1u, 3u, 0u, 0u, 0u })
                PutU32(p, v);   // pageText .. block
            PutU32(p, item.itemSet);
            for (uint32_t v : { 125u, 0u, 0u, 0u, 0u })
                PutU32(p, v);   // maxDurability .. totemCategory
            for (int i = 0; i < 3; ++i)
            {
                PutU32(p, i == 0 ? 2 : 0);
                PutU32(p, 0);
            }
            PutU32(p, 3312);   // socketBonus
            PutU32(p, 0);
            PutU32(p, 0);
            PutFloat(p, 0.0f);
            PutU32(p, 0);
            PutU32(p, 0);
            PutU32(p, 0);
            return p;
        }

        std::vector<uint8_t> ItemCacheFile()
        {
            std::vector<uint8_t> out;
            PutU32(out, 0x57494442);
            PutU32(out, 12340);
            PutU32(out, 0x656E5553);
            PutU32(out, 516);
            PutU32(out, 5);
            PutU32(out, 0);
            for (const WdbItem& item : { WdbItem{ kItemWithSet, "Blade of Tests", kItemSetId, kItemMod }, WdbItem{ kOtherItem, "Blade of Doubts", 0, 0 } })
            {
                const std::vector<uint8_t> payload = WdbPayload(item);
                PutU32(out, item.entry);
                PutU32(out, (uint32_t)payload.size());
                out.insert(out.end(), payload.begin(), payload.end());
            }
            PutU32(out, 0);
            PutU32(out, 0);
            return out;
        }

        std::vector<uint8_t> UncompressedBlp()
        {
            constexpr uint32_t kHeaderSize = 4 + 4 + 4 + 8 + 16 * 4 + 16 * 4 + 256 * 4;
            std::vector<uint8_t> out = Bytes("BLP2");
            PutU32(out, 1);
            for (uint8_t b : { (uint8_t)3, (uint8_t)8, (uint8_t)0, (uint8_t)0 })
                out.push_back(b);
            PutU32(out, 2);
            PutU32(out, 2);
            PutU32(out, kHeaderSize);
            for (int i = 1; i < 16; ++i)
                PutU32(out, 0);
            PutU32(out, 2 * 2 * 4);
            for (int i = 1; i < 16; ++i)
                PutU32(out, 0);
            for (int i = 0; i < 256; ++i)
                PutU32(out, 0);
            for (uint8_t b : { 10, 20, 30, 40, 50, 60, 70, 80, 90, 100, 110, 120, 130, 140, 150, 160 })
                out.push_back(b);
            return out;
        }

        Files LocaleFiles()
        {
            Files files;
            files["DBFilesClient\\Spell.dbc"] = SpellDbc();
            files["DBFilesClient\\SpellDuration.dbc"] = DbcBuilder("SpellDuration").Row().Set("id", 21).Set("duration", 8000).Set("maxDuration", 8000)
                .Row().Set("id", 22).Set("duration", 120000).Set("maxDuration", 90000)
                .Row().Set("id", 23).Set("duration", 3600000).Set("maxDuration", 3600000)
                .Row().Set("id", 24).Set("duration", 7200000).Set("maxDuration", 7200000)
                .Row().Set("id", 25).Set("duration", 172800000).Set("maxDuration", 172800000)
                .Row().Set("id", 26).Set("duration", -1).Set("maxDuration", -1).Bytes();
            files["DBFilesClient\\SpellCastTimes.dbc"] = DbcBuilder("SpellCastTimes").Row().Set("id", 1).Set("base", 1500).Bytes();
            files["DBFilesClient\\SpellRadius.dbc"] = DbcBuilder("SpellRadius").Row().Set("id", 7).SetFloat("radius", 10.5f).SetFloat("radiusMax", 99.0f).Bytes();
            files["DBFilesClient\\SpellDescriptionVariables.dbc"] = DbcBuilder("SpellDescriptionVariables").Row().Set("id", 5)
                .SetText("variables", "$double=${$m1*2}\r\n$pick=$?s133[${100}][${200}]\r\n$scaled=${$<double>+$AP}\r\n$junk=1\r\n").Bytes();
            files["DBFilesClient\\SkillLineAbility.dbc"] = DbcBuilder("SkillLineAbility").Row().Set("id", 1).Set("spell", kRendPlayer).Bytes();
            files["DBFilesClient\\CharVariations.dbc"] = DbcBuilder("CharVariations").Row().Set("raceId", 1).Bytes();
            files["DBFilesClient\\SpellRange.dbc"] = DbcBuilder("SpellRange").Row().Set("id", 4).SetFloat("rangeMax_0", 35.0f).SetFloat("rangeMax_1", 35.0f).SetText("displayName", "Long Range").Bytes();
            files["DBFilesClient\\SpellIcon.dbc"] = DbcBuilder("SpellIcon").Row().Set("id", 185).SetText("textureFilename", "Interface\\Icons\\Spell_Fire").Bytes();
            files["DBFilesClient\\TalentTab.dbc"] = DbcBuilder("TalentTab").Row().Set("id", 41).SetText("name", "Fire").Bytes();
            files["DBFilesClient\\Talent.dbc"] = DbcBuilder("Talent").Row().Set("id", 500).Set("tabId", 41).Set("tierId", 0).Set("columnIndex", 1).Set("spellRank_0", kTalentMod).Bytes();
            files["DBFilesClient\\GlyphProperties.dbc"] = DbcBuilder("GlyphProperties")
                .Row().Set("id", 11).Set("spellId", kGlyphMajor).Set("glyphSlotFlags", 0)
                .Row().Set("id", 12).Set("spellId", kGlyphMinor).Set("glyphSlotFlags", 1).Bytes();
            DbcBuilder itemSet("ItemSet");
            itemSet.Row().Set("id", kItemSetId).SetText("name", "Regalia of Tests").Set("setSpellId_3", kSetBonus).Set("setThreshold_3", 4);
            for (int i = 0; i < 9; ++i)
                itemSet.Set(fmt::format("itemId_{}", i), 2000 + i);
            files["DBFilesClient\\ItemSet.dbc"] = itemSet.Bytes();
            files["DBFilesClient\\SpellItemEnchantmentCondition.dbc"] = DbcBuilder("SpellItemEnchantmentCondition")
                .Row().Set("id", 9).Set("ltOperandType_0", 5).Set("ltOperand_0", 0x12345678).Set("operator_1", 3).Set("rtOperand_4", 77).Set("logic_4", 2).Bytes();
            files["DBFilesClient\\CharBaseInfo.dbc"] = DbcBuilder("CharBaseInfo").Row().Set("raceId", 1).Set("classId", 8).Row().Set("raceId", 10).Set("classId", 8).Bytes();
            files["DBFilesClient\\Item.dbc"] = DbcBuilder("Item").Row().Set("id", 3000).Set("classId", 4).Set("displayInfoId", 55).Set("inventoryType", 5).Bytes();
            files["DBFilesClient\\AnimationData.dbc"] = DbcBuilder("AnimationData")
                .Row().Set("id", 1).SetText("name", "Stand").Set("flags", 0xFFFFFFFFll)
                .Row().Set("id", 2).SetText("name", "Death").Set("flags", 0x80000000ll).Bytes();
            return files;
        }

        Files CommonFiles()
        {
            Files files;
            files[std::string(kShadowedFile)] = Bytes("-- base copy\n");
            files[std::string(kDeletedFile)] = Bytes("-- deleted by a patch\n");
            files[std::string(kRestoredFile)] = Bytes("-- deleted by a patch, restored by a later one\n");
            files[std::string(kLuaFile)] =
                Bytes("-- line one\r\nfunction GetSpellInfo(id)\r\n  return \"Огонь\", id\r\nend\r\n\r\nlocal function other() end -- GETSPELLINFO in a comment\r\n");
            files["Interface\\FrameXML\\Fixture.xml"] = Bytes("<Ui>\n<Frame name=\"TestFrame\"/>\n</Ui>\n");
            files["Interface\\Icons\\Spell_Fire.blp"] = UncompressedBlp();
            files["Interface\\Icons\\Bad.blp"] = Bytes("not a texture");
            files["World\\Maps\\Azeroth\\Azeroth.wdt"] = Bytes("MVER");
            files["World\\Maps\\Azeroth\\Azeroth_1_1.adt"] = Bytes("MVERMHDR");
            files["World\\Maps\\Kalimdor\\Kalimdor.wdt"] = Bytes("MVER");
            files["Binary\\Data.bin"] = std::vector<uint8_t>{ 0, 1, 2, 0xFF, 0xFE, 0, 'A', 'B' };
            std::string longText;
            for (int i = 0; i < 2000; ++i)
                longText += fmt::format("строка {}\n", i);
            files["Interface\\FrameXML\\Long.txt"] = Bytes(longText);
            std::string wideText;
            for (int i = 0; i < 500; ++i)
                wideText += fmt::format("{:03} {}\n", i, std::string(95, 'x'));
            wideText += std::string(50000, 'y') + "\n";
            for (int i = 0; i < 10; ++i)
                wideText += fmt::format("{:03} {}\n", i, std::string(95, 'z'));
            files["Interface\\FrameXML\\Wide.txt"] = Bytes(wideText);
            return files;
        }
    }

    DbcBuilder::DbcBuilder(std::string_view table, mpq::ClientRelease release)
    {
        const mpq::DbcSchema* schema = mpq::FindSchema(release, table);
        if (!schema)
            throw std::invalid_argument(fmt::format("no schema for {}", table));
        m_columns = mpq::FlattenSchema(*schema);
        m_cell = mpq::SchemaCellSize(*schema);
        for (const auto& c : mpq::SchemaLayout(*schema).columns)
        {
            m_fieldCount += c.span;
            m_recordSize += c.type == mpq::ColType::Byte ? 1 : 4 * (c.type == mpq::ColType::LocString ? kLocSpan : 1);
        }
    }

    DbcBuilder& DbcBuilder::Row()
    {
        ++m_rows;
        m_records.resize(m_records.size() + m_recordSize);
        return *this;
    }

    const mpq::FlatColumn& DbcBuilder::Find(std::string_view column) const
    {
        for (const auto& c : m_columns)
            if (mpq::EqualsI(c.name, column))
                return c;
        throw std::invalid_argument(fmt::format("no column {}", column));
    }

    void DbcBuilder::Poke(uint32_t offset, uint32_t width, uint32_t value)
    {
        std::memcpy(m_records.data() + (m_rows - 1) * m_recordSize + offset, &value, width);
    }

    DbcBuilder& DbcBuilder::Set(std::string_view column, int64_t value)
    {
        const mpq::FlatColumn& c = Find(column);
        if (c.packedByte >= 0)
            Poke(c.fileColumn * m_cell + c.packedByte, 1, (uint32_t)value);
        else
            Poke(c.fileColumn * m_cell, mpq::ColumnWidth(c.type), (uint32_t)value);
        return *this;
    }

    DbcBuilder& DbcBuilder::SetFloat(std::string_view column, float value)
    {
        uint32_t bits;
        std::memcpy(&bits, &value, 4);
        return Set(column, bits);
    }

    DbcBuilder& DbcBuilder::SetText(std::string_view column, std::string_view text)
    {
        const uint32_t offset = (uint32_t)m_strings.size();
        m_strings.insert(m_strings.end(), text.begin(), text.end());
        m_strings.push_back('\0');
        const mpq::FlatColumn& c = Find(column);
        Poke(c.fileColumn * m_cell, 4, offset);
        if (c.type == mpq::ColType::LocString)
            Poke((c.fileColumn + 16 * (m_cell == 1 ? 4 : 1)) * m_cell, 4, 0xFF01FE);
        return *this;
    }

    std::vector<uint8_t> DbcBuilder::Bytes() const
    {
        std::vector<uint8_t> out;
        const auto put = [&](uint32_t v) {
            const auto* p = (const uint8_t*)&v;
            out.insert(out.end(), p, p + 4);
        };
        put(0x43424457);
        put(m_rows);
        put(m_fieldCount);
        put(m_recordSize);
        put((uint32_t)m_strings.size());
        out.insert(out.end(), m_records.begin(), m_records.end());
        out.insert(out.end(), m_strings.begin(), m_strings.end());
        return out;
    }

    namespace
    {
        std::unique_ptr<TestClient>& Instance()
        {
            static std::unique_ptr<TestClient> instance;
            return instance;
        }
    }

    TestClient::TestClient()
    {
        m_base = fs::temp_directory_path() / fmt::format("walkmpq-tests-{}", GetCurrentProcessId());
        m_root = m_base / mpq::PathFromUtf8("Клиент WoW");
        m_scratch = m_base / "scratch";
        fs::remove_all(m_base);
        fs::create_directories(m_scratch);

        const fs::path data = m_root / "Data";
        WriteArchive(data / "common.MPQ", CommonFiles());
        WriteArchive(data / "enUS" / "locale-enUS.MPQ", LocaleFiles());
        WriteArchive(data / "patch.MPQ", { { "World\\Maps\\Kalimdor\\Kalimdor.wdt", Bytes("MVER2") } }, { kDeletedFile, kDeletedOnlyMarker, kRestoredFile });
        WriteArchive(data / "patch-2.MPQ", { { std::string(kShadowedFile), Bytes("-- patched copy\n") }, { std::string(kRestoredFile), Bytes("-- restored\n") } });
        WriteArchive(data / "enUS" / "patch-enUS.MPQ", { { "Interface\\FrameXML\\Localized.lua", Bytes("L = {}\n") } }, { "DBFilesClient\\CharVariations.dbc" });

        const std::vector<uint8_t> itemCache = ItemCacheFile();
        if (!mpq::WriteDiskFile(m_root / "Cache" / "WDB" / "enUS" / "itemcache.wdb", itemCache))
            throw std::runtime_error("cannot write the item cache");
    }

    const TestClient& TestClient::Get()
    {
        if (!Instance())
            Instance().reset(new TestClient());
        return *Instance();
    }

    void TestClient::Remove()
    {
        if (!Instance())
            return;
        std::error_code ec;
        fs::remove_all(Instance()->m_base, ec);
        Instance().reset();
    }

    namespace
    {
        constexpr mpq::ClientRelease kMop = mpq::ClientRelease::Mop;

        // gtSpellScaling: 17 columns of 100 levels; the values the tests read, the rest 0.
        std::vector<uint8_t> SpellScalingTable()
        {
            DbcBuilder b("gtSpellScaling", kMop);
            for (int index = 0; index < 1700; ++index)
            {
                const float value = index == 789 ? 1000.0f : index == 749 ? 500.0f : index == 1189 ? 300.0f : 0.0f;   // class 8 at 90 and 50, class -1 at 90
                b.Row().Set("ID", index).SetFloat("value", value);
            }
            return b.Bytes();
        }

        std::vector<uint8_t> BaseHealthTable()
        {
            DbcBuilder b("gtOCTBaseHPByClass", kMop);
            for (int index = 0; index < 1100; ++index)
                b.Row().Set("ID", index).SetFloat("ratio", index == 789 ? 12345.0f : 0.0f);
            return b.Bytes();
        }

        std::vector<uint8_t> MopSpells()
        {
            DbcBuilder b("Spell", kMop);
            const auto spell = [&](int32_t id, std::string_view name, std::string_view description) -> DbcBuilder& {
                return b.Row().Set("Id", id).SetText("SpellName", name).SetText("Description", description).Set("SpellMiscId", id);
            };
            spell(kMopFireball, "Fireball", "Hurls a fiery ball that causes $s1 Fire damage.").Set("SpellScalingId", 1).Set("SpellLevelsId", 1).Set("SpellClassOptionsId", 1)
                .Set("SpellCooldownsId", 1).Set("SpellCategoriesId", 1);
            spell(kMopCapped, "Capped Bolt", "$s1").Set("SpellScalingId", 2);
            spell(kMopDot, "Searing Dot", "$o1 over $d").SetText("ToolTip", "$w1 every $t1 sec.");
            spell(kMopDotAtApply, "Searing Dot", "$o1 over $d").SetText("Rank", "Instant");
            spell(kMopTokens, "Token Sheet", "").Set("SpellAuraOptionsId", 1).Set("SpellTargetRestrictionsId", 1).Set("spellDescriptionVariableID", 5)
                .SetFloat("unk_f", 0.25f);
            b.Row().Set("Id", kMopNoAuraOptions).SetText("SpellName", "Bare Spell");
            spell(kMopLevelPoints, "Level Points", "$s1").Set("SpellScalingId", 3).Set("SpellLevelsId", 2);
            spell(kMopClassless, "Classless", "$s1").Set("SpellScalingId", 4);
            spell(kMopItemLevel, "Item Level", "$s1").Set("SpellScalingId", 5);
            spell(kMopCombo, "Combo", "$b1").Set("SpellScalingId", 6);
            spell(kMopTalentMod, "Improved Fireball", "Your Fireball deals $s1 more damage.").Set("SpellClassOptionsId", 2);
            return b.Bytes();
        }

        // Fireball: rangeIndex 4, cast time 1, icon 185; the dots last 10 sec, the token sheet 8 sec and is Frostfire.
        std::vector<uint8_t> MopSpellMisc()
        {
            DbcBuilder misc("SpellMisc", kMop);
            const auto row = [&](int32_t id) -> DbcBuilder& { return misc.Row().Set("Id", id).Set("SpellId", id); };
            row(kMopFireball).Set("SchoolMask", 4).Set("rangeIndex", 4).Set("CastingTimeIndex", 1).Set("SpellIconID", 185);
            row(kMopCapped).Set("SchoolMask", 4);
            row(kMopDot).Set("SchoolMask", 32).Set("DurationIndex", 30);
            row(kMopDotAtApply).Set("SchoolMask", 32).Set("DurationIndex", 30).Set("AttributesEx5", 0x200);
            row(kMopTokens).Set("SchoolMask", 0x14).Set("DurationIndex", 21).Set("rangeIndex", 4);
            for (int32_t id : { kMopLevelPoints, kMopClassless, kMopItemLevel, kMopCombo, kMopTalentMod })
                row(id).Set("SchoolMask", 1);
            misc.Row().Set("Id", 9999).Set("SpellId", kMopFireball).Set("SpellDifficultyID", 1).Set("SchoolMask", 1);
            return misc.Bytes();
        }

        std::vector<uint8_t> MopEffects()
        {
            DbcBuilder b("SpellEffect", kMop);
            const auto effect = [&](int32_t id, int32_t spell, int32_t index, int32_t kind) -> DbcBuilder& {
                return b.Row().Set("Id", id).Set("EffectSpellId", spell).Set("EffectIndex", index).Set("Effect", kind);
            };
            effect(1, kMopFireball, 0, 2).Set("EffectBasePoints", 1).Set("EffectImplicitTargetA", 6);
            effect(2, kMopCapped, 0, 2);
            effect(3, kMopDot, 0, 6).Set("EffectApplyAuraName", 3).Set("EffectBasePoints", 99).Set("EffectAuraTickCount", 3000);
            effect(4, kMopDot, 1, 6).Set("EffectApplyAuraName", 4).Set("EffectBasePoints", 49);
            effect(5, kMopDotAtApply, 0, 6).Set("EffectApplyAuraName", 3).Set("EffectBasePoints", 99).Set("EffectAuraTickCount", 3000);
            effect(100, kMopTokens, 0, 6).Set("EffectApplyAuraName", 4).Set("EffectBasePoints", 10).SetFloat("EffectValueMultiplier", 2.5f)
                .SetFloat("EffectDamageMultiplier", 0.5f).Set("EffectChainTarget", 4).Set("EffectMiscValue", 77).SetFloat("EffectPointsPerComboPoint", 3.0f)
                .Set("EffectRadiusIndex", 7).Set("EffectRadiusMaxIndex", 8);
            effect(101, kMopTokens, 1, 6).Set("EffectApplyAuraName", 4).Set("EffectBasePoints", 20).Set("EffectAuraTickCount", 1500);
            effect(102, kMopTokens, 2, 64).Set("EffectBasePoints", 30).Set("EffectTriggerSpell", kMopFireball);
            for (int i = 3; i < 11; ++i)
                effect(100 + i, kMopTokens, i, 6).Set("EffectApplyAuraName", 4).Set("EffectBasePoints", 10 * (i + 1));
            b.Row().Set("Id", 111).Set("EffectSpellId", kMopTokens).Set("EffectIndex", 0).Set("Effect", 6).Set("EffectDifficulty", 1).Set("EffectBasePoints", 9999);
            effect(20, kMopLevelPoints, 0, 6).Set("EffectApplyAuraName", 4).Set("EffectBasePoints", 1).SetFloat("EffectRealPointsPerLevel", 0.5f);
            effect(21, kMopLevelPoints, 1, 6).Set("EffectApplyAuraName", 4).Set("EffectBasePoints", 9).Set("EffectDieSides", 11);
            effect(30, kMopClassless, 0, 2);
            effect(40, kMopItemLevel, 0, 2);
            effect(50, kMopCombo, 0, 6).Set("EffectApplyAuraName", 4);
            effect(60, kMopTalentMod, 0, 6).Set("EffectApplyAuraName", 107).Set("EffectBasePoints", 10).Set("EffectSpellClassMask_0", 1);
            return b.Bytes();
        }

        Files MopWorldFiles()
        {
            Files files;
            files["DBFilesClient\\Spell.dbc"] = MopSpells();
            files["DBFilesClient\\SpellMisc.dbc"] = MopSpellMisc();
            files["DBFilesClient\\SpellEffect.dbc"] = MopEffects();
            files["DBFilesClient\\SpellEffectScaling.dbc"] = DbcBuilder("SpellEffectScaling", kMop)
                .Row().Set("Id", 1).Set("SpellEffectId", 1).SetFloat("Multiplier", 1.5f).SetFloat("RandomPointsMultiplier", 0.24f)
                .Row().Set("Id", 2).Set("SpellEffectId", 2).SetFloat("Multiplier", 2.0f)
                .Row().Set("Id", 3).Set("SpellEffectId", 20).SetFloat("Multiplier", 0.0f)
                .Row().Set("Id", 4).Set("SpellEffectId", 30).SetFloat("Multiplier", 1.0f)
                .Row().Set("Id", 5).Set("SpellEffectId", 40).SetFloat("Multiplier", 0.5f)
                .Row().Set("Id", 6).Set("SpellEffectId", 50).SetFloat("Multiplier", 1.0f).SetFloat("OtherMultiplier", 0.1f).Bytes();
            DbcBuilder scaling("SpellScaling", kMop);
            scaling.Row().Set("Id", 1).Set("ScalingClass", 8).Set("CastTimeMin", 1500).Set("CastTimeMax", 2000).Set("CastTimeMaxLevel", 20).SetFloat("CoefBase", 1.0f);
            scaling.Row().Set("Id", 2).Set("ScalingClass", 8).Set("MaxLevel", 50);
            scaling.Row().Set("Id", 3).Set("ScalingClass", 8);
            scaling.Row().Set("Id", 4).Set("ScalingClass", -1);
            scaling.Row().Set("Id", 5).Set("ScalingClass", 8).Set("ItemLevel", 100);
            scaling.Row().Set("Id", 6).Set("ScalingClass", 8);
            files["DBFilesClient\\SpellScaling.dbc"] = scaling.Bytes();
            files["DBFilesClient\\gtSpellScaling.dbc"] = SpellScalingTable();
            files["DBFilesClient\\gtOCTBaseHPByClass.dbc"] = BaseHealthTable();
            DbcBuilder classes("ChrClasses", kMop);
            for (int32_t id = 1; id <= 11; ++id)
                classes.Row().Set("ClassID", id).SetText("name", id == 8 ? "Mage" : "Other");
            files["DBFilesClient\\ChrClasses.dbc"] = classes.Bytes();
            files["DBFilesClient\\RandPropPoints.dbc"] = DbcBuilder("RandPropPoints", kMop).Row().Set("Id", 100).Set("RarePropertiesPoints_0", 400).Bytes();
            files["DBFilesClient\\SpellDuration.dbc"] = DbcBuilder("SpellDuration", kMop)
                .Row().Set("ID", 21).Set("Duration_0", 8000).Set("Duration_2", 8000)
                .Row().Set("ID", 30).Set("Duration_0", 10000).Set("Duration_2", 10000).Bytes();
            files["DBFilesClient\\SpellRadius.dbc"] = DbcBuilder("SpellRadius", kMop)
                .Row().Set("ID", 7).SetFloat("RadiusMin", 10.5f).Row().Set("ID", 8).SetFloat("RadiusMin", 30.0f).Bytes();
            files["DBFilesClient\\SpellRange.dbc"] = DbcBuilder("SpellRange", kMop).Row().Set("ID", 4).SetFloat("maxRangeHostile", 35.0f).SetText("Name", "Long Range").Bytes();
            files["DBFilesClient\\SpellCastTimes.dbc"] = DbcBuilder("SpellCastTimes", kMop).Row().Set("ID", 1).Set("CastTime", 1500).Bytes();
            files["DBFilesClient\\SpellAuraOptions.dbc"] = DbcBuilder("SpellAuraOptions", kMop)
                .Row().Set("Id", 1).Set("StackAmount", 2).Set("procChance", 15).Set("procCharges", 3).Set("unk1", 2000).Bytes();
            files["DBFilesClient\\SpellTargetRestrictions.dbc"] = DbcBuilder("SpellTargetRestrictions", kMop)
                .Row().Set("Id", 1).Set("MaxAffectedTargets", 5).Set("MaxTargetLevel", 60).Bytes();
            files["DBFilesClient\\SpellLevels.dbc"] = DbcBuilder("SpellLevels", kMop)
                .Row().Set("Id", 1).Set("baseLevel", 12).Set("spellLevel", 12).Row().Set("Id", 2).Set("baseLevel", 10).Bytes();
            files["DBFilesClient\\SpellPower.dbc"] = DbcBuilder("SpellPower", kMop)
                .Row().Set("Id", 1).Set("spellId", kMopFireball).Set("manaCost", 1234)
                .Row().Set("Id", 2).Set("spellId", kMopTokens).Set("manaCost", 30).Set("manaPerSecond", 6).Bytes();
            files["DBFilesClient\\SpellClassOptions.dbc"] = DbcBuilder("SpellClassOptions", kMop)
                .Row().Set("Id", 1).Set("SpellFamilyName", 3).Set("SpellFamilyFlags_0", 1).Row().Set("Id", 2).Set("SpellFamilyName", 3).Bytes();
            files["DBFilesClient\\SpellCooldowns.dbc"] = DbcBuilder("SpellCooldowns", kMop).Row().Set("Id", 1).Set("StartRecoveryTime", 1500).Bytes();
            files["DBFilesClient\\SpellCategories.dbc"] = DbcBuilder("SpellCategories", kMop).Row().Set("Id", 1).Set("DmgClass", 1).Bytes();
            // Two definitions on one line, as 5.4.8's Zen Sphere has them.
            files["DBFilesClient\\SpellDescriptionVariables.dbc"] = DbcBuilder("SpellDescriptionVariables", kMop)
                .Row().Set("ID", 5).SetText("Variables", "$double=${$m1*2}\r\n$pick=$?s133[${100}][${200}]$triple=${$m1*3}\r\n")
                .Row().Set("ID", 6).SetText("Variables", "$other=${1}").Bytes();
            files["DBFilesClient\\SpellIcon.dbc"] = DbcBuilder("SpellIcon", kMop).Row().Set("ID", 185).SetText("TextureFilename", "Interface\\Icons\\Spell_Fire")
                .Row().Set("ID", 186).SetText("TextureFilename", "Interface\\Icons\\Spell_Frost").Bytes();
            files["DBFilesClient\\SkillLineAbility.dbc"] = DbcBuilder("SkillLineAbility", kMop).Row().Set("id", 1).Set("skillId", 6).Set("spellId", kMopFireball).Bytes();
            files["DBFilesClient\\Talent.dbc"] = DbcBuilder("Talent", kMop).Row().Set("TalentID", 900).Set("Row", 0).Set("Col", 1).Set("SpellId", kMopTalentMod).Set("playerClass", 8).Bytes();
            files["DBFilesClient\\GlyphProperties.dbc"] = DbcBuilder("GlyphProperties", kMop).Row().Set("Id", 1).Set("SpellId", 9999).Bytes();
            files["DBFilesClient\\ItemSet.dbc"] = DbcBuilder("ItemSet", kMop).Row().Set("id", 1).SetText("name", "Regalia of Nothing").Bytes();
            // A .db2 the reader takes by its WDBC magic all the same.
            files["DBFilesClient\\Item-sparse.db2"] = DbcBuilder("Item-sparse", kMop)
                .Row().Set("ID", kMopItem).Set("Quality", 4).SetText("Name", "Staff of Tests").Set("ItemLevel", 463).Set("RequiredLevel", 90).Set("Bonding", 1)
                .Set("InventoryType", 17).Set("ItemStatType_0", 5).Set("ItemStatValue_0", 100).Set("SpellId_0", kMopTalentMod).Set("SpellTrigger_0", 1).Bytes();
            files["DBFilesClient\\Item.db2"] = DbcBuilder("Item", kMop)
                .Row().Set("ID", kMopItem).Set("Class", 2).Set("SubClass", 10).Set("DisplayId", 555).Set("InventoryType", 17)
                .Row().Set("ID", kMopItem + 1).Set("Class", 4).Set("DisplayId", 556).Bytes();
            return files;
        }

        std::unique_ptr<MopTestClient>& MopInstance()
        {
            static std::unique_ptr<MopTestClient> instance;
            return instance;
        }
    }

    MopTestClient::MopTestClient()
    {
        m_base = fs::temp_directory_path() / fmt::format("walkmpq-mop-tests-{}", GetCurrentProcessId());
        m_root = m_base / mpq::PathFromUtf8("Клиент MoP");
        fs::remove_all(m_base);
        const fs::path data = m_root / "Data";
        WriteArchive(data / "world.MPQ", MopWorldFiles());
        WriteArchive(data / "enUS" / "locale-enUS.MPQ", { { "Interface\\FrameXML\\Localized.lua", Bytes("L = {}\n") } });
    }

    const MopTestClient& MopTestClient::Get()
    {
        if (!MopInstance())
            MopInstance().reset(new MopTestClient());
        return *MopInstance();
    }

    void MopTestClient::Remove()
    {
        if (!MopInstance())
            return;
        std::error_code ec;
        fs::remove_all(MopInstance()->m_base, ec);
        MopInstance().reset();
    }

    struct RemoveTestClient
    {
        ~RemoveTestClient()
        {
            TestClient::Remove();
            MopTestClient::Remove();
        }
    };
    BOOST_TEST_GLOBAL_FIXTURE(RemoveTestClient);
}
