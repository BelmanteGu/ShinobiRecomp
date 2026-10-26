// The scene stage (nvn_aa.cpp): FXAA 3.11 and FSR 1 on the game's 3D scene, before the interface is drawn over it.
#pragma once

#include <string>

#include "nvn_vk.h"

namespace nx::nvn {

// While set, a draw that samples `texture` reads `view` (in `layout`) instead (build_sets, nvn_sets.cpp).
struct SampledOverride {
    uint64_t texture = 0;
    VkImageView view = VK_NULL_HANDLE;
    VkImageLayout layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
};
extern SampledOverride g_sampled_override;

bool scene_aa_on();  // NX_FXAA or NX_FSR asked for, and the stage did not fail
// At a draw whose textures are gathered and whose pass has not begun: when it is the scene's blit into the window
// texture, runs the stage (ending an open pass) and sets g_sampled_override. True when it did.
bool scene_aa_apply(VkCommandBuffer cb, const Targets& t, const std::string& fs_hash);
void scene_aa_clear();  // after the draw's sets are built

}  // namespace nx::nvn
