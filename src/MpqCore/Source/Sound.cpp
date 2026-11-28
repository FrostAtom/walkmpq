#include "MpqCore/Convert.h"
#include "MpqCore/ArchiveFormat.h"

#define DR_MP3_IMPLEMENTATION
#define DR_MP3_NO_STDIO
#include <dr_mp3.h>

#include <array>
#include <climits>

namespace mpq
{
    namespace
    {
        constexpr uint16_t kPcmTag = 1;
        constexpr uint16_t kImaAdpcmTag = 0x11;
        constexpr uint16_t kPcm8Bits = 8;
        constexpr uint16_t kPcm16Bits = 16;
        constexpr uint16_t kAdpcmBits = 4;
        constexpr uint16_t kImaExtraSize = 2;
        constexpr uint32_t kPcmFormatSize = 16;
        constexpr uint32_t kImaSamplesPerBlockField = 18;
        constexpr uint32_t kRiffHeaderSize = 12;
        constexpr uint32_t kChunkHeaderSize = 8;
        constexpr uint32_t kSamplesPerGroup = 8;
        constexpr uint32_t kBytesPerGroup = 4;
        constexpr uint32_t kMostGroupsPerBlock = 255;
        constexpr uint32_t kBlockHeaderSize = 4;
        constexpr uint32_t kFewestBlockSamples = kSamplesPerGroup + 1;
        constexpr uint32_t kMostBlockSamples = kMostGroupsPerBlock * kSamplesPerGroup + 1;
        constexpr int kLastStepIndex = 88;
        constexpr int kPcm8Middle = 128;

        constexpr int kStepTable[kLastStepIndex + 1] = {
            7,     8,     9,     10,    11,    12,    13,    14,    16,    17,    19,    21,    23,    25,    28,    31,    34,    37,
            41,    45,    50,    55,    60,    66,    73,    80,    88,    97,    107,   118,   130,   143,   157,   173,   190,   209,
            230,   253,   279,   307,   337,   371,   408,   449,   494,   544,   598,   658,   724,   796,   876,   963,   1060,  1166,
            1282,  1411,  1552,  1707,  1878,  2066,  2272,  2499,  2749,  3024,  3327,  3660,  4026,  4428,  4871,  5358,  5894,  6484,
            7132,  7845,  8630,  9493,  10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767,
        };
        constexpr int kIndexStep[8] = { -1, -1, -1, -1, 2, 4, 6, 8 };

        template <class T>
        void Append(std::vector<uint8_t>& out, T value)
        {
            const auto* raw = (const uint8_t*)&value;
            out.insert(out.end(), raw, raw + sizeof(T));
        }

        struct Chunk
        {
            std::string_view id;
            std::span<const uint8_t> body;
        };

        void AppendChunk(std::vector<uint8_t>& out, std::string_view id, std::span<const uint8_t> body)
        {
            out.insert(out.end(), id.begin(), id.end());
            Append(out, (uint32_t)body.size());
            out.insert(out.end(), body.begin(), body.end());
            if (body.size() & 1)
                out.push_back(0);
        }

        struct WavParts
        {
            uint16_t tag;
            uint16_t channels;
            uint32_t rate;
            uint16_t blockAlign;
            uint16_t bits;
            uint32_t samplesPerBlock;
            std::span<const uint8_t> data;
            std::vector<uint8_t> otherChunks;
        };

