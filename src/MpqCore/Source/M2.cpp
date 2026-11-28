#include "MpqCore/Convert.h"
#include "MpqCore/ArchiveFormat.h"
#include "MpqCore/Scene.h"
#include "MpqCore/Strings.h"

#include <boost/container/flat_map.hpp>

namespace mpq
{
    namespace
    {
        constexpr uint32_t kMagic = 0x3032444D;
        constexpr uint32_t kVersionField = 0x04;
        constexpr uint32_t kVersion = 264;
        constexpr uint32_t kFlagsField = 0x10;
        constexpr uint32_t kTextureCombosFlag = 0x08;
        constexpr uint32_t kHeaderSize = 0x130;
        constexpr uint32_t kTextureCombosField = 0x130;
        constexpr uint32_t kHeaderWithCombosSize = 0x138;
        constexpr uint32_t kSequencesField = 0x1C;
        constexpr uint32_t kSequenceSize = 0x40;
        constexpr uint32_t kSequenceVariationOffset = 0x02;
        constexpr uint32_t kSequenceFlagsOffset = 0x0C;
        constexpr uint32_t kSequenceAliasNextOffset = 0x3E;
        constexpr uint32_t kArrayOffsetField = 4;
        constexpr uint32_t kArrayEntrySize = 8;
        constexpr uint32_t kTimestampSize = 4;
        constexpr uint32_t kTrackGlobalSequenceOffset = 2;
        constexpr uint32_t kTrackTimestampsOffset = 4;
        constexpr uint32_t kTrackValuesOffset = 12;
        constexpr uint32_t kPartTrackTimestampSize = 2;
        constexpr uint32_t kPartTrackValuesOffset = 8;
        constexpr uint32_t kTextureComboSize = 2;
        constexpr uint64_t kAlignment = 16;
        constexpr int32_t kNoSequence = -1;
        constexpr uint32_t kNameField = 0x08;
        constexpr uint32_t kBonesField = 0x2C;
        constexpr uint32_t kBoneSize = 0x58;
        constexpr uint32_t kVerticesField = 0x3C;
        constexpr uint32_t kVertexSize = 0x30;
        constexpr uint32_t kSkinProfilesField = 0x44;
        // Wow.exe picks the profile from a 4-entry threshold table windowed by the count; a larger count reads before the table.
        constexpr uint32_t kMostSkinProfiles = 4;
        constexpr uint32_t kTexturesField = 0x50;
        constexpr uint32_t kTextureSize = 0x10;
        constexpr uint32_t kTextureFlagsOffset = 0x04;
        constexpr uint32_t kTextureFileOffset = 0x08;
        constexpr uint32_t kTextureWithFile = 0;
        constexpr uint32_t kMaterialsField = 0x70;
        constexpr uint32_t kMaterialSize = 4;
        constexpr uint32_t kAttachmentsField = 0xF0;
        constexpr uint32_t kAttachmentSize = 0x28;
        constexpr uint32_t kEventsField = 0x100;
        constexpr uint32_t kEventSize = 0x24;
        constexpr uint32_t kLightsField = 0x108;
        constexpr uint32_t kLightSize = 0x9C;
        constexpr uint32_t kCamerasField = 0x110;
        constexpr uint32_t kCameraSize = 0x64;
        constexpr uint32_t kRibbonsField = 0x120;
        constexpr uint32_t kRibbonSize = 0xB0;
        constexpr uint32_t kParticlesField = 0x128;
        constexpr uint32_t kParticleSize = 0x1DC;
        constexpr uint32_t kParticleModelOffsets[] = { 0x18, 0x20 };
        constexpr uint32_t kSkinMagic = 0x4E494B53;
        constexpr uint32_t kSkinVerticesField = 0x04;
        constexpr uint32_t kSkinIndicesField = 0x0C;
        constexpr uint32_t kSkinSubmeshesField = 0x1C;
        constexpr uint32_t kSkinSubmeshSize = 0x30;
        constexpr uint32_t kSkinBatchesField = 0x24;
        constexpr uint32_t kSkinBatchSize = 0x18;
        constexpr uint32_t kSkinMaxBonesField = 0x2C;
        constexpr uint32_t kTriangleIndices = 3;
        constexpr uint32_t kTextureLookupField = 0x80;
        constexpr uint32_t kVertexNormalOffset = 0x14;
        constexpr uint32_t kVertexUvOffset = 0x20;
        constexpr uint32_t kTextureWrapS = 0x1;
        constexpr uint32_t kTextureWrapT = 0x2;
        constexpr uint32_t kMaterialBlendOffset = 0x02;
        constexpr uint16_t kMaterialTwoSided = 0x4;
        constexpr uint16_t kBlendOpaque = 0;
        constexpr uint16_t kBlendAlphaKey = 1;
        constexpr uint32_t kSubmeshLevelOffset = 0x02;
        constexpr uint32_t kSubmeshFirstVertexOffset = 0x04;
        constexpr uint32_t kSubmeshVertexCountOffset = 0x06;
        constexpr uint32_t kSubmeshFirstIndexOffset = 0x08;
        constexpr uint32_t kSubmeshIndexCountOffset = 0x0A;
        constexpr uint32_t kBatchSubmeshOffset = 0x04;
        constexpr uint32_t kBatchMaterialOffset = 0x0A;
        constexpr uint32_t kBatchLayerOffset = 0x0C;
        constexpr uint32_t kBatchTextureComboOffset = 0x10;
        constexpr uint16_t kBaseLayer = 0;

