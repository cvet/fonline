// FOnline Engine
// SPDX-License-Identifier: MIT

#include "AudioManager.h"

#include "Application.h"
#include "FileSystem.h"
#include "ResourceDefaults.h"

#include "vorbis/codec.h"
#include "vorbis/vorbisfile.h"

FO_BEGIN_NAMESPACE

static constexpr timespan MIN_REPEAT_DURATION {std::chrono::milliseconds {1}};

struct AudioManager::Sound
{
    vector<uint8_t> BaseBuf {};
    size_t BaseBufLen {};
    vector<uint8_t> ConvertedBuf {};
    size_t ConvertedBufCur {};
    int32_t OriginalChannels {};
    int32_t OriginalRate {};
    // Names this sound for as long as it plays, so a caller can place it again; never reused once it is gone
    uint32_t Id {};
    // Read by the mixer on the audio thread and rewritten by UpdateSound under the device lock, so a sound
    // that outlives a camera move is heard from where its source is now rather than where it was
    float32_t Attenuation {1.0f};
    float32_t Pan {};
    bool IsMusic {};
    nanotime NextPlayTime {};
    timespan RepeatTime {};
    unique_del_nptr<OggVorbis_File> OggStream {};
};

struct OggFileContext
{
    File Holder {};
    FileReader Reader;
};

AudioManager::AudioManager(ptr<AudioSettings> settings, ptr<FileSystem> resources, ptr<IAppAudio> audio) :
    _settings {settings},
    _resources {resources},
    _audio {audio},
    _musicVolume {settings->Audio.MusicVolume},
    _soundVolume {settings->Audio.SoundVolume}
{
    ignore_unused(OV_CALLBACKS_DEFAULT);
    ignore_unused(OV_CALLBACKS_NOCLOSE);
    ignore_unused(OV_CALLBACKS_STREAMONLY);
    ignore_unused(OV_CALLBACKS_STREAMONLY_NOCLOSE);

    if (!_audio->IsEnabled()) {
        return;
    }
    if (_settings->Audio.DisableAudio) {
        return;
    }

#if FO_WEB
    _streamingPortion = 0x20000; // 128kb
#else
    _streamingPortion = 0x10000; // 64kb
#endif

    _audio->SetSource([this](uint8_t silence, span<uint8_t> output) FO_DEFERRED { ProcessSounds(silence, output); });
    _isActive = true;
}

AudioManager::~AudioManager()
{
    if (_isActive) {
        _audio->SetSource(nullptr);

        _audio->LockDevice();
        _playingSounds.clear();
        _audio->UnlockDevice();
    }
}

void AudioManager::ProcessSounds(uint8_t silence, span<uint8_t> output)
{
    FO_TRACE_ZONE(Audio);

    if (output.size() > _outputBuf.size()) {
        _outputBuf.resize(output.size());
    }

    for (auto it {_playingSounds.begin()}; it != _playingSounds.end();) {
        auto sound {it->as_ptr()};
        span<uint8_t> mix_buffer {span<uint8_t> {_outputBuf.data(), output.size()}};

        if (ProcessSound(sound, silence, mix_buffer)) {
            int32_t volume {sound->IsMusic ? _musicVolume : _soundVolume};
            volume = numeric_cast<int32_t>(std::lround(numeric_cast<float32_t>(volume) * sound->Attenuation));

            // Panned on the way to the mixer, not into the decoded buffer: a sound decoded in one go would keep the lean it
            // started with for ever, and a second pan laid over the first would multiply the two
            if (sound->Pan != 0.0f) {
                ApplyPan(mix_buffer, sound->Pan);
            }

            _audio->MixAudio(output, mix_buffer, volume);
            ++it;
        }
        else {
            it = _playingSounds.erase(it);
        }
    }
}

auto AudioManager::ProcessSound(ptr<Sound> sound, uint8_t silence, span<uint8_t> output) -> bool
{
    if (output.empty()) {
        return true;
    }

    size_t offset {};
    bool waiting_for_repeat {};

    while (offset < output.size()) {
        if (sound->ConvertedBufCur == sound->ConvertedBuf.size() && !(sound->OggStream && StreamOgg(sound))) {
            if (!sound->RepeatTime) {
                break;
            }
            if (sound->RepeatTime > MIN_REPEAT_DURATION) {
                if (offset > 0) {
                    break;
                }

                nanotime now {nanotime::now()};
                if (!sound->NextPlayTime) {
                    sound->NextPlayTime = now + sound->RepeatTime;
                }

                if (now < sound->NextPlayTime) {
                    waiting_for_repeat = true;
                    break;
                }
            }

            // An immediate repeat fills this same mixer buffer with the opening samples
            if (!RewindSound(sound)) {
                break;
            }

            sound->NextPlayTime = nanotime::zero;
        }

        size_t write {std::min(sound->ConvertedBuf.size() - sound->ConvertedBufCur, output.size() - offset)};
        auto target {make_ptr(output.data()).offset(offset)};
        auto source {make_ptr(sound->ConvertedBuf.data()).offset(sound->ConvertedBufCur)};
        memory::copy(target, source, write);
        sound->ConvertedBufCur += write;
        offset += write;
    }

    if (offset < output.size()) {
        auto silence_target {make_ptr(output.data()).offset(offset)};
        memory::fill(silence_target, silence, output.size() - offset);
    }

    return offset > 0 || waiting_for_repeat;
}

