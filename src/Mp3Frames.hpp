#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>

// Finds the audio inside of an MP3 file and counts its frames, which gives its exact length.
namespace mp3 {
    struct Frame {
        int version; // 3 = MPEG-1, 2 = MPEG-2, 0 = MPEG-2.5
        int rate;
        int channels;
        int samples;
        size_t size;

        bool matches(Frame const& other) const {
            return version == other.version && rate == other.rate && channels == other.channels;
        }
    };

    struct Stream {
        size_t begin; // First byte of the first audio frame
        size_t end;   // One past the last byte of the last audio frame
        uint32_t frames;
        int samplesPerFrame;
        int rate;
        int channels;
    };

    inline std::optional<Frame> parseFrame(uint8_t const* data, size_t size) {
        if (size < 4 || data[0] != 0xff || (data[1] & 0xe0) != 0xe0) return std::nullopt;
        int version = (data[1] >> 3) & 3, layer = (data[1] >> 1) & 3;
        int bitrateIndex = data[2] >> 4, rateIndex = (data[2] >> 2) & 3, padding = (data[2] >> 1) & 1;
        // Only layer III. Bitrate index 0 ("free format") is left to FMOD.
        if (version == 1 || layer != 1 || bitrateIndex == 0 || bitrateIndex == 15 || rateIndex == 3) return std::nullopt;

        static constexpr int BITRATES[2][15] = {
            { 0, 8, 16, 24, 32, 40, 48, 56, 64, 80, 96, 112, 128, 144, 160 },
            { 0, 32, 40, 48, 56, 64, 80, 96, 112, 128, 160, 192, 224, 256, 320 },
        };
        static constexpr int RATES[3] = { 44100, 48000, 32000 };

        bool mpeg1 = version == 3;
        Frame frame;
        frame.version = version;
        frame.rate = RATES[rateIndex] >> (mpeg1 ? 0 : version == 2 ? 1 : 2);
        frame.channels = (data[3] >> 6) == 3 ? 1 : 2;
        frame.samples = mpeg1 ? 1152 : 576;
        frame.size = size_t((mpeg1 ? 144000 : 72000) * BITRATES[mpeg1][bitrateIndex] / frame.rate + padding);
        return frame;
    }

    // The number of frames according to a "Xing" header. FMOD ignores the one in "Info" headers.
    inline std::optional<uint32_t> xingFrameCount(uint8_t const* data, Frame const& frame) {
        size_t at = 4 + (frame.version == 3 ? (frame.channels == 1 ? 17 : 32) : (frame.channels == 1 ? 9 : 17));
        if (at + 12 > frame.size || std::memcmp(data + at, "Xing", 4) != 0 || !(data[at + 7] & 1)) return std::nullopt;
        return (uint32_t(data[at + 8]) << 24) | (uint32_t(data[at + 9]) << 16) | (uint32_t(data[at + 10]) << 8) | data[at + 11];
    }

    inline std::optional<Stream> scan(uint8_t const* data, size_t size) {
        size_t pos = 0;
        while (pos + 10 <= size && std::memcmp(data + pos, "ID3", 3) == 0) {
            size_t tag = (size_t(data[pos + 6] & 0x7f) << 21) | (size_t(data[pos + 7] & 0x7f) << 14)
                | (size_t(data[pos + 8] & 0x7f) << 7) | size_t(data[pos + 9] & 0x7f);
            pos += 10 + tag + ((data[pos + 5] & 0x10) ? 10 : 0);
        }

        // A header can also show up by chance, so the frames after it have to fit as well.
        auto confirmed = [&](size_t at) -> std::optional<Frame> {
            auto first = at < size ? parseFrame(data + at, size - at) : std::nullopt;
            if (!first) return std::nullopt;
            size_t next = at + first->size;
            for (int i = 0; i < 2 && next < size; i++) {
                auto frame = parseFrame(data + next, size - next);
                if (!frame || frame->version != first->version || frame->rate != first->rate) return std::nullopt;
                next += frame->size;
            }
            return first;
        };

        size_t searchEnd = pos + (1 << 16);
        std::optional<Frame> first;
        while (pos < size && pos < searchEnd && !(first = confirmed(pos))) pos++;
        if (!first) return std::nullopt;
        // The first frame often only holds information about the file ("Xing" or "Info"). It has to be
        // kept, because FMOD plays it as a moment of silence and levels are synced to that.
        auto claimed = pos + first->size <= size ? xingFrameCount(data + pos, *first) : std::nullopt;

        Stream stream { pos, pos, 0, first->samples, first->rate, first->channels };
        while (pos < size) {
            auto frame = parseFrame(data + pos, size - pos);
            if (!frame) break;
            if (frame->version != first->version || frame->rate != first->rate || frame->channels != first->channels) return std::nullopt;
            // FMOD still counts the last frame if up to 3 of its bytes are missing. This is measured, by
            // cutting several songs at every byte.
            if (pos + frame->size > size + 3) break;
            stream.frames++;
            pos += frame->size;
            stream.end = std::min(pos, size);
        }

        // Audio that continues after something unreadable: how that is timed is up to FMOD.
        for (size_t at = pos; at + 4 < size; at++) {
            if (confirmed(at) && size - at > 4096) return std::nullopt;
        }
        if (stream.frames < 4) return std::nullopt;

        // FMOD trusts this count for the length. It leaves out the information frame, so the song ends
        // one frame early. Anything else means that the file was cut or edited.
        if (claimed) {
            if (*claimed + 1 != stream.frames && *claimed != stream.frames) return std::nullopt;
            stream.frames = *claimed;
        }
        return stream;
    }
}