        struct CountedRecord
        {
            std::string_view name;
            uint32_t field;
        };

        constexpr CountedRecord kCountedRecords[] = {
            { "vertices", kVerticesField }, { "bones", kBonesField },   { "materials", kMaterialsField },      { "attachments", kAttachmentsField },
            { "events", kEventsField },     { "lights", kLightsField }, { "cameras", kCamerasField },          { "ribbon_emitters", kRibbonsField },
            { "particle_emitters", kParticlesField },
        };

        struct Field
        {
            uint32_t offset;
            uint32_t size;
        };

        struct RecordLayout
        {
            uint32_t headerField;
            uint32_t elementSize;
            std::span<const Field> arrays;
            std::span<const Field> tracks;
            std::span<const uint32_t> timelines;
            std::span<const Field> partTracks;
        };

        constexpr Field kTextureArrays[] = { { kTextureFileOffset, 1 } };
        constexpr Field kBoneTracks[] = { { 0x10, 12 }, { 0x24, 8 }, { 0x38, 12 } };
        constexpr Field kColorTracks[] = { { 0x00, 12 }, { 0x14, 2 } };
        constexpr Field kTransparencyTracks[] = { { 0x00, 2 } };
        constexpr Field kTextureTransformTracks[] = { { 0x00, 12 }, { 0x14, 16 }, { 0x28, 12 } };
        constexpr Field kAttachmentTracks[] = { { 0x14, 1 } };
        constexpr uint32_t kEventTimelines[] = { 0x18 };
        constexpr Field kLightTracks[] = { { 0x10, 12 }, { 0x24, 4 }, { 0x38, 12 }, { 0x4C, 4 }, { 0x60, 4 }, { 0x74, 4 }, { 0x88, 1 } };
        constexpr Field kCameraTracks[] = { { 0x10, 36 }, { 0x30, 36 }, { 0x50, 12 } };
        constexpr Field kRibbonArrays[] = { { 0x14, 2 }, { 0x1C, 2 } };
        constexpr Field kRibbonTracks[] = { { 0x24, 12 }, { 0x38, 2 }, { 0x4C, 4 }, { 0x60, 4 }, { 0x84, 2 }, { 0x98, 1 } };
        constexpr Field kParticleArrays[] = { { kParticleModelOffsets[0], 1 }, { kParticleModelOffsets[1], 1 }, { 0x1C0, 12 } };
        constexpr Field kParticleTracks[] = { { 0x34, 4 }, { 0x48, 4 }, { 0x5C, 4 }, { 0x70, 4 }, { 0x84, 4 }, { 0x98, 4 },
                                              { 0xB0, 4 }, { 0xC8, 4 }, { 0xDC, 4 }, { 0xF0, 4 }, { 0x1C8, 1 } };
        constexpr Field kParticlePartTracks[] = { { 0x104, 12 }, { 0x114, 2 }, { 0x124, 8 }, { 0x13C, 2 }, { 0x14C, 2 } };

