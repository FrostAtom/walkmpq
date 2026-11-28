#include "MpqCore/WdbCache.h"
#include "MpqCore/ArchiveFormat.h"
#include "MpqCore/Strings.h"

#include <boost/container/small_vector.hpp>
#include <boost/unordered/unordered_flat_set.hpp>

namespace mpq
{
    namespace
    {
        enum class Wire : uint8_t
        {
            U8,
            U32,
            F32,
            Text,
            Sized,          // the bytes its length says, no NUL
            SizedWithNul,   // its length counts the NUL; 0 and 1 are an empty string without bytes (WdbString__Read @ 0x140A68DB0)
            U32List,        // a count, then as many dwords; a JSON array
        };

        struct CacheField
        {
            std::string name;
            Wire wire;
        };

        struct CountedFields
        {
            std::vector<CacheField> fields;
            size_t count;
            uint32_t most;
        };

        // The length of the string field of the same name, which comes after the block.
        struct BitLength
        {
            std::string name;
            uint32_t bits;
            uint32_t most = UINT32_MAX;
        };

        struct BitValue
        {
            std::string name;
            uint32_t bits;
        };

        using BitField = std::variant<BitLength, BitValue>;

        // Packed most significant bit first, the block padded to whole bytes.
        struct BitFields
        {
            std::vector<BitField> fields;
        };

        // As many dwords as the column `count` says, as one JSON array.
        struct DwordList
        {
            size_t count;
        };

        // As many rows of another table as the column `count` says, each keyed by the entry of the record.
        struct ChildRows
        {
            size_t count;
            size_t table;
            const CacheLayout* layout;
        };
    }

    struct CacheLayout
    {
        std::vector<std::variant<CacheField, CountedFields, DwordList, BitFields, ChildRows>> items;
        std::vector<CacheColumn> columns;
        std::vector<std::pair<std::string, const CacheLayout*>> children;
    };

    namespace
    {
        constexpr uint64_t kHeaderSize = 24;
        constexpr uint64_t kBuildOffset = 4;
        constexpr uint64_t kRecordSizeOffset = 12;
        constexpr uint64_t kVersionOffset = 16;
        constexpr uint32_t kLengthSize = 4;
        constexpr uint32_t kLongKey = 8;
        constexpr std::string_view kKeyColumn = "entry";

        struct Named
        {
            std::string_view name;
            Wire wire;
        };

        CacheKind KindOf(Wire wire)
        {
            return wire == Wire::F32 ? CacheKind::Float : wire == Wire::U8 || wire == Wire::U32 ? CacheKind::Int : CacheKind::Text;
        }

        bool IsSized(Wire wire)
        {
            return wire == Wire::Sized || wire == Wire::SizedWithNul;
        }

        class LayoutBuilder
        {
        public:
            LayoutBuilder& Field(std::string name, Wire wire)
            {
                if (IsSized(wire) && !m_lengths.contains(name))
                    throw std::logic_error(fmt::format("{} has no length before it", name));
                m_layout.columns.push_back({ name, KindOf(wire) });
                m_layout.items.emplace_back(CacheField{ std::move(name), wire });
                return *this;
            }

            LayoutBuilder& Fields(std::initializer_list<std::string_view> names, Wire wire)
            {
                for (const std::string_view name : names)
                    Field(std::string(name), wire);
                return *this;
            }

            LayoutBuilder& Array(std::string_view name, Wire wire, uint32_t count)
            {
                for (uint32_t i = 0; i < count; ++i)
                    Field(fmt::format("{}_{}", name, i), wire);
                return *this;
            }

            LayoutBuilder& Interleaved(std::initializer_list<Named> fields, uint32_t count)
            {
                for (uint32_t i = 0; i < count; ++i)
                    for (const Named& field : fields)
                        Field(fmt::format("{}_{}", field.name, i), field.wire);
                return *this;
            }