        WavParts ReadParts(std::span<const uint8_t> wav)
        {
            if (wav.size() < kRiffHeaderSize || std::memcmp(wav.data(), "RIFF", 4) != 0 || std::memcmp(wav.data() + 8, "WAVE", 4) != 0)
                RejectDecode("not a RIFF WAVE file");
            std::optional<Chunk> format, data;
            WavParts parts{};
            for (size_t position = kRiffHeaderSize; position + kChunkHeaderSize <= wav.size();)
            {
                const uint32_t size = ReadValue<uint32_t>(wav, position + 4);
                const size_t body = position + kChunkHeaderSize;
                if (size > wav.size() - body)
                    RejectDecode("a chunk of the WAVE file is cut short");
                const Chunk chunk{ std::string_view((const char*)wav.data() + position, 4), wav.subspan(body, size) };
                if (chunk.id == "fmt ")
                    format = chunk;
                else if (chunk.id == "data")
                    data = chunk;
                else if (chunk.id != "fact")
                    AppendChunk(parts.otherChunks, chunk.id, chunk.body);
                position = body + size + (size & 1);
            }
            if (!format || !data || format->body.size() < kPcmFormatSize)
                RejectDecode("the WAVE file has no format or no data");
            parts.tag = ReadValue<uint16_t>(format->body, 0);
            parts.channels = ReadValue<uint16_t>(format->body, 2);
            parts.rate = ReadValue<uint32_t>(format->body, 4);
            parts.blockAlign = ReadValue<uint16_t>(format->body, 12);
            parts.bits = ReadValue<uint16_t>(format->body, 14);
            parts.data = data->body;
            if (parts.channels == 0)
                RejectDecode("the WAVE file has no channels");
            if (parts.tag == kImaAdpcmTag)
            {
                const uint32_t channelBytes = parts.blockAlign / parts.channels;
                if (channelBytes <= kBlockHeaderSize || channelBytes % kBytesPerGroup != 0 || parts.blockAlign % parts.channels != 0)
                    RejectDecode(fmt::format("an IMA ADPCM block of {} bytes does not fit {} channels", parts.blockAlign, parts.channels));
                parts.samplesPerBlock = (channelBytes - kBlockHeaderSize) * 2 + 1;
                if (format->body.size() >= kImaSamplesPerBlockField + sizeof(uint16_t) && ReadValue<uint16_t>(format->body, kImaSamplesPerBlockField) != parts.samplesPerBlock)
                    RejectDecode("the samples per block of the IMA ADPCM format do not match its block size");
            }
            return parts;
        }

        bool IsPcm(const WavParts& parts)
        {
            return parts.tag == kPcmTag && (parts.bits == kPcm8Bits || parts.bits == kPcm16Bits);
        }

        uint32_t FrameCount(const WavParts& parts)
        {
            if (parts.tag == kImaAdpcmTag)
                return (uint32_t)(parts.data.size() / parts.blockAlign) * parts.samplesPerBlock;
            return (uint32_t)(parts.data.size() / ((size_t)parts.bits / 8 * parts.channels));
        }

        struct ChannelState
        {
            int predicted = 0;
            int stepIndex = 0;
        };

        int Advance(ChannelState& state, uint8_t code)
        {
            const int step = kStepTable[state.stepIndex];
            int change = step >> 3;
            if (code & 4)
                change += step;
            if (code & 2)
                change += step >> 1;
            if (code & 1)
                change += step >> 2;
            state.predicted = std::clamp(code & 8 ? state.predicted - change : state.predicted + change, (int)INT16_MIN, (int)INT16_MAX);
            state.stepIndex = std::clamp(state.stepIndex + kIndexStep[code & 7], 0, kLastStepIndex);
            return state.predicted;
        }

        uint8_t EncodeSample(ChannelState& state, int sample)
        {
            int step = kStepTable[state.stepIndex];
            int difference = sample - state.predicted;
            uint8_t code = 0;
            if (difference < 0)
            {
                code = 8;
                difference = -difference;
            }
            for (uint8_t bit = 4; bit != 0; bit >>= 1, step >>= 1)
                if (difference >= step)
                {
                    code |= bit;
                    difference -= step;
                }
            Advance(state, code);
            return code;
        }

        std::vector<int16_t> DecodeImaAdpcm(const WavParts& parts)
        {
            const uint16_t channels = parts.channels;
            const uint32_t blocks = (uint32_t)(parts.data.size() / parts.blockAlign);
            std::vector<int16_t> samples((size_t)blocks * parts.samplesPerBlock * channels);
            std::vector<ChannelState> states(channels);
            for (uint32_t block = 0; block < blocks; ++block)
            {
                const std::span<const uint8_t> bytes = parts.data.subspan((size_t)block * parts.blockAlign, parts.blockAlign);
                const size_t first = (size_t)block * parts.samplesPerBlock * channels;
                for (uint16_t channel = 0; channel < channels; ++channel)
                {
                    ChannelState& state = states[channel];
                    state.predicted = ReadValue<int16_t>(bytes, channel * kBlockHeaderSize);
                    state.stepIndex = bytes[channel * kBlockHeaderSize + 2];
                    if (state.stepIndex > kLastStepIndex)
                        RejectDecode(fmt::format("block {} starts with step index {}, past {}", block, state.stepIndex, kLastStepIndex));
                    samples[first + channel] = (int16_t)state.predicted;
                }
                size_t at = (size_t)kBlockHeaderSize * channels;
                for (uint32_t sample = 1; sample < parts.samplesPerBlock; sample += kSamplesPerGroup)
                    for (uint16_t channel = 0; channel < channels; ++channel, at += kBytesPerGroup)
                        for (uint32_t i = 0; i < kSamplesPerGroup; ++i)
                        {
                            const uint8_t code = (bytes[at + i / 2] >> (i % 2 * 4)) & 0xF;
                            samples[first + (sample + i) * channels + channel] = (int16_t)Advance(states[channel], code);
                        }
            }
            return samples;
        }