        constexpr RecordLayout kRecords[] = {
            { kNameField, 1 },
            { 0x14, 4 },
            { kSequencesField, kSequenceSize },
            { 0x24, 2 },
            { kBonesField, kBoneSize, {}, kBoneTracks },
            { 0x34, 2 },
            { kVerticesField, kVertexSize },
            { 0x48, 0x28, {}, kColorTracks },
            { kTexturesField, kTextureSize, kTextureArrays },
            { 0x58, 0x14, {}, kTransparencyTracks },
            { 0x60, 0x3C, {}, kTextureTransformTracks },
            { 0x68, 2 },
            { kMaterialsField, kMaterialSize },
            { 0x78, 2 },
            { kTextureLookupField, 2 },
            { 0x88, 2 },
            { 0x90, 2 },
            { 0x98, 2 },
            { 0xD8, 2 },
            { 0xE0, 12 },
            { 0xE8, 12 },
            { kAttachmentsField, kAttachmentSize, {}, kAttachmentTracks },
            { 0xF8, 2 },
            { kEventsField, kEventSize, {}, {}, kEventTimelines },
            { kLightsField, kLightSize, {}, kLightTracks },
            { kCamerasField, kCameraSize, {}, kCameraTracks },
            { 0x118, 2 },
            { kRibbonsField, kRibbonSize, kRibbonArrays, kRibbonTracks },
            { kParticlesField, kParticleSize, kParticleArrays, kParticleTracks, {}, kParticlePartTracks },
        };

        [[noreturn]] void RejectArrayPastTheEnd(uint64_t field)
        {
            RejectPastTheEnd(fmt::format("the array at {:#x}", field));
        }

        struct Records
        {
            uint32_t count;
            uint32_t offset;
        };

        Records RecordsAt(std::span<const uint8_t> bytes, uint64_t field, uint32_t elementSize)
        {
            const Records records{ ReadValue<uint32_t>(bytes, field), ReadValue<uint32_t>(bytes, field + kArrayOffsetField) };
            if ((uint64_t)records.offset + (uint64_t)records.count * elementSize > bytes.size())
                RejectArrayPastTheEnd(field);
            return records;
        }

        std::string ArrayText(std::span<const uint8_t> bytes, uint64_t field)
        {
            const Records text = RecordsAt(bytes, field, 1);
            const std::string_view chars((const char*)bytes.data() + text.offset, text.count);
            return std::string(chars.substr(0, chars.find('\0')));
        }

        void Write32(std::vector<uint8_t>& bytes, uint64_t position, uint32_t value)
        {
            std::memcpy(bytes.data() + position, &value, sizeof(value));
        }

        using SequenceSet = boost::unordered_flat_set<int32_t>;

        struct ArrayRef
        {
            uint32_t field;
            uint32_t count;
            uint32_t offset;
            uint64_t size;
            int32_t sequence;
        };

        struct ModelArrays
        {
            std::vector<ArrayRef> arrays;
            uint32_t globalTrackSequences = 0;
        };

        class ArrayCollector
        {
        public:
            ArrayCollector(std::span<const uint8_t> bytes, const SequenceSet& external) : m_bytes(bytes), m_external(external) {}

            ArrayRef Add(uint32_t field, uint32_t elementSize, int32_t sequence = kNoSequence)
            {
                const uint32_t count = ReadValue<uint32_t>(m_bytes, field);
                const ArrayRef array{ field, count, ReadValue<uint32_t>(m_bytes, field + kArrayOffsetField), (uint64_t)count * elementSize, sequence };
                const bool inAnimFile = sequence != kNoSequence && m_external.contains(sequence);
                if (!inAnimFile && array.size != 0 && array.offset + array.size > m_bytes.size())
                    RejectArrayPastTheEnd(field);
                m_result.arrays.push_back(array);
                return array;
            }

            void Record(const RecordLayout& layout)
            {
                const ArrayRef records = Add(layout.headerField, layout.elementSize);
                for (uint32_t i = 0; i < records.count; ++i)
                {
                    const uint32_t base = records.offset + i * layout.elementSize;
                    for (const Field& array : layout.arrays)
                        Add(base + array.offset, array.size);
                    for (const Field& track : layout.tracks)
                        Track(base + track.offset, track.size);
                    for (const uint32_t timeline : layout.timelines)
                        Timeline(base + timeline);
                    for (const Field& part : layout.partTracks)
                    {
                        Add(base + part.offset, kPartTrackTimestampSize);
                        Add(base + part.offset + kPartTrackValuesOffset, part.size);
                    }
                }
            }

            ModelArrays Result() { return std::move(m_result); }

        private:
            bool Timeline(uint32_t field)
            {
                const bool perSequence = ReadValue<int16_t>(m_bytes, field + kTrackGlobalSequenceOffset) < 0;
                const ArrayRef outer = Add(field + kTrackTimestampsOffset, kArrayEntrySize);
                if (!perSequence)
                    m_result.globalTrackSequences = std::max(m_result.globalTrackSequences, outer.count);
                Inner(outer, kTimestampSize, perSequence);
                return perSequence;
            }