            LayoutBuilder& Counted(std::string_view count, std::initializer_list<Named> fields, uint32_t most)
            {
                CountedFields counted{ {}, ColumnOf(count), most };
                for (const Named& field : fields)
                    counted.fields.push_back({ std::string(field.name), field.wire });
                for (uint32_t i = 0; i < most; ++i)
                    for (const Named& field : fields)
                        m_layout.columns.push_back({ fmt::format("{}_{}", field.name, i), KindOf(field.wire) });
                m_layout.items.emplace_back(std::move(counted));
                return *this;
            }

            LayoutBuilder& Dwords(std::string_view count, std::string name)
            {
                const size_t counted = ColumnOf(count);
                m_layout.columns.push_back({ std::move(name), CacheKind::Text });
                m_layout.items.emplace_back(DwordList{ counted });
                return *this;
            }

            LayoutBuilder& Bits(std::vector<BitField> fields)
            {
                for (const BitField& field : fields)
                {
                    if (const BitValue* value = std::get_if<BitValue>(&field))
                        m_layout.columns.push_back({ value->name, CacheKind::Int });
                    else
                        m_lengths.insert(std::get<BitLength>(field).name);
                }
                m_layout.items.emplace_back(BitFields{ std::move(fields) });
                return *this;
            }

            LayoutBuilder& Children(std::string_view count, std::string table, const CacheLayout& layout)
            {
                m_layout.children.emplace_back(std::move(table), &layout);
                m_layout.items.emplace_back(ChildRows{ ColumnOf(count), m_layout.children.size(), &layout });
                return *this;
            }

            CacheLayout Done() { return std::move(m_layout); }

        private:
            size_t ColumnOf(std::string_view name) const
            {
                const auto found = std::find_if(m_layout.columns.begin(), m_layout.columns.end(), [&](const CacheColumn& column) { return column.name == name; });
                if (found == m_layout.columns.end())
                    throw std::logic_error(fmt::format("no column {} before the fields it counts", name));
                return found - m_layout.columns.begin();
            }

            CacheLayout m_layout{ {}, { { std::string(kKeyColumn), CacheKind::Int } }, {} };
            boost::unordered_flat_set<std::string> m_lengths;
        };

        const CacheLayout& CreatureLayout()
        {
            static const CacheLayout layout = LayoutBuilder()
                                                  .Array("name", Wire::Text, 4)
                                                  .Fields({ "nameAlt", "cursorName" }, Wire::Text)
                                                  .Fields({ "flags", "creatureType", "creatureFamily", "classification" }, Wire::U32)
                                                  .Array("proxyCreatureId", Wire::U32, 2)
                                                  .Array("creatureDisplayId", Wire::U32, 4)
                                                  .Fields({ "hpMulti", "energyMulti" }, Wire::F32)
                                                  .Field("leader", Wire::U8)
                                                  .Array("questItems", Wire::U32, 6)
                                                  .Field("creatureMovementInfoId", Wire::U32)
                                                  .Done();
            return layout;
        }

        const CacheLayout& GameObjectLayout()
        {
            static const CacheLayout layout = LayoutBuilder()
                                                  .Fields({ "field_0", "displayId" }, Wire::U32)
                                                  .Array("name", Wire::Text, 4)
                                                  .Fields({ "field_8", "field_C", "field_10" }, Wire::Text)
                                                  .Array("field_14", Wire::U32, 24)
                                                  .Field("scale", Wire::F32)
                                                  .Array("questItems", Wire::U32, 6)
                                                  .Done();
            return layout;
        }