        std::vector<int16_t> DecodePcm(const WavParts& parts)
        {
            const size_t count = (size_t)FrameCount(parts) * parts.channels;
            std::vector<int16_t> samples(count);
            for (size_t i = 0; i < count; ++i)
                samples[i] = parts.bits == kPcm8Bits ? (int16_t)((parts.data[i] - kPcm8Middle) << 8) : ReadValue<int16_t>(parts.data, i * sizeof(int16_t));
            return samples;
        }

        std::vector<uint8_t> Riff(std::span<const uint8_t> format, std::span<const uint8_t> fact, std::span<const uint8_t> data, std::span<const uint8_t> otherChunks)
        {
            std::vector<uint8_t> out{ 'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E' };
            AppendChunk(out, "fmt ", format);
            if (!fact.empty())
                AppendChunk(out, "fact", fact);
            AppendChunk(out, "data", data);
            out.insert(out.end(), otherChunks.begin(), otherChunks.end());
            const uint32_t riffSize = (uint32_t)(out.size() - kChunkHeaderSize);
            std::memcpy(out.data() + 4, &riffSize, sizeof(riffSize));
            return out;
        }

        std::string BlockSamplesThatFit(uint32_t frames)
        {
            std::string sizes;
            for (uint32_t samples = kFewestBlockSamples; samples <= kMostBlockSamples; samples += kSamplesPerGroup)
                if (frames % samples == 0)
                    sizes += (sizes.empty() ? "" : " ") + fmt::to_string(samples);
            return sizes.empty() ? "none" : sizes;
        }
    }

    WavFormat ReadWavFormat(std::span<const uint8_t> wav)
    {
        const WavParts parts = ReadParts(wav);
        const std::string codec = parts.tag == kImaAdpcmTag ? "ima-adpcm" : IsPcm(parts) ? fmt::format("pcm {}-bit", parts.bits) : fmt::format("format tag {:#x}", parts.tag);
        const uint32_t frames = parts.tag == kImaAdpcmTag || IsPcm(parts) ? FrameCount(parts) : 0;
        return { codec, parts.channels, parts.rate, frames, parts.tag == kImaAdpcmTag ? parts.samplesPerBlock : 0 };
    }

    Sound DecodeWav(std::span<const uint8_t> wav)
    {
        WavParts parts = ReadParts(wav);
        if (parts.tag != kImaAdpcmTag && !IsPcm(parts))
            RejectDecode(fmt::format("WAVE format tag {:#x} with {} bits is neither 8 or 16-bit PCM nor IMA ADPCM", parts.tag, parts.bits));
        Sound sound;
        sound.channels = parts.channels;
        sound.rate = parts.rate;
        sound.samples = parts.tag == kImaAdpcmTag ? DecodeImaAdpcm(parts) : DecodePcm(parts);
        sound.otherChunks = std::move(parts.otherChunks);
        return sound;
    }

