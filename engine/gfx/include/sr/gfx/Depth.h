#pragma once

// The scene's depth (ours): reversed, 1 at the near plane and 0 at the far, in a 32-bit float buffer. A float keeps its
// precision near zero, so the far away is as finely resolved as the near: a window's quad a few hundredths in front of
// its wall stays in front of it at a thousand units (the standard 0..1 range rounds such gaps away from a few hundred
// on: the windows of Constantinople's houses flickered through their walls as the camera moved).
//
// Every view the scene renderer draws in perspective uses it (the camera, the water's reflection, the metal probe's
// cube): their pipelines set rhi::GraphicsPipelineDesc::reversedDepth and their passes clear to kFarDepth. The shadow
// maps and the audio cubes keep the standard range, and so does what the game compares with the scene's depth only
// through these (the names' depth, the click's probe): they project with ScenePerspective too.

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>

namespace sr::gfx {

inline constexpr float kNearDepth = 1.0f;
inline constexpr float kFarDepth = 0.0f; // the scene depth's clear, the sky's

// Direct3D's left-handed perspective (GLM is configured so), its depth reversed: the near and far planes swapped.
inline glm::mat4 ScenePerspective(float fovY, float aspect, float nearZ, float farZ) {
    return glm::perspective(fovY, aspect, farZ, nearZ);
}

} // namespace sr::gfx