        const CacheLayout& ItemLayout()
        {
            static const CacheLayout layout =
                LayoutBuilder()
                    .Fields({ "class", "subClass", "soundOverrideSubclass" }, Wire::U32)
                    .Fields({ "name", "name2", "name3", "name4" }, Wire::Text)
                    .Fields({ "displayId", "quality", "flags_0", "flags_1", "buyPrice", "sellPrice", "inventoryType", "allowableClass", "allowableRace", "itemLevel",
                              "requiredLevel", "requiredSkill", "requiredSkillRank", "requiredSpell", "requiredHonorRank", "requiredCityRank", "requiredReputationFaction",
                              "requiredReputationRank", "maxCount", "stackable", "containerSlots", "statsCount" },
                            Wire::U32)
                    .Counted("statsCount", { { "statType", Wire::U32 }, { "statValue", Wire::U32 } }, 10)
                    .Fields({ "scalingStatDistribution", "scalingStatValue" }, Wire::U32)
                    .Interleaved({ { "damageMin", Wire::F32 }, { "damageMax", Wire::F32 }, { "damageType", Wire::U32 } }, 2)
                    .Array("resistances", Wire::U32, 7)
                    .Fields({ "delay", "ammoType" }, Wire::U32)
                    .Field("rangedModRange", Wire::F32)
                    .Interleaved({ { "spellId", Wire::U32 },
                                   { "spellTrigger", Wire::U32 },
                                   { "spellCharges", Wire::U32 },
                                   { "spellCooldown", Wire::U32 },
                                   { "spellCategory", Wire::U32 },
                                   { "spellCategoryCooldown", Wire::U32 } },
                                 5)
                    .Field("bonding", Wire::U32)
                    .Field("description", Wire::Text)
                    .Fields({ "pageText", "languageId", "pageMaterial", "startQuest", "lockId", "material", "sheatheType", "randomProperty", "randomSuffix", "block",
                              "itemSet", "maxDurability", "area", "map", "bagFamily", "totemCategory" },
                            Wire::U32)
                    .Interleaved({ { "socketColor", Wire::U32 }, { "socketContent", Wire::U32 } }, 3)
                    .Fields({ "socketBonus", "gemProperties", "requiredDisenchantSkill" }, Wire::U32)
                    .Field("armorDamageModifier", Wire::F32)
                    .Fields({ "duration", "itemLimitCategory", "holidayId" }, Wire::U32)
                    .Done();
            return layout;
        }

        const CacheLayout& ItemNameLayout()
        {
            static const CacheLayout layout = LayoutBuilder().Field("name", Wire::Text).Field("inventoryType", Wire::U32).Done();
            return layout;
        }

        const CacheLayout& ItemTextLayout()
        {
            static const CacheLayout layout = LayoutBuilder().Field("text", Wire::Text).Done();
            return layout;
        }

        const CacheLayout& NpcTextLayout()
        {
            static const CacheLayout layout = [] {
                LayoutBuilder builder;
                for (uint32_t i = 0; i < 8; ++i)
                {
                    builder.Field(fmt::format("probability_{}", i), Wire::F32)
                        .Field(fmt::format("maleText_{}", i), Wire::Text)
                        .Field(fmt::format("femaleText_{}", i), Wire::Text)
                        .Field(fmt::format("language_{}", i), Wire::U32);
                    for (uint32_t j = 0; j < 3; ++j)
                        builder.Field(fmt::format("emoteDelay_{}_{}", i, j), Wire::U32).Field(fmt::format("emote_{}_{}", i, j), Wire::U32);
                }
                return builder.Done();
            }();
            return layout;
        }

        const CacheLayout& PageTextLayout()
        {
            static const CacheLayout layout = LayoutBuilder().Field("text", Wire::Text).Field("nextPage", Wire::U32).Done();
            return layout;
        }