            void Track(uint32_t field, uint32_t valueSize)
            {
                const bool perSequence = Timeline(field);
                Inner(Add(field + kTrackValuesOffset, kArrayEntrySize), valueSize, perSequence);
            }

            void Inner(const ArrayRef& outer, uint32_t elementSize, bool perSequence)
            {
                for (uint32_t i = 0; i < outer.count; ++i)
                    Add(outer.offset + i * kArrayEntrySize, elementSize, perSequence ? (int32_t)i : kNoSequence);
            }

            std::span<const uint8_t> m_bytes;
            const SequenceSet& m_external;
            ModelArrays m_result;
        };

        void RequireModel(std::span<const uint8_t> bytes)
        {
            if (ReadValue<uint32_t>(bytes, 0) != kMagic)
                RejectDecode("not an M2 model");
            RequireVersion(ReadValue<uint32_t>(bytes, kVersionField), kVersion);
            if (bytes.size() < kHeaderWithCombosSize)
                RejectDecode("the model is cut short");
        }

        void RequireSkin(std::span<const uint8_t> bytes)
        {
            if (ReadValue<uint32_t>(bytes, 0) != kSkinMagic)
                RejectDecode("not an M2 skin");
        }

        std::vector<ModelSequence> ReadSequences(std::span<const uint8_t> bytes)
        {
            const Records records = RecordsAt(bytes, kSequencesField, kSequenceSize);
            std::vector<ModelSequence> sequences(records.count);
            for (uint32_t i = 0; i < records.count; ++i)
            {
                const uint64_t base = records.offset + (uint64_t)i * kSequenceSize;
                sequences[i] = { ReadValue<uint16_t>(bytes, base), ReadValue<uint16_t>(bytes, base + kSequenceVariationOffset), ReadValue<uint32_t>(bytes, base + kSequenceFlagsOffset),
                                 ReadValue<uint16_t>(bytes, base + kSequenceAliasNextOffset) };
            }
            return sequences;
        }

        uint32_t AnimKey(const ModelSequence& sequence)
        {
            return (uint32_t)sequence.id << 16 | sequence.variation;
        }

        std::string AnimSuffix(const ModelSequence& sequence)
        {
            return fmt::format("{:04}-{:02}.anim", sequence.id, sequence.variation);
        }

        void RequireSequence(const std::vector<ModelSequence>& sequences, uint32_t index)
        {
            if (index >= sequences.size())
                RejectDecode(fmt::format("the model has {} sequences, so there is no sequence {}", sequences.size(), index));
        }

        void AddOnce(SequenceSet& chosen, uint32_t index)
        {
            if (!chosen.insert((int32_t)index).second)
                RejectDecode(fmt::format("sequence {} is listed twice", index));
        }

        const AnimFile* FindAnim(std::span<const AnimFile> anims, int32_t sequence)
        {
            const auto found = std::find_if(anims.begin(), anims.end(), [&](const AnimFile& anim) { return (int32_t)anim.sequence == sequence; });
            return found == anims.end() ? nullptr : &*found;
        }

        SequenceSet CheckedFromAnim(const std::vector<ModelSequence>& sequences, std::span<const AnimFile> anims, std::span<const uint32_t> requested)
        {
            SequenceSet chosen;
            for (const uint32_t index : requested)
            {
                RequireSequence(sequences, index);
                if (!sequences[index].InAnimFile())
                    RejectDecode(fmt::format("sequence {} is not in an .anim file", index));
                if (!FindAnim(anims, (int32_t)index))
                    RejectDecode(fmt::format("there is no .anim file of sequence {}", index));
                AddOnce(chosen, index);
            }
            return chosen;
        }

        SequenceSet CheckedToAnim(const std::vector<ModelSequence>& sequences, const ModelArrays& model, std::span<const uint32_t> requested, const SequenceSet& fromAnim)
        {
            std::vector<bool> hasKeys(sequences.size());
            for (const ArrayRef& array : model.arrays)
                if (array.sequence != kNoSequence && array.size != 0 && (size_t)array.sequence < sequences.size())
                    hasKeys[array.sequence] = true;

            boost::unordered_flat_map<uint32_t, uint32_t> animOwners;
            for (uint32_t i = 0; i < sequences.size(); ++i)
                if (sequences[i].InAnimFile() && !fromAnim.contains((int32_t)i))
                    animOwners.emplace(AnimKey(sequences[i]), i);

            SequenceSet chosen;
            for (const uint32_t index : requested)
            {
                RequireSequence(sequences, index);
                const ModelSequence& sequence = sequences[index];
                if (fromAnim.contains((int32_t)index))
                    RejectDecode(fmt::format("sequence {} is listed to move both ways", index));
                if (sequence.InAnimFile())
                    RejectDecode(fmt::format("sequence {} is already in an .anim file", index));
                if (sequence.flags & kM2Alias || sequence.aliasNext != index)
                    RejectDecode(fmt::format("sequence {} is part of an alias ring", index));
                if (index < model.globalTrackSequences)
                    RejectDecode(fmt::format("sequence {} stays in the model: the client would also point the first {} timelines of global sequence tracks into its .anim file", index,
                                       model.globalTrackSequences));
                if (!hasKeys[index])
                    RejectDecode(fmt::format("sequence {} has no keys in the model", index));
                AddOnce(chosen, index);
                if (const auto [owner, added] = animOwners.emplace(AnimKey(sequence), index); !added)
                    RejectDecode(fmt::format("sequences {} and {} would both use {}", owner->second, index, AnimSuffix(sequence)));
            }
            return chosen;
        }

