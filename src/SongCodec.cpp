#include "SongCodec.hpp"
#include "Mp3Frames.hpp"

#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <Windows.h>
#include <process.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <shlwapi.h>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <new>
#include <unordered_set>
#include <utility>
#include <vector>

namespace {
    // Windows drops the first 528 samples (the decoder delay), FMOD keeps them. Levels are synced
    // to FMOD's timing, so they have to be put back.
    constexpr size_t DECODER_DELAY = 528;

    // Songs are kept in memory while they are open. That is about 10 MB per minute, so very long
    // ones are left to FMOD.
    constexpr size_t MAX_SECONDS = 20 * 60;
    // 20 minutes at the highest bitrate are 48 MB. The rest is room for a cover picture.
    constexpr size_t MAX_FILE_SIZE = 64 * 1024 * 1024;

    std::atomic<songcodec::Report> s_report = nullptr;

    void report(int rate, int seconds) {
        if (auto callback = s_report.load()) callback(rate, seconds);
    }

    template <class T>
    struct ComPtr {
        T* ptr = nullptr;
        ComPtr() = default;
        ComPtr(ComPtr const&) = delete;
        ComPtr& operator=(ComPtr const&) = delete;
        ~ComPtr() { if (ptr) ptr->Release(); }
        T* operator->() const { return ptr; }
        T** out() { return &ptr; }
    };

    // Loaded at runtime because some versions of Windows (and Wine) come without Media Foundation.
    // The mod should still load there and leave the songs to FMOD.
    struct MediaFoundation {
        decltype(&MFCreateMediaType) createMediaType = nullptr;
        decltype(&MFCreateMFByteStreamOnStream) createByteStream = nullptr;
        decltype(&MFCreateSourceReaderFromByteStream) createReader = nullptr;
        decltype(&SHCreateMemStream) createMemStream = nullptr;
        bool ok = false;

        MediaFoundation() {
            auto load = [](wchar_t const* dll, char const* name, auto& out) {
                auto module = LoadLibraryExW(dll, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                if (module) out = reinterpret_cast<std::decay_t<decltype(out)>>(GetProcAddress(module, name));
                return module && out;
            };
            decltype(&MFStartup) startup = nullptr;
            ok = load(L"mfplat.dll", "MFStartup", startup)
                && load(L"mfplat.dll", "MFCreateMediaType", createMediaType)
                && load(L"mfplat.dll", "MFCreateMFByteStreamOnStream", createByteStream)
                && load(L"mfreadwrite.dll", "MFCreateSourceReaderFromByteStream", createReader)
                && load(L"shlwapi.dll", "SHCreateMemStream", createMemStream)
                && SUCCEEDED(startup(MF_VERSION, MFSTARTUP_LITE));
        }

        static MediaFoundation const& get() {
            static MediaFoundation instance;
            return instance;
        }
    };

    using File = std::unique_ptr<uint8_t[]>;

    // A song that is decoded in the background, several hundred times faster than it plays.
    class Song {
    public:
        // Returns null if there is not enough memory or no thread for it. Songs are big, so that can
        // really happen, and FMOD takes over then.
        static std::shared_ptr<Song> create(File file, mp3::Stream const& info, uint64_t key) {
            auto song = std::make_shared<Song>(std::move(file), info, key);
            // Zeroed, so whatever the decoder doesn't fill in is silent.
            song->m_pcm = static_cast<int16_t*>(std::calloc(song->m_length * info.channels, sizeof(int16_t)));
            if (!song->m_pcm) return nullptr;
            // Not std::thread, because it throws an exception if it can't start. Not a shared pool of
            // threads either: FMOD waits for this one, so it must not have to queue behind other work.
            song->m_thread = reinterpret_cast<HANDLE>(_beginthreadex(nullptr, 0, [](void* self) -> unsigned {
                static_cast<Song*>(self)->run();
                return 0;
            }, song.get(), 0, nullptr));
            if (!song->m_thread) return nullptr;
            return song;
        }

