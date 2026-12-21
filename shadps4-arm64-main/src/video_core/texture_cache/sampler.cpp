// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdlib>
#include "common/elf_info.h" // stardust: game serial, for the anisotropy floor below
#include "common/logging/log.h"
#include "video_core/renderer_vulkan/liverpool_to_vk.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/texture_cache/sampler.h"

namespace VideoCore {

Sampler::Sampler(const Vulkan::Instance& instance, const AmdGpu::Sampler& sampler,
                 const AmdGpu::BorderColorBuffer border_color_base) {
    using namespace Vulkan;
    const bool anisotropy_asked = instance.IsAnisotropicFilteringSupported() &&
                                  (AmdGpu::IsAnisoFilter(sampler.xy_mag_filter) ||
                                   AmdGpu::IsAnisoFilter(sampler.xy_min_filter));
    // SHADPS4_MAX_ANISO=<n>: no more than n samples along a texture seen at a slant, whatever
    // the title asks for (a measuring aid: what that filtering costs).
    static const float aniso_cap = [] {
        const char* value = std::getenv("SHADPS4_MAX_ANISO");
        return value != nullptr ? std::max(1.0f, static_cast<float>(std::atof(value))) : 16.0f;
    }();
    // stardust: Super Stardust (CUSA05951) asks for anisotropic filtering on few of its
    // samplers; the mipmapped ones it leaves bilinear or point get this floor instead, so
    // textures seen at a slant stay sharp in the headset. SHADPS4_STARDUST_ANISO=<n> sets it
    // (0 turns it off); the other titles are not touched.
    static const float stardust_aniso_floor = [] {
        if (Common::ElfInfo::Instance().GameSerial() != "CUSA05951") {
            return 0.0f;
        }
        const char* value = std::getenv("SHADPS4_STARDUST_ANISO");
        return value != nullptr ? std::clamp(static_cast<float>(std::atof(value)), 0.0f, 16.0f)
                                : 8.0f;
    }();
    const bool stardust_floor = !anisotropy_asked && stardust_aniso_floor >= 1.0f &&
                                sampler.mip_filter != AmdGpu::MipFilter::None &&
                                instance.IsAnisotropicFilteringSupported();
    const bool anisotropy_enable = anisotropy_asked || stardust_floor;
    const float max_anisotropy =
        anisotropy_asked
            ? std::clamp(sampler.MaxAniso(), 1.0f,
                         std::min(instance.MaxSamplerAnisotropy(), aniso_cap))
            : stardust_floor ? std::clamp(stardust_aniso_floor, 1.0f,
                                          std::min(instance.MaxSamplerAnisotropy(), aniso_cap))
                             : 1.0f;
    if (anisotropy_asked) {
        // Which ratios a title asks for, the first few times each.
        static std::array<std::atomic<u32>, 17> seen{};
        const u32 ratio = std::clamp(static_cast<u32>(sampler.MaxAniso()), 1u, 16u);
        if (const u32 count = ++seen[ratio]; count <= 3) {
            LOG_INFO(Render_Vulkan, "A sampler with anisotropic filtering up to {}x (given {}x)",
                     ratio, max_anisotropy);
        }
    }
    if (stardust_floor) {
        // stardust: the first few such samplers, to show the floor is in use.
        static std::atomic<u32> floored{};
        if (const u32 count = ++floored; count <= 3) {
            LOG_INFO(Core, "stardust: a mipmapped sampler gets anisotropic filtering {}x (floor)",
                     max_anisotropy);
        }
    }
    auto border_color = LiverpoolToVK::BorderColor(sampler.border_color_type);
    if (border_color == vk::BorderColor::eFloatCustomEXT &&
        !instance.IsCustomBorderColorSupported()) {
        LOG_WARNING(Render_Vulkan, "Custom border color is not supported, falling back to black");
        border_color = vk::BorderColor::eFloatOpaqueBlack;
    }

    const auto custom_color = [&]() -> std::optional<vk::SamplerCustomBorderColorCreateInfoEXT> {
        if (border_color == vk::BorderColor::eFloatCustomEXT) {
            const auto border_color_index = sampler.border_color_ptr.Value();
            const auto border_color_buffer = border_color_base.Address<std::array<float, 4>*>();
            const auto custom_border_color_array = border_color_buffer[border_color_index];

            const vk::SamplerCustomBorderColorCreateInfoEXT ret{
                .customBorderColor =
                    vk::ClearColorValue{
                        .float32 = custom_border_color_array,
                    },
                .format = vk::Format::eR32G32B32A32Sfloat,
            };
            return ret;
        } else {
            return std::nullopt;
        }
    }();

    const vk::SamplerCreateInfo sampler_ci = {
        .pNext = custom_color ? &*custom_color : nullptr,
        .magFilter = LiverpoolToVK::Filter(sampler.xy_mag_filter),
        .minFilter = LiverpoolToVK::Filter(sampler.xy_min_filter),
        .mipmapMode = LiverpoolToVK::MipFilter(sampler.mip_filter),
        .addressModeU = LiverpoolToVK::ClampMode(sampler.clamp_x),
        .addressModeV = LiverpoolToVK::ClampMode(sampler.clamp_y),
        .addressModeW = LiverpoolToVK::ClampMode(sampler.clamp_z),
        .mipLodBias = std::min(sampler.LodBias(), instance.MaxSamplerLodBias()),
        .anisotropyEnable = anisotropy_enable,
        .maxAnisotropy = max_anisotropy,
        .compareEnable = sampler.depth_compare_func != AmdGpu::DepthCompare::Never,
        .compareOp = LiverpoolToVK::DepthCompare(sampler.depth_compare_func),
        .minLod = sampler.MinLod(),
        .maxLod = sampler.MaxLod(),
        .borderColor = border_color,
        .unnormalizedCoordinates = false, // Handled in shader due to Vulkan limitations.
    };
    auto [sampler_result, smplr] = instance.GetDevice().createSamplerUnique(sampler_ci);
    ASSERT_MSG(sampler_result == vk::Result::eSuccess, "Failed to create sampler: {}",
               vk::to_string(sampler_result));
    handle = std::move(smplr);
}

Sampler::~Sampler() = default;

} // namespace VideoCore
