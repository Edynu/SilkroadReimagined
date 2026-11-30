#include "sr/audio/SoundSystem.h"

#include <AL/al.h>
#include <AL/alc.h>
#include <AL/efx.h>

#include <algorithm>
#include <array>
#include <atomic>

#include "sr/assets/FileSystem.h"
#include "sr/audio/Decode.h"
#include "sr/core/Jobs.h"
#include "sr/core/Log.h"
#include "sr/core/Path.h"
#include "sr/core/Trace.h"

namespace sr::audio {

namespace {

// The music's stream: kStreamBuffers pieces of kStreamFrames frames queued ahead (about 2 s at
// 44,100 Hz), one decoding job at a time refilling the ones played. Our jobs run at Normal
// priority, ahead of the world's Streaming decodes: a click must not wait behind a region loading.
constexpr int kStreamBuffers = 4;
constexpr std::size_t kStreamFrames = 22050;

ALenum Format(int channels) { return channels == 2 ? AL_FORMAT_STEREO16 : AL_FORMAT_MONO16; }

ALuint Id(std::uint32_t v) { return static_cast<ALuint>(v); }

// The EFX filter calls, found on the device (ALC_EXT_EFX).
LPALGENFILTERS genFilters = nullptr;
LPALDELETEFILTERS deleteFilters = nullptr;
LPALFILTERI filteri = nullptr;
LPALFILTERF filterf = nullptr;
LPALGENEFFECTS genEffects = nullptr;
LPALDELETEEFFECTS deleteEffects = nullptr;
LPALEFFECTI effecti = nullptr;
LPALEFFECTF effectf = nullptr;
LPALGENAUXILIARYEFFECTSLOTS genSlots = nullptr;
LPALDELETEAUXILIARYEFFECTSLOTS deleteSlots = nullptr;
LPALAUXILIARYEFFECTSLOTI sloti = nullptr;
LPALAUXILIARYEFFECTSLOTF slotf = nullptr;

// The game's left-handed coordinates to OpenAL's right-handed ones.
void Flip(const Vec3& v, ALfloat out[3]) {
    out[0] = v.x;
    out[1] = v.y;
    out[2] = -v.z;
}

} // namespace

// A file decoded whole: the job fills `pcm` and sets `done`; the game thread hands it to OpenAL.
struct SoundSystem::Clip {
    struct Task {
        std::atomic<bool> done{false};
        bool ok = false;
        Pcm pcm;
        std::string error;
    };
    enum class State : std::uint8_t { Loading, Ready, Failed } state = State::Loading;
    std::string path;
    std::shared_ptr<Task> task;
    std::uint32_t buffer = 0;
    std::size_t bytes = 0;
    double used = 0.0;
};

struct SoundSystem::Voice {
    std::uint32_t source = 0;
    std::uint32_t filter = 0; // its low-pass filter (EFX; 0: none)
    bool positional = false;
    Vec3 position;
    float muffle = 0.0f; // its low-pass as applied, 0 .. 1
    float target = 0.0f; // the occlusion's last answer
    bool busy = false;
    Channel channel = Channel::Effects;
    float volume = 1.0f;
    std::uint32_t loop = 0; // its loop's id; 0: a one-shot
    double started = 0.0;
    const Clip* clip = nullptr;
};

struct SoundSystem::Pending {
    std::string key;
    Channel channel = Channel::Effects;
    float volume = 1.0f;
    bool positional = false;
    Vec3 position;
    float muffle = 0.0f; // 0 .. 1 (occluded)
    std::uint32_t loop = 0;
    double asked = 0.0;
};

// One music track: its file read and pieces decoded on jobs (one at a time, `busy` while one
// runs), queued on its own source.
struct SoundSystem::Stream {
    struct Task {
        std::atomic<bool> busy{false};
        bool opened = false, failed = false;
        std::string error;
        OggStream ogg;
        int channels = 2, rate = 44100;
        int want = 0;                                   // pieces the next job decodes
        std::vector<std::vector<std::int16_t>> pieces;  // decoded, waiting for a free buffer
    };
    std::string path;
    std::shared_ptr<Task> task;
    std::uint32_t source = 0;
    std::array<std::uint32_t, kStreamBuffers> buffers{};
    std::vector<std::uint32_t> free; // buffers not queued
    float fade = 0.0f, target = 1.0f, speed = 1.0f; // the fade's gain now, where it goes, per second
    bool ended = false;                             // failed, or faded out
    bool waiting = false;                           // starts once every track before it has faded out (silent till then)
};

SoundSystem::SoundSystem(core::JobSystem& jobs, const assets::FileSystem& files)
    : jobs_(jobs), files_(files), work_(std::make_unique<core::JobCounter>()) {}

SoundSystem::~SoundSystem() { Shutdown(); }

bool SoundSystem::Open(std::string& error) { return OpenLoopback(0, error); }

bool SoundSystem::OpenLoopback(int rate, std::string& error) {
    if (!(rate > 0 ? device_.OpenLoopback(rate, error) : device_.Open(error))) return false;
    // Every voice the modern sound may use, made now (a device that gives fewer: those, at least the classic's).
    voices_.clear();
    voices_.reserve(kModernVoices);
    for (int i = 0; i < kModernVoices; ++i) {
        ALuint source = 0;
        alGenSources(1, &source);
        if (alGetError() != AL_NO_ERROR) break;
        voices_.emplace_back().source = source;
    }
    if (voices_.size() < std::size_t(kVoices)) {
        error = "cannot make the OpenAL sources";
        Shutdown();
        return false;
    }
    voiceLimit_ = std::min(voiceLimit_, int(voices_.size()));
    // The low-pass filters (ours: the muffled sounds behind walls), when the device has EFX.
    efx_ = false;
    if (ALCdevice* dev = alcGetContextsDevice(alcGetCurrentContext()); dev != nullptr && alcIsExtensionPresent(dev, "ALC_EXT_EFX") == ALC_TRUE) {
        genFilters = reinterpret_cast<LPALGENFILTERS>(alGetProcAddress("alGenFilters"));
        deleteFilters = reinterpret_cast<LPALDELETEFILTERS>(alGetProcAddress("alDeleteFilters"));
        filteri = reinterpret_cast<LPALFILTERI>(alGetProcAddress("alFilteri"));
        filterf = reinterpret_cast<LPALFILTERF>(alGetProcAddress("alFilterf"));
        efx_ = genFilters != nullptr && deleteFilters != nullptr && filteri != nullptr && filterf != nullptr;
        for (Voice& v : voices_) {
            if (!efx_) break;
            ALuint filter = 0;
            genFilters(1, &filter);
            filteri(filter, AL_FILTER_TYPE, AL_FILTER_LOWPASS);
            filterf(filter, AL_LOWPASS_GAIN, kMuffledGain);
            filterf(filter, AL_LOWPASS_GAINHF, kMuffledGainHf);
            v.filter = filter;
        }
        // The room's echo: one reverb in one auxiliary slot, silent until SetReverb.
        genEffects = reinterpret_cast<LPALGENEFFECTS>(alGetProcAddress("alGenEffects"));
        deleteEffects = reinterpret_cast<LPALDELETEEFFECTS>(alGetProcAddress("alDeleteEffects"));
        effecti = reinterpret_cast<LPALEFFECTI>(alGetProcAddress("alEffecti"));
        effectf = reinterpret_cast<LPALEFFECTF>(alGetProcAddress("alEffectf"));
        genSlots = reinterpret_cast<LPALGENAUXILIARYEFFECTSLOTS>(alGetProcAddress("alGenAuxiliaryEffectSlots"));
        deleteSlots = reinterpret_cast<LPALDELETEAUXILIARYEFFECTSLOTS>(alGetProcAddress("alDeleteAuxiliaryEffectSlots"));
        sloti = reinterpret_cast<LPALAUXILIARYEFFECTSLOTI>(alGetProcAddress("alAuxiliaryEffectSloti"));
        slotf = reinterpret_cast<LPALAUXILIARYEFFECTSLOTF>(alGetProcAddress("alAuxiliaryEffectSlotf"));
        if (efx_ && genEffects && deleteEffects && effecti && effectf && genSlots && deleteSlots && sloti && slotf) {
            ALuint effect = 0, slot = 0;
            genEffects(1, &effect);
            effecti(effect, AL_EFFECT_TYPE, AL_EFFECT_REVERB);
            genSlots(1, &slot);
            if (alGetError() == AL_NO_ERROR) {
                reverbEffect_ = effect;
                reverbSlot_ = slot;
                reverbAmount_ = reverbWantAmount_ = 0.0f;
                ApplyReverb();
            }
        }
        alGetError();
    }
    // The loudness by distance is ours (SetHearing, in each voice's gain); OpenAL places the sounds, no falloff of its own.
    alDistanceModel(AL_NONE);
    return true;
}

void SoundSystem::Shutdown() {
    jobs_.Wait(*work_); // the jobs read through files_ and must be done before it goes
    if (!device_.IsOpen()) return;
    for (Voice& v : voices_) {
        ALuint source = Id(v.source);
        alSourceStop(source);
        alDeleteSources(1, &source);
        if (v.filter != 0 && deleteFilters != nullptr) {
            ALuint filter = Id(v.filter);
            deleteFilters(1, &filter);
        }
    }
    voices_.clear();
    if (reverbSlot_ != 0) {
        ALuint slot = Id(reverbSlot_), effect = Id(reverbEffect_);
        deleteSlots(1, &slot);
        deleteEffects(1, &effect);
        reverbSlot_ = reverbEffect_ = 0;
    }
    for (auto& s : streams_) {
        ALuint source = Id(s->source);
        alSourceStop(source);
        alSourcei(source, AL_BUFFER, 0);
        alDeleteSources(1, &source);
        for (const std::uint32_t b : s->buffers) {
            ALuint buffer = Id(b);
            alDeleteBuffers(1, &buffer);
        }
    }
    streams_.clear();
    for (auto& [key, clip] : clips_) {
        ALuint buffer = Id(clip->buffer);
        if (buffer != 0) alDeleteBuffers(1, &buffer);
    }
    clips_.clear();
    loading_.clear();
    clipBytes_ = 0;
    pending_.clear();
    musicPath_.clear();
    device_.Close();
}

void SoundSystem::SetGain(Channel channel, float gain) {
    gains_[std::size_t(channel)] = std::clamp(gain, 0.0f, 1.0f);
    if (!device_.IsOpen()) return;
    for (const Voice& v : voices_) {
        if (v.busy && v.channel == channel) alSourcef(Id(v.source), AL_GAIN, Audible(v));
    }
    // The music's sources follow in UpdateStreams.
}

void SoundSystem::SetListener(Vec3 position, Vec3 forward, Vec3 up) {
    if (!device_.IsOpen()) return;
    ALfloat p[3], o[6];
    Flip(position, p);
    Flip(forward, o);
    Flip(up, o + 3);
    alListenerfv(AL_POSITION, p);
    alListenerfv(AL_ORIENTATION, o);
    listener_ = position;
}

void SoundSystem::SetHearing(float nearDistance, float farDistance, float floorDb, int copies) {
    near_ = std::max(1.0f, nearDistance);
    far_ = std::max(near_ + 1.0f, farDistance);
    floorDb_ = std::min(0.0f, floorDb);
    copies_ = std::max(1, copies);
}

void SoundSystem::SetVoiceLimit(int voices) {
    voiceLimit_ = std::clamp(voices, std::min(kVoices, int(voices_.size())), voices_.empty() ? kModernVoices : int(voices_.size()));
}

float SoundSystem::Distance(Vec3 p) const {
    const float dx = p.x - listener_.x, dy = p.y - listener_.y, dz = p.z - listener_.z;
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

float SoundSystem::DistanceGain(Vec3 position) const {
    const float d = Distance(position);
    if (d <= near_) return 1.0f;
    if (d >= far_) return 0.0f;
    // Linear in decibels (the original's volume is DirectSound's, in hundredths of a decibel).
    return std::pow(10.0f, floorDb_ * (d - near_) / (far_ - near_) / 20.0f);
}

float SoundSystem::Audible(const Voice& v) const {
    if (!v.positional) return VoiceGain(v);
    const float muffle = std::clamp(v.muffle, 0.0f, 1.0f);
    return VoiceGain(v) * DistanceGain(v.position) * (1.0f + (kMuffledGain - 1.0f) * muffle);
}

SoundSystem::Clip& SoundSystem::Request(std::string_view path) {
    std::string key = core::NormalizeAssetPath(path);
    auto it = clips_.find(key);
    if (it == clips_.end()) {
        auto clip = std::make_unique<Clip>();
        loading_.push_back(clip.get());
        clip->path = key;
        clip->task = std::make_shared<Clip::Task>();
        jobs_.Run(
            [task = clip->task, files = &files_, path = key] {
                SR_ZONE("audio: decode");
                if (std::optional<assets::FileData> data = files->Read(path)) {
                    task->ok = DecodeSound(data->Bytes(), task->pcm, task->error);
                } else {
                    task->error = "not in the game files";
                }
                task->done.store(true, std::memory_order_release);
            },
            core::JobPriority::Normal, work_.get());
        it = clips_.emplace(std::move(key), std::move(clip)).first;
    }
    it->second->used = now_;
    return *it->second;
}

void SoundSystem::Preload(std::string_view path) {
    if (device_.IsOpen() && !path.empty()) Request(path);
}

void SoundSystem::Play(std::string_view path, Channel channel, float volume) {
    if (!device_.IsOpen() || path.empty()) return;
    Clip& clip = Request(path);
    Pending p{clip.path, channel, volume, false, {}, 0.0f, 0, now_};
    if (clip.state == Clip::State::Ready) Start(p, clip);
    else if (clip.state == Clip::State::Loading) pending_.push_back(std::move(p));
}

void SoundSystem::PlayAt(std::string_view path, Channel channel, Vec3 position, float volume) {
    if (!device_.IsOpen() || path.empty()) return;
    ++positionalPlayed;
    // Past the hearing range: not started (not even read).
    if (Distance(position) >= far_) {
        ++tooFar;
        return;
    }
    Clip& clip = Request(path);
    Pending p{clip.path, channel, volume, true, position, 0.0f, 0, now_};
    if (occluded) p.muffle = std::clamp(occluded(listener_, position), 0.0f, 1.0f);
    if (p.muffle > 0.0f) ++muffled;
    if (clip.state == Clip::State::Ready) Start(p, clip);
    else if (clip.state == Clip::State::Loading) pending_.push_back(std::move(p));
}

std::uint32_t SoundSystem::StartLoop(std::string_view path, Channel channel, float volume) {
    if (!device_.IsOpen() || path.empty()) return 0;
    Clip& clip = Request(path);
    const std::uint32_t id = nextLoop_++;
    Pending p{clip.path, channel, volume, false, {}, 0.0f, id, now_};
    if (clip.state == Clip::State::Ready) Start(p, clip);
    else if (clip.state == Clip::State::Loading) pending_.push_back(std::move(p));
    return id;
}

void SoundSystem::StopLoop(std::uint32_t loop) {
    if (loop == 0) return;
    std::erase_if(pending_, [&](const Pending& p) { return p.loop == loop; });
    for (Voice& v : voices_) {
        if (v.busy && v.loop == loop) Release(v);
    }
}

float SoundSystem::VoiceGain(const Voice& v) const { return v.volume * gains_[std::size_t(v.channel)]; }

SoundSystem::Voice* SoundSystem::VoiceFor(const Pending& p, const Clip& clip) {
    // How loud the new one would play (a sound at the listener, an ambience: louder than any at a place).
    const float loud = p.positional ? std::clamp(p.volume, 0.0f, 1.0f) * gains_[std::size_t(p.channel)] * DistanceGain(p.position) *
                                          (1.0f + (kMuffledGain - 1.0f) * std::clamp(p.muffle, 0.0f, 1.0f))
                                    : 2.0f;
    const auto cutFor = [&](Voice& v) {
        const double d = Distance(v.position);
        cutNearest = cut == 0 ? d : std::min(cutNearest, d);
        ++cut;
        cutDistance += d;
        Release(v);
        return &v;
    };
    // Its file's copies: at most copies_ at once; the quietest of them gives way to a louder one.
    if (p.positional && p.loop == 0) {
        int count = 0;
        Voice* quietestCopy = nullptr;
        for (Voice& v : voices_) {
            if (!v.busy || v.clip != &clip || v.loop != 0 || !v.positional) continue;
            ++count;
            if (quietestCopy == nullptr || Audible(v) < Audible(*quietestCopy)) quietestCopy = &v;
        }
        if (count >= copies_) {
            if (quietestCopy == nullptr || Audible(*quietestCopy) >= loud) {
                ++copiesBusy;
                return nullptr;
            }
            return cutFor(*quietestCopy);
        }
    }
    // A free voice within the limit, else the quietest one-shot at a place (the ambience and the sounds at the listener
    // stay).
    Voice* quiet = nullptr;
    float quietGain = 0.0f;
    const std::size_t limit = std::min(voices_.size(), std::size_t(std::max(1, voiceLimit_)));
    for (std::size_t i = 0; i < limit; ++i) {
        Voice& v = voices_[i];
        if (!v.busy) return &v;
        if (v.loop != 0 || !v.positional) continue;
        const float a = Audible(v);
        if (quiet == nullptr || a < quietGain) {
            quiet = &v;
            quietGain = a;
        }
    }
    if (quiet == nullptr || quietGain >= loud) {
        ++quietest;
        return nullptr;
    }
    return cutFor(*quiet);
}

void SoundSystem::Muffle(Voice& v, float muffle) {
    muffle = std::clamp(muffle, 0.0f, 1.0f);
    if (v.filter == 0 || muffle == v.muffle) return;
    const ALuint source = Id(v.source);
    if (muffle <= 0.005f) {
        alSourcei(source, AL_DIRECT_FILTER, AL_FILTER_NULL);
        v.muffle = 0.0f;
        return;
    }
    filterf(v.filter, AL_LOWPASS_GAIN, 1.0f + (kMuffledGain - 1.0f) * muffle);
    filterf(v.filter, AL_LOWPASS_GAINHF, 1.0f + (kMuffledGainHf - 1.0f) * muffle);
    alSourcei(source, AL_DIRECT_FILTER, ALint(v.filter)); // a filter's change is taken when it is set on the source again
    v.muffle = muffle;
}

void SoundSystem::SetReverb(float amount, float decay) {
    reverbWantAmount_ = std::clamp(amount, 0.0f, 1.0f);
    reverbWantDecay_ = std::clamp(decay, 0.1f, 20.0f);
}

void SoundSystem::ApplyReverb() {
    if (reverbSlot_ == 0) return;
    // A room as big as its echo is long: the decay from the room, the reflections later and the late reverb denser with
    // it; how much of each sound goes into it is the slot's gain.
    const ALuint effect = Id(reverbEffect_), slot = Id(reverbSlot_);
    effectf(effect, AL_REVERB_DECAY_TIME, std::clamp(reverbDecay_, 0.1f, 20.0f));
    effectf(effect, AL_REVERB_DENSITY, 1.0f);
    effectf(effect, AL_REVERB_DIFFUSION, 1.0f);
    effectf(effect, AL_REVERB_GAIN, 0.32f);
    effectf(effect, AL_REVERB_REFLECTIONS_DELAY, std::clamp(0.005f + reverbDecay_ * 0.01f, 0.0f, 0.3f));
    effectf(effect, AL_REVERB_LATE_REVERB_DELAY, std::clamp(0.01f + reverbDecay_ * 0.015f, 0.0f, 0.1f));
    sloti(slot, AL_EFFECTSLOT_EFFECT, ALint(effect)); // a changed effect is taken when it is put in the slot again
    slotf(slot, AL_EFFECTSLOT_GAIN, std::clamp(reverbAmount_, 0.0f, 1.0f));
    alGetError();
}

void SoundSystem::Release(Voice& v) {
    const ALuint source = Id(v.source);
    alSourceStop(source);
    alSourcei(source, AL_BUFFER, 0);
    v.busy = false;
    v.loop = 0;
    v.clip = nullptr;
}

void SoundSystem::Start(const Pending& p, Clip& clip) {
    Voice* v = VoiceFor(p, clip);
    if (v == nullptr) return;
    if (p.positional) ++positionalStarted;
    v->busy = true;
    v->channel = p.channel;
    v->volume = std::clamp(p.volume, 0.0f, 1.0f);
    v->loop = p.loop;
    v->started = now_;
    v->clip = &clip;
    clip.used = now_;
    const ALuint source = Id(v->source);
    alSourcei(source, AL_BUFFER, ALint(clip.buffer));
    alSourcei(source, AL_LOOPING, p.loop != 0 ? AL_TRUE : AL_FALSE);
    v->positional = p.positional;
    v->position = p.position;
    v->target = p.muffle;
    v->muffle = -1.0f; // set below
    if (efx_) {
        Muffle(*v, p.positional ? p.muffle : 0.0f);
        // The room's echo for the sounds of the world (not the interface's, at the listener).
        if (reverbSlot_ != 0) alSource3i(source, AL_AUXILIARY_SEND_FILTER, p.positional ? ALint(reverbSlot_) : AL_EFFECTSLOT_NULL, 0, AL_FILTER_NULL);
    }
    if (p.positional) {
        ALfloat at[3];
        Flip(p.position, at);
        alSourcei(source, AL_SOURCE_RELATIVE, AL_FALSE);
        alSourcefv(source, AL_POSITION, at);
    } else {
        // At the listener, whatever it does.
        const ALfloat zero[3] = {0, 0, 0};
        alSourcei(source, AL_SOURCE_RELATIVE, AL_TRUE);
        alSourcefv(source, AL_POSITION, zero);
    }
    alSourcef(source, AL_GAIN, Audible(*v));
    alSourcePlay(source);
}

void SoundSystem::Update(double dt) {
    if (!device_.IsOpen()) return;
    SR_ZONE("audio: update");
    now_ += std::max(0.0, dt);

    // Clips decoded since the last frame (those still decoding alone looked at).
    std::erase_if(loading_, [&](Clip* clip) {
        if (clip->state != Clip::State::Loading) return true;
        if (!clip->task->done.load(std::memory_order_acquire)) return false;
        const std::string& key = clip->path;
        Clip::Task& task = *clip->task;
        if (task.ok && !task.pcm.samples.empty()) {
            ALuint buffer = 0;
            alGenBuffers(1, &buffer);
            alBufferData(buffer, Format(task.pcm.channels), task.pcm.samples.data(), ALsizei(task.pcm.samples.size() * 2), task.pcm.rate);
            if (alGetError() == AL_NO_ERROR) {
                clip->buffer = buffer;
                clip->bytes = task.pcm.samples.size() * 2;
                clip->state = Clip::State::Ready;
                clipBytes_ += clip->bytes;
            } else {
                alDeleteBuffers(1, &buffer);
                clip->state = Clip::State::Failed;
                core::LogWarning("audio: {}: OpenAL refused its samples", key);
            }
        } else {
            clip->state = Clip::State::Failed; // a file of no samples plays nothing, quietly
            if (!task.ok) core::LogWarning("audio: {}: {}", key, task.error);
        }
        clip->task.reset(); // the samples are OpenAL's now
        return true;
    });

    // Sounds waiting for their clip: started, or dropped when too late (a loop waits).
    std::erase_if(pending_, [&](const Pending& p) {
        const auto it = clips_.find(p.key);
        if (it == clips_.end() || it->second->state == Clip::State::Failed) return true;
        if (it->second->state == Clip::State::Ready) {
            Start(p, *it->second);
            return true;
        }
        return p.loop == 0 && now_ - p.asked > kLateSeconds;
    });

    // The positional sounds playing: asked again every kOcclusionRefresh, their muffle eased toward the answer (a fifth of
    // a second to it), the room's echo eased toward what was set.
    if (efx_) {
        const bool ask = occluded && now_ - occlusionAt_ >= kOcclusionRefresh;
        if (ask) occlusionAt_ = now_;
        const float ease = std::min(1.0f, float(dt) * 5.0f);
        for (Voice& v : voices_) {
            if (!v.busy || !v.positional) continue;
            if (ask) v.target = std::clamp(occluded(listener_, v.position), 0.0f, 1.0f);
            else if (!occluded) v.target = 0.0f;
            if (std::abs(v.target - v.muffle) > 0.005f) Muffle(v, v.muffle + (v.target - v.muffle) * ease);
        }
    }
    // The sounds at a place as loud as the listener's distance makes them now (it moves).
    for (const Voice& v : voices_) {
        if (v.busy && v.positional) alSourcef(Id(v.source), AL_GAIN, Audible(v));
    }
    if (efx_) {
        if (reverbSlot_ != 0 && now_ - reverbAt_ >= 0.05 &&
            (std::abs(reverbWantAmount_ - reverbAmount_) > 0.01f || std::abs(reverbWantDecay_ - reverbDecay_) > 0.02f)) {
            reverbAt_ = now_;
            const float step = std::min(1.0f, float(dt) * 4.0f + 0.05f);
            reverbAmount_ += (reverbWantAmount_ - reverbAmount_) * step;
            reverbDecay_ += (reverbWantDecay_ - reverbDecay_) * step;
            ApplyReverb();
        }
    }

    // Finished one-shots free their voice.
    for (Voice& v : voices_) {
        if (!v.busy || v.loop != 0) continue;
        ALint state = AL_STOPPED;
        alGetSourcei(Id(v.source), AL_SOURCE_STATE, &state);
        if (state == AL_STOPPED) Release(v);
    }

    UpdateStreams(dt);
    TrimClips();
}

void SoundSystem::TrimClips() {
    if (clipBytes_ <= kClipBudgetBytes) return;
    std::size_t& total = clipBytes_;
    while (total > kClipBudgetBytes) {
        // The least recently used clip no voice plays.
        Clip* victim = nullptr;
        for (auto& [key, clip] : clips_) {
            if (clip->state != Clip::State::Ready) continue;
            const bool playing = std::any_of(voices_.begin(), voices_.end(), [&](const Voice& v) { return v.busy && v.clip == clip.get(); });
            if (!playing && (victim == nullptr || clip->used < victim->used)) victim = clip.get();
        }
        if (victim == nullptr) return;
        total -= victim->bytes;
        ALuint buffer = Id(victim->buffer);
        alDeleteBuffers(1, &buffer);
        const std::string key = victim->path;
        clips_.erase(key);
    }
}

void SoundSystem::PlayMusic(std::string_view path, float fadeSeconds, bool afterFade) {
    if (!device_.IsOpen()) return;
    const std::string key = core::NormalizeAssetPath(path);
    if (key == musicPath_) return;
    musicPath_ = key;
    const float speed = 1.0f / std::max(0.05f, fadeSeconds);
    for (auto& s : streams_) {
        s->target = 0.0f;
        s->speed = speed;
    }
    if (key.empty()) return;

    auto stream = std::make_unique<Stream>();
    stream->path = key;
    stream->speed = speed;
    stream->fade = streams_.empty() ? 1.0f : 0.0f; // the first track starts at once, later ones cross-fade
    // Or, after the fade: silent until the tracks before it are gone, then at full volume.
    if (afterFade && !streams_.empty()) {
        stream->waiting = true;
        stream->fade = 1.0f;
    }
    ALuint source = 0;
    alGenSources(1, &source);
    ALuint buffers[kStreamBuffers] = {};
    alGenBuffers(kStreamBuffers, buffers);
    if (alGetError() != AL_NO_ERROR) {
        alDeleteSources(1, &source);
        alDeleteBuffers(kStreamBuffers, buffers);
        core::LogWarning("audio: cannot make the music's source");
        return;
    }
    stream->source = source;
    for (int i = 0; i < kStreamBuffers; ++i) {
        stream->buffers[std::size_t(i)] = buffers[i];
        stream->free.push_back(buffers[i]);
    }
    alSourcei(source, AL_SOURCE_RELATIVE, AL_TRUE);
    alSourcef(source, AL_ROLLOFF_FACTOR, 0.0f);
    alSourcef(source, AL_GAIN, 0.0f);

    // The file read and the first pieces decoded on a job.
    stream->task = std::make_shared<Stream::Task>();
    stream->task->want = kStreamBuffers;
    stream->task->busy.store(true, std::memory_order_relaxed);
    jobs_.Run(
        [task = stream->task, files = &files_, path = key] {
            SR_ZONE("audio: music open");
            std::optional<assets::FileData> data = files->Read(path);
            if (!data) {
                task->failed = true;
                task->error = "not in the game files";
            } else if (!task->ogg.Open(std::vector<std::byte>(data->Bytes().begin(), data->Bytes().end()), task->error)) {
                task->failed = true;
            } else {
                task->opened = true;
                task->channels = task->ogg.Channels();
                task->rate = task->ogg.Rate();
                for (int i = 0; i < task->want; ++i) {
                    std::vector<std::int16_t> piece(kStreamFrames * std::size_t(task->channels));
                    piece.resize(task->ogg.Read(piece.data(), kStreamFrames, true) * std::size_t(task->channels));
                    if (piece.empty()) break;
                    task->pieces.push_back(std::move(piece));
                }
            }
            task->busy.store(false, std::memory_order_release);
        },
        core::JobPriority::Normal, work_.get());
    streams_.push_back(std::move(stream));
}

void SoundSystem::UpdateStreams(double dt) {
    const float music = gains_[std::size_t(Channel::Music)];
    for (auto& s : streams_) {
        const ALuint source = Id(s->source);
        // A track waiting for the ones before it to fade out: silent, not started, until they are gone.
        if (s->waiting) {
            const bool before = std::any_of(streams_.begin(), streams_.end(), [&](const auto& o) { return o.get() != s.get() && !o->ended && !o->waiting; });
            if (before) {
                alSourcef(source, AL_GAIN, 0.0f);
                continue;
            }
            s->waiting = false;
        }
        // The fade.
        const float step = s->speed * float(dt);
        s->fade = s->fade < s->target ? std::min(s->target, s->fade + step) : std::max(s->target, s->fade - step);
        alSourcef(source, AL_GAIN, s->fade * music);
        if (s->target == 0.0f && s->fade == 0.0f) {
            s->ended = true;
            continue;
        }
        // Played pieces back to the free list.
        ALint processed = 0;
        alGetSourcei(source, AL_BUFFERS_PROCESSED, &processed);
        while (processed-- > 0) {
            ALuint buffer = 0;
            alSourceUnqueueBuffers(source, 1, &buffer);
            s->free.push_back(buffer);
        }
        Stream::Task& task = *s->task;
        if (task.busy.load(std::memory_order_acquire)) continue;
        if (task.failed) {
            core::LogWarning("audio: music {}: {}", s->path, task.error);
            s->ended = true;
            continue;
        }
        // Decoded pieces into free buffers, queued.
        while (!task.pieces.empty() && !s->free.empty()) {
            const std::vector<std::int16_t>& piece = task.pieces.front();
            const ALuint buffer = s->free.back();
            alBufferData(buffer, Format(task.channels), piece.data(), ALsizei(piece.size() * 2), task.rate);
            alSourceQueueBuffers(source, 1, &buffer);
            s->free.pop_back();
            task.pieces.erase(task.pieces.begin());
        }
        // Playing (again, after running dry).
        ALint state = AL_STOPPED, queued = 0;
        alGetSourcei(source, AL_SOURCE_STATE, &state);
        alGetSourcei(source, AL_BUFFERS_QUEUED, &queued);
        if (state != AL_PLAYING && queued > 0) alSourcePlay(source);
        // The next pieces for the buffers played.
        if (!s->free.empty() && task.opened) {
            task.want = int(s->free.size());
            task.busy.store(true, std::memory_order_relaxed);
            jobs_.Run(
                [t = s->task] {
                    SR_ZONE("audio: music decode");
                    for (int i = 0; i < t->want; ++i) {
                        std::vector<std::int16_t> piece(kStreamFrames * std::size_t(t->channels));
                        piece.resize(t->ogg.Read(piece.data(), kStreamFrames, true) * std::size_t(t->channels));
                        if (piece.empty()) break;
                        t->pieces.push_back(std::move(piece));
                    }
                    t->busy.store(false, std::memory_order_release);
                },
                core::JobPriority::Normal, work_.get());
        }
    }
    // Tracks faded out (or failed) go; a job still decoding for one keeps only its task alive.
    std::erase_if(streams_, [](const std::unique_ptr<Stream>& s) {
        if (!s->ended) return false;
        ALuint source = Id(s->source);
        alSourceStop(source);
        alSourcei(source, AL_BUFFER, 0);
        alDeleteSources(1, &source);
        for (const std::uint32_t b : s->buffers) {
            ALuint buffer = Id(b);
            alDeleteBuffers(1, &buffer);
        }
        return true;
    });
}

SoundSystem::Stats SoundSystem::GetStats() const {
    Stats s;
    for (const Voice& v : voices_) s.voicesBusy += v.busy ? 1 : 0;
    for (const auto& [key, clip] : clips_) {
        ++s.clips;
        s.clipBytes += clip->bytes;
        s.decoding += clip->state == Clip::State::Loading ? 1 : 0;
    }
    s.musicStreams = int(streams_.size());
    return s;
}

} // namespace sr::audio