        // Only for create().
        Song(File file, mp3::Stream const& info, uint64_t key)
            : m_file(std::move(file)), m_info(info), m_key(key), m_length(size_t(info.frames) * info.samplesPerFrame) {}

        ~Song() {
            m_cancel = true;
            if (m_thread) {
                WaitForSingleObject(m_thread, INFINITE);
                CloseHandle(m_thread);
            }
            std::free(m_pcm);
        }

        Song(Song const&) = delete;
        Song& operator=(Song const&) = delete;

        mp3::Stream const& info() const { return m_info; }
        uint64_t key() const { return m_key; }
        size_t length() const { return m_length; }

        // Waits until everything before the given sample is decoded. Returns false if it can't be.
        bool waitFor(size_t sample) {
            sample = std::min(sample, m_length);
            std::unique_lock lock(m_mutex);
            m_changed.wait(lock, [&] { return m_done || m_ready >= sample; });
            return !m_failed;
        }

        int16_t const* at(size_t sample) const { return m_pcm + sample * m_info.channels; }

    private:
        File m_file;
        mp3::Stream m_info;
        uint64_t m_key;
        size_t m_length;
        int16_t* m_pcm = nullptr;

        std::mutex m_mutex;
        std::condition_variable m_changed;
        size_t m_ready = 0;
        bool m_done = false;
        bool m_failed = false;
        std::atomic<bool> m_cancel = false;
        HANDLE m_thread = nullptr;

        void run() {
            auto com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            size_t written = 0;
            bool ok = this->decode(written);
            if (SUCCEEDED(com)) CoUninitialize();

            m_file.reset();
            {
                std::lock_guard lock(m_mutex);
                // One missing frame at the very end is normal, some encoders write an incomplete one.
                m_failed = !ok || written + 2 * m_info.samplesPerFrame < m_length;
                m_done = true;
            }
            m_changed.notify_all();
        }

        bool decode(size_t& written) {
            auto const& mf = MediaFoundation::get();

            ComPtr<IStream> stream;
            stream.ptr = mf.createMemStream(m_file.get() + m_info.begin, UINT(m_info.end - m_info.begin));
            if (!stream.ptr) return false;

            ComPtr<IMFByteStream> bytes;
            if (FAILED(mf.createByteStream(stream.ptr, bytes.out()))) return false;

            ComPtr<IMFAttributes> attributes;
            if (SUCCEEDED(bytes->QueryInterface(IID_PPV_ARGS(attributes.out())))) {
                attributes->SetString(MF_BYTESTREAM_CONTENT_TYPE, L"audio/mpeg");
            }

            ComPtr<IMFSourceReader> reader;
            if (FAILED(mf.createReader(bytes.ptr, nullptr, reader.out()))) return false;

            constexpr auto AUDIO = DWORD(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
            ComPtr<IMFMediaType> wanted;
            if (FAILED(mf.createMediaType(wanted.out()))
                || FAILED(wanted->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio))
                || FAILED(wanted->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float))
                || FAILED(reader->SetCurrentMediaType(AUDIO, nullptr, wanted.ptr))) return false;

            ComPtr<IMFMediaType> actual;
            UINT32 rate = 0, channels = 0;
            if (FAILED(reader->GetCurrentMediaType(AUDIO, actual.out()))
                || FAILED(actual->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate))
                || FAILED(actual->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels))
                || rate != UINT32(m_info.rate) || channels != UINT32(m_info.channels)) return false;

            written = DECODER_DELAY;
            while (!m_cancel) {
                DWORD flags = 0;
                ComPtr<IMFSample> sample;
                if (FAILED(reader->ReadSample(AUDIO, 0, nullptr, &flags, nullptr, sample.out()))) return false;
                if (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED)) return false;

