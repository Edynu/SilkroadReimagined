#include "audio/SoundSpace.h"

#include <algorithm>
#include <cmath>
#include <format>
#include <vector>

#include <glm/glm.hpp>
#include <stb_image_write.h>

#include "audio/GameAudio.h"
#include "frame/FrameSnapshot.h"
#include "screens/Screen.h"
#include "sr/core/Log.h"

namespace sr::client {

void SoundSpace::Request(SceneView& scene, bool on, const glm::vec3* head) {
    scene.audioCube = false;
#ifdef SR_AUDIO_OCCLUSION
    if (!on || head == nullptr) return;
    scene.audioCube = true;
    scene.audioEye = {head->x, head->y, head->z};
#else
    (void)on, (void)head;
#endif
}

void SoundSpace::Listen(ScreenContext& context, GameAudio& audio, bool on, Ground ground) {
#ifdef SR_AUDIO_OCCLUSION
    ground_ = std::move(ground);
    // The muffled sounds (ours, experimental): the render thread's depth cube round the head (the static world's
    // objects, read back a few frames late) and the terrain's heights along the way, asked when a sound starts
    // (Occlusion).
    if (on && context.feedback != nullptr) {
        // A new cube only (ten a second): the latest stays in the channel between them.
        if (std::shared_ptr<const AudioCube> cube = context.feedback->LatestAudioCube(); cube && cube != cube_) {
            dump_ = context.config.GetString("audio-cube-dump", "");
            // The room's echo from the cube: how many directions round the head (every fourth texel of the five faces
            // but the one below) meet the world within 800, and how far they meet it. The open: next to none; a street
            // between houses: some; a hall or a dungeon's corridor: much, longer the farther its walls.
            int hits = 0, samples = 0;
            double far = 0.0;
            constexpr int F = AudioCube::kFace;
            for (int face = 0; face < 6; ++face) {
                if (face == 3) continue; // below: the ground is always there
                for (int y = 2; y < F; y += 4) {
                    for (int x = 2; x < F; x += 4) {
                        ++samples;
                        const float d = cube->depth[std::size_t((face / 3) * F + y) * AudioCube::kWidth + std::size_t((face % 3) * F + x)];
                        if (d >= 0.9999f) continue;
                        const float z = cube->nearZ * cube->farZ / (cube->farZ - d * (cube->farZ - cube->nearZ));
                        if (z > 800.0f) continue;
                        ++hits;
                        far += z;
                    }
                }
            }
            const float enclosed = samples > 0 ? float(hits) / float(samples) : 0.0f;
            const float meanDistance = hits > 0 ? float(far / hits) : 0.0f;
            const float amount = glm::smoothstep(0.3f, 0.85f, enclosed);
            // Longer the farther its walls and the more wholly closed (a cave's corridor about 2 s, a big hall about 3).
            const float decay = std::clamp(0.6f + meanDistance / 120.0f + enclosed, 0.4f, 4.0f);
            audio.SetReverb(amount, decay);
            if (context.time - toldRoom_ > 5.0) {
                toldRoom_ = context.time;
                core::LogInfo("audio: the room: {:.0f} % enclosed, {:.0f} away: echo {:.2f}, {:.1f} s", enclosed * 100.0f, meanDistance, amount, decay);
            }
            cube_ = std::move(cube);
        }
    }
    if (on != audio.Occluding()) {
        if (!on) {
            Off(audio);
        } else {
            audio.SetOcclusion([this](glm::vec3 ear, glm::vec3 at) { return Occlusion(ear, at); });
            audio.SetModern(true); // the modern sound's voices
        }
    }
#else
    (void)context, (void)audio, (void)on, (void)ground;
#endif
}

void SoundSpace::Off(GameAudio& audio) {
    audio.SetOcclusion(nullptr);
    audio.SetReverb(0.0f, 1.0f);
    audio.SetModern(false);
    cube_.reset();
}

float SoundSpace::Occlusion(glm::vec3 ear, glm::vec3 at) const {
#ifdef SR_AUDIO_OCCLUSION
    // From the head (the cube's eye; the camera's `ear` only without a cube) to the sound a little off the ground (its
    // body's height, not its feet).
    if (cube_) ear = cube_->eye;
    const glm::vec3 to = at + glm::vec3(0.0f, 10.0f, 0.0f);
    if (glm::length(to - ear) < 20.0f) return 0.0f;
    float muffle = 0.0f;
    // The cube: the face the sound is seen in, its texel and the 3 x 3 round it; a texel whose surface stands nearer than
    // the sound (by 15) is a share of the way blocked.
    const auto faceOf = [](glm::vec3 rel) {
        const glm::vec3 a = glm::abs(rel);
        return a.x >= a.y && a.x >= a.z ? (rel.x > 0 ? 0 : 1) : a.y >= a.z ? (rel.y > 0 ? 2 : 3) : (rel.z > 0 ? 4 : 5);
    };
    if (const AudioCube* cube = cube_.get(); cube != nullptr && cube->depth.size() == std::size_t(AudioCube::kWidth) * AudioCube::kHeight) {
        const int face = faceOf(to - cube->eye);
        const glm::vec4 clip = cube->viewProj[std::size_t(face)] * glm::vec4(to, 1.0f);
        if (clip.w > 0.0f) {
            const float soundDepth = clip.w;
            constexpr int F = AudioCube::kFace;
            const int tx = std::clamp(int((clip.x / clip.w * 0.5f + 0.5f) * float(F)), 0, F - 1);
            const int ty = std::clamp(int((clip.y / clip.w * 0.5f + 0.5f) * float(F)), 0, F - 1);
            const float n = cube->nearZ, f = cube->farZ;
            int blocked = 0;
            for (int dy = -1; dy <= 1; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int x = std::clamp(tx + dx, 0, F - 1), y = std::clamp(ty + dy, 0, F - 1);
                    const float d = cube->depth[std::size_t((face / 3) * F + y) * AudioCube::kWidth + std::size_t((face % 3) * F + x)];
                    if (d >= 0.9999f) continue; // nothing there
                    const float z = n * f / (f - d * (f - n));
                    if (z < soundDepth - 15.0f) ++blocked;
                }
            }
            muffle = float(blocked) / 9.0f;
        }
    }
    // The terrain (a hill between): its heights at eight points along the way.
    if (muffle < 1.0f && ground_) {
        for (int i = 1; i <= 8; ++i) {
            const glm::vec3 p = ear + (to - ear) * (float(i) / 9.0f);
            if (float g = 0.0f; ground_(p, g) && p.y < g - 5.0f) {
                muffle = 1.0f;
                break;
            }
        }
    }
    if (muffle > 0.0f && told_ < 20) {
        ++told_;
        core::LogInfo("audio: a sound {:.0f} away muffled {:.0f} % (cube of frame {}; eye {:.0f},{:.0f},{:.0f}, sound {:.0f},{:.0f},{:.0f})",
                      glm::length(to - ear), muffle * 100.0f, cube_ ? cube_->frame : 0, ear.x, ear.y, ear.z, to.x, to.y, to.z);
        // --audio-cube-dump FILE: the first three muffling cubes as pictures (FILE_1.png ..; near white, far dark, nothing
        // black; the sound's texel red).
        if (const AudioCube* cube = cube_.get(); cube != nullptr && !dump_.empty() && told_ <= 3) {
            std::vector<std::uint8_t> rgba(cube->depth.size() * 4, 255);
            for (std::size_t i = 0; i < cube->depth.size(); ++i) {
                const float d = cube->depth[i];
                const float z = d >= 0.9999f ? cube->farZ : cube->nearZ * cube->farZ / (cube->farZ - d * (cube->farZ - cube->nearZ));
                const auto g = std::uint8_t(d >= 0.9999f ? 0.0f : 255.0f * (1.0f - std::clamp(z / 600.0f, 0.0f, 0.9f)));
                rgba[i * 4] = rgba[i * 4 + 1] = rgba[i * 4 + 2] = g;
            }
            const int face = faceOf(to - cube->eye);
            const glm::vec4 clip = cube->viewProj[std::size_t(face)] * glm::vec4(to, 1.0f);
            if (clip.w > 0.0f) {
                constexpr int F = AudioCube::kFace;
                const int tx = std::clamp(int((clip.x / clip.w * 0.5f + 0.5f) * float(F)), 0, F - 1);
                const int ty = std::clamp(int((clip.y / clip.w * 0.5f + 0.5f) * float(F)), 0, F - 1);
                const std::size_t texel = (std::size_t((face / 3) * F + ty) * AudioCube::kWidth + std::size_t((face % 3) * F + tx)) * 4;
                rgba[texel] = 255, rgba[texel + 1] = 0, rgba[texel + 2] = 0;
            }
            const std::string path = std::format("{}_{}.png", dump_, told_);
            stbi_write_png(path.c_str(), AudioCube::kWidth, AudioCube::kHeight, 4, rgba.data(), AudioCube::kWidth * 4);
        }
    }
    return muffle;
#else
    (void)ear, (void)at;
    return 0.0f;
#endif
}

} // namespace sr::client