        struct Span
        {
            uint64_t begin;
            uint64_t end;
        };

        std::vector<Span> Merged(std::vector<Span> spans)
        {
            std::sort(spans.begin(), spans.end(), [](const Span& a, const Span& b) { return a.begin < b.begin; });
            std::vector<Span> merged;
            for (const Span& span : spans)
            {
                if (!merged.empty() && span.begin <= merged.back().end)
                    merged.back().end = std::max(merged.back().end, span.end);
                else
                    merged.push_back(span);
            }
            return merged;
        }

        void AlignLike(std::vector<uint8_t>& out, uint64_t original)
        {
            while (out.size() % kAlignment != original % kAlignment)
                out.push_back(0);
        }

        class Relocation
        {
        public:
            Relocation(std::span<const uint8_t> bytes, uint32_t headerSize, std::vector<Span> kept) : m_spans(Merged(std::move(kept)))
            {
                m_model.assign(bytes.begin(), bytes.begin() + headerSize);
                for (const Span& span : m_spans)
                {
                    AlignLike(m_model, span.begin);
                    m_starts.push_back(m_model.size());
                    m_model.insert(m_model.end(), bytes.begin() + span.begin, bytes.begin() + span.end);
                }
                AlignLike(m_model, 0);
            }

            std::optional<uint64_t> Find(uint64_t position) const
            {
                auto it = std::upper_bound(m_spans.begin(), m_spans.end(), position, [](uint64_t p, const Span& s) { return p < s.begin; });
                if (it == m_spans.begin() || position >= (--it)->end)
                    return std::nullopt;
                return m_starts[it - m_spans.begin()] + position - it->begin;
            }

            uint64_t Moved(uint64_t position, uint32_t headerSize) const
            {
                if (position < headerSize)
                    return position;
                const std::optional<uint64_t> moved = Find(position);
                if (!moved)
                    RejectDecode(fmt::format("the field at {:#x} is outside the data the model keeps", position));
                return *moved;
            }

            std::vector<uint8_t>& Model() { return m_model; }

        private:
            std::vector<Span> m_spans;
            std::vector<uint64_t> m_starts;
            std::vector<uint8_t> m_model;
        };

        bool InSet(const SequenceSet& set, int32_t sequence)
        {
            return sequence != kNoSequence && set.contains(sequence);
        }
    }

    std::vector<ModelSequence> ReadModelSequences(std::span<const uint8_t> model)
    {
        RequireModel(model);
        return ReadSequences(model);
    }

    std::string AnimFileName(std::string_view modelPath, const ModelSequence& sequence)
    {
        return fmt::format("{}{}", StripExtension(modelPath), AnimSuffix(sequence));
    }

    std::string SkinFileName(std::string_view modelPath, uint32_t profile)
    {
        return fmt::format("{}{:02}.skin", StripExtension(modelPath), profile);
    }

    // The client opens a model named .mdx or .mdl as .m2.
    std::string ClientModelName(std::string_view name)
    {
        const std::string_view extension = Extension(name);
        return EqualsI(extension, "mdx") || EqualsI(extension, "mdl") ? fmt::format("{}.m2", StripExtension(name)) : std::string(name);
    }