        const CacheLayout& QuestLayout()
        {
            static const CacheLayout layout =
                LayoutBuilder()
                    .Fields({ "questID", "questMethod", "questLevel", "questMinLevel", "questSortID", "questType", "suggestedGroupNum", "requiredFactionId0",
                              "requiredFactionValue0", "requiredFactionId1", "requiredFactionValue1", "rewardNextQuest", "rewardXPDifficulty", "rewardMoney",
                              "rewardBonusMoney", "rewardDisplaySpell", "rewardSpell", "rewardHonor" },
                            Wire::U32)
                    .Field("rewardKillHonor", Wire::F32)
                    .Fields({ "startItem", "flags", "rewardTitleId", "requiredPlayerKills", "rewardTalents", "rewardArenaPoints", "rewardFactionFlags" }, Wire::U32)
                    .Interleaved({ { "rewardItems", Wire::U32 }, { "rewardItemsAmount", Wire::U32 } }, 4)
                    .Interleaved({ { "rewardChoiceItemId", Wire::U32 }, { "rewardChoiceItemCount", Wire::U32 } }, 6)
                    .Array("rewardFactionID", Wire::U32, 5)
                    .Array("rewardFactionValue", Wire::U32, 5)
                    .Array("rewardFactionValueOverride", Wire::U32, 5)
                    .Field("POIContinent", Wire::U32)
                    .Fields({ "POIx", "POIy" }, Wire::F32)
                    .Field("POIPriority", Wire::U32)
                    .Fields({ "title", "objectives", "details", "areaDescription", "completedText" }, Wire::Text)
                    .Interleaved({ { "objectiveRequiredNpcOrGo", Wire::U32 },
                                   { "objectiveRequiredNpcOrGoCount", Wire::U32 },
                                   { "field_1C74", Wire::U32 },
                                   { "field_1C84", Wire::U32 } },
                                 4)
                    .Interleaved({ { "objectiveRequiredItemid", Wire::U32 }, { "objectiveRequiredItemCount", Wire::U32 } }, 6)
                    .Array("objectiveText", Wire::Text, 4)
                    .Done();
            return layout;
        }

        // Wow-64.exe 5.4.8 body parser @ 0x14055C930: the bit block measures the strings, which come after it in another order.
        // The quest items have no limit of their own, only the record has to hold them.
        const CacheLayout& MopCreatureLayout()
        {
            static const CacheLayout layout = [] {
                std::vector<BitField> bits = { BitLength{ "title", 11, 0x400 }, BitLength{ "titleAlt", 11, 0x400 }, BitLength{ "cursorName", 6, 0x20 }, BitValue{ "racialLeader", 1 } };
                for (uint32_t i = 0; i < 4; ++i)
                    bits.insert(bits.end(), { BitLength{ fmt::format("name_{}", i), 11, 0x401 }, BitLength{ fmt::format("nameAlt_{}", i), 11, 0x401 } });
                return LayoutBuilder()
                    .Bits(std::move(bits))
                    .Interleaved({ { "name", Wire::SizedWithNul }, { "nameAlt", Wire::SizedWithNul } }, 4)
                    .Array("typeFlags", Wire::U32, 2)
                    .Fields({ "creatureType", "creatureFamily", "classification" }, Wire::U32)
                    .Array("proxyCreatureId", Wire::U32, 2)
                    .Array("creatureDisplayId", Wire::U32, 4)
                    .Fields({ "hpMulti", "energyMulti" }, Wire::F32)
                    .Fields({ "questItemCount", "movementInfoId", "requiredExpansion" }, Wire::U32)
                    .Fields({ "title", "titleAlt", "cursorName" }, Wire::SizedWithNul)
                    .Dwords("questItemCount", "questItems")
                    .Done();
            }();
            return layout;
        }

        // The meaning of field_18 is not known. The last dword is the level a player needs (record +0xC8, shown as ITEM_MIN_LEVEL).
        const CacheLayout& MopGameObjectLayout()
        {
            static const CacheLayout layout = LayoutBuilder()
                                                  .Fields({ "type", "displayId" }, Wire::U32)
                                                  .Array("name", Wire::Text, 4)
                                                  .Fields({ "iconName", "castBarCaption", "field_18" }, Wire::Text)
                                                  .Array("data", Wire::U32, 32)
                                                  .Field("size", Wire::F32)
                                                  .Field("questItemCount", Wire::U8)
                                                  .Dwords("questItemCount", "questItems")
                                                  .Field("requiredLevel", Wire::U32)
                                                  .Done();
            return layout;
        }

