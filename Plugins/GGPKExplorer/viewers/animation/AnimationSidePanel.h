#pragma once

#include "../../core/GGPKExplorerSettings.h"
#include "AnimationPlayer.h"

namespace GGPKExp { namespace Animation {

// Draws the clip panel at the cursor, Width(state) wide: the caller leaves that room at the right.
// True when a setting that is saved changed (collapsed, follow, speed).
bool RenderAnimationSidePanel(AnimationPlayer& player,
                              AnimationPanelState& state,
                              float* playbackSpeed,   // the saved speed, can be null
                              float panelHeight);

// The panel's width: kCollapsedWidth, or state.width within the two limits below.
float Width(const AnimationPanelState& state);

inline constexpr float kCollapsedWidth = 20.0f;
inline constexpr float kMinWidth       = 180.0f;
inline constexpr float kMaxWidth       = 800.0f;

}} // namespace GGPKExp::Animation