    ProbedFile ProbeModel(std::string_view name, const std::vector<uint8_t>& bytes)
    {
        RequireModel(bytes);
        ProbedFile probed;
        json& facts = probed.facts;
        facts = { { "format", "M2 v264" }, { "model_name", ArrayText(bytes, kNameField) }, { "flags", ReadValue<uint32_t>(bytes, kFlagsField) } };
        for (const CountedRecord& counted : kCountedRecords)
            facts[counted.name] = ReadValue<uint32_t>(bytes, counted.field);

        const uint32_t skins = ReadValue<uint32_t>(bytes, kSkinProfilesField);
        if (skins > kMostSkinProfiles)
            RejectDecode(fmt::format("{} skin profiles, the client chooses among at most {}", skins, kMostSkinProfiles));
        facts["skins"] = skins;
        for (uint32_t i = 0; i < skins; ++i)
            probed.loads.push_back(SkinFileName(name, i));

        json textures = json::array();
        const Records textureRecords = RecordsAt(bytes, kTexturesField, kTextureSize);
        for (uint32_t i = 0; i < textureRecords.count; ++i)
        {
            const uint64_t base = textureRecords.offset + (uint64_t)i * kTextureSize;
            const uint32_t type = ReadValue<uint32_t>(bytes, base);
            std::string file = ArrayText(bytes, base + kTextureFileOffset);
            if (type == kTextureWithFile && !file.empty())
                probed.loads.push_back(file);
            textures.push_back({ { "type", type }, { "flags", ReadValue<uint32_t>(bytes, base + kTextureFlagsOffset) }, { "file", std::move(file) } });
        }
        facts["textures"] = std::move(textures);

        json particleModels = json::array();
        const Records particles = RecordsAt(bytes, kParticlesField, kParticleSize);
        for (uint32_t i = 0; i < particles.count; ++i)
            for (const uint32_t offset : kParticleModelOffsets)
            {
                const std::string file = ArrayText(bytes, particles.offset + (uint64_t)i * kParticleSize + offset);
                if (file.empty() || std::find(particleModels.begin(), particleModels.end(), file) != particleModels.end())
                    continue;
                particleModels.push_back(file);
                probed.loads.push_back(ClientModelName(file));
            }
        facts["particle_models"] = std::move(particleModels);

        json sequences = json::array();
        const std::vector<ModelSequence> read = ReadSequences(bytes);
        for (uint32_t i = 0; i < read.size(); ++i)
        {
            const ModelSequence& sequence = read[i];
            const std::string anim = AnimFileName(name, sequence);
            if (sequence.InAnimFile())
                probed.loads.push_back(anim);
            const std::string keys(sequence.InAnimFile() ? Leaf(anim) : sequence.flags & kM2Alias ? "alias" : "model");
            sequences.push_back({ { "index", i }, { "id", sequence.id }, { "variation", sequence.variation }, { "flags", sequence.flags }, { "alias_next", sequence.aliasNext }, { "keys", keys } });
        }
        facts["sequences"] = std::move(sequences);
        return probed;
    }

    ProbedFile ProbeSkin(std::string_view, const std::vector<uint8_t>& bytes)
    {
        RequireSkin(bytes);
        return { json{
                     { "format", "SKIN" },
                     { "vertices", RecordsAt(bytes, kSkinVerticesField, sizeof(uint16_t)).count },
                     { "triangles", RecordsAt(bytes, kSkinIndicesField, sizeof(uint16_t)).count / kTriangleIndices },
                     { "submeshes", RecordsAt(bytes, kSkinSubmeshesField, kSkinSubmeshSize).count },
                     { "batches", RecordsAt(bytes, kSkinBatchesField, kSkinBatchSize).count },
                     { "max_bones", ReadValue<uint32_t>(bytes, kSkinMaxBonesField) },
                 },
                 {} };
    }