auto AudioManager::RewindSound(ptr<Sound> sound) -> bool
{
    if (sound->OggStream) {
        auto ogg_stream {sound->OggStream.as_nptr()};
        FO_VERIFY_AND_THROW(ogg_stream, "Ogg stream is null");

        return ov_pcm_seek(ogg_stream.get(), 0) == 0 && StreamOgg(sound);
    }

    sound->ConvertedBufCur = 0;
    return !sound->ConvertedBuf.empty();
}

auto AudioManager::Load(string_view fname, bool is_music, timespan repeat_time, float32_t attenuation, float32_t pan) -> uint32_t
{
    FO_TRACE_ZONE(Audio);

    // Every audio resource is baked to Ogg Vorbis, so the authored extension names the source format only
    auto file {_resources->ReadFile(fname)};

    if (!file) {
        return 0;
    }

    auto sound {safe_alloc::make_unique<Sound>()};
    sound->Attenuation = attenuation;
    sound->Pan = pan;

    ov_callbacks callbacks {};

    callbacks.read_func = [](void* output_buf, size_t size, size_t count, void* datasource) -> size_t {
        auto file_context {cast_from_void<OggFileContext*>(datasource)};
        FO_VERIFY_AND_THROW(file_context, "Missing Ogg file context");
        size_t bytes_read {std::min(file_context->Reader.GetSize() - file_context->Reader.GetCurPos(), size * count)};

        if (bytes_read > 0) {
            FO_VERIFY_AND_THROW(output_buf != nullptr, "Ogg read output buffer is null");
            file_context->Reader.ReadBytes(make_span(output_buf, bytes_read));
        }

        return bytes_read;
    };

    callbacks.seek_func = [](void* datasource, ogg_int64_t offset, int32_t whence) -> int32_t {
        auto file_context {cast_from_void<OggFileContext*>(datasource)};
        FO_VERIFY_AND_THROW(file_context, "Missing Ogg file context");

        switch (whence) {
        case SEEK_SET:
            file_context->Reader.SetCurPos(numeric_cast<size_t>(offset));
            break;
        case SEEK_CUR:
            if (offset >= 0) {
                file_context->Reader.GoForward(numeric_cast<size_t>(offset));
            }
            else {
                file_context->Reader.GoBack(numeric_cast<size_t>(-offset));
            }

            break;
        case SEEK_END:
            file_context->Reader.SetCurPos(file_context->Reader.GetSize() - numeric_cast<size_t>(offset));
            break;
        default:
            return -1;
        }

        return 0;
    };

    callbacks.close_func = [](void* datasource) -> int32_t {
        auto file_context {cast_from_void<OggFileContext*>(datasource)};
        FO_VERIFY_AND_THROW(file_context, "Missing Ogg file context");
        auto owned_file_context {adopt_unique_ptr(file_context)};
        ignore_unused(owned_file_context);
        return 0;
    };

    callbacks.tell_func = [](void* datasource) -> long {
        auto file_context {cast_from_void<const OggFileContext*>(datasource)};
        FO_VERIFY_AND_THROW(file_context, "Missing Ogg file context");
        return numeric_cast<long>(file_context->Reader.GetCurPos());
    };

    auto ogg_stream_owner {safe_alloc::make_unique<OggVorbis_File>()};
    auto released_ogg_stream {ogg_stream_owner.release()};
    sound->OggStream = make_unique_del_ptr(released_ogg_stream, [](OggVorbis_File* raw_vf) noexcept {
        auto vf {make_ptr(raw_vf)};
        auto owned_vf {adopt_unique_ptr(vf)};
        ov_clear(owned_vf.get());
    });

    auto ogg_stream {sound->OggStream.as_nptr()};
    FO_VERIFY_AND_THROW(ogg_stream, "Ogg stream is null");

    FileReader reader {file.GetReader()};
    auto file_context {safe_alloc::make_unique<OggFileContext>(OggFileContext {std::move(file), std::move(reader)})};
    int32_t error {ov_open_callbacks(make_nptr(file_context.get()).void_cast(), ogg_stream.get(), nullptr, 0, callbacks)};

    if (error != 0) {
        logging::write(logging::type::warning, "Open OGG file '{}' fail, error:", fname);

        switch (error) {
        case OV_EREAD:
            logging::write(logging::type::warning, "A read from media returned an error");
            break;
        case OV_ENOTVORBIS:
            logging::write(logging::type::warning, "Bitstream does not contain any Vorbis data");
            break;
        case OV_EVERSION:
            logging::write(logging::type::warning, "Vorbis version mismatch");
            break;
        case OV_EBADHEADER:
            logging::write(logging::type::warning, "Invalid Vorbis bitstream header");
            break;
        case OV_EFAULT:
            logging::write(logging::type::warning, "Internal logic fault; indicates a bug or heap/stack corruption");
            break;
        default:
            logging::write(logging::type::warning, "Unknown error code {}", error);
            break;
        }

        // A resource that exists and still cannot be played is a defect in what was baked, and a zero handle
        // alone says only that nothing is playing, so the failure is made visible to whoever is debugging
        break_into_debugger();
        return 0;
    }

    auto released_file_context {file_context.release()};
    ignore_unused(released_file_context);

    auto vi {make_nptr(ov_info(ogg_stream.get(), -1))};
    FO_VERIFY_AND_THROW(vi, "Vorbis info is null");

    sound->OriginalChannels = vi->channels;
    sound->OriginalRate = numeric_cast<int32_t>(vi->rate);
    sound->BaseBuf.resize(numeric_cast<size_t>(_streamingPortion));
    sound->BaseBufLen = numeric_cast<size_t>(_streamingPortion);

    int32_t result {};
    int32_t decoded {0};
    span<uint8_t> base_buf {span<uint8_t> {sound->BaseBuf.data(), sound->BaseBuf.size()}};

    while (true) {
        auto output {make_ptr(base_buf.data()).offset(numeric_cast<size_t>(decoded)).reinterpret_as<char>()};
        int32_t read_size {numeric_cast<int32_t>(_streamingPortion - decoded)};
        result = numeric_cast<int32_t>(ov_read(ogg_stream.get(), output.get(), read_size, 0, 2, 1, nullptr));

        if (result <= 0) {
            break;
        }

        decoded += numeric_cast<int32_t>(result);

        if (decoded >= _streamingPortion) {
            break;
        }
    }

    if (result < 0) {
        logging::write(logging::type::warning, "Decode of sound '{}' failed, error code {}", fname, result);
        break_into_debugger();
        return 0;
    }

    sound->BaseBufLen = numeric_cast<size_t>(decoded);

    // No need streaming
    if (result == 0) {
        sound->OggStream.reset();
    }

    if (!ConvertData(sound) || sound->ConvertedBuf.empty()) {
        logging::write(logging::type::warning, "Conversion of sound '{}' to the mixing format failed", fname);
        break_into_debugger();
        return 0;
    }

    sound->IsMusic = is_music;
    sound->RepeatTime = repeat_time;

    // The handle is taken where the sound enters the list, so a load that fails part-way leaves the manager
    // exactly as it was
    uint32_t sound_id {++_soundIdCounter};
    sound->Id = sound_id;

    _audio->LockDevice();
    _playingSounds.emplace_back(std::move(sound));
    _audio->UnlockDevice();

    return sound_id;
}