        // @ 0x1405B88B0.
        const CacheLayout& MopNpcTextLayout()
        {
            static const CacheLayout layout = LayoutBuilder().Array("probability", Wire::F32, 8).Array("broadcastTextId", Wire::U32, 8).Done();
            return layout;
        }

        // @ 0x1404BC770: the length is 12 bits in two bytes, under 0xFA1.
        const CacheLayout& MopPageTextLayout()
        {
            static const CacheLayout layout = LayoutBuilder()
                                                  .Fields({ "pageTextId", "nextPageId" }, Wire::U32)
                                                  .Bits({ BitLength{ "text", 12, 0xFA0 } })
                                                  .Field("text", Wire::Sized)
                                                  .Done();
            return layout;
        }

        const CacheLayout& MopQuestObjectiveLayout()
        {
            static const CacheLayout layout = LayoutBuilder()
                                                  .Field("id", Wire::U32)
                                                  .Fields({ "type", "storageIndex" }, Wire::U8)
                                                  .Fields({ "objectId", "amount", "flags" }, Wire::U32)
                                                  .Field("visualEffects", Wire::U32List)
                                                  .Bits({ BitLength{ "description", 8 } })
                                                  .Field("description", Wire::Sized)
                                                  .Done();
            return layout;
        }

        // @ 0x140443EE0. The objectives, any number of them with any number of visual effects each, go to a table of their own;
        // field_<offset> are members whose meaning is unknown.
        const CacheLayout& MopQuestLayout()
        {
            static const CacheLayout layout =
                LayoutBuilder()
                    .Field("questId", Wire::U32)
                    .Array("field_4", Wire::U32, 5)
                    .Field("questType", Wire::U32)
                    .Array("field_1C", Wire::U32, 3)
                    .Field("rewardMoney", Wire::U32)
                    .Array("field_2C", Wire::U32, 5)
                    .Field("field_2C_5", Wire::F32)
                    .Fields({ "field_2C_6", "flags", "field_4C_0" }, Wire::U32)
                    .Interleaved({ { "rewardItemId", Wire::U32 }, { "rewardItemQty", Wire::U32 }, { "itemDropId", Wire::U32 }, { "itemDropQty", Wire::U32 } }, 4)
                    .Interleaved({ { "choiceItemId", Wire::U32 }, { "choiceQty", Wire::U32 }, { "choiceDisplayId", Wire::U32 } }, 6)
                    .Field("field_4C_1", Wire::U32)
                    .Fields({ "field_4C_2", "field_4C_3" }, Wire::F32)
                    .Field("field_4C_4", Wire::U32)
                    .Array("field_1BD0", Wire::U32, 5)
                    .Fields({ "portraitGiver", "portraitTurnIn" }, Wire::U32)
                    .Interleaved({ { "rewardFactionId", Wire::U32 }, { "rewardFactionValue", Wire::U32 }, { "rewardFactionOverride", Wire::U32 } }, 5)
                    .Field("field_2DEC_0", Wire::U32)
                    .Interleaved({ { "rewardCurrencyId", Wire::U32 }, { "rewardCurrencyQty", Wire::U32 } }, 4)
                    .Fields({ "field_2DEC_1", "field_2DEC_2", "objectiveCount" }, Wire::U32)
                    .Children("objectiveCount", "QuestObjectiveCache", MopQuestObjectiveLayout())
                    .Bits({ BitLength{ "logTitle", 9 },
                            BitLength{ "logDescription", 12 },
                            BitLength{ "questDescription", 12 },
                            BitLength{ "areaDescription", 9 },
                            BitLength{ "portraitGiverText", 10 },
                            BitLength{ "portraitGiverName", 8 },
                            BitLength{ "portraitTurnInText", 10 },
                            BitLength{ "portraitTurnInName", 8 },
                            BitLength{ "completionLog", 11 } })
                    .Fields({ "logTitle", "logDescription", "questDescription", "areaDescription", "portraitGiverText", "portraitGiverName", "portraitTurnInText",
                              "portraitTurnInName", "completionLog" },
                            Wire::Sized)
                    .Done();
            return layout;
        }