    std::vector<ModelMesh> AddModelMeshes(Scene& scene, std::span<const uint8_t> model, std::span<const uint8_t> skin)
    {
        RequireModel(model);
        RequireSkin(skin);
        const Records vertices = RecordsAt(model, kVerticesField, kVertexSize);
        const Records textures = RecordsAt(model, kTexturesField, kTextureSize);
        const Records materials = RecordsAt(model, kMaterialsField, kMaterialSize);
        const Records textureLookup = RecordsAt(model, kTextureLookupField, sizeof(uint16_t));
        const Records skinVertices = RecordsAt(skin, kSkinVerticesField, sizeof(uint16_t));
        const Records skinIndices = RecordsAt(skin, kSkinIndicesField, sizeof(uint16_t));
        const Records submeshes = RecordsAt(skin, kSkinSubmeshesField, kSkinSubmeshSize);
        const Records batches = RecordsAt(skin, kSkinBatchesField, kSkinBatchSize);

        std::vector<ModelMesh> meshes;
        for (uint32_t s = 0; s < submeshes.count; ++s)
        {
            const uint64_t submesh = submeshes.offset + (uint64_t)s * kSkinSubmeshSize;
            const uint32_t firstVertex = ReadValue<uint16_t>(skin, submesh + kSubmeshFirstVertexOffset);
            const uint32_t vertexCount = ReadValue<uint16_t>(skin, submesh + kSubmeshVertexCountOffset);
            const uint32_t firstIndex = ReadValue<uint16_t>(skin, submesh + kSubmeshFirstIndexOffset) | (uint32_t)ReadValue<uint16_t>(skin, submesh + kSubmeshLevelOffset) << 16;
            const uint32_t indexCount = ReadValue<uint16_t>(skin, submesh + kSubmeshIndexCountOffset);
            if ((uint64_t)firstVertex + vertexCount > skinVertices.count || (uint64_t)firstIndex + indexCount > skinIndices.count)
                RejectDecode(fmt::format("submesh {} reaches past the vertices or triangles of the skin", s));

            std::vector<ScenePrimitive> primitives;
            for (uint32_t b = 0; b < batches.count; ++b)
            {
                const uint64_t batch = batches.offset + (uint64_t)b * kSkinBatchSize;
                if (ReadValue<uint16_t>(skin, batch + kBatchSubmeshOffset) != s || ReadValue<uint16_t>(skin, batch + kBatchLayerOffset) != kBaseLayer)
                    continue;
                const uint32_t materialIndex = ReadValue<uint16_t>(skin, batch + kBatchMaterialOffset);
                const uint32_t lookup = ReadValue<uint16_t>(skin, batch + kBatchTextureComboOffset);
                if (materialIndex >= materials.count || lookup >= textureLookup.count)
                    RejectDecode(fmt::format("batch {} names material {} and texture combo {} of {} and {}", b, materialIndex, lookup, materials.count, textureLookup.count));
                const uint32_t textureIndex = ReadValue<uint16_t>(model, textureLookup.offset + (uint64_t)lookup * sizeof(uint16_t));
                if (textureIndex >= textures.count)
                    RejectDecode(fmt::format("texture combo {} names texture {} of {}", lookup, textureIndex, textures.count));
                const uint64_t texture = textures.offset + (uint64_t)textureIndex * kTextureSize;
                const uint64_t material = materials.offset + (uint64_t)materialIndex * kMaterialSize;
                const uint32_t textureFlags = ReadValue<uint32_t>(model, texture + kTextureFlagsOffset);
                const uint16_t blend = ReadValue<uint16_t>(model, material + kMaterialBlendOffset);
                scene.materials.push_back({ ReadValue<uint32_t>(model, texture) == kTextureWithFile ? ArrayText(model, texture + kTextureFileOffset) : std::string(),
                                            (textureFlags & kTextureWrapS) != 0, (textureFlags & kTextureWrapT) != 0,
                                            blend == kBlendOpaque ? AlphaMode::Opaque : blend == kBlendAlphaKey ? AlphaMode::Mask : AlphaMode::Blend,
                                            (ReadValue<uint16_t>(model, material) & kMaterialTwoSided) != 0 });

                ScenePrimitive primitive{ {}, {}, {}, {}, (uint32_t)scene.materials.size() - 1 };
                for (uint32_t v = firstVertex; v < firstVertex + vertexCount; ++v)
                {
                    const uint32_t global = ReadValue<uint16_t>(skin, skinVertices.offset + (uint64_t)v * sizeof(uint16_t));
                    if (global >= vertices.count)
                        RejectDecode(fmt::format("skin vertex {} names model vertex {} of {}", v, global, vertices.count));
                    const uint64_t vertex = vertices.offset + (uint64_t)global * kVertexSize;
                    for (uint32_t axis = 0; axis < 3; ++axis)
                    {
                        primitive.positions.push_back(ReadValue<float>(model, vertex + axis * sizeof(float)));
                        primitive.normals.push_back(ReadValue<float>(model, vertex + kVertexNormalOffset + axis * sizeof(float)));
                    }
                    primitive.uvs.push_back(ReadValue<float>(model, vertex + kVertexUvOffset));
                    primitive.uvs.push_back(ReadValue<float>(model, vertex + kVertexUvOffset + sizeof(float)));
                }
                for (uint32_t i = firstIndex; i < firstIndex + indexCount; ++i)
                {
                    const uint32_t local = ReadValue<uint16_t>(skin, skinIndices.offset + (uint64_t)i * sizeof(uint16_t));
                    if (local < firstVertex || local >= firstVertex + vertexCount)
                        RejectDecode(fmt::format("submesh {} has a triangle on vertex {} outside its {} vertices from {}", s, local, vertexCount, firstVertex));
                    primitive.indices.push_back(local - firstVertex);
                }
                primitives.push_back(std::move(primitive));
            }
            if (primitives.empty())
                continue;
            meshes.push_back({ (uint32_t)scene.meshes.size(), ReadValue<uint16_t>(skin, submesh) });
            scene.meshes.push_back(std::move(primitives));
        }
        return meshes;
    }