auto AudioManager::StreamOgg(ptr<Sound> sound) -> bool
{
    FO_TRACE_ZONE(Audio);

    FO_VERIFY_AND_THROW(sound->OggStream, "Sound has no Ogg stream to read");
    auto ogg_stream {sound->OggStream.as_nptr()};
    FO_VERIFY_AND_THROW(ogg_stream, "Ogg stream is null");
    long result {};
    int32_t decoded {0};
    span<uint8_t> base_buf {span<uint8_t> {sound->BaseBuf.data(), sound->BaseBuf.size()}};

    while (true) {
        auto output {make_ptr(base_buf.data()).offset(numeric_cast<size_t>(decoded)).reinterpret_as<char>()};
        int32_t read_size {numeric_cast<int32_t>(_streamingPortion - decoded)};
        result = ov_read(ogg_stream.get(), output.get(), read_size, 0, 2, 1, nullptr);

        if (result <= 0) {
            break;
        }

        decoded += numeric_cast<int32_t>(result);

        if (decoded >= _streamingPortion) {
            break;
        }
    }

    if (result < 0 || decoded == 0) {
        return false;
    }

    sound->BaseBufLen = numeric_cast<size_t>(decoded);

    if (!ConvertData(sound) || sound->ConvertedBuf.empty()) {
        sound->ConvertedBufCur = sound->ConvertedBuf.size();
        return false;
    }

    return true;
}

auto AudioManager::ConvertData(ptr<Sound> sound) -> bool
{
    sound->ConvertedBuf = sound->BaseBuf;
    sound->ConvertedBuf.resize(sound->BaseBufLen);

    if (!_audio->ConvertAudio(sound->OriginalChannels, sound->OriginalRate, sound->ConvertedBuf)) {
        return false;
    }

    sound->ConvertedBufCur = 0;

    return true;
}