        constexpr WdbCache kWotlkCaches[] = {
            { "CreatureCache", "creaturecache.wdb", "CreatureCache", FourCC("WMOB"), std::nullopt, 108, 1, 4, CreatureLayout },
            { "GameObjectCache", "gameobjectcache.wdb", "GameObjectCache", FourCC("WGOB"), std::nullopt, 160, 1, 4, GameObjectLayout },
            { kItemCacheTable, "itemcache.wdb", "ItemStats_C", FourCC("WIDB"), std::nullopt, 516, 5, 4, ItemLayout },
            { "ItemNameCache", "itemnamecache.wdb", "", FourCC("WNDB"), std::nullopt, 8, 1, 4, ItemNameLayout },
            { "ItemTextCache", "itemtextcache.wdb", "", FourCC("WITX"), std::nullopt, 8000, 1, kLongKey, ItemTextLayout },
            { "NpcCache", "npccache.wdb", "NPCText", FourCC("WNPC"), std::nullopt, 320, 1, 4, NpcTextLayout },
            { "PageTextCache", "pagetextcache.wdb", "PageTextCache", FourCC("WPTX"), std::nullopt, 12, 1, 4, PageTextLayout },
            { "QuestCache", "questcache.wdb", "QuestCache", FourCC("WQST"), std::nullopt, 10468, 3, 4, QuestLayout },
        };

        // DBCache_*__Load of Wow-64.exe 5.4.8; the record size is the client's struct, not the body. wowcache.wdb holds Warden modules.
        constexpr WdbCache kMopCaches[] = {
            { "CreatureCache", "creaturecache.wdb", "", FourCC("WMOB"), kMopBuild, 280, 3, 4, MopCreatureLayout },
            { "GameObjectCache", "gameobjectcache.wdb", "", FourCC("WGOB"), kMopBuild, 240, 2, 4, MopGameObjectLayout },
            { "ItemTextCache", "itemtextcache.wdb", "", FourCC("WITX"), kMopBuild, 8001, 1, kLongKey, ItemTextLayout },
            { "NpcCache", "npccache.wdb", "", FourCC("WNPC"), kMopBuild, 64, 2, 4, MopNpcTextLayout },
            { "PageTextCache", "pagetextcache.wdb", "", FourCC("WPTX"), kMopBuild, 4012, 2, 4, MopPageTextLayout },
            { "QuestCache", "questcache.wdb", "", FourCC("WQST"), kMopBuild, 12040, 5, 4, MopQuestLayout },
        };

        class PayloadReader
        {
        public:
            explicit PayloadReader(std::span<const uint8_t> bytes) : m_bytes(bytes) {}

            CacheValue Read(Wire wire, uint32_t length)
            {
                switch (wire)
                {
                case Wire::U8:
                    return (int64_t)Take<uint8_t>();
                case Wire::U32:
                    return (int64_t)(int32_t)Take<uint32_t>();
                case Wire::F32:
                    return Take<float>();
                case Wire::Sized:
                    return TakeText(length);
                case Wire::SizedWithNul:
                    return TakeTextWithNul(length);
                case Wire::U32List:
                    return TakeList();
                case Wire::Text:
                    break;
                }
                const auto end = std::find(m_bytes.begin() + m_at, m_bytes.end(), 0);
                if (end == m_bytes.end())
                    RejectDecode("a string runs past the end of its record");
                std::string text(m_bytes.begin() + m_at, end);
                m_at = end - m_bytes.begin() + 1;
                return text;
            }