    Mp3 DecodeMp3(std::span<const uint8_t> mp3)
    {
        drmp3dec decoder;
        drmp3dec_init(&decoder);
        std::array<drmp3d_sample_t, DRMP3_MAX_SAMPLES_PER_FRAME> pcm;
        Mp3 decoded;
        uint64_t audioFrames = 0, bitrateSum = 0;
        for (size_t at = 0; at < mp3.size();)
        {
            drmp3dec_frame_info info{};
            const int frames = drmp3dec_decode_frame(&decoder, mp3.data() + at, (int)std::min<size_t>(mp3.size() - at, INT_MAX), pcm.data(), &info);
            if (info.frame_bytes == 0)
                break;
            at += info.frame_bytes;
            if (frames == 0)
                continue;
            if (audioFrames == 0)
            {
                decoded.sound.channels = (uint16_t)info.channels;
                decoded.sound.rate = (uint32_t)info.sample_rate;
            }
            else if (info.channels != decoded.sound.channels || (uint32_t)info.sample_rate != decoded.sound.rate)
                RejectDecode(fmt::format("the stream changes from {} channels at {} Hz to {} at {}", decoded.sound.channels, decoded.sound.rate, info.channels, info.sample_rate));
            ++audioFrames;
            bitrateSum += (uint32_t)info.bitrate_kbps;
            decoded.sound.samples.insert(decoded.sound.samples.end(), pcm.begin(), pcm.begin() + (size_t)frames * info.channels);
        }
        if (audioFrames == 0)
            RejectDecode("no MPEG audio frame");
        decoded.bitrate = (uint32_t)(bitrateSum / audioFrames);
        return decoded;
    }

    std::vector<uint8_t> EncodePcmWav(const Sound& sound)
    {
        const uint16_t blockAlign = (uint16_t)(sound.channels * sizeof(int16_t));
        std::vector<uint8_t> format;
        Append(format, kPcmTag);
        Append(format, sound.channels);
        Append(format, sound.rate);
        Append(format, sound.rate * blockAlign);
        Append(format, blockAlign);
        Append(format, kPcm16Bits);
        return Riff(format, {}, std::span((const uint8_t*)sound.samples.data(), sound.samples.size() * sizeof(int16_t)), sound.otherChunks);
    }

    std::vector<uint8_t> EncodeImaAdpcmWav(const Sound& sound, uint32_t samplesPerBlock)
    {
        if (samplesPerBlock < kFewestBlockSamples || samplesPerBlock > kMostBlockSamples || (samplesPerBlock - 1) % kSamplesPerGroup != 0)
            throw std::invalid_argument(fmt::format("samples per block must be 8k+1 from {} to {}, not {}", kFewestBlockSamples, kMostBlockSamples, samplesPerBlock));
        const uint16_t channels = sound.channels;
        if (channels != 1 && channels != 2)
            RejectDecode("IMA ADPCM in the client is mono or stereo");
        const uint32_t frames = (uint32_t)(sound.samples.size() / channels);
        if (frames % samplesPerBlock != 0)
            RejectDecode(fmt::format("{} frames do not split into blocks of {} samples, and the client drops a partial last block; block sizes that fit: {}", frames, samplesPerBlock,
                               BlockSamplesThatFit(frames)));

        const uint32_t blockAlign = (kBlockHeaderSize + (samplesPerBlock - 1) / 2) * channels;
        const auto sample = [&](uint32_t frame, uint16_t channel) { return (int)sound.samples[(size_t)frame * channels + channel]; };
        std::vector<ChannelState> states(channels);
        std::vector<uint8_t> data;
        data.reserve((size_t)frames / samplesPerBlock * blockAlign);
        for (uint32_t first = 0; first < frames; first += samplesPerBlock)
        {
            for (uint16_t channel = 0; channel < channels; ++channel)
            {
                ChannelState& state = states[channel];
                state.predicted = sample(first, channel);
                Append(data, (int16_t)state.predicted);
                Append(data, (uint8_t)state.stepIndex);
                Append(data, (uint8_t)0);
            }
            for (uint32_t group = first + 1; group < first + samplesPerBlock; group += kSamplesPerGroup)
                for (uint16_t channel = 0; channel < channels; ++channel)
                    for (uint32_t pair = 0; pair < kBytesPerGroup; ++pair)
                    {
                        const uint8_t low = EncodeSample(states[channel], sample(group + pair * 2, channel));
                        const uint8_t high = EncodeSample(states[channel], sample(group + pair * 2 + 1, channel));
                        data.push_back((uint8_t)(low | high << 4));
                    }
        }

        std::vector<uint8_t> format;
        Append(format, kImaAdpcmTag);
        Append(format, channels);
        Append(format, sound.rate);
        Append(format, (uint32_t)((uint64_t)sound.rate * blockAlign / samplesPerBlock));
        Append(format, (uint16_t)blockAlign);
        Append(format, kAdpcmBits);
        Append(format, kImaExtraSize);
        Append(format, (uint16_t)samplesPerBlock);
        std::vector<uint8_t> fact;
        Append(fact, frames);
        return Riff(format, fact, data, sound.otherChunks);
    }
}