void AudioManager::ApplyPan(span<uint8_t> buf, float32_t pan)
{
    // A stream can decode to nothing, and an empty buffer has no data pointer to walk
    if (buf.empty()) {
        return;
    }

    // Safe on any mixer buffer, whose format is the engine's own S16 stereo whatever the device runs. A balance, not constant power:
    // lifting the near channel above unity would clip a loud sample, a worse artefact than the three decibels given up at full deflection
    float32_t left_gain {pan > 0.0f ? 1.0f - pan : 1.0f};
    float32_t right_gain {pan < 0.0f ? 1.0f + pan : 1.0f};

    size_t frame_count {buf.size() / (sizeof(int16_t) * 2)};
    auto samples {make_ptr(buf.data()).reinterpret_as<int16_t>()};

    for (size_t i {0}; i < frame_count; i++) {
        *samples.offset(i * 2) = numeric_cast<int16_t>(std::lround(numeric_cast<float32_t>(*samples.offset(i * 2)) * left_gain));
        *samples.offset(i * 2 + 1) = numeric_cast<int16_t>(std::lround(numeric_cast<float32_t>(*samples.offset(i * 2 + 1)) * right_gain));
    }
}

void AudioManager::IndexFiles()
{
    FO_TRACE_ZONE(Audio);

    for (string_view audio_format : ResourceExtensions::AudioFormats) {
        for (const auto& file_header : _resources->FilterFiles(audio_format)) {
            _soundNames.emplace_back(file_header.GetPath());
        }
    }
}

auto AudioManager::PlaySound(string_view name) -> uint32_t
{
    return PlaySound(name, 1.0f, 0.0f);
}

auto AudioManager::PlaySound(string_view name, float32_t attenuation, float32_t pan) -> uint32_t
{
    // A silent device plays nothing, so there is no handle to hand out. This is not a refusal: a player who
    // turned the volume down is a normal state, and the resource itself is untouched
    if (!_isActive || _soundVolume == 0) {
        return 0;
    }

    // Out of earshot: return before the read so a distant event costs neither a file read nor a decode
    if (attenuation <= 0.0f) {
        return 0;
    }

    // The name is a resource path the caller already resolved: which file a game concept maps to, and how a
    // set of numbered variants is picked among, is naming convention rather than mixing
    return Load(name, false, timespan::zero, attenuation, pan);
}

auto AudioManager::PlaySoundLoop(string_view name) -> uint32_t
{
    if (!_isActive || _soundVolume == 0) {
        return 0;
    }

    return Load(name, false, MIN_REPEAT_DURATION, 1.0f, 0.0f);
}

auto AudioManager::UpdateSound(uint32_t sound_id, float32_t attenuation, float32_t pan) -> bool
{
    if (!_isActive || sound_id == 0) {
        return false;
    }

    // The mixer drops a finished sound from this list on the audio thread, so both the search and the write
    // are made with the device held
    _audio->LockDevice();

    bool updated {false};

    for (auto& sound : _playingSounds) {
        if (sound->Id == sound_id) {
            sound->Attenuation = attenuation;
            sound->Pan = pan;
            updated = true;
            break;
        }
    }

    _audio->UnlockDevice();

    return updated;
}

auto AudioManager::StopSound(uint32_t sound_id) -> bool
{
    if (!_isActive || sound_id == 0) {
        return false;
    }

    _audio->LockDevice();
    auto removed {std::erase_if(_playingSounds, [sound_id](auto&& sound) { return !sound->IsMusic && sound->Id == sound_id; })};
    _audio->UnlockDevice();

    return removed != 0;
}

auto AudioManager::PlayMusic(string_view fname, timespan repeat_time) -> bool
{
    if (!_isActive) {
        return true;
    }

    StopMusic();

    return Load(fname, true, repeat_time, 1.0f, 0.0f) != 0;
}

auto AudioManager::IsMusicPlaying() -> bool
{
    if (!_isActive) {
        return false;
    }

    _audio->LockDevice();
    bool playing {std::ranges::any_of(_playingSounds, [](auto&& sound) { return sound->IsMusic; })};
    _audio->UnlockDevice();

    return playing;
}

void AudioManager::StopSounds()
{
    if (!_isActive) {
        return;
    }

    _audio->LockDevice();
    std::erase_if(_playingSounds, [](auto&& s) { return !s->IsMusic; });
    _audio->UnlockDevice();
}

void AudioManager::StopMusic()
{
    if (!_isActive) {
        return;
    }

    _audio->LockDevice();
    std::erase_if(_playingSounds, [](auto&& s) { return s->IsMusic; });
    _audio->UnlockDevice();
}

FO_END_NAMESPACE