    ModelFiles MoveAnimations(const ModelFiles& files, std::span<const uint32_t> toAnim, std::span<const uint32_t> fromAnim)
    {
        const std::span<const uint8_t> bytes = files.model;
        RequireModel(bytes);
        const bool hasCombos = ReadValue<uint32_t>(bytes, kFlagsField) & kTextureCombosFlag;
        const uint32_t headerSize = hasCombos ? kHeaderWithCombosSize : kHeaderSize;

        const std::vector<ModelSequence> sequences = ReadSequences(bytes);
        const uint32_t sequencesOffset = ReadValue<uint32_t>(bytes, kSequencesField + kArrayOffsetField);
        SequenceSet external;
        for (uint32_t i = 0; i < sequences.size(); ++i)
            if (!(sequences[i].flags & kM2DataInModel))
                external.insert((int32_t)i);

        ArrayCollector collector(bytes, external);
        if (hasCombos)
            collector.Add(kTextureCombosField, kTextureComboSize);
        for (const RecordLayout& layout : kRecords)
            collector.Record(layout);
        const ModelArrays model = collector.Result();

        const SequenceSet inlined = CheckedFromAnim(sequences, files.anims, fromAnim);
        const SequenceSet moved = CheckedToAnim(sequences, model, toAnim, inlined);

        std::vector<Span> kept;
        for (const ArrayRef& array : model.arrays)
            if (array.size != 0 && !InSet(external, array.sequence) && !InSet(moved, array.sequence))
                kept.push_back({ array.offset, array.offset + array.size });
        Relocation relocation(bytes, headerSize, std::move(kept));
        std::vector<uint8_t>& out = relocation.Model();

        boost::container::flat_map<int32_t, std::vector<uint8_t>> anims;
        for (const ArrayRef& array : model.arrays)
        {
            uint64_t offset = array.offset;
            if (InSet(inlined, array.sequence))
            {
                offset = 0;
                if (array.size != 0)
                {
                    const std::vector<uint8_t>& anim = FindAnim(files.anims, array.sequence)->bytes;
                    if (array.offset + array.size > anim.size())
                        RejectDecode(fmt::format("the .anim file of sequence {} is cut short", array.sequence));
                    AlignLike(out, array.offset);
                    offset = out.size();
                    out.insert(out.end(), anim.begin() + array.offset, anim.begin() + array.offset + array.size);
                }
            }
            else if (InSet(external, array.sequence))
                continue;
            else if (InSet(moved, array.sequence))
            {
                offset = 0;
                if (array.size != 0)
                {
                    std::vector<uint8_t>& anim = anims[array.sequence];
                    AlignLike(anim, array.offset);
                    offset = anim.size();
                    anim.insert(anim.end(), bytes.begin() + array.offset, bytes.begin() + array.offset + array.size);
                }
            }
            else if (const std::optional<uint64_t> found = relocation.Find(array.offset))
                offset = *found;
            else if (array.size != 0)
                RejectDecode(fmt::format("the array at {:#x} is outside the data the model keeps", array.field));
            Write32(out, relocation.Moved(array.field, headerSize) + kArrayOffsetField, (uint32_t)offset);
        }
        AlignLike(out, 0);
        const auto setFlags = [&](int32_t index, uint32_t flags) { Write32(out, relocation.Moved(sequencesOffset + (uint64_t)index * kSequenceSize + kSequenceFlagsOffset, headerSize), flags); };
        for (const int32_t index : moved)
            setFlags(index, sequences[index].flags & ~kM2DataInModel);
        for (const int32_t index : inlined)
            setFlags(index, sequences[index].flags | kM2DataInModel);

        ModelFiles result{ std::move(out), {} };
        for (const AnimFile& anim : files.anims)
            if (!inlined.contains((int32_t)anim.sequence))
                result.anims.push_back(anim);
        for (auto& [index, anim] : anims)
        {
            AlignLike(anim, 0);
            result.anims.push_back({ (uint32_t)index, std::move(anim) });
        }
        std::sort(result.anims.begin(), result.anims.end(), [](const AnimFile& a, const AnimFile& b) { return a.sequence < b.sequence; });
        return result;
    }
}