            // `count` bits from `bit` bits into what is not read yet, the most significant first.
            uint32_t PeekBits(uint64_t bit, uint32_t count) const
            {
                uint32_t value = 0;
                for (uint64_t at = bit; at < bit + count; ++at)
                    value = value << 1 | (ReadValue<uint8_t>(m_bytes, m_at + at / 8) >> (7 - at % 8) & 1);
                return value;
            }

            void Skip(uint64_t bytes) { m_at += bytes; }

            uint64_t Position() const { return m_at; }

            std::string TakeDwords(uint32_t count)
            {
                std::string list = "[";
                for (uint32_t i = 0; i < count; ++i)
                    fmt::format_to(std::back_inserter(list), "{}{}", i ? "," : "", (int32_t)Take<uint32_t>());
                return list + "]";
            }

        private:
            template <class T>
            T Take()
            {
                const T value = ReadValue<T>(m_bytes, m_at);
                m_at += sizeof(T);
                return value;
            }

            std::string TakeText(uint32_t length)
            {
                if (m_at + length > m_bytes.size())
                    RejectDecode("a string runs past the end of its record");
                std::string text(m_bytes.begin() + m_at, m_bytes.begin() + m_at + length);
                m_at += length;
                return text;
            }

            std::string TakeTextWithNul(uint32_t length)
            {
                if (length <= 1)
                    return {};
                std::string text = TakeText(length);
                if (text.back() != '\0')
                    RejectDecode("a string does not end with the NUL its length counts");
                text.pop_back();
                return text;
            }

            std::string TakeList() { return TakeDwords(Take<uint32_t>()); }


            std::span<const uint8_t> m_bytes;
            uint64_t m_at = 0;
        };

        CacheValue Empty(Wire wire)
        {
            return wire == Wire::F32 ? CacheValue(0.0f) : KindOf(wire) == CacheKind::Text ? CacheValue(std::string()) : CacheValue((int64_t)0);
        }

        struct Record
        {
            uint64_t key;
            PayloadReader reader;
            std::vector<std::vector<CacheRow>>& tables;
        };

        void ReadItems(const CacheLayout& layout, CacheRow& row, Record& record);

        class ItemReader
        {
        public:
            ItemReader(CacheRow& row, Record& record) : m_row(row), m_record(record) {}

            void operator()(const CacheField& field) { m_row.push_back(m_record.reader.Read(field.wire, IsSized(field.wire) ? LengthOf(field.name) : 0)); }

            void operator()(const CountedFields& counted)
            {
                const int64_t count = std::get<int64_t>(m_row[counted.count]);
                if (count < 0 || count > counted.most)
                    RejectDecode(fmt::format("{} {} of entry {}, at most {}", count, counted.fields.front().name, m_record.key, counted.most));
                for (uint32_t i = 0; i < counted.most; ++i)
                    for (const CacheField& field : counted.fields)
                        m_row.push_back(i < count ? m_record.reader.Read(field.wire, 0) : Empty(field.wire));
            }

            void operator()(const DwordList& list) { m_row.push_back(m_record.reader.TakeDwords((uint32_t)std::get<int64_t>(m_row[list.count]))); }

            void operator()(const BitFields& block)
            {
                uint64_t bit = 0;
                for (const BitField& field : block.fields)
                {
                    const uint32_t bits = std::visit([](const auto& packed) { return packed.bits; }, field);
                    const uint32_t value = m_record.reader.PeekBits(bit, bits);
                    bit += bits;
                    const BitLength* length = std::get_if<BitLength>(&field);
                    if (!length)
                        m_row.push_back((int64_t)value);
                    else if (value > length->most)
                        RejectDecode(fmt::format("{} of entry {} takes {} bytes, at most {}", length->name, m_record.key, value, length->most));
                    else
                        m_lengths.emplace_back(length->name, value);
                }
                m_record.reader.Skip((bit + 7) / 8);
            }