                if (sample.ptr) {
                    ComPtr<IMFMediaBuffer> buffer;
                    BYTE* data = nullptr;
                    DWORD size = 0;
                    if (FAILED(sample->ConvertToContiguousBuffer(buffer.out()))
                        || FAILED(buffer->Lock(&data, nullptr, &size))) return false;

                    auto in = reinterpret_cast<float const*>(data);
                    auto count = std::min<size_t>(size / sizeof(float) / channels, m_length - std::min(written, m_length));
                    auto out = m_pcm + written * channels;
                    for (size_t i = 0; i < count * channels; i++) {
                        out[i] = int16_t(std::lrintf(std::clamp(in[i] * 32768.f, -32768.f, 32767.f)));
                    }
                    buffer->Unlock();
                    written += count;

                    {
                        std::lock_guard lock(m_mutex);
                        m_ready = written;
                    }
                    m_changed.notify_all();
                }
                if (flags & MF_SOURCE_READERF_ENDOFSTREAM) return true;
            }
            return false;
        }
    };

    // The last song stays in memory after it is closed, so restarting a level is instant.
    // Never destroyed: stopping its thread while the game is exiting could hang.
    struct Cache {
        std::mutex mutex;
        std::shared_ptr<Song> last;
        std::unordered_set<uint64_t> broken;

        static Cache& get() {
            static auto instance = new Cache();
            return *instance;
        }
    };

    struct Playback {
        std::shared_ptr<Song> song;
        size_t position = 0;
        FMOD_CODEC_WAVEFORMAT format{};
    };

    // Only has to tell a player's songs apart (FNV-1a, but with 8 bytes at a time).
    uint64_t hash(uint8_t const* data, size_t size) {
        uint64_t value = 14695981039346656037ull ^ size;
        size_t i = 0;
        for (; i + 8 <= size; i += 8) {
            uint64_t word;
            std::memcpy(&word, data + i, 8);
            value = (value ^ word) * 1099511628211ull;
            value ^= value >> 32;
        }
        for (; i < size; i++) value = (value ^ data[i]) * 1099511628211ull;
        return value;
    }

    std::shared_ptr<Song> load(FMOD_CODEC_STATE* state) {
        if (!MediaFoundation::get().ok) return nullptr;

        unsigned int size = 0;
        if (FMOD_CODEC_FILE_SIZE(state, &size) != FMOD_OK || size < 128 || size > MAX_FILE_SIZE) return nullptr;
        if (FMOD_CODEC_FILE_SEEK(state, 0, FMOD_CODEC_SEEK_METHOD_SET) != FMOD_OK) return nullptr;

        // Don't read the whole file if it is something else. An MP3 can start with anything, though.
        uint8_t start[4];
        unsigned int got = 0;
        if (FMOD_CODEC_FILE_READ(state, start, 4, &got) != FMOD_OK || got != 4) return nullptr;
        for (auto other : { "OggS", "RIFF", "fLaC", "FORM" }) if (std::memcmp(start, other, 4) == 0) return nullptr;
        if (FMOD_CODEC_FILE_SEEK(state, 0, FMOD_CODEC_SEEK_METHOD_SET) != FMOD_OK) return nullptr;

        File file(new (std::nothrow) uint8_t[size]);
        if (!file) return nullptr;
        size_t total = 0;
        while (total < size) {
            unsigned int read = 0;
            auto result = FMOD_CODEC_FILE_READ(state, file.get() + total, unsigned(size - total), &read);
            total += read;
            if (result != FMOD_OK || !read) break;
        }

        auto info = mp3::scan(file.get(), total);
        if (!info || size_t(info->frames) * info->samplesPerFrame > MAX_SECONDS * info->rate) return nullptr;

        auto key = hash(file.get(), total);
        auto& cache = Cache::get();
        {
            std::lock_guard lock(cache.mutex);
            if (cache.broken.contains(key)) return nullptr;
            if (cache.last && cache.last->key() == key) return cache.last;
        }

        auto song = Song::create(std::move(file), *info, key);
        if (!song) return nullptr;
        // Make sure that the decoder accepts the file while FMOD can still take over.
        if (!song->waitFor(size_t(info->rate) / 4)) {
            std::lock_guard lock(cache.mutex);
            cache.broken.insert(key);
            return nullptr;
        }

        std::shared_ptr<Song> old;
        std::lock_guard lock(cache.mutex);
        old = std::exchange(cache.last, song);
        return song;
    }

    FMOD_RESULT F_CALLBACK onOpen(FMOD_CODEC_STATE* state, FMOD_MODE, FMOD_CREATESOUNDEXINFO* info) {
        if (!info || info->userdata != songcodec::marker()) return FMOD_ERR_FORMAT;

        auto song = load(state);
        if (!song) {
            // With this error, FMOD asks its own decoders next.
            FMOD_CODEC_FILE_SEEK(state, 0, FMOD_CODEC_SEEK_METHOD_SET);
            report(0, 0);
            return FMOD_ERR_FORMAT;
        }

        auto playback = std::make_unique<Playback>();
        auto& format = playback->format;
        format.format = FMOD_SOUND_FORMAT_PCM16;
        format.channels = song->info().channels;
        format.frequency = song->info().rate;
        format.lengthpcm = unsigned(song->length());
        format.lengthbytes = unsigned(song->length() * song->info().channels * sizeof(int16_t));
        format.loopend = int(song->length()) - 1;
        format.mode = FMOD_DEFAULT;
        format.channelorder = FMOD_CHANNELORDER_DEFAULT;

        playback->song = std::move(song);
        state->waveformat = &format;
        state->numsubsounds = 0;
        state->plugindata = playback.release();
        report(format.frequency, int(format.lengthpcm / format.frequency));
        return FMOD_OK;
    }

    FMOD_RESULT F_CALLBACK onClose(FMOD_CODEC_STATE* state) {
        delete static_cast<Playback*>(state->plugindata);
        state->plugindata = nullptr;
        return FMOD_OK;
    }

    FMOD_RESULT F_CALLBACK onRead(FMOD_CODEC_STATE* state, void* buffer, unsigned int wanted, unsigned int* read) {
        auto& playback = *static_cast<Playback*>(state->plugindata);
        auto& song = *playback.song;
        auto count = std::min<size_t>(wanted, song.length() - playback.position);
        if (!count) {
            *read = 0;
            return FMOD_ERR_FILE_EOF;
        }

        // Whatever a damaged file is missing is silent. It goes to FMOD the next time it's opened.
        if (!song.waitFor(playback.position + count)) {
            auto& cache = Cache::get();
            std::lock_guard lock(cache.mutex);
            cache.broken.insert(song.key());
        }

        std::memcpy(buffer, song.at(playback.position), count * song.info().channels * sizeof(int16_t));
        playback.position += count;
        *read = unsigned(count);
        return FMOD_OK;
    }

    FMOD_RESULT F_CALLBACK onSetPosition(FMOD_CODEC_STATE* state, int, unsigned int position, FMOD_TIMEUNIT) {
        auto& playback = *static_cast<Playback*>(state->plugindata);
        if (position > playback.song->length()) return FMOD_ERR_INVALID_POSITION;
        playback.position = position;
        return FMOD_OK;
    }
}

void* songcodec::marker() {
    static char marker;
    return &marker;
}

FMOD_RESULT songcodec::install(FMOD::System* system) {
    static FMOD_CODEC_DESCRIPTION description = [] {
        FMOD_CODEC_DESCRIPTION result{};
        result.apiversion = FMOD_CODEC_PLUGIN_VERSION;
        result.name = "Pure Audio MP3";
        result.version = 0x00010000;
        result.defaultasstream = 0;
        result.timeunits = FMOD_TIMEUNIT_PCM;
        result.open = &onOpen;
        result.close = &onClose;
        result.read = &onRead;
        result.setposition = &onSetPosition;
        return result;
    }();
    unsigned int handle = 0;
    // Comes before all of FMOD's own codecs, but onOpen only accepts sounds that have the marker.
    return system->registerCodec(&description, &handle, 0);
}

void songcodec::setReport(Report report) { s_report = report; }
