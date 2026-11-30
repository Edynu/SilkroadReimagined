#pragma once

// The Beta page's sound in space (ours, experimental; SR_AUDIO_OCCLUSION): the render thread's depth cube round the
// listener's head (SceneView::audioCube, read back as FeedbackChannel::LatestAudioCube) gives the room's echo and,
// with the terrain's heights along the way, how much of the world stands between the head and a sound (its muffle).
// The game screen's (the player's head) and the world screen's crowd (the ground under the camera).

#include <functional>
#include <memory>
#include <string>

#include <glm/vec3.hpp>

#include "frame/FrameStats.h"

namespace sr::client {

class GameAudio;
struct ScreenContext;
struct SceneView;

class SoundSpace {
public:
    // The terrain's height at an origin-relative place (false: none known there).
    using Ground = std::function<bool(glm::vec3 at, float& ground)>;

    // The cube asked of the render thread for this frame, round `head` (null or `on` false: none).
    static void Request(SceneView& scene, bool on, const glm::vec3* head);
    // Each frame on the game thread, after Request: the newest cube taken (the room's echo from it), and the muffle test
    // handed to the audio while `on`, taken back when off. `ground` answers the terrain between.
    void Listen(ScreenContext& context, GameAudio& audio, bool on, Ground ground);
    // Off: the test taken back and no echo (a screen's Exit).
    void Off(GameAudio& audio);
    // 0 nothing between .. 1 wholly.
    float Occlusion(glm::vec3 ear, glm::vec3 at) const;

private:
    std::shared_ptr<const AudioCube> cube_;
    Ground ground_;
    std::string dump_;          // --audio-cube-dump: the first muffling cubes' pictures
    double toldRoom_ = -100.0;  // the room's line in the log, every 5 s
    mutable int told_ = 0;      // muffled sounds told in the log (the first 20)
};

} // namespace sr::client