            void operator()(const ChildRows& child)
            {
                const uint32_t count = (uint32_t)std::get<int64_t>(m_row[child.count]);
                for (uint32_t i = 0; i < count; ++i)
                {
                    CacheRow row{ (int64_t)m_record.key };
                    ReadItems(*child.layout, row, m_record);
                    m_record.tables[child.table].push_back(std::move(row));
                }
            }

        private:
            uint32_t LengthOf(std::string_view name) const
            {
                return std::find_if(m_lengths.begin(), m_lengths.end(), [&](const auto& length) { return length.first == name; })->second;
            }

            CacheRow& m_row;
            Record& m_record;
            boost::container::small_vector<std::pair<std::string_view, uint32_t>, 12> m_lengths;
        };

        void ReadItems(const CacheLayout& layout, CacheRow& row, Record& record)
        {
            ItemReader reader(row, record);
            for (const auto& item : layout.items)
                std::visit(reader, item);
        }
    }

    std::span<const WdbCache> WdbCaches(ClientRelease release)
    {
        return release == ClientRelease::Mop ? std::span<const WdbCache>(kMopCaches) : std::span<const WdbCache>(kWotlkCaches);
    }

    const WdbCache* FindWdbCache(ClientRelease release, std::string_view table)
    {
        for (const WdbCache& cache : WdbCaches(release))
            for (const CacheTable& filled : CacheTables(cache))
                if (EqualsI(filled.name, table))
                    return &cache;
        return nullptr;
    }

    std::vector<CacheTable> CacheTables(const WdbCache& cache)
    {
        const CacheLayout& layout = cache.layout();
        std::vector<CacheTable> tables{ { cache.table, layout.columns } };
        for (const auto& [name, child] : layout.children)
            tables.push_back({ name, child->columns });
        return tables;
    }

    CacheRows ReadWdbCache(const WdbCache& cache, std::span<const uint8_t> bytes)
    {
        if (ReadValue<uint32_t>(bytes, 0) != cache.magic)
            RejectDecode(fmt::format("the file does not start with the magic of {}", cache.file));
        const uint32_t build = ReadValue<uint32_t>(bytes, kBuildOffset);
        if (cache.build && build != *cache.build)
            RejectDecode(fmt::format("build {}, the client loads {}", build, *cache.build));
        const uint32_t recordSize = ReadValue<uint32_t>(bytes, kRecordSizeOffset), version = ReadValue<uint32_t>(bytes, kVersionOffset);
        if (recordSize != cache.recordSize || version != cache.version)
            RejectDecode(fmt::format("record size {} and version {}, the client loads {} and {}", recordSize, version, cache.recordSize, cache.version));
        const CacheLayout& layout = cache.layout();
        CacheRows out{ build, std::vector<std::vector<CacheRow>>(1 + layout.children.size()) };
        for (uint64_t at = kHeaderSize;;)
        {
            const uint64_t key = cache.keyBytes == kLongKey ? ReadValue<uint64_t>(bytes, at) : ReadValue<uint32_t>(bytes, at);
            const uint32_t length = ReadValue<uint32_t>(bytes, at + cache.keyBytes);
            at += cache.keyBytes + kLengthSize;
            if (key == 0)
                return out;
            if (at + length > bytes.size())
                RejectPastTheEnd(fmt::format("the record of entry {}", key));
            Record record{ key, PayloadReader(bytes.subspan(at, length)), out.tables };
            CacheRow row{ (int64_t)key };
            row.reserve(layout.columns.size());
            ReadItems(layout, row, record);
            if (record.reader.Position() != length)
                RejectDecode(fmt::format("the record of entry {} has {} bytes, its fields take {}", key, length, record.reader.Position()));
            out.tables.front().push_back(std::move(row));
            at += length;
        }
    }
}
