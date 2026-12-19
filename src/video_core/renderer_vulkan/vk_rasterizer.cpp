#include "mm3d/effect_capture.h"
// Copyright 2023-2026 Citra Emulator Project / Azahar Emulator Project
// Licensed under GPLv3 or any later version
// Refer to the LICENSE.txt file included.

#include <cmath>
#include "common/alignment.h"
#include "common/checked.h"
#include "common/data_cache.h"
#include "common/diagnostics.h"
#include "common/hitch_tracker.h"
#include "common/literals.h"
#include "common/logging/log.h"
#include "common/math_util.h"
#include "common/microprofile.h"
#include "common/settings.h"
#include "common/trace_markers.h"
#include "core/core.h"
#include "core/loader/loader.h"
#include "core/memory.h"
#include "video_core/frame_state_dump.h"
#include "video_core/pica/pica_core.h"
#include "video_core/pica/vertex_loader.h"
#include "video_core/renderer_vulkan/pica_to_vk.h"
#include "video_core/renderer_vulkan/renderer_vulkan.h"
#include "video_core/renderer_vulkan/vk_clear_substitution.h"
#include "video_core/renderer_vulkan/vk_depth_first.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_rasterizer.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"
#include "video_core/renderer_vulkan/vk_shader_timing.h"
#include "video_core/shader/generator/pica_fs_config.h"
#include "video_core/texture/texture_decode.h"

#ifdef ENABLE_MM3D_PRESENTATION
#include "mm3d/hud_texture_sampling.h"
#include "mm3d/diagnostics.h"
#include "mm3d/cpu_interpolation.h"
#include "mm3d/glare_interpolation.h"
#include "mm3d/ripple_interpolation.h"
#include "mm3d/splash_interpolation.h"
#include "mm3d/input_latency.h"
#include "mm3d/interpolation_performance.h"
#include "mm3d/memory_policy.h"
#include "mm3d/screen_shrink.h"
#include "mm3d/link_pose_capture.h"
#include "mm3d/bloom_sampling.h"
#include "mm3d/prompt_layer.h"
#include "mm3d/minimap.h"
#include "mm3d/notebook.h"
#include "mm3d/draw_probe.h"
#include "mm3d/texture_picker.h"
#include "mm3d/trace.h"
#include "mm3d/camera_live.h"
#include <chrono>
#include "mm3d/widescreen.h"
#include "mm3d/widescreen_probe.h"
#endif

namespace Vulkan {

namespace {

MICROPROFILE_DEFINE(Vulkan_VS, "Vulkan", "Vertex Shader Setup", MP_RGB(192, 128, 128));
MICROPROFILE_DEFINE(Vulkan_GS, "Vulkan", "Geometry Shader Setup", MP_RGB(128, 192, 128));
MICROPROFILE_DEFINE(Vulkan_Drawing, "Vulkan", "Drawing", MP_RGB(128, 128, 192));

using TriangleTopology = Pica::PipelineRegs::TriangleTopology;
using VideoCore::SurfaceType;

using namespace Common::Literals;
using namespace Pica::Shader::Generator;

constexpr u64 STREAM_BUFFER_SIZE = 64_MiB;
constexpr u64 UNIFORM_BUFFER_SIZE = 8_MiB;
constexpr u64 TEXTURE_BUFFER_SIZE = 2_MiB;

constexpr vk::BufferUsageFlags BUFFER_USAGE =
    vk::BufferUsageFlagBits::eVertexBuffer | vk::BufferUsageFlagBits::eIndexBuffer;

/// How many states of draws are kept (DrawSite), each in the one slot its hash comes to.
constexpr u32 DRAW_SITE_BITS = DrawSite::SITE_BITS;

/// The emulated memory for the host GPU to use where it is
[[nodiscard]] std::span<u8> PoolForGpu(Memory::MemorySystem& memory) {
    return memory.GetHostPool();
}

[[nodiscard]] u64 TextureBufferSize(const Instance& instance) {
    // Use the smallest texel size from the texel views
    // which corresponds to eR32G32Sfloat
    const u64 max_size = instance.MaxTexelBufferElements() * 8;
    return std::min(max_size, TEXTURE_BUFFER_SIZE);
}

} // Anonymous namespace

RasterizerVulkan::RasterizerVulkan(Memory::MemorySystem& memory, Pica::PicaCore& pica,
                                   VideoCore::CustomTexManager& custom_tex_manager,
                                   VideoCore::RendererBase& renderer,
                                   Frontend::EmuWindow& emu_window, const Instance& instance,
                                   Scheduler& scheduler, RenderManager& renderpass_cache,
                                   DescriptorUpdateQueue& update_queue_, u32 image_count)
    : RasterizerAccelerated{memory, pica}, instance{instance}, scheduler{scheduler},
      renderpass_cache{renderpass_cache}, update_queue{update_queue_},
      pipeline_cache{instance, scheduler, renderpass_cache, update_queue},
      runtime{instance, scheduler, renderpass_cache, update_queue, image_count},
      res_cache{memory, custom_tex_manager, runtime, regs, renderer},
      stream_buffer{instance, scheduler, BUFFER_USAGE,
#ifdef ENABLE_MM3D_PRESENTATION
                    MM3D::MemoryPolicy::StreamBufferBytes()
#else
                    STREAM_BUFFER_SIZE
#endif
      },
      uniform_buffer{instance, scheduler, vk::BufferUsageFlagBits::eUniformBuffer,
                     UNIFORM_BUFFER_SIZE},
      texture_buffer{instance, scheduler, vk::BufferUsageFlagBits::eUniformTexelBuffer,
                     TextureBufferSize(instance)},
      texture_lf_buffer{instance, scheduler, vk::BufferUsageFlagBits::eUniformTexelBuffer,
                        TextureBufferSize(instance)},
      guest_memory{instance, PoolForGpu(memory)},
      in_place_data{
          [this](PAddr addr, u32 size, bool watch) {
              this->memory.RasterizerMarkRegionWatched(addr, size, watch);
          },
          [this](PAddr addr, u32 size) {
              // A page is read in place from now on. Where the GPU does not see through the
              // processor's cache, what the cache holds of the page goes to memory first.
              if (guest_memory.IsCoherent()) {
                  return;
              }
              if (const u8* const data = this->memory.GetPhysicalPointer(addr)) {
                  Common::WriteOutDataCache(data, size);
              }
          },
          (Common::TraceMarkers::Experiments2() & Common::TraceMarkers::MeasureVertexData) != 0},
      watch_data{(Common::TraceMarkers::Experiments2() & Common::TraceMarkers::MeasureVertexData) !=
                 0},
      async_shaders{Settings::values.async_shader_compilation.GetValue()} {
    // (Which screen a picture is for is told by the display buffer it is copied into)
    res_cache.SetScreenBuffers(pica.regs.framebuffer_config);

#ifdef ENABLE_MM3D_PRESENTATION
    ResetPause();
    MM3D::PauseCapture::backend.store(this);
#endif
    vertex_buffers.fill(stream_buffer.Handle());
    // What the cache writes back into the emulated memory may be vertex or index data that a
    // draw still on its way through the GPU reads there: a game can bring such data to where
    // it draws from with a GPU copy, which lands in a surface first
    res_cache.SetGuestWriteCallback(
        [this](PAddr addr, u32 size) { WaitForDataInPlace(addr, size); });

    // Query uniform buffer alignment.
    uniform_buffer_alignment = instance.UniformMinAlignment();
    uniform_size_aligned_vs_pica =
        Common::AlignUp<u32>(sizeof(VSPicaUniformData), uniform_buffer_alignment);
    uniform_size_aligned_vs = Common::AlignUp<u32>(sizeof(VSUniformData), uniform_buffer_alignment);
    constexpr u32 fs_size=sizeof(FSUniformData)
#ifdef ENABLE_MM3D_PRESENTATION
        +sizeof(MM3D::Atlas::Uniforms)
#endif
        ;
    uniform_size_aligned_fs = Common::AlignUp<u32>(fs_size, uniform_buffer_alignment);

    // Define vertex layout for software shaders
    MakeSoftwareVertexLayout();
    pipeline_info.state.vertex_layout = software_layout;

    const vk::Device device = instance.GetDevice();
    texture_lf_view = device.createBufferViewUnique({
        .buffer = texture_lf_buffer.Handle(),
        .format = vk::Format::eR32G32Sfloat,
        .offset = 0,
        .range = VK_WHOLE_SIZE,
    });
    texture_rg_view = device.createBufferViewUnique({
        .buffer = texture_buffer.Handle(),
        .format = vk::Format::eR32G32Sfloat,
        .offset = 0,
        .range = VK_WHOLE_SIZE,
    });
    texture_rgba_view = device.createBufferViewUnique({
        .buffer = texture_buffer.Handle(),
        .format = vk::Format::eR32G32B32A32Sfloat,
        .offset = 0,
        .range = VK_WHOLE_SIZE,
    });

    scheduler.RegisterOnSubmit([this, &renderpass_cache] {
        renderpass_cache.EndRendering();
        if (watch_data) {
            data_watch.OnSubmit();
        }
    });
    depth_first = std::make_unique<DepthFirst>();
    // (Why from that version on, and only with that driver: the note at DepthFirst)
    depth_first_by_default = instance.OwnDriverVersion() >= 21;
    LOG_INFO(Render_Vulkan, "Depth drawn first by default: {} (the app's own driver: {})",
             depth_first_by_default ? "yes" : "no",
             instance.OwnDriverVersion() != 0 ? fmt::format("v{}", instance.OwnDriverVersion())
                                              : std::string{"not in use"});
    LOG_INFO(Render_Vulkan, "A target that draws read at their own pixel: {}",
             instance.OwnPixelReadsByPrimitive()
                 ? "always from its second image (the driver draws a pass that reads what it "
                   "writes one primitive at a time)"
                 : "from the framebuffer where its second image would have to copy");
    renderpass_cache.SetBeforePassEnds([this] { PassEnds(); });

    // The stand-in fragment shader, where it is asked for: as it comes, where the GPU can shade
    // it coarsely for the frames it is used, which then cost about what the game's own shaders
    // do (shaded pixel by pixel it takes several times as long, and is for whoever asks). It
    // is drawn with only where shaders are compiled in the background (waited for, there is
    // nothing to stand in for) and where the driver puts a pipeline together from stages built
    // one by one, asked whether it can without compiling: with any other a pipeline of the
    // stand-in would be as long in coming as the draw's own.
    const u32 stand_in_switches = Common::TraceMarkers::Experiments5();
    const Settings::StandInShaders stand_in_setting =
        (stand_in_switches & Common::TraceMarkers::NoStandInShaders) != 0
            ? Settings::StandInShaders::Off
        : (stand_in_switches & Common::TraceMarkers::StandInShaders) != 0
            ? Settings::StandInShaders::On
            : Settings::values.stand_in_shaders.GetValue();
    const bool stand_in_wanted = stand_in_setting == Settings::StandInShaders::On ||
                                 stand_in_setting == Settings::StandInShaders::Auto;
    const bool stand_in_fast =
        instance.MaxShadingRateLog2() == 0 &&
        (stand_in_switches & Common::TraceMarkers::StandInAtFullRate) == 0;
    if (stand_in_wanted && async_shaders && instance.IsGraphicsPipelineLibrarySupported() &&
        instance.IsPipelineCreationCacheControlSupported()) {
        stand_in = std::make_unique<StandIn>(instance, stand_in_fast);
        stand_in_profile.has_custom_border_color = instance.IsCustomBorderColorSupported();
        stand_in_profile.has_blend_minmax_factor = false;
        stand_in_profile.has_logic_op = !instance.NeedsLogicOpEmulation();
        stand_in_profile.is_vulkan = true;
        uniform_size_aligned_stand_in =
            Common::AlignUp<u32>(sizeof(StandInUniformData), uniform_buffer_alignment);
        // (Before the set of every draw, which stays the one acquired last)
        stand_in_buffer_set = pipeline_cache.Acquire(DescriptorHeapType::Buffer);
        update_queue.AddBuffer(stand_in_buffer_set, 0, uniform_buffer.Handle(), 0,
                               sizeof(VSPicaUniformData));
        update_queue.AddBuffer(stand_in_buffer_set, 1, uniform_buffer.Handle(), 0,
                               sizeof(VSUniformData));
        update_queue.AddBuffer(stand_in_buffer_set, 2, uniform_buffer.Handle(), 0,
                               sizeof(StandInUniformData));
        update_queue.AddTexelBuffer(stand_in_buffer_set, 3, *texture_lf_view);
        update_queue.AddTexelBuffer(stand_in_buffer_set, 4, *texture_rg_view);
        update_queue.AddTexelBuffer(stand_in_buffer_set, 5, *texture_rgba_view);
    }
    LOG_INFO(Render_Vulkan, "Stand-in fragment shader: {} (setting {}, the GPU shades up to {}x{})",
             stand_in          ? (stand_in->IsFast() ? "in use (fast-lit full-TEV)" : "in use")
             : stand_in_wanted ? "asked for, not possible here"
                               : "off",
             static_cast<u32>(stand_in_setting), 1u << instance.MaxShadingRateLog2(),
             1u << instance.MaxShadingRateLog2());

    // Prepare the static buffer descriptor set.
    const auto buffer_set = pipeline_cache.Acquire(DescriptorHeapType::Buffer);
    update_queue.AddBuffer(buffer_set, 0, uniform_buffer.Handle(), 0, sizeof(VSPicaUniformData));
    update_queue.AddBuffer(buffer_set, 1, uniform_buffer.Handle(), 0, sizeof(VSUniformData));
    update_queue.AddBuffer(buffer_set, 2, uniform_buffer.Handle(), 0, fs_size);
    update_queue.AddTexelBuffer(buffer_set, 3, *texture_lf_view);
    update_queue.AddTexelBuffer(buffer_set, 4, *texture_rg_view);
    update_queue.AddTexelBuffer(buffer_set, 5, *texture_rgba_view);

    const auto texture_set = pipeline_cache.Acquire(DescriptorHeapType::Texture);
    Surface& null_surface = res_cache.GetSurface(VideoCore::NULL_SURFACE_ID);
    Sampler& null_sampler = res_cache.GetSampler(VideoCore::NULL_SAMPLER_ID);

    const vk::ImageView null_surface_view =
        instance.IsNullDescriptorSupported() ? vk::ImageView{} : null_surface.ImageView();
    const vk::ImageView null_surface_storage_view =
        instance.IsNullDescriptorSupported() ? vk::ImageView{} : null_surface.StorageView();

    // Prepare texture and utility descriptor sets.
    for (u32 i = 0; i < 4; i++) {
        update_queue.AddImageSampler(texture_set, i, 0, null_surface_view, null_sampler.Handle());
    }

    const auto utility_set = pipeline_cache.Acquire(DescriptorHeapType::Utility);
    update_queue.AddStorageImage(utility_set, 0, null_surface_storage_view);
    update_queue.AddImageSampler(utility_set, 1, 0, null_surface_view, null_sampler.Handle());
    update_queue.Flush();
}

#ifdef ENABLE_MM3D_PRESENTATION
void RasterizerVulkan::UpdateVisibilityDepth() {
    using namespace MM3D::GlareDepth;
    ++visibility_frame;
    const auto requests = mailbox.Advance();
    if (!requests.count && std::none_of(visibility_downloads.begin(), visibility_downloads.end(),
                                       [](auto& tile){ return tile.base != 0; })) return;
    const u64 completed = runtime.GetResourceFreeTick();
    for (auto& tile : visibility_downloads) {
        if (!tile.base || tile.tick > completed) continue;
        const u64 age = visibility_frame - tile.submitted;
        if (age <= 4 && tile.generation == runtime.DownloadGeneration()) {
            runtime.InvalidateStaging(tile.staging);
            Tile bytes{};
            VideoCore::EncodeTexture(tile.info, tile.base, tile.base + TileBytes,
                                     tile.staging.mapped, bytes, tile.convert);
            mailbox.Publish(tile.base, bytes, age);
        }
        tile.base = 0;
    }
    if (requests.count && visibility_frame % 120 == 0) {
        LOG_INFO(Render_Vulkan, "Visibility tiles: {} requested", requests.count);
    }
    for (size_t i = 0; i < requests.count; ++i) {
        const u32 base = requests.bases[i];
        if (std::any_of(visibility_downloads.begin(), visibility_downloads.end(),
                        [base](auto& t){return t.base == base;})) continue;
        auto free = std::find_if(visibility_downloads.begin(), visibility_downloads.end(),
                                 [](auto& t){return !t.base;});
        if (free == visibility_downloads.end()) break;
        // The visibility buffer can already have been transferred into guest VRAM.
        // At the decoder's frame boundary, take the same ordered snapshot used for
        // texture reads. Never wait on the game thread for a clean tile.
        if (!res_cache.HoldsNewer(base, TileBytes)) {
            memory.NoteGpuReference(base, TileBytes, Memory::GpuReference::Texture);
            if (const auto* source = memory.GpuRead(base, TileBytes)) {
                Tile bytes;
                std::memcpy(bytes.data(), source, bytes.size());
                mailbox.Publish(base, bytes, 0);
            }
            continue;
        }
        auto* owner = res_cache.DirtyTileOwner(base, TileBytes);
        if (i == 0 && visibility_frame % 120 == 0) {
            LOG_INFO(Render_Vulkan, "Visibility tile owner {:08X}: format {}", base,
                     owner ? static_cast<int>(owner->pixel_format) : -1);
            if (owner) LOG_INFO(Render_Vulkan, "Visibility geometry base {:08X} tiled {} levels {} stride {} size {}x{}", owner->addr, owner->is_tiled, unsigned(owner->levels), owner->stride, owner->width, owner->height);
        }
        if (!owner || (owner->pixel_format != VideoCore::PixelFormat::D24S8 &&
                       owner->pixel_format != VideoCore::PixelFormat::RGBA8) ||
            !owner->is_tiled || owner->levels != 1 || (owner->addr % TileBytes)) continue;
        const auto info = owner->FromInterval({base, base + TileBytes});
        if (info.addr != base || info.width != 8 || info.height != 8) continue;
        const auto staging = runtime.FindStaging(64 * owner->GetInternalBytesPerPixel(), false);
        *free = {base, runtime.GetResourceTick(), runtime.DownloadGeneration(), visibility_frame,
                 info, staging, runtime.NeedsConversion(*owner)};
        owner->Download({staging.offset, staging.size, owner->GetSubRect(info), 0}, staging, false);
    }
}
#endif

RasterizerVulkan::~RasterizerVulkan() {
#ifdef ENABLE_MM3D_PRESENTATION
    MM3D::GlareDepth::mailbox.Reset();
#endif
    // (The render manager outlives this: a pass it ends from here on has nothing held)
    renderpass_cache.SetBeforePassEnds({});
}

void RasterizerVulkan::TickFrame() {
    CHECKED_GPU_SIDE("RasterizerVulkan::TickFrame");
    // The cache frees what the GPU is done with, going by how far its submissions got. That
    // is past anything the render thread still has to pass on, so there is nothing to wait
    // for here. With LibRetro the frontend owns the device and that progress is not known.
#ifdef HAVE_LIBRETRO
#ifdef ENABLE_MM3D_PRESENTATION
    MM3D::PauseCapture::Backend* expected=this;
    MM3D::PauseCapture::backend.compare_exchange_strong(expected,nullptr);
    runtime.Finish();
#endif
}

void RasterizerVulkan::TickFrame() {
#ifdef ENABLE_MM3D_PRESENTATION
    MM3D::Widescreen::corrected_draws.store(MM3D::Widescreen::frame_corrected_draws);
    MM3D::Widescreen::frame_corrected_draws=0;
#endif
#ifdef ENABLE_MM3D_PRESENTATION
    MM3D::CameraMidpoint::copied_draws=midpoint_copies;
    MM3D::CameraMidpoint::rejected_draws=midpoint_rejected;
    MM3D::CameraMidpoint::fallback_draws=midpoint_fallback;
    midpoint_copies=midpoint_rejected=midpoint_fallback=0;
    if(!MM3D::CameraMidpoint::enabled.load()) {
        midpoint_history.Reset();world_map_history.Reset();glare_cpu_history.Reset();message_history.Reset();message_override.reset();item_slide_history.Reset();item_slide_override.reset();file_select_history.Reset();file_select_override.reset();inventory_history.Reset();banner_history.Reset();magic_meter_history.Reset();heart_history.Reset();lens_history.Reset();letterbox_history.Reset();inventory_override.reset();
    }
    MM3D::Minimap::NextFrame();
    MM3D::Profiles::CompleteDetectionFrame();
    const auto preview_now=std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    for (auto& [id,layer] : prompt_layers) {
        if(id!="@camera_midpoint" && id!="@camera_midpoint_fade" && id!="@camera_midpoint_hud") {
            layer->NextFrame();
        } else if(!MM3D::CameraMidpoint::enabled.load() ||
                  midpoint_generation!=MM3D::CameraMidpoint::generation.load() ||
                  preview_now-midpoint_last_draw_ms>200) {
            layer->NextFrame();
            midpoint_target_frame.reset();
        }
    }
#endif
    scheduler.WaitWorker();
#endif
#ifdef ENABLE_MM3D_PRESENTATION
    UpdateVisibilityDepth();
#endif
    res_cache.TickFrame();
    runtime.FreeRetired();
    ++frame_count;
    stand_in_cpu_vertices = 0;
    stand_in_cpu_worst_frame_ms = std::max(stand_in_cpu_worst_frame_ms, stand_in_cpu_frame_ms);
    stand_in_cpu_frame_ms = 0.0;
    if (stand_in &&
        (stand_in_draws | stand_in_not_ready | stand_in_not_known | stand_in_cpu_taken) != 0 &&
        frame_count - stand_in_logged_frame >= 30) {
        LOG_INFO(
            Render_Vulkan,
            "Stand-in fragment shader, frames {} to {}: {} draws drawn with it ({} of them "
            "batches with their vertices shaded on the CPU: {} draws, {} vertices, {:.1f} ms of "
            "shading, the longest draw {:.1f} ms, the most in a frame {:.1f} ms, {:.1f} ms of "
            "drawing, {} batches not drawn), {} left out with its pipeline not there either, {} "
            "left out that it does not know",
            stand_in_logged_frame, frame_count, stand_in_draws, stand_in_cpu_draws,
            stand_in_cpu_taken, stand_in_cpu_logged_vertices, stand_in_cpu_shading_ms,
            stand_in_cpu_longest_ms, stand_in_cpu_worst_frame_ms, stand_in_cpu_drawing_ms,
            stand_in_cpu_not_drawn, stand_in_not_ready, stand_in_not_known);
        stand_in_draws = 0;
        stand_in_cpu_draws = 0;
        stand_in_cpu_taken = 0;
        stand_in_cpu_logged_vertices = 0;
        stand_in_cpu_not_drawn = 0;
        stand_in_cpu_shading_ms = 0.0;
        stand_in_cpu_longest_ms = 0.0;
        stand_in_cpu_worst_frame_ms = 0.0;
        stand_in_cpu_drawing_ms = 0.0;
        stand_in_not_ready = 0;
        stand_in_not_known = 0;
        stand_in_logged_frame = frame_count;
    }
    if (stand_in && frame_count % 512 == 0) {
        stand_in->StoreDriverCacheWhenGrown();
    }
    in_place_data.OnFrame();
    if (watch_data) {
        MasterSemaphore* const semaphore = scheduler.GetMasterSemaphore();
        semaphore->Refresh();
        data_watch.OnFrame(semaphore->KnownGpuTick());
    }
}

void RasterizerVulkan::LoadDefaultDiskResources(
    const std::atomic_bool& stop_loading, const VideoCore::DiskResourceLoadCallback& callback) {

    u64 program_id;
    if (Core::System::GetInstance().GetAppLoader().ReadProgramId(program_id) !=
        Loader::ResultStatus::Success) {
        program_id = 0;
    }

    if (callback) {
        callback(VideoCore::LoadCallbackStage::Prepare, 0, 0, "");
    }

    pipeline_cache.SetAccurateMul(accurate_mul);
    if (pipeline_cache.LoadCacheCrashed(program_id)) {
        LOG_WARNING(Render_Vulkan,
                    "Last load of the shader cache of title_id={:016X} crashed, not loading it",
                    program_id);
    } else {
        pipeline_cache.SetProgramID(program_id);
        pipeline_cache.LoadCache(stop_loading, callback);
    }

    if (callback) {
        callback(VideoCore::LoadCallbackStage::Complete, 0, 0, "");
    }
}

void RasterizerVulkan::SyncDrawState() {
    SyncDrawUniforms();

    // SyncCullMode();
    pipeline_info.state.rasterization.cull_mode.Assign(regs.rasterizer.cull_mode);
    // If the framebuffer is flipped, request to also flip vulkan viewport
    const bool is_flipped = regs.framebuffer.framebuffer.IsFlipped();
    pipeline_info.state.rasterization.flip_viewport.Assign(is_flipped);
    // SyncBlendEnabled();
    pipeline_info.state.blending.blend_enable = regs.framebuffer.output_merger.alphablend_enable;
    // SyncBlendFuncs();
    pipeline_info.state.blending.color_blend_eq.Assign(
        regs.framebuffer.output_merger.alpha_blending.blend_equation_rgb);
    pipeline_info.state.blending.alpha_blend_eq.Assign(
        regs.framebuffer.output_merger.alpha_blending.blend_equation_a);
    pipeline_info.state.blending.src_color_blend_factor.Assign(
        regs.framebuffer.output_merger.alpha_blending.factor_source_rgb);
    pipeline_info.state.blending.dst_color_blend_factor.Assign(
        regs.framebuffer.output_merger.alpha_blending.factor_dest_rgb);
    pipeline_info.state.blending.src_alpha_blend_factor.Assign(
        regs.framebuffer.output_merger.alpha_blending.factor_source_a);
    pipeline_info.state.blending.dst_alpha_blend_factor.Assign(
        regs.framebuffer.output_merger.alpha_blending.factor_dest_a);
    // SyncBlendColor();
    const auto blend_color = PicaToVK::ColorRGBA8(regs.framebuffer.output_merger.blend_const.raw);
    if (fs_data.blend_color != blend_color) {
        fs_data.blend_color = blend_color;
        fs_data_dirty = true;
    }
    pipeline_info.dynamic_info.blend_color = regs.framebuffer.output_merger.blend_const.raw;
    // SyncLogicOp();
    // SyncColorWriteMask();
    pipeline_info.state.blending.logic_op = regs.framebuffer.output_merger.logic_op;

    const u32 color_mask = regs.framebuffer.framebuffer.allow_color_write != 0
                               ? (regs.framebuffer.output_merger.depth_color_mask >> 8) & 0xF
                               : 0;
    pipeline_info.state.blending.color_write_mask = color_mask;

    bool rgb_blend_emulation = false;
    bool alpha_blend_emulation = false;
    pipeline_cache.QueryBlendEmulation(regs, rgb_blend_emulation, alpha_blend_emulation);
    pipeline_info.state.blending.rgb_blend_emulation.Assign(rgb_blend_emulation);
    pipeline_info.state.blending.alpha_blend_emulation.Assign(alpha_blend_emulation);

    // SyncStencilTest();
    const auto& stencil_test = regs.framebuffer.output_merger.stencil_test;
    const bool test_enable = stencil_test.enable && regs.framebuffer.framebuffer.depth_format ==
                                                        Pica::FramebufferRegs::DepthFormat::D24S8;

    pipeline_info.state.depth_stencil.stencil_test_enable.Assign(test_enable);
    pipeline_info.state.depth_stencil.stencil_fail_op.Assign(stencil_test.action_stencil_fail);
    pipeline_info.state.depth_stencil.stencil_pass_op.Assign(stencil_test.action_depth_pass);
    pipeline_info.state.depth_stencil.stencil_depth_fail_op.Assign(stencil_test.action_depth_fail);
    pipeline_info.state.depth_stencil.stencil_compare_op.Assign(stencil_test.func);
    pipeline_info.dynamic_info.stencil_reference = stencil_test.reference_value;
    pipeline_info.dynamic_info.stencil_compare_mask = stencil_test.input_mask;
    // SyncStencilWriteMask();
    pipeline_info.dynamic_info.stencil_write_mask =
        (regs.framebuffer.framebuffer.allow_depth_stencil_write != 0)
            ? static_cast<u32>(regs.framebuffer.output_merger.stencil_test.write_mask)
            : 0;
    // SyncDepthTest();
    const bool test_enabled = regs.framebuffer.output_merger.depth_test_enable == 1 ||
                              regs.framebuffer.output_merger.depth_write_enable == 1;
    const auto compare_op = regs.framebuffer.output_merger.depth_test_enable == 1
                                ? regs.framebuffer.output_merger.depth_test_func.Value()
                                : Pica::FramebufferRegs::CompareFunc::Always;

    pipeline_info.state.depth_stencil.depth_test_enable.Assign(test_enabled);
    pipeline_info.state.depth_stencil.depth_compare_op.Assign(compare_op);
    // SyncDepthWriteMask();
    const bool write_enable = (regs.framebuffer.framebuffer.allow_depth_stencil_write != 0 &&
                               regs.framebuffer.output_merger.depth_write_enable);
    pipeline_info.state.depth_stencil.depth_write_enable.Assign(write_enable);
}

void RasterizerVulkan::SetupVertexArray() {
    const auto [vs_input_index_min, vs_input_index_max, vs_input_size] = vertex_info;
    auto [array_ptr, array_offset, invalidate] = stream_buffer.Map(vs_input_size, 16);

    /**
     * The Nintendo 3DS has 12 attribute loaders which are used to tell the GPU
     * how to interpret vertex data. The program firsts sets GPUREG_ATTR_BUF_BASE to the base
     * address containing the vertex array data. The data for each attribute loader (i) can be found
     * by adding GPUREG_ATTR_BUFi_OFFSET to the base address. Attribute loaders can be thought
     * as something analogous to Vulkan bindings. The user can store attributes in separate loaders
     * or interleave them in the same loader.
     **/
    const auto& vertex_attributes = regs.pipeline.vertex_attributes;
    const PAddr base_address = vertex_attributes.GetPhysicalBaseAddress(); // GPUREG_ATTR_BUF_BASE
    const u32 stride_alignment = instance.GetMinVertexStrideAlignment();

    VertexLayout& layout = pipeline_info.state.vertex_layout;
    layout.binding_count = 0;
    layout.attribute_count = 16;
    enable_attributes.fill(false);
    bindings_in_guest_memory = 0;
    if (watch_data) {
        data_watch.NoteDraw();
    }

    u32 buffer_offset = 0;
    for (const auto& loader : vertex_attributes.attribute_loaders) {
        if (loader.component_count == 0 || loader.byte_count == 0) {
            continue;
        }

        // Analyze the attribute loader by checking which attributes it provides
        u32 offset = 0;
        for (u32 comp = 0; comp < loader.component_count && comp < 12; comp++) {
            const u32 attribute_index = loader.GetComponent(comp);
            if (attribute_index >= 12) {
                // Attribute ids 12, to 15 signify 4, 8, 12 and 16-byte paddings respectively.
                offset = Common::AlignUp(offset, 4);
                offset += (attribute_index - 11) * 4;
                continue;
            }

            const u32 size = vertex_attributes.GetNumElements(attribute_index);
            if (size == 0) {
                continue;
            }

            offset =
                Common::AlignUp(offset, vertex_attributes.GetElementSizeInBytes(attribute_index));

            const u32 input_reg = regs.vs.GetRegisterForAttribute(attribute_index);
            const auto format = vertex_attributes.GetFormat(attribute_index);

            VertexAttribute& attribute = layout.attributes[input_reg];
            attribute.binding.Assign(layout.binding_count);
            attribute.location.Assign(input_reg);
            attribute.offset.Assign(offset);
            attribute.type.Assign(format);
            attribute.size.Assign(size);

            enable_attributes[input_reg] = true;
            offset += vertex_attributes.GetStride(attribute_index);
        }

        const PAddr data_addr =
            base_address + loader.data_offset + (vs_input_index_min * loader.byte_count);
        const u32 vertex_num = vs_input_index_max - vs_input_index_min + 1;
        u32 data_size = loader.byte_count * vertex_num;
#ifdef ENABLE_MM3D_PRESENTATION
        MM3D::InterpolationPerformance::ReadbackScope readback{"vertex data",data_addr,data_size};
#endif
        memory.NoteGpuReference(data_addr, data_size, Memory::GpuReference::VertexData);
        res_cache.FlushRegion(data_addr, data_size);

        // A plain pointer: a reference would count the memory's users up and down, with
        // the bus locked, for every stream of every draw
        // (From the copy that came with the command, for a page the game keeps writing:
        // that is outside the emulated memory, and so not read in place below)
        const u8* src_ptr = memory.GpuRead(data_addr, data_size);
        u8* dst_ptr = array_ptr + buffer_offset;

        // Create the binding associated with this loader
        VertexBinding& binding = layout.bindings[layout.binding_count];
        binding.binding.Assign(layout.binding_count);
        binding.fixed.Assign(0);
        // Will be adjusted on pipeline build, to keep the info transferable.
        binding.byte_count.Assign(loader.byte_count);

        // Align stride up if required by Vulkan implementation.
        const u32 aligned_stride =
            Common::AlignUp(static_cast<u32>(loader.byte_count), stride_alignment);

        if (src_ptr == nullptr) {
            // Memory the game has not mapped (an array set up from stale state): zeros, not a
            // read through a null pointer
            std::memset(dst_ptr, 0, aligned_stride * vertex_num);
            binding_offsets[layout.binding_count++] = static_cast<u32>(array_offset + buffer_offset);
            buffer_offset += Common::AlignUp(aligned_stride * vertex_num, 4);
            continue;
        }

        // With the emulated memory a buffer of the host GPU, the data is used where the game
        // has it. Not if the device wants another stride than the game's, and not from an
        // address the copy below would not put it at either: one that is no multiple of four,
        // which a device may refuse for an attribute of that size.
        std::optional<u32> in_place;
        if (aligned_stride == loader.byte_count) {
            in_place = guest_memory.Offset(src_ptr, data_size);
            // And only what the game leaves alone: the GPU reads it later than now
            if (in_place && (*in_place % 4 != 0 || !MayReadInPlace(data_addr, data_size))) {
                in_place.reset();
            }
        }
        if (watch_data) {
            data_watch.NoteUse(src_ptr, data_size, false, in_place.has_value(),
                               scheduler.CurrentTick());
        }
        if (in_place) {
            bindings_in_guest_memory |= static_cast<u16>(1u << layout.binding_count);
            binding_offsets[layout.binding_count++] = *in_place;
            continue;
        }

        if (aligned_stride == loader.byte_count) {
            std::memcpy(dst_ptr, src_ptr, data_size);
        } else {
            for (std::size_t vertex = 0; vertex < vertex_num; vertex++) {
                std::memcpy(dst_ptr + vertex * aligned_stride, src_ptr + vertex * loader.byte_count,
                            loader.byte_count);
            }
        }

        // Keep track of the binding offsets so we can bind the vertex buffer later
        binding_offsets[layout.binding_count++] = static_cast<u32>(array_offset + buffer_offset);
        buffer_offset += Common::AlignUp(aligned_stride * vertex_num, 4);
    }

    stream_buffer.Commit(buffer_offset);

#ifdef ENABLE_MM3D_PRESENTATION
    glare_vertex_offset.reset();
    const auto& merger=regs.framebuffer.output_merger;
    const auto& loader=vertex_attributes.attribute_loaders[0];
    const auto& uv=vertex_attributes.attribute_loaders[1];
    if(MM3D::CameraMidpoint::present_60.load() &&
       pica.vs_setup.GetProgramCodeHash()==0x89b1ab98da3d9241ULL &&
       pica.vs_setup.GetSwizzleDataHash()==0x6f0b398b1fc186a9ULL &&
       regs.pipeline.num_vertices==72 && vs_input_index_min==0 && vs_input_index_max==48 &&
       loader.component_count==1 && loader.GetComponent(0)==0 && loader.byte_count==12 &&
       uv.component_count==1 && uv.GetComponent(0)==1 && uv.byte_count==8 &&
       vertex_attributes.GetFormat(0)==Pica::PipelineRegs::VertexAttributeFormat::FLOAT &&
       vertex_attributes.GetNumElements(0)==3 && regs.vs.GetRegisterForAttribute(0)==0 &&
       merger.alphablend_enable && merger.depth_color_mask==3856 &&
       merger.alpha_blending.factor_source_rgb==Pica::FramebufferRegs::BlendFactor::SourceAlpha &&
       merger.alpha_blending.factor_dest_rgb==Pica::FramebufferRegs::BlendFactor::One &&
       merger.alpha_blending.blend_equation_rgb==Pica::FramebufferRegs::BlendEquation::Add &&
       pica.vs_setup.uniforms.f[3].w.ToFloat32()==1.f) {
        const u64 address=u64(base_address)+loader.data_offset;
        if(address<=0xffffffff) {
            const auto src=memory.GetPhysicalRef(static_cast<PAddr>(address));
            MM3D::GlareInterpolation::Points points;
            if(src.GetSize()>=sizeof(points)) {
                std::memcpy(points.data(),src.GetPtr(),sizeof(points));
                if(auto blended=glare_history.Apply(MM3D::RenderGuestFrames(),
                    regs.texturing.texture0.GetPhysicalAddress(),MM3D::CameraMidpoint::generation.load(),points)) {
                    const auto stride=Common::AlignUp(12u,stride_alignment);
                    auto [dst,offset,unused]=stream_buffer.Map(stride*49,16);
                    for(unsigned i=0;i<49;++i)std::memcpy(dst+i*stride,(*blended)[i].data(),12);
                    stream_buffer.Commit(stride*49);
                    glare_vertex_offset=static_cast<u32>(offset);
                }
            }
        }
    }
    ripple_offsets.reset();
    const auto& color_loader=vertex_attributes.attribute_loaders[1];
    const auto& tex_loader=vertex_attributes.attribute_loaders[2];
    const unsigned ripple_count=vs_input_index_max+1;
    if(MM3D::CameraMidpoint::present_60.load() &&
       pica.vs_setup.GetProgramCodeHash()==0x89b1ab98da3d9241ULL &&
       pica.vs_setup.GetSwizzleDataHash()==0x6f0b398b1fc186a9ULL &&
       vs_input_index_min==0 && ripple_count>=9 && ripple_count<=257 && (ripple_count-1)%8==0 &&
       regs.pipeline.num_vertices==(ripple_count-1)/8*12 &&
       loader.component_count==1 && loader.GetComponent(0)==0 && loader.byte_count==12 &&
       color_loader.component_count==1 && color_loader.GetComponent(0)==1 && color_loader.byte_count==16 &&
       tex_loader.component_count==1 && tex_loader.GetComponent(0)==2 && tex_loader.byte_count==8 &&
       vertex_attributes.GetFormat(0)==Pica::PipelineRegs::VertexAttributeFormat::FLOAT && vertex_attributes.GetNumElements(0)==3 &&
       vertex_attributes.GetFormat(1)==Pica::PipelineRegs::VertexAttributeFormat::FLOAT && vertex_attributes.GetNumElements(1)==4 &&
       vertex_attributes.GetFormat(2)==Pica::PipelineRegs::VertexAttributeFormat::FLOAT && vertex_attributes.GetNumElements(2)==2 &&
       regs.vs.GetRegisterForAttribute(0)==0 && regs.vs.GetRegisterForAttribute(1)==3 && regs.vs.GetRegisterForAttribute(2)==4 &&
       merger.alphablend_enable && merger.alpha_blending.factor_source_rgb==Pica::FramebufferRegs::BlendFactor::SourceAlpha &&
       merger.alpha_blending.factor_dest_rgb==Pica::FramebufferRegs::BlendFactor::One &&
       merger.alpha_blending.blend_equation_rgb==Pica::FramebufferRegs::BlendEquation::Add) {
        const u64 pa=u64(base_address)+loader.data_offset,ca=u64(base_address)+color_loader.data_offset,
                  ta=u64(base_address)+tex_loader.data_offset;
        if(pa<=0xffffffff && ca<=0xffffffff && ta<=0xffffffff) {
            const auto positions=memory.GetPhysicalRef(PAddr(pa)),colors=memory.GetPhysicalRef(PAddr(ca)),coords=memory.GetPhysicalRef(PAddr(ta));
            if(positions.GetSize()>=ripple_count*12 && colors.GetSize()>=ripple_count*16 && coords.GetSize()>=ripple_count*8) {
                bool valid=true;
                for(unsigned i=0;i+1<ripple_count;++i) {
                    std::array<float,2> uv_value;std::memcpy(uv_value.data(),coords.GetPtr()+i*8,8);
                    valid &= uv_value[0]==(i%2?0.f:1.f) && uv_value[1]==(i%4<2?0.f:1.f);
                }
                if(valid) {
                    MM3D::RippleInterpolation::Mesh mesh;mesh.points.resize(ripple_count);mesh.colors.resize(ripple_count);
                    std::memcpy(mesh.points.data(),positions.GetPtr(),ripple_count*12);
                    std::memcpy(mesh.colors.data(),colors.GetPtr(),ripple_count*16);
                    if(auto half=ripple_history.Apply(MM3D::RenderGuestFrames(),regs.texturing.texture0.GetPhysicalAddress(),
                                                     MM3D::CameraMidpoint::generation.load(),mesh)) {
                        std::array<u32,2> offsets{};
                        for(unsigned part=0;part<2;++part) {
                            const unsigned size=part?16:12,stride=Common::AlignUp(size,stride_alignment);
                            auto [dst,offset,unused]=stream_buffer.Map(stride*ripple_count,16);
                            for(unsigned i=0;i<ripple_count;++i)std::memcpy(dst+i*stride,
                                part?static_cast<const void*>(half->colors[i].data()):static_cast<const void*>(half->points[i].data()),size);
                            stream_buffer.Commit(stride*ripple_count);offsets[part]=u32(offset);
                        }
                        ripple_offsets=offsets;
                    }
                }
            }
        }
    }
    splash_offsets.reset();splash_blend=false;
    if(MM3D::CameraMidpoint::present_60.load() &&
       pica.vs_setup.GetProgramCodeHash()==0x89b1ab98da3d9241ULL &&
       pica.vs_setup.GetSwizzleDataHash()==0x6f0b398b1fc186a9ULL &&
       regs.pipeline.num_vertices==6 && vs_input_index_min==0 && vs_input_index_max==4 &&
       loader.component_count==1 && loader.GetComponent(0)==0 && loader.byte_count==12 &&
       color_loader.component_count==1 && color_loader.GetComponent(0)==1 && color_loader.byte_count==16 &&
       tex_loader.component_count==1 && tex_loader.GetComponent(0)==2 && tex_loader.byte_count==8 &&
       vertex_attributes.GetFormat(0)==Pica::PipelineRegs::VertexAttributeFormat::FLOAT && vertex_attributes.GetNumElements(0)==3 &&
       vertex_attributes.GetFormat(1)==Pica::PipelineRegs::VertexAttributeFormat::FLOAT && vertex_attributes.GetNumElements(1)==4 &&
       vertex_attributes.GetFormat(2)==Pica::PipelineRegs::VertexAttributeFormat::FLOAT && vertex_attributes.GetNumElements(2)==2 &&
       regs.vs.GetRegisterForAttribute(0)==0 && regs.vs.GetRegisterForAttribute(1)==3 && regs.vs.GetRegisterForAttribute(2)==4 &&
       merger.alphablend_enable && merger.alpha_blending.factor_source_rgb==Pica::FramebufferRegs::BlendFactor::SourceAlpha &&
       merger.alpha_blending.factor_dest_rgb==Pica::FramebufferRegs::BlendFactor::One &&
       merger.alpha_blending.blend_equation_rgb==Pica::FramebufferRegs::BlendEquation::Add) {
        const u64 pa=u64(base_address)+loader.data_offset,ca=u64(base_address)+color_loader.data_offset,ta=u64(base_address)+tex_loader.data_offset;
        if(pa<=0xffffffff && ca<=0xffffffff && ta<=0xffffffff) {
            const auto p=memory.GetPhysicalRef(PAddr(pa)),c=memory.GetPhysicalRef(PAddr(ca)),t=memory.GetPhysicalRef(PAddr(ta));
            if(p.GetSize()>=60 && c.GetSize()>=80 && t.GetSize()>=40) {
                MM3D::SplashInterpolation::Sprite sprite;
                std::memcpy(sprite.points.data(),p.GetPtr(),60);std::memcpy(sprite.colors.data(),c.GetPtr(),80);std::memcpy(sprite.uv.data(),t.GetPtr(),40);
                if(auto mid=splash_history.Apply(MM3D::RenderGuestFrames(),regs.texturing.texture0.GetPhysicalAddress(),MM3D::CameraMidpoint::generation.load(),sprite)) {
                    std::array<u32,3> offsets;
                    for(unsigned part=0;part<3;++part) {
                        const unsigned size=part==0?12:part==1?16:8,stride=Common::AlignUp(size,stride_alignment);
                        auto [dst,offset,unused]=stream_buffer.Map(stride*5,16);
                        for(unsigned i=0;i<5;++i)std::memcpy(dst+i*stride,part==0?static_cast<const void*>(mid->sprite.points[i].data()):
                            part==1?static_cast<const void*>(mid->sprite.colors[i].data()):static_cast<const void*>(mid->old_uv[i].data()),size);
                        stream_buffer.Commit(stride*5);offsets[part]=u32(offset);
                    }
                    splash_offsets=offsets;splash_blend=mid->blend;
                }
            }
        }
    }
#endif
    // Assign the rest of the attributes to the last binding
    SetupFixedAttribs();
}

void RasterizerVulkan::SetupFixedAttribs() {
    const auto& vertex_attributes = regs.pipeline.vertex_attributes;
    VertexLayout& layout = pipeline_info.state.vertex_layout;

    auto [fixed_ptr, fixed_offset, _] = stream_buffer.Map(16 * sizeof(Common::Vec4f), 0);
    binding_offsets[layout.binding_count] = static_cast<u32>(fixed_offset);

    // Reserve the last binding for fixed and default attributes
    // Place the default attrib at offset zero for easy access
    static const Common::Vec4f default_attrib{0.f, 0.f, 0.f, 1.f};
    std::memcpy(fixed_ptr, default_attrib.AsArray(), sizeof(Common::Vec4f));

    // Find all fixed attributes and assign them to the last binding
    u32 offset = sizeof(Common::Vec4f);
    for (std::size_t i = 0; i < 16; i++) {
        if (vertex_attributes.IsDefaultAttribute(i)) {
            const u32 reg = regs.vs.GetRegisterForAttribute(i);
            if (!enable_attributes[reg]) {
                const auto& attr = pica.input_default_attributes[i];
                const std::array data = {attr.x.ToFloat32(), attr.y.ToFloat32(), attr.z.ToFloat32(),
                                         attr.w.ToFloat32()};

                const u32 data_size = sizeof(float) * static_cast<u32>(data.size());
                std::memcpy(fixed_ptr + offset, data.data(), data_size);

                VertexAttribute& attribute = layout.attributes[reg];
                attribute.binding.Assign(layout.binding_count);
                attribute.location.Assign(reg);
                attribute.offset.Assign(offset);
                attribute.type.Assign(Pica::PipelineRegs::VertexAttributeFormat::FLOAT);
                attribute.size.Assign(4);

                offset += data_size;
                enable_attributes[reg] = true;
            }
        }
    }

    // Loop one more time to find unused attributes and assign them to the default one
    // If the attribute is just disabled, shove the default attribute to avoid
    // errors if the shader ever decides to use it.
    for (u32 i = 0; i < 16; i++) {
        if (!enable_attributes[i]) {
            VertexAttribute& attribute = layout.attributes[i];
            attribute.binding.Assign(layout.binding_count);
            attribute.location.Assign(i);
            attribute.offset.Assign(0);
            attribute.type.Assign(Pica::PipelineRegs::VertexAttributeFormat::FLOAT);
            attribute.size.Assign(4);
        }
    }

    // Define the fixed+default binding
    VertexBinding& binding = layout.bindings[layout.binding_count];
    binding.binding.Assign(layout.binding_count++);
    binding.fixed.Assign(1);
    binding.byte_count.Assign(offset);

    stream_buffer.Commit(offset);
}

void RasterizerVulkan::LookUpDrawSite() {
    site = nullptr;
    site_matches = false;
    if (draw_sites.empty()) {
        draw_sites.resize(std::size_t{1} << DRAW_SITE_BITS);
    }
    const u64 shaping = ShapingHash();
    const u64 code_hash = pica.vs_setup.GetProgramCodeHash();
    const u64 swizzle_hash = pica.vs_setup.GetSwizzleDataHash();
    const void* const shader_cache = pipeline_cache.DiskCacheIdentity();
    const bool wide = pica.DrawsWide();
    const u64 slot =
        (shaping ^ (code_hash * 0x9E3779B97F4A7C15ull) ^ (swizzle_hash * 0xC2B2AE3D27D4EB4Full)) *
        0xD6E8FEB86659FD93ull;
    DrawSite& entry = draw_sites[slot >> (64 - DRAW_SITE_BITS)];
    site = &entry;

    if (entry.filled && entry.shaping == shaping && entry.vs_code_hash == code_hash &&
        entry.vs_swizzle_hash == swizzle_hash && entry.shader_cache == shader_cache &&
        entry.wide == wide &&
        std::memcmp(&entry.user_config, &user_config, sizeof(user_config)) == 0) {
        site_matches = true;
        return;
    }
    entry = DrawSite{};
    entry.filled = true;
    entry.shaping = shaping;
    entry.vs_code_hash = code_hash;
    entry.vs_swizzle_hash = swizzle_hash;
    entry.shader_cache = shader_cache;
    entry.wide = wide;
    entry.user_config = user_config;
}

bool RasterizerVulkan::SetupVertexShader() {
    MICROPROFILE_SCOPE(Vulkan_VS);
    vs_pending = false;
    if (site_matches && site->has_vs) {
        pipeline_cache.RestoreShader(ProgramType::VS, site->vs);
        vs_pending = PendingByTurn();
        return true;
    }
    // With shaders compiled in the background the source of a new vertex shader is written
    // there too. Until it is, the draw goes on to be put together (its fragment shader is asked
    // for meanwhile) and is then treated as one whose pipeline is not built: see
    // AccelerateDrawBatchInternal.
    using Use = PipelineCache::VertexShaderUse;
    const Use use = pipeline_cache.UseProgrammableVertexShader(
        regs, pica.vs_setup, pipeline_info.state.vertex_layout, pica.DrawsWide(), async_shaders);
    vs_pending = use == Use::Pending;
    const bool usable = use == Use::Usable;
    if (usable && site) {
        site->vs = pipeline_cache.ChosenFor(ProgramType::VS);
        site->has_vs = true;
    }
    if (vs_pending && WaitingDrawsLogged()) [[unlikely]] {
        const u16 bools = static_cast<u16>(regs.vs.bool_uniforms.Value());
        const u32 entry = regs.vs.main_offset;
        const auto reached = pica.vs_setup.GetReached(entry);
        LOG_INFO(Render_Vulkan,
                 "VS pending: frame {} program {:016X} of {} words, swizzle {:016X} of {} words, "
                 "entry {:03X}, bools {:04X} of which tested {:04X} with {:04X}, {} vertices; as "
                 "far as it is run: code {:016X}, descriptors {:016X}",
                 frame_count, pica.vs_setup.GetProgramCodeHash(),
                 pica.vs_setup.GetBiggestProgramSize(), pica.vs_setup.GetSwizzleDataHash(),
                 pica.vs_setup.GetBiggestSwizzleSize(), entry, bools, reached.tested_bools,
                 static_cast<u16>(bools & reached.tested_bools),
                 static_cast<u32>(regs.pipeline.num_vertices), reached.code_hash,
                 reached.swizzle_hash);
    }
    if (usable) {
        vs_pending = PendingByTurn();
    }
    return usable || vs_pending;
}

bool RasterizerVulkan::PendingByTurn() const {
    const u32 switches = Common::TraceMarkers::Experiments6();
    if ((switches & Common::TraceMarkers::VertexSourcesPendingByTurns) == 0) [[likely]] {
        return false;
    }
    if (frame_count % 64 >= 2) {
        return false;
    }
    const u32 vertices = regs.pipeline.num_vertices;
    const bool small = vertices <= 6;
    return ((switches & Common::TraceMarkers::PendingByTurnsSmallOnly) == 0 || small) &&
           ((switches & Common::TraceMarkers::PendingByTurnsLargeOnly) == 0 || !small) &&
           ((switches & Common::TraceMarkers::PendingByTurnsUpTo24) == 0 || vertices <= 24);
}

bool RasterizerVulkan::WaitingDrawsLogged() {
    static const bool wanted = [] {
        const auto value = Common::Diagnostics::Property("debug.azahar.left_out");
        return value && !value->empty() && *value != "0";
    }();
    return wanted;
}

void RasterizerVulkan::LogWaitingDraw(const char* waits_for, const char* outcome) {
    if (!WaitingDrawsLogged()) [[likely]] {
        return;
    }
    const auto& merger = regs.framebuffer.output_merger;
    LOG_INFO(Render_Vulkan,
             "Waiting draw: frame {} for {}: {} | {} vertices, target {:08X} {}x{}, blend {} "
             "({} {}), depth write {}, pipeline {:016X} fs {:016X}",
             frame_count, waits_for, outcome, static_cast<u32>(regs.pipeline.num_vertices),
             regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress(),
             regs.framebuffer.framebuffer.GetWidth(), regs.framebuffer.framebuffer.GetHeight(),
             merger.alphablend_enable != 0 ? 1 : 0,
             static_cast<u32>(merger.alpha_blending.factor_source_rgb.Value()),
             static_cast<u32>(merger.alpha_blending.factor_dest_rgb.Value()),
             merger.depth_write_enable != 0 ? 1 : 0, pipeline_info.Hash(),
             pipeline_cache.ChosenFor(ProgramType::FS).hash);
}

bool RasterizerVulkan::SetupGeometryShader() {
    MICROPROFILE_SCOPE(Vulkan_GS);

    if (regs.pipeline.use_gs != Pica::PipelineRegs::UseGS::No) {
        LOG_ERROR(Render_Vulkan, "Accelerate draw doesn't support geometry shader");
        return false;
    }

    // Enable the quaternion fix-up geometry-shader only if we are actually doing per-fragment
    // lighting and care about proper quaternions. Otherwise just use standard vertex+fragment
    // shaders. We also don't need a geometry shader if the barycentric extension is supported,
    // but that will be decided later as the GS config needs to be cached anyways.
    if (regs.lighting.disable) {
        pipeline_cache.UseTrivialGeometryShader();
        return true;
    }

    if (site_matches && site->has_gs) {
        pipeline_cache.RestoreShader(ProgramType::GS, site->gs);
        return true;
    }
    const bool usable = pipeline_cache.UseFixedGeometryShader(regs);
    if (usable && site) {
        site->gs = pipeline_cache.ChosenFor(ProgramType::GS);
        site->has_gs = true;
    }
    return usable;
}

bool RasterizerVulkan::AccelerateDrawBatch(bool is_indexed) {
    return AccelerateDrawBatch(is_indexed, VideoCore::DrawHints{});
}

bool RasterizerVulkan::AccelerateDrawBatch(bool is_indexed, const VideoCore::DrawHints& hints) {
    if (hints.subpixel_all_culled) {
        CITRA_FRAME_DUMP("  vk draw culled: all flat 2D triangles miss 1x pixel centers");
        return true;
    }
    if (hints.texel_step_units != 0) {
        if (hints.native_blur_target) {
            NoteNativeBlurTarget(hints.texel_step_units);
        } else {
            NoteTexelSteppedUnits(hints.texel_step_units);
        }
    }
    if (regs.pipeline.use_gs != Pica::PipelineRegs::UseGS::No) {
        if (regs.pipeline.gs_config.mode != Pica::PipelineRegs::GSMode::Point) {
            return false;
        }
        if (regs.pipeline.triangle_topology != Pica::PipelineRegs::TriangleTopology::Shader) {
            return false;
        }
    }

    pipeline_info.state.rasterization.topology.Assign(regs.pipeline.triangle_topology);
    if (regs.pipeline.triangle_topology == TriangleTopology::Fan &&
        !instance.IsTriangleFanSupported()) {
        LOG_DEBUG(Render_Vulkan,
                  "Skipping accelerated draw with unsupported triangle fan topology");
        return false;
    }

    // Vertex data setup might involve scheduler flushes so perform it
    // early to avoid invalidating our state in the middle of the draw.
    LookUpDrawSite();

    // The range of the indices is worked out by reading them all. A draw in a state seen
    // before, whose indices were read in place then and have not been written since (the
    // cache's own writing back included: that ends their being read in place), has the range
    // it had.
    bool scan = true;
    if (is_indexed && site_matches && site->has_index_range) {
        const PAddr index_addr = regs.pipeline.vertex_attributes.GetPhysicalBaseAddress() +
                                 regs.pipeline.index_array.offset;
        const u32 index_size =
            regs.pipeline.num_vertices * (regs.pipeline.index_array.format != 0 ? 2 : 1);
        res_cache.FlushRegion(index_addr, index_size);
        if (site->index_generation == in_place_data.Generation()) {
            vertex_info = MakeVertexArrayInfo(site->index_min, site->index_max,
                                              instance.GetMinVertexStrideAlignment());
            scan = false;
        }
    }
    if (scan) {
        reading_draw_data = true;
        vertex_info = AnalyzeVertexArray(is_indexed, instance.GetMinVertexStrideAlignment());
        reading_draw_data = false;
        if (site) {
            site->has_index_range = false;
            site->index_min = vertex_info.vs_input_index_min;
            site->index_max = vertex_info.vs_input_index_max;
        }
    }
    if (vertex_info.Invalid()) {
        // Do not draw anything if the vertex array is invalid.
        site = nullptr;
        site_matches = false;
        return true;
    }
    SetupVertexArray();

    if (!SetupVertexShader() || !SetupGeometryShader()) {
        site = nullptr;
        site_matches = false;
        return false;
    }

    const bool drawn = Draw(true, is_indexed, hints);
    site = nullptr;
    site_matches = false;
    return drawn;
}

bool RasterizerVulkan::AccelerateDrawBatchInternal(bool is_indexed, u64 culled_triangle_mask) {
    u32 draw_vertex_count = regs.pipeline.num_vertices;
    bool draw_indexed = is_indexed;
    s32 draw_vertex_offset = -static_cast<s32>(vertex_info.vs_input_index_min);
    if (culled_triangle_mask != 0) {
        draw_vertex_count = SetupFilteredIndexArray(is_indexed, culled_triangle_mask);
        if (draw_vertex_count == 0) {
            return true;
        }
        draw_indexed = true;
        if (!is_indexed) {
            draw_vertex_offset = 0;
        }
    } else if (is_indexed && !scheduler.ReplayBatchingEnabled()) {
        SetupIndexArray();
    }

    // With shaders compiled in the background a draw whose pipeline is not built yet is left
    // out, to turn up a frame or two later. Small draws used to wait instead, all of them,
    // since among them are the passes over the whole screen; now only those wait that would
    // be missed.
    const u32 vertices = regs.pipeline.num_vertices;
    if (vs_pending) {
        // A worker is still writing the source of the draw's vertex shader, so there is no
        // pipeline to ask for yet: left out for now like a draw whose pipeline is not built,
        // or, if it would be missed, shown with its vertices shaded on the CPU (the caller does
        // that when this fails)
        if (vertices > 6 || !SmallDrawMustShow(is_indexed)) {
            if (StandInOnCpu(vertices)) {
                LogWaitingDraw("its vertex source", "shaded on the CPU, not waited for");
                waiting_cpu_batch = true;
                return false;
            }
            LogWaitingDraw("its vertex source", "left out");
            left_out_draw = LeftOutDraw{2, pipeline_info.Hash(), frame_count};
            return true;
        }
        LOG_SHADER_TIMING("Small draw shown with its vertices shaded on the CPU");
        LogWaitingDraw("its vertex source", "small, shaded on the CPU and waited for");
        waiting_cpu_batch = true;
        return false;
    }
    GraphicsPipeline* pipeline = pipeline_cache.FindPipeline(pipeline_info, !async_shaders);
    const bool own_there = pipeline != nullptr;
    // Not built yet: drawn with the stand-in for its fragment shader, where that is asked for
    // and can be had at once
    PipelineInfo stand_in_info{};
    PipelineCache::Bindings stand_in_bindings{};
    PipelineCache::ChosenShader own_shader{};
    bool stood_in = false;
    const u32 not_ready_before = stand_in_not_ready;
    if (stand_in) {
        RefreshStandIn();
        const bool for_all =
            (Common::TraceMarkers::Experiments5() & Common::TraceMarkers::StandInForAll) != 0;
        if (!pipeline || for_all) {
            if (GraphicsPipeline* const other =
                    FindStandIn(stand_in_info, stand_in_bindings, own_shader)) {
                pipeline = other;
                stood_in = true;
            }
        }
    }
    if (!pipeline) {
        if (vertices > 6 || !SmallDrawMustShow(is_indexed)) {
            // (The stand-in's pipeline was not there either: its vertex stage is not built. The
            // draw was counted as left out for that, and is counted again where it is drawn.)
            if (StandInOnCpu(vertices)) {
                stand_in_not_ready = not_ready_before;
                LogWaitingDraw("its pipeline", "shaded on the CPU, not waited for");
                waiting_cpu_batch = true;
                return false;
            }
            LogWaitingDraw("its pipeline", "left out");
            left_out_draw = LeftOutDraw{1, pipeline_info.Hash(), frame_count};
            return true;
        }
        LogWaitingDraw("its pipeline", "small, shaded on the CPU and waited for");
        waiting_cpu_batch = true;
        // It has to be drawn now, but not with this pipeline: its vertex shader can take
        // the driver tens of milliseconds, and the render thread would stand still for
        // them. The caller shades the few vertices on the CPU when this fails and draws
        // them with the pass-through vertex shader, which is always there. What is left to
        // wait for is the fragment shader, a few milliseconds, if that is new as well. The
        // pipeline asked for here is built in the background for the frames to come.
        LOG_SHADER_TIMING("Small draw shown with its vertices shaded on the CPU");
        return false;
    }

    if (stood_in && !own_there) {
        LogWaitingDraw("its pipeline", "drawn with the stand-in");
    }

    HeldDraw draw{};
    draw.info = stood_in ? stand_in_info : pipeline_info;
    draw.pipeline = pipeline;
    draw.bindings = stood_in ? stand_in_bindings : pipeline_cache.CurrentBindings();
    draw.accelerated = true;
    draw.params = {
        .vertex_count = draw_vertex_count,
        .vertex_offset = draw_vertex_offset,
        .binding_count = pipeline_info.state.vertex_layout.binding_count,
        .bindings = binding_offsets,
        .in_guest_memory = bindings_in_guest_memory,
        .is_indexed = draw_indexed,
    };
    draw.index = index_binding;
    draw.reads_target = own_pixel != 0;
    KeepPassOpen();
    HoldOrRecord(draw);
    draw_recorded = true;
    if (stood_in) {
        pipeline_cache.RestoreShader(ProgramType::FS, own_shader);
    }
    return true;
}

void RasterizerVulkan::TellDrawReads() {
    if (draw_reads_known) {
        renderpass_cache.NoteDrawReads(
            std::span<const vk::Image>{draw_reads.data(), draw_reads.size()});
    }
}

void RasterizerVulkan::KeepPassOpen() {
    if (renderpass_cache.OpenFramebuffer() != 0 || !draw_framebuffer) {
        return;
    }
    TellDrawReads();
    // (With what is there: whatever the draw was going to overwrite at the pass's beginning,
    // the draws before it in the pass that has ended have drawn there since)
    renderpass_cache.BeginRendering(draw_framebuffer, draw_area, false, false);
    renderpass_cache.SetClearDeferral(false);
}

Common::Rectangle<u32> RasterizerVulkan::WrittenBy(bool accelerate, bool is_indexed,
                                                   const Common::Rectangle<u32>& draw_rect,
                                                   const VideoCore::ViewportInfo& viewport,
                                                   Common::ResolutionScale res_scale) {
    // A game that scales an image down step by step inside one target (the levels of a glow,
    // side by side) draws a small quad at each step that samples what the step before drew.
    // For each of them the target's second image is brought up to date where the target was
    // written since the last time: with every draw counted as writing all of the rectangle it
    // is confined to that was the whole screen each time, 25 times a frame in Metal Gear
    // Solid: Snake Eater 3D, more pixels copied than drawn.
    if (Common::TraceMarkers::Experiments3() & Common::TraceMarkers::WholeAreaWritten) {
        return draw_rect;
    }
    // The box around the triangles, in the coordinates of the viewport
    Pica::PicaCore::DrawBox box{1.f, -1.f, 1.f, -1.f};
    if (accelerate) {
        if (!pica.SmallDrawBox(is_indexed, box)) {
            return draw_rect;
        }
    } else {
        // Shaded on the CPU, the vertices are here, of one draw or of several drawn together
        constexpr std::size_t MOST_VERTICES = 384;
        if (vertex_batch.empty() || vertex_batch.size() > MOST_VERTICES) {
            return draw_rect;
        }
        for (const HardwareVertex& vertex : vertex_batch) {
            const f32 w = vertex.position.w;
            const f32 x = vertex.position.x / w;
            const f32 y = vertex.position.y / w;
            if (!(w > 0.f) || !std::isfinite(x) || !std::isfinite(y)) {
                return draw_rect;
            }
            box.left = std::min(box.left, std::clamp(x, -1.f, 1.f));
            box.right = std::max(box.right, std::clamp(x, -1.f, 1.f));
            box.bottom = std::min(box.bottom, std::clamp(y, -1.f, 1.f));
            box.top = std::max(box.top, std::clamp(y, -1.f, 1.f));
        }
    }
    if (!(box.right >= box.left && box.top >= box.bottom)) {
        return draw_rect;
    }
    // The viewport of the host puts -1 at its x and y and 1 at the far side, as the console's
    // does. The host shades the vertices itself and may end up a fraction of a pixel away from
    // where they were found here: a pixel of the console on every side covers that.
    const auto along = [](f32 at, f32 start, f32 length) {
        return start + (at + 1.f) * 0.5f * length;
    };
    const s32 spare = static_cast<s32>(res_scale.RoundedUp()) + 1;
    const s32 x0 =
        static_cast<s32>(std::floor(along(box.left, viewport.x, viewport.width))) - spare;
    const s32 x1 =
        static_cast<s32>(std::ceil(along(box.right, viewport.x, viewport.width))) + spare;
    const s32 y0 =
        static_cast<s32>(std::floor(along(box.bottom, viewport.y, viewport.height))) - spare;
    const s32 y1 = static_cast<s32>(std::ceil(along(box.top, viewport.y, viewport.height))) + spare;

    const s32 rect_x0 = static_cast<s32>(std::min(draw_rect.left, draw_rect.right));
    const s32 rect_x1 = static_cast<s32>(std::max(draw_rect.left, draw_rect.right));
    const s32 rect_y0 = static_cast<s32>(std::min(draw_rect.bottom, draw_rect.top));
    const s32 rect_y1 = static_cast<s32>(std::max(draw_rect.bottom, draw_rect.top));
    const u32 left = static_cast<u32>(std::clamp(x0, rect_x0, rect_x1));
    const u32 right = static_cast<u32>(std::clamp(x1, rect_x0, rect_x1));
    const u32 bottom = static_cast<u32>(std::clamp(y0, rect_y0, rect_y1));
    const u32 top = static_cast<u32>(std::clamp(y1, rect_y0, rect_y1));
    if (right - left < draw_rect.GetWidth() || top - bottom < draw_rect.GetHeight()) {
        CITRA_FRAME_DUMP("  vk draw writes only {}x{} at {},{} of its rectangle", right - left,
                         top - bottom, left, bottom);
    }
    return Common::Rectangle<u32>{left, top, right, bottom};
}

void RasterizerVulkan::SetupIndexArray() {
    const bool index_u8 = regs.pipeline.index_array.format == 0;
    const bool native_u8 = index_u8 && instance.IsIndexTypeUint8Supported();
    const u32 index_buffer_size = regs.pipeline.num_vertices * (native_u8 ? 1 : 2);
    const vk::IndexType index_type = native_u8 ? vk::IndexType::eUint8EXT : vk::IndexType::eUint16;

    const PAddr index_addr =
        regs.pipeline.vertex_attributes.GetPhysicalBaseAddress() + regs.pipeline.index_array.offset;
    const u8* index_data =
        memory.GpuRead(index_addr, regs.pipeline.num_vertices * (index_u8 ? 1 : 2));
    memory.NoteGpuReference(index_addr, regs.pipeline.num_vertices * (index_u8 ? 1 : 2),
                            Memory::GpuReference::IndexData);

    // The indices as the game has them, if the device can read them there
    std::optional<u32> in_place;
    if (!index_u8 || native_u8) {
        in_place = guest_memory.Offset(index_data, index_buffer_size);
        if (in_place &&
            ((!index_u8 && *in_place % 2 != 0) || !MayReadInPlace(index_addr, index_buffer_size))) {
            in_place.reset();
        }
    }
    if (watch_data) {
        data_watch.NoteUse(index_data, regs.pipeline.num_vertices * (index_u8 ? 1 : 2), true,
                           in_place.has_value(), scheduler.CurrentTick());
    }
    // Read where they are, the indices cannot change without the watch hearing of it: from
    // here on the range that was worked out for this draw holds until it does
    if (site && !site->has_index_range) {
        site->has_index_range = in_place.has_value();
        site->index_generation = in_place_data.Generation();
    }
    if (in_place) {
        index_binding = {guest_memory.Handle(), *in_place, index_type};
        return;
    }

    auto [index_ptr, index_offset, _] = stream_buffer.Map(index_buffer_size, 2);

    if (index_u8 && !native_u8) {
        u16* index_ptr_u16 = reinterpret_cast<u16*>(index_ptr);
        for (u32 i = 0; i < regs.pipeline.num_vertices; i++) {
            index_ptr_u16[i] = index_data[i];
        }
    } else {
        std::memcpy(index_ptr, index_data, index_buffer_size);
    }

    stream_buffer.Commit(index_buffer_size);
    replay_index_offset = index_offset;
    replay_index_type = index_type;

    index_binding = {stream_buffer.Handle(), static_cast<u32>(index_offset), index_type};
}

u32 RasterizerVulkan::SetupFilteredIndexArray(bool is_indexed, u64 culled_triangle_mask) {
    const u32 num_triangles = regs.pipeline.num_vertices / 3;
    u32 kept_triangles = 0;
    for (u32 tri = 0; tri < num_triangles; ++tri) {
        if (((culled_triangle_mask >> tri) & 1) == 0) {
            kept_triangles++;
        }
    }
    if (kept_triangles == 0) {
        return 0;
    }

    const u32 kept_vertices = kept_triangles * 3;
    const u32 index_buffer_size = kept_vertices * sizeof(u16);
    auto [index_ptr, index_offset, _] = stream_buffer.Map(index_buffer_size, sizeof(u16));
    u16* out = reinterpret_cast<u16*>(index_ptr);

    if (is_indexed) {
        const bool index_u8 = regs.pipeline.index_array.format == 0;
        const u32 src_bytes = regs.pipeline.num_vertices * (index_u8 ? 1 : 2);
        const PAddr index_addr = regs.pipeline.vertex_attributes.GetPhysicalBaseAddress() +
                                 regs.pipeline.index_array.offset;
        const u8* index_data = memory.GpuRead(index_addr, src_bytes);
        memory.NoteGpuReference(index_addr, src_bytes, Memory::GpuReference::IndexData);
        const u16* index_data_16 = reinterpret_cast<const u16*>(index_data);
        for (u32 tri = 0; tri < num_triangles; ++tri) {
            if (((culled_triangle_mask >> tri) & 1) != 0) {
                continue;
            }
            const u32 base = tri * 3;
            for (u32 k = 0; k < 3; ++k) {
                *out++ = index_u8 ? static_cast<u16>(index_data[base + k]) : index_data_16[base + k];
            }
        }
    } else {
        const u32 base_offset = regs.pipeline.vertex_offset - vertex_info.vs_input_index_min;
        for (u32 tri = 0; tri < num_triangles; ++tri) {
            if (((culled_triangle_mask >> tri) & 1) != 0) {
                continue;
            }
            const u32 base = base_offset + tri * 3;
            for (u32 k = 0; k < 3; ++k) {
                *out++ = static_cast<u16>(base + k);
            }
        }
    }

    stream_buffer.Commit(index_buffer_size);
    index_binding = {stream_buffer.Handle(), static_cast<u32>(index_offset),
                     vk::IndexType::eUint16};
    replay_index_offset = index_offset;
    replay_index_type = vk::IndexType::eUint16;
    CITRA_FRAME_DUMP("  vk sub-pixel flat cull: kept {}/{} triangles", kept_triangles,
                     num_triangles);
    return kept_vertices;
}

void RasterizerVulkan::DrawTriangles() {
    DrawTriangles(VideoCore::DrawHints{});
}

void RasterizerVulkan::DrawTriangles(const VideoCore::DrawHints& hints) {
    if (vertex_batch.empty()) {
        if (stand_in_cpu_draw) {
            // (Nothing of it was left to draw)
            EndStandInCpuShading();
            stand_in_cpu_draw = false;
        }
        if (waiting_cpu_batch && WaitingDrawsLogged()) [[unlikely]] {
            LOG_INFO(Render_Vulkan, "Waiting draws' triangles: frame {}, none left to draw",
                     frame_count);
        }
        waiting_cpu_batch = false;
        return;
    }

    pipeline_info.state.rasterization.topology.Assign(Pica::PipelineRegs::TriangleTopology::List);
    pipeline_info.state.vertex_layout = software_layout;

    pipeline_cache.UseTrivialVertexShader(pica.DrawsWide());
    pipeline_cache.UseTrivialGeometryShader();

    Draw(false, false, hints);
    stand_in_cpu_draw = false;
    waiting_cpu_batch = false;
}

void RasterizerVulkan::NoteTexelSteppedUnits(u32 units) {
    // The buffers such a filter reads are remembered where surfaces are made
    const auto textures = regs.texturing.GetTextures();
    for (u32 unit = 0; unit < textures.size(); unit++) {
        if (((units >> unit) & 1) != 0) {
            const auto& config = textures[unit].config;
            res_cache.NoteTexelStepped(config.GetPhysicalAddress(), config.width, config.height);
        }
    }
}

void RasterizerVulkan::NoteNativeBlurTarget(u32 units) {
    const auto& fb = regs.framebuffer.framebuffer;
    const PAddr dst_addr = fb.GetColorBufferPhysicalAddress();
    const u32 dst_w = fb.GetWidth();
    const u32 dst_h = fb.GetHeight();
    const auto textures = regs.texturing.GetTextures();
    for (u32 unit = 0; unit < textures.size(); unit++) {
        if (((units >> unit) & 1) != 0) {
            const auto& config = textures[unit].config;
            res_cache.NoteNativeBlurTarget(config.GetPhysicalAddress(), config.width, config.height,
                                           dst_addr, dst_w, dst_h);
        }
    }
}

bool RasterizerVulkan::WantsDepthResets(bool stencil_too) const {
    return stencil_too || stencil_tested_frame == 0 ||
           frame_count - stencil_tested_frame > STENCIL_FORGOTTEN_AFTER;
}

bool RasterizerVulkan::Draw(bool accelerate, bool is_indexed, const VideoCore::DrawHints& hints) {
    CHECKED_GPU_SIDE("RasterizerVulkan::Draw");
    MICROPROFILE_SCOPE(Vulkan_Drawing);
    bool cpu_interpolation = false;
#ifdef ENABLE_MM3D_PRESENTATION
    cpu_interpolation = !accelerate && MM3D::CpuInterpolation::Enabled() &&
                        MM3D::CameraMidpoint::enabled.load();
    const bool replay_geometry = accelerate || cpu_interpolation;
    const bool replay_world = accelerate || (cpu_interpolation && pica.CanReplayCpuVertices());
    MM3D::InterpolationPerformance::Scope performance_draw{MM3D::InterpolationPerformance::Part::Draw};
    MM3D::Profiles::ClearDrawTexcoordBounds();
    const auto midpoint_background = [&] {
        const auto& fb=regs.framebuffer.framebuffer;
        return midpoint_color_clears.Background(MM3D::RenderGuestFrames(),
            fb.GetColorBufferPhysicalAddress(),fb.GetWidth(),fb.GetHeight(),
            fb.color_format==Pica::FramebufferRegs::ColorFormat::RGBA8);
    };
#endif
    SyncDrawState();

    const bool shadow_rendering = regs.framebuffer.IsShadowRendering();
    const bool has_stencil = regs.framebuffer.HasStencil();
    if (has_stencil && regs.framebuffer.output_merger.stencil_test.enable) {
        stencil_tested_frame = frame_count;
    }

    const bool write_color_fb = shadow_rendering || pipeline_info.GetFinalColorWriteMask(instance);
    const bool write_depth_fb = pipeline_info.IsDepthWriteEnabled();
    const bool needs_color_fb =
        regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress() != 0 && write_color_fb;
#ifdef ENABLE_MM3D_PRESENTATION
    if (needs_color_fb) {
        const auto& fb=regs.framebuffer.framebuffer;
        const auto address=fb.GetColorBufferPhysicalAddress();
        midpoint_scene_copies.InvalidatePadded(address,u64(address)+u64(fb.GetWidth())*
            fb.GetHeight()*Pica::FramebufferRegs::BytesPerColorPixel(fb.color_format));
    }
#endif
    const bool needs_depth_fb =
        !shadow_rendering && regs.framebuffer.framebuffer.GetDepthBufferPhysicalAddress() != 0 &&
        (write_depth_fb || regs.framebuffer.output_merger.depth_test_enable != 0 ||
         (has_stencil && pipeline_info.state.depth_stencil.stencil_test_enable));

    // Games alternate between draws that only touch depth and draws that touch colour (depth
    // pre-passes, occluders for glows, 2D layers). Selecting a different attachment set for each
    // would end the render pass every time, which on tile-based GPUs means storing and reloading
    // the whole target. So an attachment stays bound for as long as consecutive draws render to
    // the same guest target; the write masks and depth state already keep it untouched.
    const auto& fb_regs = regs.framebuffer.framebuffer;
    const BoundTarget target{
        .color_addr = fb_regs.GetColorBufferPhysicalAddress(),
        .depth_addr = fb_regs.GetDepthBufferPhysicalAddress(),
        .width = fb_regs.GetWidth(),
        .height = fb_regs.GetHeight(),
        .color_format = static_cast<u32>(fb_regs.color_format.Value()),
        .depth_format = static_cast<u32>(fb_regs.depth_format.Value()),
    };
    const bool same_target =
        bound_target.valid && !shadow_rendering && bound_target.color_addr == target.color_addr &&
        bound_target.depth_addr == target.depth_addr && bound_target.width == target.width &&
        bound_target.height == target.height && bound_target.color_format == target.color_format &&
        bound_target.depth_format == target.depth_format;
    const bool using_color_fb = needs_color_fb || (same_target && bound_target.color);
    const bool using_depth_fb = needs_depth_fb || (same_target && bound_target.depth);
    if (!same_target || target_use_frame != frame_count) {
        TargetUse& use = target_use[target.color_addr != 0 ? target.color_addr : target.depth_addr];
        if (use.last != frame_count) {
            use.before = use.last;
            use.last = frame_count;
        }
        // Drawn to a few frames ago too: a game at 20 frames a second draws every third
        target_redrawn = use.before != 0 && frame_count - use.before <= 4;
        target_use_frame = frame_count;
    }
    bound_target = target;
    bound_target.color = using_color_fb;
    bound_target.depth = using_depth_fb;
    bound_target.valid = !shadow_rendering;

    // Getting the target ready brings to it what the game filled its memory with. That is
    // held back until the render pass begins, which can then clear instead of load.
    renderpass_cache.SetClearDeferral(true);
    // A draw that replaces depth and stencil in all of its viewport needs nothing of what the
    // depth buffer held there, which can be costly to bring (RasterizerCache::ValidateSurface)
    const bool depth_overwritten =
        hints.overwrites_depth && write_depth_fb && !shadow_rendering &&
        (Common::TraceMarkers::Experiments3() & Common::TraceMarkers::LoadOverwrittenDepth) == 0;
    // The same goes for a backdrop: a mesh drawn with the depth test at always, which gives
    // every pixel of its viewport a new depth, and a new stencil or one the game does not
    // test. A game that draws its bloom and its bottom screen into the memory of its depth
    // buffer and begins each eye with such a backdrop had those pictures read back from the
    // GPU for depth at the start of every frame, each read waiting for the GPU to be done with
    // the frame before: the GPU's time and the emulation's came one after the other (Batman:
    // Arkham Origins Blackgate at 7x on an Adreno 722: a frame in 40 ms with the GPU at work
    // for 30 of them). Its triangles are known to cover the middle of every pixel, not every
    // pixel of the host's, so what is said of it ends here: the pass loads the depth image as
    // it is, and the pixels of the host the backdrop leaves at the viewport's edge keep the
    // depth the image had, as those beside a viewport narrower than its target do.
    const bool depth_values_reset =
        !depth_overwritten && hints.resets_depth && write_depth_fb && !shadow_rendering &&
        (Common::TraceMarkers::Experiments3() & Common::TraceMarkers::LoadOverwrittenDepth) == 0;
    if (depth_values_reset && !depth_reset_told) {
        depth_reset_told = true;
        LOG_INFO(Render_Vulkan,
                 "A backdrop of {} vertices resets the depth of its viewport: what the depth "
                 "buffer at {:08X} held there is not brought to it",
                 static_cast<u32>(regs.pipeline.num_vertices), target.depth_addr);
    }
    // (Whatever of that ends the pass that is open: this draw goes on where that pass was.
    // And whatever it ends that had this draw's depth buffer leaves it for this draw.)
    renderpass_cache.NoteDrawGetsReady(same_target, shadow_rendering ? 0 : target.depth_addr,
                                       depth_overwritten);
    // And a draw that replaces the colour in all of its viewport needs nothing of what the
    // colour buffer held there, unless it reads the buffer it goes into: a texture unit that
    // takes its memory (a filter over the picture, done in place) reads it before it is
    // written. What the cache makes of that: GetFramebufferSurfaces.
    const bool color_overwritten = hints.overwrites_color && needs_color_fb &&
                                   !shadow_rendering && [&] {
        const auto textures = regs.texturing.GetTextures();
        using TextureType = Pica::TexturingRegs::TextureConfig::TextureType;
        if (textures[0].enabled && (textures[0].config.type == TextureType::ShadowCube ||
                                    textures[0].config.type == TextureType::TextureCube)) {
            return false;
        }
        // (At the most four bytes a pixel, of the buffer and of a texture)
        const u64 begin = target.color_addr;
        const u64 end = begin + u64{target.width} * target.height * 4;
        for (const auto& texture : textures) {
            if (!texture.enabled) {
                continue;
            }
            const u64 first = texture.config.GetPhysicalAddress();
            const u64 bytes = static_cast<u64>(texture.config.width.Value()) *
                              static_cast<u64>(texture.config.height.Value()) * 4;
            if (first < end && first + bytes > begin) {
                return false;
            }
        }
        return true;
    }();
    auto fb_helper = res_cache.GetFramebufferSurfaces(using_color_fb, using_depth_fb,
                                                      depth_overwritten || depth_values_reset,
                                                      color_overwritten);
    // A draw that only tests depth leaves the depth buffer as it was: it is not written, and
    // other surfaces of the same memory keep what they hold. (Dragon Quest VIII tests its
    // scene's depth, a buffer of 512x400, through a target of 512x512 at the same address
    // and then goes on with the scene: counted as written, the depth went back into the
    // scene's own image by a copy of all of it, every frame.)
    fb_helper.SetWrittenAttachments(needs_color_fb, needs_depth_fb && write_depth_fb);
    const Framebuffer* framebuffer = fb_helper.Framebuffer();
    if (!framebuffer->Handle()) {
        renderpass_cache.SetClearDeferral(false);
        return true;
    }

    const auto draw_rect = fb_helper.DrawRect();
    draw_framebuffer = framebuffer;
    draw_area = draw_rect;
    if (draw_rect.GetArea() == 0) {
        renderpass_cache.SetClearDeferral(false);
        return true;
    }

    // A draw that begins a render pass by filling all it covers with one depth and stencil, and
    // one colour or none: the quad a game clears its scene's target with before the scene
    // (Monster Hunter 4 Ultimate). Done as the clears the pass begins with (DrawAsDepthClear):
    // a GPU that renders in tiles then has the depth from the start, to cull hidden geometry
    // with, and does not draw the quad.
    if (hints.overwrites_depth && hints.vertex_depth && write_depth_fb && needs_depth_fb &&
        !shadow_rendering && framebuffer->Samples() == 1 && framebuffer->color_level == 0 &&
        framebuffer->depth_level == 0 && framebuffer->depth_id &&
        framebuffer->Format(SurfaceType::Depth) != VideoCore::PixelFormat::Invalid &&
        renderpass_cache.OpenFramebuffer() !=
            reinterpret_cast<uintptr_t>(static_cast<VkFramebuffer>(framebuffer->Handle()))) {
        using CompareFunc = Pica::FramebufferRegs::CompareFunc;
        const auto& merger = regs.framebuffer.output_merger;
        const auto& stencil = merger.stencil_test;
        // Every fragment of the draw is written: no test or scissor leaves any out
        const bool writes_all =
            merger.fragment_operation_mode ==
                Pica::FramebufferRegs::FragmentOperationMode::Default &&
            (!merger.alpha_test.enable || merger.alpha_test.func == CompareFunc::Always) &&
            (!merger.depth_test_enable || merger.depth_test_func == CompareFunc::Always) &&
            regs.rasterizer.scissor_test.mode != Pica::RasterizerRegs::ScissorMode::Exclude;
        // The stencil it leaves: the reference, where every fragment replaces all of its bits
        std::optional<u8> stencil_value;
        if (!has_stencil) {
            stencil_value = u8{0};
        } else if (stencil.enable && stencil.func == CompareFunc::Always &&
                   stencil.action_depth_pass == Pica::FramebufferRegs::StencilAction::Replace &&
                   stencil.write_mask == 0xFF) {
            stencil_value = static_cast<u8>(stencil.reference_value.Value());
        }
        // The colour it leaves: one colour, or none written
        std::optional<std::array<u8, 4>> colour;
        bool colour_known = !needs_color_fb;
        if (needs_color_fb && hints.overwrites_color &&
            framebuffer->Format(SurfaceType::Color) != VideoCore::PixelFormat::Invalid) {
            colour = ConstantDrawColour(regs, hints.vertex_colour, nullptr, true);
            colour_known = colour.has_value();
        }
        if (writes_all && stencil_value && colour_known) {
            Common::Rectangle<s32> area{static_cast<s32>(draw_rect.left),
                                        static_cast<s32>(draw_rect.top),
                                        static_cast<s32>(draw_rect.right),
                                        static_cast<s32>(draw_rect.bottom)};
            if (regs.rasterizer.scissor_test.mode == Pica::RasterizerRegs::ScissorMode::Include) {
                const auto scissor = fb_helper.Scissor();
                area.left = std::max(area.left, scissor.left);
                area.bottom = std::max(area.bottom, scissor.bottom);
                area.right = std::min(area.right, scissor.right);
                area.top = std::min(area.top, scissor.top);
            }
            if (area.right > area.left && area.top > area.bottom) {
                if (colour && framebuffer->color_id) {
                    // All of the colour there is replaced: a target whose picture waits to be
                    // copied out leaves its image to that copy and goes on in another
                    // (Surface::HandOver), before anything of the clear is recorded
                    runtime.NoteAreaOverwritten(
                        res_cache.GetSurface(framebuffer->color_id),
                        Common::Rectangle<u32>{
                            static_cast<u32>(area.left), static_cast<u32>(area.top),
                            static_cast<u32>(area.right), static_cast<u32>(area.bottom)});
                    framebuffer = fb_helper.Refresh();
                    draw_framebuffer = framebuffer;
                }
                if (DrawAsDepthClear(framebuffer, area, *hints.vertex_depth, *stencil_value,
                                     colour)) {
                    renderpass_cache.SetClearDeferral(false);
                    return true;
                }
            }
        }
    }

    // A draw that fills all it covers with one colour that the registers tell is a clear: a
    // quad most games clear a target with. The clear writes the same bytes without the draw's
    // shader, pipeline and textures (ConstantDrawColour says when that holds).
    if (hints.overwrites_color && needs_color_fb && !shadow_rendering &&
        framebuffer->Samples() == 1 && framebuffer->color_level == 0 &&
        framebuffer->Format(SurfaceType::Color) != VideoCore::PixelFormat::Invalid) {
        u32 why = 0;
        const auto colour = ConstantDrawColour(regs, hints.vertex_colour, &why);
        Common::Hitches::NoteFullAreaDraw(why);
        if (colour) {
            Common::Rectangle<s32> area{static_cast<s32>(draw_rect.left),
                                        static_cast<s32>(draw_rect.top),
                                        static_cast<s32>(draw_rect.right),
                                        static_cast<s32>(draw_rect.bottom)};
            if (regs.rasterizer.scissor_test.mode == Pica::RasterizerRegs::ScissorMode::Include) {
                const auto scissor = fb_helper.Scissor();
                area.left = std::max(area.left, scissor.left);
                area.bottom = std::max(area.bottom, scissor.bottom);
                area.right = std::min(area.right, scissor.right);
                area.top = std::min(area.top, scissor.top);
            }
            if (area.right > area.left && area.top > area.bottom) {
                if (framebuffer->color_id) {
                    Surface& color_target = res_cache.GetSurface(framebuffer->color_id);
                    const Common::Rectangle<u32> cleared{
                        static_cast<u32>(area.left), static_cast<u32>(area.top),
                        static_cast<u32>(area.right), static_cast<u32>(area.bottom)};
                    // (As above; and what still waits to be read from the target is read before
                    // the clear, which nothing said of this way of clearing)
                    runtime.NoteAreaOverwritten(color_target, cleared);
                    color_target.NoteWritten(cleared);
                    framebuffer = fb_helper.Refresh();
                    draw_framebuffer = framebuffer;
                }
                DrawAsClear(framebuffer, draw_rect, area, *colour);
                renderpass_cache.SetClearDeferral(false);
                return true;
            }
        }
    }

    // A draw tests and writes its depth target without asking the surface for its image: what
    // waits to be put there (a list's depth put back, TextureRuntime::CopyWhenUsed) goes there
    // first
    if (framebuffer->depth_id && runtime.HasPendingBlits()) [[unlikely]] {
        runtime.CarryOutBlitsInto(res_cache.GetSurface(framebuffer->depth_id).SerialIfAny());
    }

    // A draw that takes its colour target as a texture, at the pixel each fragment is written
    // to: a filter over the picture done in place (Monster Hunter 4 Ultimate runs three of them
    // a frame over the target both its screens are drawn into). Its shader reads the pixel
    // from the framebuffer, which a GPU that renders in tiles has at hand, and the draw stays
    // in the pass with what was drawn before it and what comes after. Otherwise the target
    // has to be in a second image for the draw to sample the first: the pass ends and is
    // stored, what the draw does not cover is copied across, and the next pass loads again.
    // The target is drawn as one that is read like this from here on (its passes have the
    // colour attachment as an input, and the pipelines of all draws into it are made for such
    // passes), until no draw has done so for a while. Off with `debug.azahar.experiment5`
    // 262144.
    // Not where the second image costs nothing: a draw that overwrites all of its area in a
    // target of which nothing else has changed since the draw before it of this kind (Kid
    // Icarus: Uprising runs one such filter a frame, as the first draw of its pass). The
    // target then changes places with its second image, nothing is copied, and no pass has
    // to read what it writes, which is not free everywhere: a GPU without coherent caches for
    // its framebuffer compression (an Adreno 6xx) draws the primitives of a reading draw one
    // at a time when it renders direct, and Mesa's driver for it renders every pass of such
    // a target in tiles instead (that game at 7x on an Adreno 650: 12.7 ms of GPU a VBlank
    // read in place against 11.3 with the second image; Monster Hunter 4 Ultimate, whose
    // filters leave parts of the target to copy, 14.3 against 15.2). So a target is read in
    // place once changing places has had to copy at three of its last eight times
    // (Surface::SwapsCost).
    // And never where the driver draws such a pass one primitive at a time whatever is drawn in
    // it, which the app's own driver says of itself where it renders every pass direct on such
    // a GPU (Instance::OwnPixelReadsByPrimitive; Monster Hunter 4 Ultimate at 7x on an Adreno
    // 650 with that driver: 28 to 36 ms of GPU a VBlank read in place, 13 to 14 with the
    // second image).
    u32 own_pixel_units = 0;
    if (framebuffer->color_id && !shadow_rendering) {
        Surface& color_target = res_cache.GetSurface(framebuffer->color_id);
        const u32 frame = static_cast<u32>(frame_count);
        const bool reads_own =
            hints.own_pixel_units != 0 && write_color_fb && framebuffer->Samples() == 1 &&
            framebuffer->color_level == 0 && !instance.OwnPixelReadsByPrimitive();
        // (As SyncTextureUnits takes the second image)
        const bool second_image_does =
            reads_own && !color_target.read_in_place && hints.overwrites_color &&
            !pipeline_info.state.blending.rgb_blend_emulation &&
            !pipeline_info.state.blending.alpha_blend_emulation &&
            color_target.CanSwapForOverwrite() && !color_target.SwapsCost();
        if (reads_own && !second_image_does && color_target.MakeReadInPlace()) {
            if (!color_target.read_in_place) {
                LOG_INFO(Render_Vulkan,
                         "Target {:08X} is read by draws into it at their own pixels: from the "
                         "framebuffer from here on",
                         color_target.addr);
            }
            color_target.read_in_place = true;
            color_target.read_in_place_frame = frame;
            own_pixel_units = hints.own_pixel_units;
        } else if (color_target.read_in_place &&
                   frame - color_target.read_in_place_frame > READ_IN_PLACE_FRAMES) {
            color_target.read_in_place = false;
        }
        // (For the target as it is now: other images, or passes of the other kind)
        framebuffer = fb_helper.Refresh();
        draw_framebuffer = framebuffer;
    }

    pipeline_info.state.attachments.color = framebuffer->Format(SurfaceType::Color);
    pipeline_info.state.attachments.depth = framebuffer->Format(SurfaceType::Depth);
    pipeline_info.state.attachments.sample_count = framebuffer->Samples();
    pipeline_info.state.attachments.color_input =
        framebuffer->color_input && framebuffer->Samples() == 1 &&
                framebuffer->Format(SurfaceType::Color) != VideoCore::PixelFormat::Invalid
            ? 1
            : 0;

    // Update scissor uniforms
    const auto [scissor_x1, scissor_y2, scissor_x2, scissor_y1] = fb_helper.Scissor();
    if (fs_data.scissor_x1 != scissor_x1 || fs_data.scissor_x2 != scissor_x2 ||
        fs_data.scissor_y1 != scissor_y1 || fs_data.scissor_y2 != scissor_y2) {

        fs_data.scissor_x1 = scissor_x1;
        fs_data.scissor_x2 = scissor_x2;
        fs_data.scissor_y1 = scissor_y1;
        fs_data.scissor_y2 = scissor_y2;
        fs_data_dirty = true;
    }

    // Sync and bind the texture surfaces
#ifdef ENABLE_MM3D_PRESENTATION
    // MM3D uses a 480x400 top viewport (the display itself is 240x400). Compress its display-X
    // clip coordinate before clipping: perspective draws reveal more world,
    // while orthographic UI recovers its proportions in the 16:9 compositor.
    const auto wide_viewport=regs.rasterizer.GetViewportRect();
    const bool wide_top=MM3D::Widescreen::Active() && !shadow_rendering && using_color_fb &&
        MM3D::Widescreen::IsTopViewport(wide_viewport.GetWidth(),wide_viewport.GetHeight());
    std::optional<unsigned> lens_kind,letterbox_kind;
    MM3D::LensInterpolation::Values lens_values{};
    if(!shadow_rendering && using_color_fb &&
       MM3D::Widescreen::IsTopViewport(wide_viewport.GetWidth(),wide_viewport.GetHeight()) &&
       (regs.pipeline.num_vertices==18 || regs.pipeline.num_vertices==4) &&
       pica.vs_setup.GetProgramCodeHash()==0x89b1ab98da3d9241ULL &&
       pica.vs_setup.GetSwizzleDataHash()==0x6f0b398b1fc186a9ULL) {
        MM3D::LensInterpolation::Material material;
        const auto& b=pipeline_info.state.blending;
        const auto& ds=pipeline_info.state.depth_stencil;
        const auto& di=pipeline_info.dynamic_info;
        const auto& textures=regs.texturing.main_config;
        material.state={unsigned(b.blend_enable),unsigned(b.src_color_blend_factor.Value()),
            unsigned(b.dst_color_blend_factor.Value()),unsigned(b.color_blend_eq.Value()),
            unsigned(b.color_write_mask),unsigned(ds.depth_test_enable),unsigned(ds.stencil_test_enable)};
        material.stencil={unsigned(ds.stencil_test_enable),unsigned(ds.stencil_compare_op.Value()),
            di.stencil_reference,di.stencil_compare_mask,di.stencil_write_mask,
            unsigned(ds.stencil_fail_op.Value()),unsigned(ds.stencil_depth_fail_op.Value()),unsigned(ds.stencil_pass_op.Value())};
        const auto& alpha=regs.framebuffer.output_merger.alpha_test;
        material.alpha={unsigned(alpha.enable),unsigned(alpha.func.Value()),unsigned(alpha.ref)};
        material.textures=unsigned(textures.texture0_enable)|(unsigned(textures.texture1_enable)<<1)|(unsigned(textures.texture2_enable)<<2);
        material.depth_write=bool(ds.depth_write_enable);
        const auto stages=regs.texturing.GetTevStages();
        for(unsigned i=0;i<6;++i)material.tev[i]={stages[i].sources_raw,stages[i].modifiers_raw,
            stages[i].ops_raw,stages[i].const_color,stages[i].scales_raw};
        for(unsigned r=0;r<96;++r)for(unsigned c=0;c<4;++c)lens_values[r][c]=pica.vs_setup.uniforms.f[r][c].ToFloat32();
        if(regs.pipeline.num_vertices==18)lens_kind=MM3D::LensInterpolation::Identify(lens_values,material);
        else letterbox_kind=MM3D::LetterboxInterpolation::Identify(lens_values,material);
    }
    bool wide_bypass=false;
    if(wide_top && regs.pipeline.num_vertices<=24 && !write_depth_fb) {
        const auto& textures=regs.texturing.main_config;
        const auto& merger=regs.framebuffer.output_merger;
        const auto scissor=fb_helper.Scissor();
        wide_bypass=MM3D::WidescreenProbe::Observe({pica.vs_setup.GetProgramCodeHash(),
            pica.vs_setup.GetSwizzleDataHash(),u32(regs.pipeline.num_vertices),
            unsigned(wide_viewport.GetWidth()),unsigned(wide_viewport.GetHeight()),
            unsigned(textures.texture0_enable)|(unsigned(textures.texture1_enable)<<1)|(unsigned(textures.texture2_enable)<<2),
            unsigned(merger.alpha_blending.factor_source_rgb.Value())|
                (unsigned(merger.alpha_blending.factor_dest_rgb.Value())<<4)|
                (unsigned(merger.alpha_blending.blend_equation_rgb.Value())<<8)|
                (unsigned(merger.alphablend_enable)<<16),u32(merger.depth_color_mask)},
            {int(scissor.left),int(scissor.top),int(scissor.right),int(scissor.bottom)});
        if(wide_bypass) {
            const auto row=[&](unsigned r) {
                std::array<float,4> result{};
                for(unsigned c=0;c<4;++c)result[c]=pica.vs_setup.uniforms.f[r][c].ToFloat32();
                return result;
            };
            if(MM3D::WidescreenProbe::LocalLayoutPane(pica.vs_setup.GetProgramCodeHash(),
                pica.vs_setup.GetSwizzleDataHash(),u32(regs.pipeline.num_vertices),
                unsigned(textures.texture0_enable)|(unsigned(textures.texture1_enable)<<1)|
                    (unsigned(textures.texture2_enable)<<2),row(10),row(11),row(12)))
                wide_bypass=false;
        }
    }
    // All three lens passes must cover the same full viewport. Compressing
    // only the stencil masks leaves visible-state strips beside the purple cover.
    wide_bypass |= lens_kind.has_value();
    const float wide_scale=wide_top && !wide_bypass?MM3D::Widescreen::HorizontalScale:1.f;
    // Depth testing is a provisional world-draw filter, not a verified camera identity.
    // Keep zoom independent of the widescreen checkbox and exclude shadow/offscreen layouts.
    const auto& depth = regs.framebuffer.output_merger;
    const bool zoom_world = MM3D::Widescreen::supported_layout.load() &&
        !shadow_rendering && using_color_fb && !wide_bypass &&
        MM3D::Widescreen::IsTopViewport(wide_viewport.GetWidth(), wide_viewport.GetHeight()) &&
        depth.depth_test_enable != 0 &&
        depth.depth_test_func != Pica::FramebufferRegs::CompareFunc::Always &&
        depth.depth_test_func != Pica::FramebufferRegs::CompareFunc::Never;
    const float zoom_scale = zoom_world ?
        1.f / std::clamp(MM3D::Widescreen::camera_zoom_out.load(), 1.f, 1.5f) : 1.f;
    if(vs_data.clip_scale_x != zoom_scale || vs_data.clip_scale_y != wide_scale * zoom_scale) {
        vs_data.clip_scale_x = zoom_scale;
        vs_data.clip_scale_y = wide_scale * zoom_scale;
        vs_data_dirty = true;
    }
    if(wide_top) ++MM3D::Widescreen::frame_corrected_draws;
    MM3D::Textures::hide_current_draw = false;
    mm3d_draw_profiles.clear();
    panel_excluded = false;
    panel_draw_identities.clear();
    std::optional<std::array<float,4>> native_uv_bounds;
    if (accelerate) {
        Pica::VertexLoader loader(memory, regs.pipeline);
        Pica::AttributeBuffer input{}, defaults{};
        float min_x=1.f,min_y=1.f,max_x=0.f,max_y=0.f;
        const u32 attr_reg=regs.vs.GetRegisterForAttribute(1); // conventional texture0 input
        for (u32 i=vertex_info.vs_input_index_min; i<=vertex_info.vs_input_index_max; ++i) {
            loader.LoadVertex(regs.pipeline.vertex_attributes.GetPhysicalBaseAddress(), i, i, input, defaults);
            min_x=std::min(min_x,input[attr_reg][0].ToFloat32()); min_y=std::min(min_y,input[attr_reg][1].ToFloat32());
            max_x=std::max(max_x,input[attr_reg][0].ToFloat32()); max_y=std::max(max_y,input[attr_reg][1].ToFloat32());
        }
        if (max_x>=min_x && max_y>=min_y) {
            native_uv_bounds=std::array{min_x,min_y,max_x,max_y};
            MM3D::Profiles::SetDrawTexcoordBounds(min_x,min_y,max_x,max_y);
        }
    } else if (!vertex_batch.empty()) {
        float min_x=1.f,min_y=1.f,max_x=0.f,max_y=0.f;
        for (const auto& v:vertex_batch) { min_x=std::min(min_x,v.tex_coord0.x); min_y=std::min(min_y,v.tex_coord0.y); max_x=std::max(max_x,v.tex_coord0.x); max_y=std::max(max_y,v.tex_coord0.y); }
        if(max_x>=min_x && max_y>=min_y)native_uv_bounds=std::array{min_x,min_y,max_x,max_y};
        MM3D::Profiles::SetDrawTexcoordBounds(min_x,min_y,max_x,max_y);
    }
    MM3D::Minimap::marker_draw=false;
#endif
    bool overwrites_color = hints.overwrites_color && write_color_fb && !shadow_rendering;
    const bool overwrites_depth = hints.overwrites_depth && write_depth_fb && !shadow_rendering;
    SyncTextureUnits(framebuffer, draw_rect, overwrites_color, own_pixel_units, hints.texel_bounds);
    framebuffer = fb_helper.Refresh();
    draw_framebuffer = framebuffer;
    if (own_pixel != 0) {
        // (What it overwrites it reads first: a pass that begins with it loads the colour)
        overwrites_color = false;
    }
    SyncUtilityTextures(framebuffer);

#ifdef ENABLE_MM3D_PRESENTATION
    const bool use_pause=pause_draw[0]||pause_draw[1]||pause_draw[2]||pause_draw[3];
    const auto inventory_owner=MM3D::InventoryInterpolation::Owner(MM3D::RenderGuestFrames(),
        MM3D::LinkPoseCapture::interpolation_generation.load());
    const bool padded_scene_copy=[&] {
        if(!MM3D::CameraMidpoint::present_60.load() || !replay_geometry || shadow_rendering ||
           !using_color_fb || use_pause ||
           !MM3D::Widescreen::IsTopViewport(wide_viewport.GetWidth(),wide_viewport.GetHeight()) ||
           pica.vs_setup.GetProgramCodeHash()!=0x89b1ab98da3d9241ULL ||
           pica.vs_setup.GetSwizzleDataHash()!=0x6f0b398b1fc186a9ULL)return false;
        const auto frame=MM3D::RenderGuestFrames();
        const auto& row=pica.vs_setup.uniforms.f[3];
        const bool ortho=row.x.ToFloat32()==0 && row.y.ToFloat32()==0 &&
            row.z.ToFloat32()==0 && row.w.ToFloat32()==1;
        const auto& blend=pipeline_info.state.blending;
        const auto& textures=regs.texturing.main_config;
        const unsigned texture_mask=unsigned(textures.texture0_enable)|
            (unsigned(textures.texture1_enable)<<1)|(unsigned(textures.texture2_enable)<<2);
        using BF=Pica::FramebufferRegs::BlendFactor;
        const bool opaque=blend.blend_enable && blend.src_color_blend_factor==BF::One &&
            blend.dst_color_blend_factor==BF::Zero &&
            blend.color_blend_eq==Pica::FramebufferRegs::BlendEquation::Add && blend.color_write_mask==15;
        if(!MM3D::ScreenShrink::native_normalized.load() || !ortho || !opaque ||
           regs.pipeline.num_vertices!=4 || texture_mask!=1 || !native_uv_bounds ||
           !midpoint_scene_clear.Pending(frame) ||
           midpoint_scene_clear.target!=regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress() ||
           pipeline_info.state.depth_stencil.depth_test_enable ||
           regs.framebuffer.output_merger.alpha_test.enable ||
           regs.texturing.texture0.type!=Pica::TexturingRegs::TextureConfig::Texture2D ||
           !midpoint_scene_copies.PaddedTextureContains(frame,
               regs.texturing.texture0.GetPhysicalAddress(),regs.texturing.texture0.width,
               regs.texturing.texture0.height,
               regs.texturing.texture0_format==Pica::TexturingRegs::TextureFormat::RGBA8))return false;
        const auto stages=regs.texturing.GetTevStages();
        for(unsigned i=0;i<stages.size();++i) {
            const auto& stage=stages[i];
            if(stage.sources_raw!=(i?0x0fff0fffU:0x0ee30ee3U) || stage.modifiers_raw ||
               stage.ops_raw || stage.scales_raw || stage.const_color!=(i?0xffffffffU:0U))return false;
        }
        MM3D::CameraMidpoint::Matrix projection{},model=MM3D::CameraMidpoint::Identity();
        for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c) {
            projection[r][c]=pica.vs_setup.uniforms.f[r][c].ToFloat32();
            if(r<3)model[r][c]=pica.vs_setup.uniforms.f[20+r][c].ToFloat32();
        }
        return MM3D::CameraMidpoint::NormalizedShrinkMesh(projection,model,*native_uv_bounds);
    }();
    // This texture already contains the widescreen-corrected scene and HUD.
    // A second clip correction squeezes only native frames: midpoint replay
    // omits this redundant copy. Keep both presentations at the same width.
    if(padded_scene_copy && (vs_data.clip_scale_x!=1.f || vs_data.clip_scale_y!=1.f)) {
        vs_data.clip_scale_x=vs_data.clip_scale_y=1.f;
        vs_data_dirty=true;
    }
    using AtlasBF=Pica::FramebufferRegs::BlendFactor;
    const auto& atlas_blend=pipeline_info.state.blending;
    const bool atlas_supported=!shadow_rendering &&
        !pipeline_info.state.depth_stencil.stencil_test_enable && !write_depth_fb &&
        (!pipeline_info.state.depth_stencil.depth_test_enable ||
         pipeline_info.state.depth_stencil.depth_compare_op==Pica::FramebufferRegs::CompareFunc::Always) &&
        atlas_blend.blend_enable && atlas_blend.src_color_blend_factor==AtlasBF::SourceAlpha &&
        atlas_blend.dst_color_blend_factor==AtlasBF::OneMinusSourceAlpha &&
        atlas_blend.color_blend_eq==Pica::FramebufferRegs::BlendEquation::Add &&
        (atlas_blend.color_write_mask&7)==7 && regs.lighting.disable.Value()!=0 &&
        regs.texturing.texture0.type==Pica::TexturingRegs::TextureConfig::Texture2D;
    std::erase_if(mm3d_draw_profiles,[&](const auto& p){
        if(p.atlas_selection && !atlas_supported) { ++MM3D::prompt_unsupported; return true; }
        return false;
    });
    MM3D::Atlas::Uniforms guest_regions;
    // Overlapping guest groups use the first match, so the same pixels are never drawn twice.
    std::erase_if(mm3d_draw_profiles,[&](const auto& p){
        if(!p.atlas_selection || p.presentation) return false;
        MM3D::Atlas::Uniforms mask;
        if(!MM3D::Atlas::Build(p,mask) || MM3D::Atlas::Overlaps(guest_regions,mask)) {++MM3D::prompt_unsupported;return true;}
        auto combined=guest_regions;
        for(int i=0;i<mask.info[0];++i) if(!MM3D::Atlas::Add(combined,mask.regions[i])) {++MM3D::prompt_unsupported;return true;}
        guest_regions=combined;return false;
    });
    const bool had_atlas=atlas_uniforms.info[0]>0||atlas_uniforms.info[2]||atlas_uniforms.pause[0]||atlas_uniforms.pause[1]||atlas_uniforms.pause[2]||atlas_uniforms.pause[3];
    guest_regions.pause=pause_draw;
    guest_regions.info[2]=padded_scene_copy?1:0;
    atlas_uniforms=guest_regions;
    atlas_uniforms.info[1]=1; // Original pass keeps everything outside the selected regions.
    fs_data_dirty |= had_atlas || guest_regions.info[0]>0 || use_pause || padded_scene_copy;
#endif

    bool uses_atlas = false;
#ifdef ENABLE_MM3D_PRESENTATION
    uses_atlas = guest_regions.info[0] > 0 || use_pause || padded_scene_copy;
#endif
    if (Common::Hitches::IsEnabled() && !regs.lighting.disable) [[unlikely]] {
        // Lights that add no colour, to see what leaving their lookups out would come to
        const u32 lights = regs.lighting.max_light_index + 1;
        u32 colourless = 0;
        for (u32 n = 0; n < lights; n++) {
            const auto& light = regs.lighting.light[regs.lighting.light_enable.GetNum(n)];
            const auto none = [](const Pica::LightingRegs::LightColor& colour) {
                return colour.r == 0 && colour.g == 0 && colour.b == 0;
            };
            if (none(light.ambient) && none(light.diffuse) && none(light.specular_0) &&
                none(light.specular_1)) {
                colourless++;
            }
        }
        Common::Hitches::NoteLitDraw(lights, colourless);
    }

    // Sync and bind the shader. With Z-buffering the viewport applies the PICA depth range, so
    // the shader does not write depth and the host GPU can reject hidden fragments early.
    const auto depth_range = Pica::Shader::GetViewportDepthRange(regs.rasterizer);
    // A scissor that keeps the inside of a rectangle is done with the scissor of the draw
    const bool host_scissor =
        regs.rasterizer.scissor_test.mode == Pica::RasterizerRegs::ScissorMode::Include;
    // A draw that writes no colour (a stencil mask, depth-only geometry) still has the scene's
    // lighting and combiner state set. Unless the alpha test can drop fragments by it, or the
    // shader writes a shadow map itself, what that state computes goes nowhere: such a draw
    // gets a shader without it. A GPU that cannot leave an unused fragment shader out runs it
    // for every pixel otherwise (an Adreno 6xx does: 1.9 ms for one mask of 1.2 million pixels
    // in Luigi's Mansion: Dark Moon at 5x).
    const auto& alpha_test = regs.framebuffer.output_merger.alpha_test;
    const bool color_unused =
        !write_color_fb && !shadow_rendering &&
        (alpha_test.enable == 0 || alpha_test.func == Pica::FramebufferRegs::CompareFunc::Always);
    // The lighting tables first: those that hold 0 or 1 throughout are put in the shader
    SyncAndUploadLUTsLF();
    const bool fold_tables = !regs.lighting.disable;
    const u64 flat_tables =
        fold_tables ? u64{lut_flat_zero} | (u64{lut_flat_one} << 32) : u64{0};
    stand_in_draw = StandInDraw{
        .depth_from_viewport = depth_range.has_value(),
        .host_scissor = host_scissor,
        .color_unused = color_unused,
        .rows_from_top = rows_from_top,
        .own_pixel = own_pixel,
        .flat_tables = flat_tables,
    };
    if (!uses_atlas && site_matches && site->has_fs && site->fs_depth_from_viewport == depth_range.has_value() &&
        site->fs_host_scissor == host_scissor && site->fs_color_unused == color_unused &&
        site->fs_rows_from_top == rows_from_top && site->fs_own_pixel == own_pixel &&
        site->fs_flat_tables == flat_tables) {
        pipeline_cache.RestoreShader(ProgramType::FS, site->fs);
    } else {
        pipeline_cache.UseFragmentShader(regs, user_config, depth_range.has_value(), host_scissor,
                                         color_unused, rows_from_top,
                                         static_cast<u32>(flat_tables),
                                         static_cast<u32>(flat_tables >> 32), own_pixel, uses_atlas);
        if (site && !uses_atlas) {
            site->fs = pipeline_cache.ChosenFor(ProgramType::FS);
            site->has_fs = true;
            site->fs_depth_from_viewport = depth_range.has_value();
            site->fs_host_scissor = host_scissor;
            site->fs_color_unused = color_unused;
            site->fs_rows_from_top = static_cast<u8>(rows_from_top);
            site->fs_own_pixel = static_cast<u8>(own_pixel);
            site->fs_flat_tables = flat_tables;
        }
    }
    pipeline_info.dynamic_info.depth_min = depth_range ? depth_range->min_depth : 0.f;
    pipeline_info.dynamic_info.depth_max = depth_range ? depth_range->max_depth : 1.f;
    if (Common::Hitches::IsEnabled()) [[unlikely]] {
        // Measuring: what differs in the key of the fragment shader where it changes
        const u64 fs_hash = pipeline_cache.ChosenFor(ProgramType::FS).hash;
        if (fs_hash != census_fs_hash) {
            census_fs_hash = fs_hash;
            Pica::Shader::FSConfig fs{regs};
            fs.lighting.FoldFlatTables(static_cast<u32>(flat_tables),
                                       static_cast<u32>(flat_tables >> 32));
            fs.framebuffer.depth_from_viewport.Assign(depth_range.has_value());
            fs.texture.rows_from_top.Assign(rows_from_top);
            fs.texture.own_pixel.Assign(own_pixel);
            if (host_scissor && fs.framebuffer.scissor_test_mode ==
                                    Pica::RasterizerRegs::ScissorMode::Include) {
                fs.framebuffer.scissor_test_mode.Assign(
                    Pica::RasterizerRegs::ScissorMode::Disabled);
            }
            if (color_unused) {
                fs.KeepDepthOnly();
            }
            NoteFragmentShaderChange(fs);
        }
    }

    // Sync the LUTs within the texture buffer
    SyncAndUploadLUTs();

    if (!regs.lighting.disable) {
        CountLightingLookups(static_cast<u64>(draw_rect.GetWidth()) * draw_rect.GetHeight());
    }

#ifdef ENABLE_MM3D_PRESENTATION
    if (MM3D::Trace::active.load() || MM3D::CameraCapture::active.load()) {
        MM3D::Trace::Uniforms observed{};
        if (accelerate) {
            for (unsigned slot = 0; slot < 96; ++slot) {
                const auto& value = pica.vs_setup.uniforms.f[slot];
                observed[slot] = {value.x.ToFloat32(), value.y.ToFloat32(),
                                  value.z.ToFloat32(), value.w.ToFloat32()};
            }
        }
        if(!shadow_rendering && using_color_fb) {
            MM3D::CameraCapture::Observe(MM3D::RenderGuestFrames(), pica.vs_setup.GetProgramCodeHash(),
                pica.vs_setup.GetSwizzleDataHash(), regs.pipeline.num_vertices, accelerate,
                wide_viewport.GetWidth(), wide_viewport.GetHeight(),
                u32(regs.framebuffer.output_merger.depth_color_mask), observed,
                {.vertex_base=regs.pipeline.vertex_attributes.GetPhysicalBaseAddress(),
                 .first_vertex=accelerate ? vertex_info.vs_input_index_min : 0,
                 .last_vertex=accelerate ? vertex_info.vs_input_index_max : 0,
                 .index_offset=is_indexed ? u32(regs.pipeline.index_array.offset) : 0,
                 .topology=u32(regs.pipeline.triangle_topology.Value()),
                 .indexed=is_indexed, .index16=is_indexed && regs.pipeline.index_array.format!=0,
                 .valid=accelerate});
        }
        MM3D::Trace::Observe(MM3D::RenderGuestFrames(), pica.vs_setup.GetProgramCodeHash(),
            pica.vs_setup.GetSwizzleDataHash(), regs.pipeline.num_vertices, accelerate, observed,
            std::span<const u32>(pica.vs_setup.GetProgramCode()).first(
                std::min<u32>(pica.vs_setup.GetBiggestProgramSize(), Pica::MAX_PROGRAM_CODE_LENGTH)));
    }
#endif
#ifdef ENABLE_MM3D_PRESENTATION
    const bool glare_candidate=[&] {
        using BF=Pica::FramebufferRegs::BlendFactor;
        const auto& blend=pipeline_info.state.blending;
        const auto& depth=pipeline_info.state.depth_stencil;
        const auto& texture=regs.texturing.main_config;
        if(!MM3D::CameraMidpoint::present_60.load() || shadow_rendering || !using_color_fb ||
           !MM3D::Widescreen::IsTopViewport(wide_viewport.GetWidth(),wide_viewport.GetHeight()) ||
           pica.vs_setup.GetProgramCodeHash()!=0x89b1ab98da3d9241ULL ||
           pica.vs_setup.GetSwizzleDataHash()!=0x6f0b398b1fc186a9ULL ||
           regs.pipeline.num_vertices!=72 || !blend.blend_enable ||
           blend.src_color_blend_factor!=BF::SourceAlpha || blend.dst_color_blend_factor!=BF::One ||
           blend.color_blend_eq!=Pica::FramebufferRegs::BlendEquation::Add || blend.color_write_mask!=15 ||
           depth.depth_test_enable || depth.depth_write_enable || depth.stencil_test_enable ||
           !texture.texture0_enable || texture.texture1_enable || texture.texture2_enable)return false;
        MM3D::CameraMidpoint::Matrix projection{},model=MM3D::CameraMidpoint::Identity();
        for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)projection[r][c]=pica.vs_setup.uniforms.f[r][c].ToFloat32();
        for(unsigned r=0;r<3;++r)for(unsigned c=0;c<4;++c)model[r][c]=pica.vs_setup.uniforms.f[20+r][c].ToFloat32();
        MM3D::GlareInterpolation::Tev tev{};const auto stages=regs.texturing.GetTevStages();
        for(unsigned i=0;i<6;++i)tev[i]={stages[i].sources_raw,stages[i].modifiers_raw,
            stages[i].ops_raw,stages[i].const_color,stages[i].scales_raw};
        return MM3D::GlareInterpolation::ScreenDraw(projection,model,tev);
    }();
    // The original PICA palette is still available when vertices ran on the CPU.
    // Capture both methods so actor poses can be correlated with their actual draws.
    if(MM3D::LinkPoseCapture::Recording() && !shadow_rendering && using_color_fb &&
       MM3D::Widescreen::IsTopViewport(wide_viewport.GetWidth(),wide_viewport.GetHeight()) &&
       pica.vs_setup.GetProgramCodeHash()==0x89b1ab98da3d9241ULL &&
       pica.vs_setup.GetSwizzleDataHash()==0x6f0b398b1fc186a9ULL) {
        MM3D::LinkPoseCapture::Draw sample;
        sample.frame=MM3D::RenderGuestFrames();sample.vertices=regs.pipeline.num_vertices;
        sample.vertex_base=regs.pipeline.vertex_attributes.GetPhysicalBaseAddress();
        sample.index_offset=is_indexed?u32(regs.pipeline.index_array.offset):0;
        for(unsigned bone=0;bone<10;++bone)for(unsigned i=0;i<12;++i)
            sample.palette[bone][i]=pica.vs_setup.uniforms.f[20+bone*3+i/4][i%4].ToFloat32();
        MM3D::LinkPoseCapture::Observe(std::move(sample));
    }
#endif
#ifdef ENABLE_MM3D_PRESENTATION
    if(MM3D::EffectCapture::Recording(MM3D::RenderGuestFrames()) && !shadow_rendering && using_color_fb &&
       MM3D::Widescreen::IsTopViewport(wide_viewport.GetWidth(),wide_viewport.GetHeight())) {
        MM3D::EffectCapture::Draw d;
        d.frame=MM3D::RenderGuestFrames();d.shader=pica.vs_setup.GetProgramCodeHash();
        d.swizzle=pica.vs_setup.GetSwizzleDataHash();d.vertices=regs.pipeline.num_vertices;
        d.base=regs.pipeline.vertex_attributes.GetPhysicalBaseAddress();
        d.offset=is_indexed?u32(regs.pipeline.index_array.offset):0;
        d.indexed=is_indexed;d.accelerated=accelerate;
        d.textures={regs.texturing.texture0.GetPhysicalAddress(),regs.texturing.texture1.GetPhysicalAddress(),regs.texturing.texture2.GetPhysicalAddress()};
        const auto& b=pipeline_info.state.blending;
        d.state={unsigned(b.blend_enable),unsigned(b.src_color_blend_factor.Value()),unsigned(b.dst_color_blend_factor.Value()),
            unsigned(b.color_blend_eq.Value()),unsigned(b.color_write_mask),
            unsigned(pipeline_info.state.depth_stencil.depth_test_enable),unsigned(pipeline_info.state.depth_stencil.stencil_test_enable)};
        d.depth_write=bool(pipeline_info.state.depth_stencil.depth_write_enable);
        const auto& native_fb=regs.framebuffer.framebuffer;
        d.framebuffer=native_fb.GetColorBufferPhysicalAddress();
        d.framebuffer_width=native_fb.GetWidth();d.framebuffer_height=native_fb.GetHeight();
        d.framebuffer_format=unsigned(native_fb.color_format.Value());
        const auto& texture_units=regs.texturing.main_config;
        d.texture_mask=unsigned(texture_units.texture0_enable)|
            (unsigned(texture_units.texture1_enable)<<1)|(unsigned(texture_units.texture2_enable)<<2);
        d.alpha_blend={unsigned(b.src_alpha_blend_factor.Value()),unsigned(b.dst_alpha_blend_factor.Value()),
            unsigned(b.alpha_blend_eq.Value())};
        const auto& merger=regs.framebuffer.output_merger;
        d.alpha_test={unsigned(merger.alpha_test.enable),unsigned(merger.alpha_test.func.Value()),unsigned(merger.alpha_test.ref)};
        const auto& stencil_state=pipeline_info.state.depth_stencil;
        const auto& dynamic=pipeline_info.dynamic_info;
        d.stencil={unsigned(stencil_state.stencil_test_enable),unsigned(stencil_state.stencil_compare_op.Value()),
            dynamic.stencil_reference,dynamic.stencil_compare_mask,dynamic.stencil_write_mask,
            unsigned(stencil_state.stencil_fail_op.Value()),unsigned(stencil_state.stencil_depth_fail_op.Value()),
            unsigned(stencil_state.stencil_pass_op.Value())};
        d.clip_scale={vs_data.clip_scale_x,vs_data.clip_scale_y};
        const bool small_stencil=stencil_state.stencil_test_enable && d.vertices<=144;
        if(small_stencil && !accelerate && vertex_batch.size()<=432) {
            for(const auto& vertex:vertex_batch)
                d.clip_positions.push_back({vertex.position.x,vertex.position.y,vertex.position.z,vertex.position.w});
        }
        d.blend_constant=merger.blend_const.raw;
        const auto stages=regs.texturing.GetTevStages();
        for(unsigned i=0;i<stages.size();++i)
            d.tev[i]={stages[i].sources_raw,stages[i].modifiers_raw,stages[i].ops_raw,
                stages[i].const_color,stages[i].scales_raw};
        for(unsigned r=0;r<96;++r)for(unsigned c=0;c<4;++c)d.uniforms[r][c]=pica.vs_setup.uniforms.f[r][c].ToFloat32();
        // Capture full ripple and four-attribute debris strips, including
        // Majora's hundred-fragment burst (600 submitted vertices).
        const bool particle_strip=d.vertices<=768 &&
            regs.pipeline.triangle_topology==Pica::PipelineRegs::TriangleTopology::Strip &&
            regs.vs.GetRegisterForAttribute(0)==0 &&
            ((regs.vs.max_input_attribute_index==2 && regs.vs.GetRegisterForAttribute(1)==3 &&
              regs.vs.GetRegisterForAttribute(2)==4) ||
             (regs.vs.max_input_attribute_index==3 && regs.vs.GetRegisterForAttribute(1)==1 &&
              regs.vs.GetRegisterForAttribute(2)==3 && regs.vs.GetRegisterForAttribute(3)==4));
        const unsigned cpu_capture_limit=particle_strip?768u:144u;
        if(cpu_interpolation && pica.CanReplayCpuVertices() &&
           d.shader==0x89b1ab98da3d9241ULL && d.vertices<=cpu_capture_limit &&
           (glare_candidate || small_stencil || (b.blend_enable && b.src_color_blend_factor==Pica::FramebufferRegs::BlendFactor::SourceAlpha &&
           (pipeline_info.state.depth_stencil.depth_test_enable || d.vertices==4)))) {
            const auto& replay=pica.GetCpuVertexReplay();
            if(replay.Inputs().size()<=cpu_capture_limit && replay.Order().size()<=cpu_capture_limit) {
                d.cpu_topology=unsigned(regs.pipeline.triangle_topology.Value());
                d.cpu_attribute_count=unsigned(regs.vs.max_input_attribute_index)+1;
                for(unsigned a=0;a<16;++a)d.cpu_input_registers[a]=regs.vs.GetRegisterForAttribute(a);
                d.cpu_inputs.resize(replay.Inputs().size());
                for(std::size_t i=0;i<replay.Inputs().size();++i)
                    for(unsigned a=0;a<16;++a)for(unsigned c=0;c<4;++c)
                        d.cpu_inputs[i][a][c]=replay.Inputs()[i][a][c].ToFloat32();
                d.cpu_order=replay.Order();
            }
        }
        if(accelerate && d.shader==0x89b1ab98da3d9241ULL && d.vertices<=144 &&
           (glare_candidate || small_stencil || (b.blend_enable && b.src_color_blend_factor==Pica::FramebufferRegs::BlendFactor::SourceAlpha &&
           (pipeline_info.state.depth_stencil.depth_test_enable || d.vertices==4)))) {
            const auto& attributes=regs.pipeline.vertex_attributes;
            for(unsigned i=0;i<12;++i)d.formats[i]={unsigned(attributes.GetFormat(i)),
                attributes.GetNumElements(i),regs.vs.GetRegisterForAttribute(i)};
            unsigned total=0;
            for(const auto& loader:attributes.attribute_loaders) {
                if(!loader.component_count || !loader.byte_count ||
                   vertex_info.vs_input_index_max<vertex_info.vs_input_index_min)continue;
                const u64 address=u64(attributes.GetPhysicalBaseAddress())+loader.data_offset+
                    u64(vertex_info.vs_input_index_min)*loader.byte_count;
                const u64 size=(u64(vertex_info.vs_input_index_max)-vertex_info.vs_input_index_min+1)*loader.byte_count;
                if(address>0xffffffff || !size || size>4096 || total+size>8192)continue;
                const auto src=memory.GetPhysicalRef(static_cast<PAddr>(address));
                if(src.GetSize()<size)continue;
                MM3D::EffectCapture::Buffer buffer;
                buffer.first=vertex_info.vs_input_index_min;buffer.last=vertex_info.vs_input_index_max;
                buffer.stride=loader.byte_count;
                for(unsigned i=0;i<loader.component_count && i<12;++i)buffer.components.push_back(loader.GetComponent(i));
                buffer.bytes.assign(src.GetPtr(),src.GetPtr()+size);total+=unsigned(size);
                d.buffers.push_back(std::move(buffer));
            }
        }
        MM3D::EffectCapture::Observe(std::move(d));
    }
#endif
    UploadUniforms(accelerate);
#ifdef ENABLE_MM3D_PRESENTATION
    if (MM3D::Textures::hide_current_draw) {
        MM3D::Textures::hidden.fetch_add(1);
        return true;
    }
    if (MM3D::draw_probe.Hide(MM3D::RenderGuestFrames(), pica.vs_setup.GetProgramCodeHash(),
                              regs.pipeline.num_vertices, accelerate)) {
        return true;
    }
#endif

    // CPU geometry must be uploaded outside recording scopes: Map can drain
    // batches or submit work. Retain immutable offsets for both target draws.
    struct CpuDraw { u32 offset{}, count{}; };
    CpuDraw native_cpu_draw{}, midpoint_cpu_draw{}, splash_old_cpu_draw{};
    bool use_midpoint_cpu_draw = false;
    const auto upload_cpu_draw = [&](const std::vector<HardwareVertex>& vertices) {
        CpuDraw draw;
        draw.count = static_cast<u32>(vertices.size());
        if (!draw.count) return draw;
        const u32 bytes = draw.count * sizeof(HardwareVertex);
        const auto [data, offset, invalidated] = stream_buffer.Map(bytes, sizeof(HardwareVertex));
        std::memcpy(data, vertices.data(), bytes);
        stream_buffer.Commit(bytes);
        draw.offset = offset;
        return draw;
    };
    if (cpu_interpolation) native_cpu_draw = upload_cpu_draw(vertex_batch);

    // Begin rendering
    // Mapping indices may submit work and end an open pass. In batched mode
    // upload once before beginning the native pass, then reuse for its replays.
    if (accelerate && is_indexed && scheduler.ReplayBatchingEnabled()) SetupIndexArray();
    Scheduler::NativeDrawScope native_draw_scope{scheduler,
        (accelerate || cpu_interpolation) && !shadow_rendering};
    // Begin rendering
    CITRA_FRAME_DUMP("  vk draw rect {},{} {}x{}", draw_rect.left, draw_rect.bottom,
                     draw_rect.GetWidth(), draw_rect.GetHeight());
#ifdef CITRA_ENABLE_TRACE_MARKERS
    if (VideoCore::FrameStateDump::IsActive() && !regs.lighting.disable) {
        // What the lighting tables of this draw hold: the range of their values, and whether
        // they are flat (one value, no slope), in which case a lookup tells nothing
        const auto describe = [&](std::string_view name, u32 index) {
            const auto& lut = pica.lighting.luts[index];
            f32 low = 1.f, high = 0.f;
            bool flat = true;
            for (const auto& entry : lut) {
                low = std::min(low, entry.ToFloat());
                high = std::max(high, entry.ToFloat());
                flat = flat && entry.DiffToFloat() == 0.f;
            }
            flat = flat && low == high;
            return fmt::format(" {}={:.3f}..{:.3f}{}", name, low, high, flat ? " flat" : "");
        };
        std::string text = "  luts:";
        text += describe("D0", 0) + describe("D1", 1) + describe("FR", 3) + describe("RB", 4) +
                describe("RG", 5) + describe("RR", 6);
        for (u32 i = 0; i <= regs.lighting.max_light_index; i++) {
            const u32 num = regs.lighting.light_enable.GetNum(i);
            text += describe(fmt::format("SP{}", num), 8 + num);
            text += describe(fmt::format("DA{}", num), 16 + num);
        }
        CITRA_FRAME_DUMP("{}", text);
    }
#endif
    if (framebuffer->color_id) {
        // Where the colour target is written: its second image is kept up with it only there
        Surface& color_target = res_cache.GetSurface(framebuffer->color_id);
        if (shadow_rendering) {
            color_target.NoteAllWritten();
        } else if (color_target.TracksWritten()) {
            color_target.NoteWritten(WrittenBy(accelerate, is_indexed, draw_rect,
                                               fb_helper.Viewport(), color_target.GetResScale()));
        } else {
            color_target.NoteWritten(draw_rect);
        }
    }
    // The draw is confined to that rectangle. If it overwrites all of it and a render pass
    // begins with it, there is nothing in the rectangle for the pass to load.
    TellDrawReads();
    {
        // Whether the draw's outcome depends on what its depth and stencil buffer holds: a
        // depth test that can fail, or a stencil test. (One that always passes only writes.)
        using CompareFunc = Pica::FramebufferRegs::CompareFunc;
        const auto& merger = regs.framebuffer.output_merger;
        const bool tests_depth =
            framebuffer->depth_id && !shadow_rendering &&
            ((merger.depth_test_enable != 0 &&
              merger.depth_test_func.Value() != CompareFunc::Always &&
              merger.depth_test_func.Value() != CompareFunc::Never) ||
             (has_stencil && pipeline_info.state.depth_stencil.stencil_test_enable));
        renderpass_cache.NoteDrawTestsDepth(tests_depth);
    }
    renderpass_cache.BeginRendering(framebuffer, draw_rect, overwrites_color, overwrites_depth);
    renderpass_cache.SetClearDeferral(false);

    // Configure viewport and scissor
    const auto viewport = fb_helper.Viewport();
    pipeline_info.dynamic_info.viewport = Common::Rectangle<f32>{
        viewport.x,
        viewport.y,
        viewport.x + viewport.width,
        viewport.y + viewport.height,
    };
    pipeline_info.dynamic_info.scissor = draw_rect;
    if (host_scissor) {
        // The same pixels the shader's test would keep: those from x1, y1 up to x2, y2
        const s32 left = std::max(static_cast<s32>(draw_rect.left), scissor_x1);
        const s32 right = std::max(left, std::min(static_cast<s32>(draw_rect.right), scissor_x2));
        const s32 bottom = std::max(static_cast<s32>(draw_rect.bottom), scissor_y1);
        const s32 top = std::max(bottom, std::min(static_cast<s32>(draw_rect.top), scissor_y2));
        pipeline_info.dynamic_info.scissor =
            Common::Rectangle<u32>{static_cast<u32>(left), static_cast<u32>(top),
                                   static_cast<u32>(right), static_cast<u32>(bottom)};
    }

    // Whether the draw's depth can be drawn first, and whether it ends a run of draws held back
    // for that: see DepthFirst for why these and no others
    {
        using Func = Pica::FramebufferRegs::CompareFunc;
        using Factor = Pica::FramebufferRegs::BlendFactor;
        using Equation = Pica::FramebufferRegs::BlendEquation;
        const auto& depth_stencil = pipeline_info.state.depth_stencil;
        const auto& blending = pipeline_info.state.blending;
        const Func func = depth_stencil.depth_compare_op;
        const bool writes_depth =
            depth_stencil.depth_test_enable && depth_stencil.depth_write_enable;
        const bool usual =
            !shadow_rendering && regs.framebuffer.output_merger.fragment_operation_mode ==
                                     Pica::FramebufferRegs::FragmentOperationMode::Default;
        const bool replaces = blending.blend_enable
                                  ? blending.src_color_blend_factor == Factor::One &&
                                        blending.dst_color_blend_factor == Factor::Zero &&
                                        blending.src_alpha_blend_factor == Factor::One &&
                                        blending.dst_alpha_blend_factor == Factor::Zero &&
                                        blending.color_blend_eq == Equation::Add &&
                                        blending.alpha_blend_eq == Equation::Add
                                  : blending.logic_op == Pica::FramebufferRegs::LogicOp::Copy;
        // Covers what is below it wherever it passes: all four channels, nothing mixed in
        const bool covers = replaces && !blending.rgb_blend_emulation &&
                            !blending.alpha_blend_emulation && blending.color_write_mask == 0xF &&
                            !color_unused;
        // A draw that writes depth where it lets what is below show (blended, or without all
        // the channels): a solid draw behind it that comes after it is not seen, and yet its
        // depth, drawn first, would turn away what was drawn before both and shows through
        depth_first->veils =
            writes_depth && !covers &&
            (Common::TraceMarkers::Experiments5() & Common::TraceMarkers::DepthFirstPastVeils) == 0;
        depth_first->ends_run = !usual || depth_stencil.stencil_test_enable || depth_first->veils ||
                                (writes_depth && func != Func::LessThan &&
                                 func != Func::LessThanOrEqual && func != Func::Never);
        const auto scissor_mode = regs.rasterizer.scissor_test.mode.Value();
        const bool scissor_outside_shader =
            scissor_mode == Pica::RasterizerRegs::ScissorMode::Disabled ||
            (scissor_mode == Pica::RasterizerRegs::ScissorMode::Include && host_scissor);
        depth_first->eligible = accelerate && !depth_first->ends_run && writes_depth &&
                                func == Func::LessThanOrEqual && needs_color_fb && needs_depth_fb &&
                                framebuffer->color_id && framebuffer->depth_id && covers &&
                                depth_range.has_value() &&
                                (alpha_test.enable == 0 || alpha_test.func == Func::Always) &&
                                scissor_outside_shader && !regs.rasterizer.clip_enable;
        depth_first->host_scissor = host_scissor;
    }

#ifdef ENABLE_MM3D_PRESENTATION
    auto guest_profile = std::find_if(mm3d_draw_profiles.begin(),mm3d_draw_profiles.end(),
        [](const auto& p){return !p.presentation && !p.atlas_selection && p.id == "@preview";});
    if (guest_profile == mm3d_draw_profiles.end())
        guest_profile = std::find_if(mm3d_draw_profiles.begin(),mm3d_draw_profiles.end(),
            [](const auto& p){return !p.presentation && !p.atlas_selection;});
    const auto transform_viewport=[&](const MM3D::Profiles::Profile& transform) {
        // Diagnostic screen-space transform; shader animation and guest data stay intact.
        // Preserve viewport orientation, including flipped/negative-height viewports.
        auto& bounds = pipeline_info.dynamic_info.viewport;
        const s32 dx = bounds.right - bounds.left;
        const s32 dy = bounds.bottom - bounds.top;
        if (std::abs(dx) >= 2 && std::abs(dy) >= 2) {
            const float scale = std::clamp(transform.scale, .1f, 2.f);
            const s32 width = static_cast<s32>(dx * scale);
            const s32 height = static_cast<s32>(dy * scale);
            const s32 cx = bounds.left + dx / 2 + static_cast<s32>(dx * transform.y);
            const s32 cy = bounds.top + dy / 2 + static_cast<s32>(dy * transform.x);
            bounds.left = cx - width / 2;
            bounds.top = cy - height / 2;
            bounds.right = bounds.left + width;
            bounds.bottom = bounds.top + height;
            // Crop follows the transformed draw. Display X/Y are rotated relative to PICA X/Y.
            const auto& crop = transform.crop;
            auto& scissor = pipeline_info.dynamic_info.scissor;
            const s32 min_x = std::min(bounds.left,bounds.right), min_y = std::min(bounds.top,bounds.bottom);
            const s32 size_x = std::abs(bounds.right-bounds.left), size_y = std::abs(bounds.bottom-bounds.top);
            const s32 left = std::clamp<s32>(min_x+size_x*(1.f-crop[3]),scissor.left,scissor.right);
            const s32 right = std::clamp<s32>(min_x+size_x*(1.f-crop[1]),left,scissor.right);
            const s32 bottom = std::clamp<s32>(min_y+size_y*crop[0],scissor.bottom,scissor.top);
            const s32 top = std::clamp<s32>(min_y+size_y*crop[2],bottom,scissor.top);
            scissor = {u32(left),u32(top),u32(right),u32(bottom)};
            MM3D::Textures::scaled_draws.fetch_add(1);
        }
    };
    if (guest_profile != mm3d_draw_profiles.end()) transform_viewport(*guest_profile);
    MM3D::draw_probe.ObserveScissor(MM3D::RenderGuestFrames(),
        pica.vs_setup.GetProgramCodeHash(), regs.pipeline.num_vertices,
        pipeline_info.dynamic_info.scissor.left, pipeline_info.dynamic_info.scissor.top,
        pipeline_info.dynamic_info.scissor.right, pipeline_info.dynamic_info.scissor.bottom);
    if(guest_regions.info[0]>0 || padded_scene_copy) pipeline_cache.BindPipeline(pipeline_info,true);
#endif

    // Every replay must use the same geometry path as the original draw. CPU
    // shader output is already a triangle list in vertex_batch; do not route it
    // through the accelerated path's guest attribute/index bindings.
    const auto draw_batch = [&]() -> bool {
        if (accelerate) {
            return AccelerateDrawBatchInternal(is_indexed, hints.subpixel_cull_mask);
        }
        if (cpu_interpolation) {
            const auto cpu_draw = use_midpoint_cpu_draw ? midpoint_cpu_draw : native_cpu_draw;
            if (!cpu_draw.count) {
                return true;
            }
            GraphicsPipeline* const pipeline = pipeline_cache.FindPipeline(pipeline_info, true);
            if (!pipeline) {
                return false;
            }
            HeldDraw draw{};
            draw.pipeline = pipeline;
            draw.info = pipeline_info;
            draw.bindings = pipeline_cache.CurrentBindings();
            draw.stream_offset = cpu_draw.offset;
            draw.stream_count = cpu_draw.count;
            draw.reads_target = pipeline_info.state.attachments.color_input != 0 && own_pixel != 0;
            KeepPassOpen();
            HoldOrRecord(draw);
            draw_recorded = true;
            return true;
        }
        const u32 vertex_count = static_cast<u32>(vertex_batch.size());
        const u32 vertex_size = vertex_count * sizeof(HardwareVertex);
        const auto [buffer, offset, _] = stream_buffer.Map(vertex_size, sizeof(HardwareVertex));
        std::memcpy(buffer, vertex_batch.data(), vertex_size);
        stream_buffer.Commit(vertex_size);

        // (For the log: what shading a draw here for the stand-in took, and what drawing it takes)
        if (stand_in_cpu_draw) {
            EndStandInCpuShading();
        }
        const auto cpu_draw_start = std::chrono::steady_clock::now();

        HeldDraw draw{};
        // Such a draw waits for its pipeline. Where the stand-in is asked for it does not, if
        // the pipeline with that is there: its own is built behind it.
        PipelineCache::ChosenShader own_shader{};
        bool stood_in = false;
        if (stand_in) {
            RefreshStandIn();
        }
        if (stand_in || stand_in_cpu_draw) {
            draw.pipeline = pipeline_cache.FindPipeline(pipeline_info, false, false);
            if (!draw.pipeline && stand_in) {
                draw.pipeline = FindStandIn(draw.info, draw.bindings, own_shader);
                stood_in = draw.pipeline != nullptr;
            }
        }
        // (A draw shaded here only so as not to be left out is not waited for: StandInOnCpu)
        bool waited = false;
        if (!draw.pipeline && !stand_in_cpu_draw) {
            draw.pipeline = pipeline_cache.FindPipeline(pipeline_info, true);
            waited = true;
        }
        if (stand_in_cpu_draw && stood_in) {
            stand_in_cpu_draws++;
        } else if (stand_in_cpu_draw && !draw.pipeline) {
            // (Neither its own pipeline, built meanwhile, nor the stand-in's is there)
            stand_in_cpu_not_drawn++;
        }
        if (waiting_cpu_batch && WaitingDrawsLogged()) [[unlikely]] {
            LOG_INFO(Render_Vulkan,
                     "Waiting draws' triangles: frame {}, {} vertices, {} | target {:08X}, not "
                     "waited for {}, fs {:016X}",
                     frame_count, vertex_count,
                     stood_in         ? "drawn with the stand-in"
                     : !draw.pipeline ? "NOT DRAWN"
                     : waited         ? "drawn with their own pipeline, waited for"
                                      : "drawn with their own pipeline, there at once",
                     regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress(),
                     stand_in_cpu_draw ? 1 : 0,
                     stood_in ? own_shader.hash : pipeline_cache.ChosenFor(ProgramType::FS).hash);
        }
        if (!stood_in) {
            draw.info = pipeline_info;
            draw.bindings = pipeline_cache.CurrentBindings();
        }
        draw.stream_offset = static_cast<u32>(offset);
        draw.stream_count = vertex_count;
        draw.reads_target = own_pixel != 0;
        if (draw.pipeline) {
            KeepPassOpen();
            HoldOrRecord(draw);
            draw_recorded = true;
        }
        if (stood_in) {
            pipeline_cache.RestoreShader(ProgramType::FS, own_shader);
        }
        if (stand_in_cpu_draw) {
            stand_in_cpu_drawing_ms += std::chrono::duration<double, std::milli>(
                                           std::chrono::steady_clock::now() - cpu_draw_start)
                                           .count();
        }
        return true;
    };
#ifdef ENABLE_MM3D_PRESENTATION
    if(MM3D::CameraMidpoint::suppress_transform_feedback.load() &&
       MM3D::CameraMidpoint::present_60.load() && replay_geometry && !shadow_rendering &&
       using_color_fb && !use_pause &&
       MM3D::Widescreen::IsTopViewport(wide_viewport.GetWidth(),wide_viewport.GetHeight()) &&
       pica.vs_setup.GetProgramCodeHash()==0x89b1ab98da3d9241ULL &&
       pica.vs_setup.GetSwizzleDataHash()==0x6f0b398b1fc186a9ULL) {
        using namespace MM3D::CameraMidpoint;
        Matrix projection{},model=Identity();
        for(unsigned i=0;i<4;++i)for(unsigned j=0;j<4;++j)
            projection[i][j]=pica.vs_setup.uniforms.f[i][j].ToFloat32();
        for(unsigned i=0;i<3;++i)for(unsigned j=0;j<4;++j)
            model[i][j]=pica.vs_setup.uniforms.f[20+i][j].ToFloat32();
        const auto& blend=pipeline_info.state.blending;
        const auto& textures=regs.texturing.main_config;
        using BF=Pica::FramebufferRegs::BlendFactor;
        if(blend.blend_enable && blend.src_color_blend_factor==BF::SourceAlpha &&
           blend.dst_color_blend_factor==BF::OneMinusSourceAlpha &&
           blend.color_blend_eq==Pica::FramebufferRegs::BlendEquation::Add &&
           blend.color_write_mask==15 && !pipeline_info.state.depth_stencil.stencil_test_enable &&
           TransformationFeedback(projection,model,
               midpoint_scene_copies.PreviousContains(MM3D::RenderGuestFrames(),
                   regs.texturing.texture0.GetPhysicalAddress()),regs.pipeline.num_vertices,
               unsigned(textures.texture0_enable)|(unsigned(textures.texture1_enable)<<1)|
                   (unsigned(textures.texture2_enable)<<2))) {
            vertex_batch.clear();return true;
        }
    }
#endif
    draw_recorded = false;
    const bool succeeded = draw_batch();
    if (!draw_recorded) {
        fb_helper.SetWrittenAttachments(false, false);
        if (succeeded) ++draws_not_drawn;
    }
    native_draw_scope.End();

#ifdef ENABLE_MM3D_PRESENTATION
    const bool midpoint_title_logo=[&] {
        if(!MM3D::CameraMidpoint::enabled.load() ||
           pica.vs_setup.GetProgramCodeHash()!=0x89b1ab98da3d9241ULL ||
           pica.vs_setup.GetSwizzleDataHash()!=0x6f0b398b1fc186a9ULL)return false;
        auto camera=MM3D::CameraMidpoint::Identity();
        MM3D::CameraMidpoint::Matrix projection{};
        for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)
            projection[r][c]=pica.vs_setup.uniforms.f[r][c].ToFloat32();
        for(unsigned r=0;r<3;++r)for(unsigned c=0;c<4;++c)
            camera[r][c]=pica.vs_setup.uniforms.f[70+r][c].ToFloat32();
        return MM3D::CameraMidpoint::TitleLogoCamera(camera,projection);
    }();
    // Immediate replay retains the original draw's geometry/textures. Only this
    // private diagnostic target gets a different camera; the guest target stays native.
    // Depth-disabled/always-pass perspective draws include sky and translucent
    // effects. Keep their native depth/blending state and original draw order;
    // perspective + verified shader identify this path, not depth testing alone.
    std::optional<MM3D::EffectCapture::MapReplay> map_trace;
    if(MM3D::EffectCapture::Recording(MM3D::RenderGuestFrames()) &&
       pica.vs_setup.GetProgramCodeHash()==0x89b1ab98da3d9241ULL &&
       pica.vs_setup.GetSwizzleDataHash()==0x6f0b398b1fc186a9ULL) {
        MM3D::CameraMidpoint::Matrix p{};
        for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)p[r][c]=pica.vs_setup.uniforms.f[r][c].ToFloat32();
        if(MM3D::WorldMapInterpolation::Projection(p)) {
            map_trace.emplace();auto& t=*map_trace;
            t.frame=MM3D::RenderGuestFrames();t.texture=regs.texturing.texture0.GetPhysicalAddress();
            t.vertices=regs.pipeline.num_vertices;
            t.owner=MM3D::InventoryInterpolation::Owner(t.frame,MM3D::LinkPoseCapture::interpolation_generation.load(),true);
            t.flags=(pica.CanReplayCpuVertices()?4u:0u)|(cpu_interpolation?32u:0u)|
                (use_pause?64u:0u)|(succeeded?128u:0u);
            t.gates=(MM3D::CameraMidpoint::enabled.load()?1u:0u)|(replay_world?2u:0u)|
                (MM3D::Widescreen::supported_layout.load()?4u:0u)|(!shadow_rendering&&using_color_fb?8u:0u)|
                (MM3D::Widescreen::IsTopViewport(wide_viewport.GetWidth(),wide_viewport.GetHeight())?16u:0u)|
                ((!pipeline_info.state.depth_stencil.stencil_test_enable||midpoint_stencil_frame==t.frame)?32u:0u)|
                (!guest_regions.info[0]?64u:0u)|
                (viewport.x==0&&viewport.y==0&&viewport.width>0&&viewport.height>0?128u:0u);
        }
    }
    if(MM3D::CameraMidpoint::enabled.load() && !midpoint_title_logo && replay_world && succeeded &&
       MM3D::Widescreen::supported_layout.load() && !shadow_rendering && using_color_fb &&
       MM3D::Widescreen::IsTopViewport(wide_viewport.GetWidth(),wide_viewport.GetHeight()) &&
       pica.vs_setup.GetProgramCodeHash()==0x89b1ab98da3d9241ULL &&
       pica.vs_setup.GetSwizzleDataHash()==0x6f0b398b1fc186a9ULL &&
       (!pipeline_info.state.depth_stencil.stencil_test_enable ||
        midpoint_stencil_frame==MM3D::RenderGuestFrames()) && !guest_regions.info[0] &&
       !use_pause && viewport.x==0 && viewport.y==0 && viewport.width>0 && viewport.height>0) {
        MM3D::InterpolationPerformance::Scope performance_replay{MM3D::InterpolationPerformance::Part::Replay};
        using namespace MM3D::CameraMidpoint;
        const auto now=std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count();
        const auto cpu=MM3D::CameraLive::GetSnapshot();
        static std::uint64_t logged_camera_context=0;
        if(cpu.camera_context_valid&&logged_camera_context!=cpu.CameraContext()) {
            logged_camera_context=cpu.CameraContext();
            LOG_INFO(Render_Vulkan,"Interpolation camera handover: mode={} native_aiming={}",
                cpu.camera_mode,cpu.NativeAiming());
        }
        Matrix camera=Identity(),projection{};
        for(unsigned i=0;i<4;++i)for(unsigned j=0;j<4;++j)
            projection[i][j]=pica.vs_setup.uniforms.f[i][j].ToFloat32();
        for(unsigned i=0;i<3;++i)for(unsigned j=0;j<4;++j)
            camera[i][j]=pica.vs_setup.uniforms.f[70+i][j].ToFloat32();
        bool matches=cpu.valid && now>=cpu.sampled_at_ms && now-cpu.sampled_at_ms<=100;
        double direction_length=0,direction_dot=0;
        for(unsigned i=0;i<3;++i) {
            matches &= std::abs(camera[i][3]-cpu.eye[i])<1.;
            const double direction=cpu.target[i]-cpu.eye[i];
            direction_length+=direction*direction;direction_dot-=direction*camera[i][2];
        }
        matches &= direction_length>1e-6 && direction_dot/std::sqrt(std::max(direction_length,1e-6))>.9999;
        const bool valid_transform=Rigid(camera) && WorldProjection(projection);
        const auto epoch=generation.load();
        if(epoch!=midpoint_generation || midpoint_width!=unsigned(viewport.width) || midpoint_height!=unsigned(viewport.height)) {
            midpoint_scene_clear.Reset();
            midpoint_history.Reset();world_map_history.Reset();glare_cpu_history.Reset();forest_particle_history.Reset();snow_history.Reset();fire_impact_history.Reset();leaf_particle_history.Reset();moth_history.Reset();message_history.Reset();message_override.reset();item_slide_history.Reset();item_slide_override.reset();file_select_history.Reset();file_select_override.reset();inventory_history.Reset();banner_history.Reset();magic_meter_history.Reset();heart_history.Reset();lens_history.Reset();letterbox_history.Reset();inventory_override.reset();torch_history.Reset();water_particle_history.Reset();water_model_history.Reset();moving_effect_history.Reset();splash_cpu_history.Reset();burst_particle_history.Reset();spark_history.Reset();firework_history.Reset();chest_particle_history.Reset();sword_trail_history.Reset();shockwave_history.Reset();bubble_history.Reset();midpoint_target_frame.reset();midpoint_world_frame.reset();midpoint_opaque_world_frame.reset();midpoint_stencil_frame.reset();midpoint_generation=epoch;
            link_history.Reset();song_history.Reset();song_overrides.reset();link_frame.reset();link_overrides={};
            midpoint_width=unsigned(viewport.width);midpoint_height=unsigned(viewport.height);
        }
        using CF=Pica::FramebufferRegs::CompareFunc;
        const auto compare=regs.framebuffer.output_merger.depth_test_func.Value();
        const bool valid_depth=!regs.framebuffer.output_merger.depth_test_enable ||
            compare==CF::Always || compare==CF::LessThan || compare==CF::LessThanOrEqual ||
            compare==CF::GreaterThan || compare==CF::GreaterThanOrEqual;
        if(valid_transform && valid_depth) {
            if(map_trace)map_trace->gates|=256;
            // Sample both accepted and rejected cameras together. Title/attract
            // rendering can mix cameras; rejection counters alone cannot tell
            // an auxiliary draw from a stale CPU snapshot. Bound trace volume.
            if(MM3D::InputLatency::Active()) {
                static std::uint64_t trace_frame=~std::uint64_t{};
                static unsigned trace_draws[2]{};
                const auto frame=MM3D::RenderGuestFrames();
                if(trace_frame!=frame) { trace_frame=frame;trace_draws[0]=trace_draws[1]=0; }
                if(frame%30<2 && trace_draws[matches?1:0]++<24) {
                    LOG_INFO(Render_Vulkan,
                        "Camera match trace frame={} vertices={} matches={} cpu_valid={} age={} base={:08x} eye={},{},{} target={},{},{} camera={},{},{},{};{},{},{},{};{},{},{},{} lens={},{},{},{}",
                        frame,regs.pipeline.num_vertices,matches,cpu.valid,now-cpu.sampled_at_ms,cpu.base,
                        cpu.eye[0],cpu.eye[1],cpu.eye[2],cpu.target[0],cpu.target[1],cpu.target[2],
                        camera[0][0],camera[0][1],camera[0][2],camera[0][3],
                        camera[1][0],camera[1][1],camera[1][2],camera[1][3],
                        camera[2][0],camera[2][1],camera[2][2],camera[2][3],
                        projection[0][0],projection[1][1],projection[2][2],projection[2][3]);
                }
            }
            bool fallback=false;
            const auto map_owner=MM3D::InventoryInterpolation::Owner(MM3D::RenderGuestFrames(),
                MM3D::LinkPoseCapture::interpolation_generation.load(),true);
            auto map_model_view=MM3D::CameraMidpoint::Identity();
            for(unsigned r=0;r<3;++r)for(unsigned c=0;c<4;++c)
                map_model_view[r][c]=pica.vs_setup.uniforms.f[20+r][c].ToFloat32();
            const bool map_camera=world_map_history.Recognize(MM3D::RenderGuestFrames(),
                map_owner,epoch,camera,projection,map_model_view);
            const auto map_half=world_map_history.Apply(MM3D::RenderGuestFrames(),now,
                map_owner,epoch,camera,projection,map_model_view,native_preview.load());
            // Map geometry already contains its current view transform. The
            // private projection applies the halfway camera/lens to every map
            // material; its shared skeleton must not interpolate it a second time.
            Matrix selected;
            if(map_camera) {
                fallback=!map_half;
                selected=map_half.value_or(projection);
                if(map_trace) {
                    map_trace->flags|=1u|(map_half?2u:0u);
                    for(unsigned r=0;r<4;++r)for(unsigned c=0;c<4;++c)
                        map_trace->uniform_delta=std::max(map_trace->uniform_delta,float(std::abs(selected[r][c]-projection[r][c])));
                }
            } else {
                selected=midpoint_history.Preview(MM3D::RenderGuestFrames(),now,
                    camera,projection,matches,native_preview.load(),fallback,cpu.CameraContext(),cpu.NativeAiming());
            }
            {
                auto& layer=prompt_layers["@camera_midpoint"];
                if(!layer) {
                    layer=std::make_unique<MM3D::PromptLayer>(instance,scheduler,renderpass_cache,true);
                    layer->profile.id="@camera_midpoint";layer->profile.source_top=true;
                    layer->profile.scale=.42f;layer->profile.x=.26f;layer->profile.y=-.26f;
                }
                const auto frame=MM3D::RenderGuestFrames();
                if(midpoint_target_frame!=frame) {
                    layer->NextFrame(midpoint_background());
                    midpoint_target_frame=frame;
                    midpoint_frame_interpolated=false;
                    if(midpoint_fade_frame!=frame) {
                        if(const auto fade=prompt_layers.find("@camera_midpoint_fade");fade!=prompt_layers.end())
                            fade->second->NextFrame();
                    }
                }
                const auto saved=pipeline_info;
                midpoint_projection=selected;
                if(MM3D::LinkPoseCapture::Enabled() && !map_camera) {
                    const auto link_epoch=MM3D::LinkPoseCapture::interpolation_generation.load();
                    if(link_epoch!=link_generation) {
                        link_history.Reset();song_history.Reset();leaf_particle_history.Reset();moth_history.Reset();message_history.Reset();message_override.reset();item_slide_history.Reset();item_slide_override.reset();file_select_history.Reset();file_select_override.reset();inventory_history.Reset();banner_history.Reset();magic_meter_history.Reset();heart_history.Reset();lens_history.Reset();letterbox_history.Reset();inventory_override.reset();torch_history.Reset();water_particle_history.Reset();water_model_history.Reset();moving_effect_history.Reset();splash_cpu_history.Reset();burst_particle_history.Reset();spark_history.Reset();firework_history.Reset();chest_particle_history.Reset();sword_trail_history.Reset();shockwave_history.Reset();bubble_history.Reset();song_overrides.reset();link_frame.reset();link_generation=link_epoch;
                    }
                    if(link_frame!=frame) {
                        link_poses=MM3D::LinkPoseCapture::ForFrame(frame);link_frame=frame;
                    }
                    MM3D::LinkInterpolation::Palette palette;
                    for(unsigned bone=0;bone<10;++bone) {
                        palette[bone]=Identity();
                        for(unsigned i=0;i<12;++i)
                            palette[bone][i/4][i%4]=pica.vs_setup.uniforms.f[20+bone*3+i/4][i%4].ToFloat32();
                    }
                    // Sample consecutive frames of the verified song effect during
                    // an explicit timing trace, before midpoint uniforms are applied.
                    if(MM3D::InputLatency::Active() && frame%10<3) {
                        bool song_effect=false;
                        for(const auto& pose:link_poses) {
                            if(pose.signature!=0x04e3fb346228fd20ull ||
                               pose.pose.bones.size()!=4 || pose.bind.size()!=4)continue;
                            std::vector<MM3D::LinkPoseMath::Matrix> bones;
                            for(const auto& bone:pose.pose.bones)
                                bones.push_back(MM3D::LinkPoseMath::Expand(bone));
                            if(MM3D::LinkInterpolation::ResolvePalette(palette[0],pose,bones,Identity()))
                                song_effect=true;
                        }
                        if(song_effect) {
                            const auto& blend=pipeline_info.state.blending;
                            LOG_INFO(Render_Vulkan,
                                "Song effect draw frame={} vertices={} shader={:016x} swizzle={:016x} textures={:08x},{:08x},{:08x} blend={} src={} dst={} equation={}",
                                frame,regs.pipeline.num_vertices,pica.vs_setup.GetProgramCodeHash(),
                                pica.vs_setup.GetSwizzleDataHash(),regs.texturing.texture0.GetPhysicalAddress(),
                                regs.texturing.texture1.GetPhysicalAddress(),regs.texturing.texture2.GetPhysicalAddress(),
                                unsigned(blend.blend_enable),unsigned(blend.src_color_blend_factor.Value()),
                                unsigned(blend.dst_color_blend_factor.Value()),unsigned(blend.color_blend_eq.Value()));
                            const auto& uniforms=pica.vs_setup.uniforms.f;
                            for(unsigned index=0;index<uniforms.size();++index) {
                                const auto& v=uniforms[index];
                                LOG_INFO(Render_Vulkan,"Song effect uniform frame={} vertices={} index={} value={},{},{},{}",
                                    frame,regs.pipeline.num_vertices,index,v.x.ToFloat32(),v.y.ToFloat32(),
                                    v.z.ToFloat32(),v.w.ToFloat32());
                            }
                        }
                    }
                    song_overrides.reset();
                    if(pica.vs_setup.GetProgramCodeHash()==0x89b1ab98da3d9241ULL &&
                       pica.vs_setup.GetSwizzleDataHash()==0x6f0b398b1fc186a9ULL) {
                        MM3D::SongEffectInterpolation::Values values{};
                        for(unsigned r=0;r<MM3D::SongEffectInterpolation::Rows.size();++r)for(unsigned c=0;c<4;++c)
                            values[r][c]=pica.vs_setup.uniforms.f[MM3D::SongEffectInterpolation::Rows[r]][c].ToFloat32();
                        const auto& blend=pipeline_info.state.blending;
                        using BF=Pica::FramebufferRegs::BlendFactor;
                        const bool portal=MM3D::SongEffectInterpolation::BossEntrance(regs.pipeline.num_vertices,values);
                        const auto& textures=regs.texturing.main_config;
                        const unsigned texture_mask=unsigned(textures.texture0_enable) |
                            (unsigned(textures.texture1_enable)<<1) | (unsigned(textures.texture2_enable)<<2);
                        const auto* waterfall=MM3D::SongEffectInterpolation::WoodfallWater(regs.pipeline.num_vertices,values,texture_mask);
                        const bool epona=MM3D::SongEffectInterpolation::EponaSingleTexture(regs.pipeline.num_vertices,values,texture_mask).has_value();
                        const auto* moon=MM3D::SongEffectInterpolation::MoonEffect(regs.pipeline.num_vertices,values,texture_mask);
                        namespace Bay=MM3D::GreatBayWaterInterpolation;
                        const auto bay=Bay::Identify(regs.pipeline.num_vertices,texture_mask,values);
                        const auto coastal=MM3D::CoastalWaterInterpolation::Identify(regs.pipeline.num_vertices,texture_mask,values);
                        bool bay_material=false,coastal_material=false;
                        if(bay || coastal) {
                            Bay::Tev tev{};const auto stages=regs.texturing.GetTevStages();
                            for(unsigned i=0;i<6;++i)tev[i]={stages[i].sources_raw,stages[i].modifiers_raw,
                                stages[i].ops_raw,stages[i].const_color,stages[i].scales_raw};
                            if(bay)bay_material=Bay::MatchesMaterial(*bay,unsigned(blend.src_color_blend_factor.Value()),
                                unsigned(blend.dst_color_blend_factor.Value()),
                                pipeline_info.state.depth_stencil.depth_write_enable,tev);
                            if(coastal)coastal_material=MM3D::CoastalWaterInterpolation::MatchesMaterial(*coastal,
                                unsigned(blend.src_color_blend_factor.Value()),unsigned(blend.dst_color_blend_factor.Value()),
                                pipeline_info.state.depth_stencil.depth_write_enable,tev);
                        }
                        if((coastal_material || bay_material || (MM3D::SongEffectInterpolation::Recognized(regs.pipeline.num_vertices,values,texture_mask) &&
                           (!moon || (!pipeline_info.state.depth_stencil.depth_write_enable &&
                            unsigned(blend.color_blend_eq.Value())==moon->equation &&
                            blend.dst_color_blend_factor==(moon->additive?BF::One:BF::OneMinusSourceAlpha))) &&
                           (!epona || (!pipeline_info.state.depth_stencil.depth_write_enable && blend.dst_color_blend_factor==BF::One)) &&
                           (!waterfall || (texture_mask==waterfall->texture_mask &&
                            !pipeline_info.state.depth_stencil.depth_write_enable &&
                            blend.dst_color_blend_factor==(waterfall->additive?BF::One:BF::OneMinusSourceAlpha))) &&
                           (!portal || (textures.texture0_enable && textures.texture1_enable && textures.texture2_enable &&
                            !pipeline_info.state.depth_stencil.depth_write_enable && blend.dst_color_blend_factor==BF::One)) &&
                           blend.src_color_blend_factor==BF::SourceAlpha &&
                           (blend.dst_color_blend_factor==BF::One || blend.dst_color_blend_factor==BF::OneMinusSourceAlpha))) &&
                           blend.blend_enable &&
                           (blend.color_blend_eq==Pica::FramebufferRegs::BlendEquation::Add || (moon && moon->equation==2)) &&
                           pipeline_info.state.depth_stencil.depth_test_enable &&
                           !pipeline_info.state.depth_stencil.stencil_test_enable && blend.color_write_mask==15) {
                            song_overrides=song_history.Apply(frame,{
                                regs.pipeline.vertex_attributes.GetPhysicalBaseAddress(),
                                regs.texturing.texture0.GetPhysicalAddress(),(epona || (coastal_material && !(texture_mask&2)))?0u:regs.texturing.texture1.GetPhysicalAddress(),
                                (epona || (coastal_material && !(texture_mask&4)))?0u:regs.texturing.texture2.GetPhysicalAddress(),unsigned(blend.dst_color_blend_factor.Value())|(texture_mask<<8)|(unsigned(blend.color_blend_eq.Value())<<16)|(coastal_material?1u<<24:0u),
                                regs.pipeline.num_vertices,is_indexed?u32(regs.pipeline.index_array.offset):0},
                                values,!fallback && !native_preview.load(),texture_mask,coastal_material?coastal:std::nullopt);
                        }
                    }
                    {
                        MM3D::InterpolationPerformance::Scope performance_skeleton{MM3D::InterpolationPerformance::Part::Skeleton};
                        link_overrides=link_history.Apply(frame,now,camera,palette,link_poses,
                            !fallback && !native_preview.load(),regs.pipeline.num_vertices);
                    }
                    if(MM3D::InputLatency::Active() && frame%10<3 &&
                       (regs.pipeline.num_vertices==4 || regs.pipeline.num_vertices==18 ||
                        regs.pipeline.num_vertices==24)) {
                        for(const auto& pose:link_poses) {
                            if(pose.signature!=0x09e2df0cf6765f8eull)continue;
                            const bool glow=MM3D::LinkInterpolation::FairyGlow(palette[0],pose,regs.pipeline.num_vertices);
                            if(!glow && !MM3D::LinkInterpolation::Identify(palette[0],pose))continue;
                            const auto output=link_overrides[0].value_or(palette[0]);
                            LOG_INFO(Render_Vulkan,
                                "Fairy alignment frame={} instance={:08x} vertices={} glow={} cpu_match={} fallback={} override={} camera={},{},{} native={},{},{} output={},{},{}",
                                frame,pose.pose.instance,regs.pipeline.num_vertices,glow,matches,fallback,
                                bool(link_overrides[0]),camera[0][3],camera[1][3],camera[2][3],
                                palette[0][0][3],palette[0][1][3],palette[0][2][3],
                                output[0][3],output[1][3],output[2][3]);
                        }
                    }
                    if(MM3D::InputLatency::Active() && frame%10==0 &&
                       regs.pipeline.num_vertices==1284 &&
                       std::any_of(link_poses.begin(),link_poses.end(),[](const auto& pose) {
                           return pose.signature==0x79937db4f6cb5c95ull;
                       })) {
                        const auto scale=[](const auto& m) {
                            return std::sqrt(m[0][0]*m[0][0]+m[1][0]*m[1][0]+m[2][0]*m[2][0]);
                        };
                        for(const auto& pose:link_poses)if(pose.signature==0x79937db4f6cb5c95ull) {
                            for(unsigned bone=0;bone<pose.pose.bones.size();++bone)
                                LOG_INFO(Render_Vulkan,"Deku pipe skeleton frame={} instance={} bone={} scale={}",
                                    frame,pose.pose.instance,bone,scale(MM3D::LinkPoseMath::Expand(pose.pose.bones[bone])));
                        }
                        for(unsigned slot=0;slot<6;++slot)
                            LOG_INFO(Render_Vulkan,
                                "Deku pipe interpolation frame={} slot={} fallback={} comparison={} override={} scale={} midpoint_scale={}",
                                frame,slot,fallback,native_preview.load(),bool(link_overrides[slot]),
                                scale(palette[slot]),link_overrides[slot]?scale(*link_overrides[slot]):-1.0);
                    }
                }
                // Water impacts use independent model instances, not actor bones.
                // Recover their world transforms so camera movement is applied
                // once by the ordinary midpoint projection on both CPU and GPU.
                {
                    using BF=Pica::FramebufferRegs::BlendFactor;
                    const auto& blend=pipeline_info.state.blending;
                    const auto& depth_state=pipeline_info.state.depth_stencil;
                    const auto& tex=regs.texturing.main_config;
                    const unsigned count=regs.pipeline.num_vertices;
                    if((count==120 || count==192 || count==288) && !map_camera &&
                       blend.blend_enable && blend.src_color_blend_factor==BF::SourceAlpha &&
                       blend.color_blend_eq==Pica::FramebufferRegs::BlendEquation::Add &&
                       blend.color_write_mask==15 && depth_state.depth_test_enable &&
                       !depth_state.depth_write_enable && !depth_state.stencil_test_enable) {
                        namespace W=MM3D::WaterModelInterpolation;
                        W::Sample sample{};auto model=Identity();
                        for(unsigned r=0;r<3;++r)for(unsigned c=0;c<4;++c)
                            model[r][c]=pica.vs_setup.uniforms.f[20+r][c].ToFloat32();
                        sample.model=MM3D::CameraMidpoint::Multiply(camera,model);
                        for(unsigned r=0;r<6;++r)for(unsigned c=0;c<4;++c)
                            sample.uv[r][c]=pica.vs_setup.uniforms.f[MM3D::SongEffectInterpolation::Rows[r]][c].ToFloat32();
                        const unsigned mask=unsigned(tex.texture0_enable)|(unsigned(tex.texture1_enable)<<1)|
                            (unsigned(tex.texture2_enable)<<2);
                        W::Tev tev{};const auto stages=regs.texturing.GetTevStages();
                        for(unsigned i=0;i<6;++i)tev[i]={stages[i].sources_raw,stages[i].modifiers_raw,
                            stages[i].ops_raw,stages[i].const_color,stages[i].scales_raw};
                        if(const auto kind=W::Identify(count,mask,unsigned(blend.dst_color_blend_factor.Value()),sample.uv,tev)) {
                            const auto alpha_stage=W::Patterns[*kind].alpha_stage;
                            sample.alpha=float(tev[alpha_stage][3]>>24)/255.f;
                            const auto half=water_model_history.Apply(frame,
                                {regs.texturing.texture0.GetPhysicalAddress(),
                                 tex.texture1_enable?regs.texturing.texture1.GetPhysicalAddress():0u,
                                 tex.texture2_enable?regs.texturing.texture2.GetPhysicalAddress():0u,epoch,*kind},sample);
                            if(half && !fallback && !native_preview.load()) {
                                link_overrides[0]=MM3D::CameraMidpoint::Multiply(MM3D::CameraMidpoint::InverseRigid(camera),half->model);
                                song_overrides=half->uv;
                                water_model_alpha_override=std::pair{alpha_stage,half->alpha};fs_data_dirty=true;
                            }
                        }
                    }
                }
                // Moving flame and wake layers need per-instance histories;
                // sharing only texture addresses would mix nearby enemies.
                {
                    using BF=Pica::FramebufferRegs::BlendFactor;
                    const auto& blend=pipeline_info.state.blending;
                    const auto& depth_state=pipeline_info.state.depth_stencil;
                    const unsigned count=regs.pipeline.num_vertices;
                    if((count==12 || count==24 || count==144 || count==180 || count==324) && !map_camera &&
                       blend.blend_enable && blend.src_color_blend_factor==BF::SourceAlpha &&
                       blend.dst_color_blend_factor==BF::One &&
                       blend.color_blend_eq==Pica::FramebufferRegs::BlendEquation::Add &&
                       blend.color_write_mask==15 && depth_state.depth_test_enable &&
                       !depth_state.depth_write_enable && !depth_state.stencil_test_enable) {
                        namespace E=MM3D::MovingEffectInterpolation;
                        E::Sample sample{};auto model=Identity();
                        for(unsigned r=0;r<3;++r)for(unsigned c=0;c<4;++c)
                            model[r][c]=pica.vs_setup.uniforms.f[20+r][c].ToFloat32();
                        sample.model=Multiply(camera,model);
                        for(unsigned r=0;r<6;++r)for(unsigned c=0;c<4;++c)
                            sample.uv[r][c]=pica.vs_setup.uniforms.f[MM3D::SongEffectInterpolation::Rows[r]][c].ToFloat32();
                        const auto& tex=regs.texturing.main_config;
                        const unsigned mask=unsigned(tex.texture0_enable)|(unsigned(tex.texture1_enable)<<1)|(unsigned(tex.texture2_enable)<<2);
                        E::Tev tev{};const auto stages=regs.texturing.GetTevStages();
                        for(unsigned i=0;i<6;++i)tev[i]={stages[i].sources_raw,stages[i].modifiers_raw,
                            stages[i].ops_raw,stages[i].const_color,stages[i].scales_raw};
                        if(const auto kind=E::Identify(count,mask,sample.uv,tev)) {
                            if(E::AnimatedColors(*kind))for(unsigned stage=0;stage<6;++stage)for(unsigned c=0;c<4;++c)
                                sample.colors[stage][c]=fs_data.const_color[stage][c];
                            const auto half=moving_effect_history.Apply(frame,
                                {regs.texturing.texture0.GetPhysicalAddress(),regs.texturing.texture1.GetPhysicalAddress(),
                                 tex.texture2_enable?regs.texturing.texture2.GetPhysicalAddress():0u,epoch,*kind},sample);
                            if(half && !fallback && !native_preview.load()) {
                                link_overrides[0]=Multiply(InverseRigid(camera),half->model);
                                song_overrides=half->uv;
                                if(E::AnimatedColors(*kind)){moving_effect_colors=half->colors;fs_data_dirty=true;}
                            }
                        }
                    }
                }
                if (cpu_interpolation) {
                    MM3D::InterpolationPerformance::Scope cpu_replay_timing{
                        MM3D::InterpolationPerformance::Part::CpuVertexReplay};
                    // Override only verified particle input layouts. Work
                    // on a copy; the native draw and its replay cache stay intact.
                    std::vector<Pica::AttributeBuffer> particle_inputs, splash_old_inputs;
                    std::optional<Matrix> moth_override;
                    const auto& blend = pipeline_info.state.blending;
                    using BF = Pica::FramebufferRegs::BlendFactor;
                    const bool burst_flame = regs.vs.max_input_attribute_index == 4 &&
                        regs.vs.GetRegisterForAttribute(3) == 5 && regs.vs.GetRegisterForAttribute(4) == 6 &&
                        regs.texturing.main_config.texture1_enable && regs.texturing.main_config.texture2_enable &&
                        blend.dst_color_blend_factor == BF::One;
                    const bool burst_sprite = regs.vs.max_input_attribute_index == 2 &&
                        !regs.texturing.main_config.texture1_enable && !regs.texturing.main_config.texture2_enable &&
                        blend.dst_color_blend_factor == BF::OneMinusSourceAlpha;
                    if ((burst_flame || burst_sprite) &&
                        pica.vs_setup.GetProgramCodeHash() == 0x89b1ab98da3d9241ULL &&
                        pica.vs_setup.GetSwizzleDataHash() == 0x6f0b398b1fc186a9ULL &&
                        regs.pipeline.triangle_topology == Pica::PipelineRegs::TriangleTopology::Strip &&
                        regs.pipeline.num_vertices <= 768 && pica.GetCpuVertexReplay().Inputs().size() <= 513 &&
                        regs.vs.GetRegisterForAttribute(0) == 0 && regs.vs.GetRegisterForAttribute(1) == 3 &&
                        regs.vs.GetRegisterForAttribute(2) == 4 && regs.texturing.main_config.texture0_enable &&
                        blend.blend_enable && blend.src_color_blend_factor == BF::SourceAlpha &&
                        blend.color_blend_eq == Pica::FramebufferRegs::BlendEquation::Add && blend.color_write_mask == 15 &&
                        pipeline_info.state.depth_stencil.depth_test_enable &&
                        !pipeline_info.state.depth_stencil.depth_write_enable &&
                        !pipeline_info.state.depth_stencil.stencil_test_enable) {
                        const auto& replay = pica.GetCpuVertexReplay();
                        const unsigned attributes = burst_flame ? 5 : 3;
                        std::vector<MM3D::BurstParticleInterpolation::Vertex> inputs(replay.Inputs().size());
                        for (unsigned i = 0; i < inputs.size(); ++i)
                            for (unsigned a = 0; a < attributes; ++a)
                                for (unsigned c = 0; c < 4; ++c)
                                    inputs[i][a][c] = replay.Inputs()[i][a][c].ToFloat32();
                        std::array<std::array<u32,5>,6> burst_tev{};
                        const auto stages=regs.texturing.GetTevStages();
                        for(unsigned i=0;i<6;++i)burst_tev[i]={stages[i].sources_raw,stages[i].modifiers_raw,
                            stages[i].ops_raw,stages[i].const_color,stages[i].scales_raw};
                        if (const auto quads = MM3D::BurstParticleInterpolation::Decode(inputs, replay.Order(), attributes,
                            MM3D::BurstParticleInterpolation::BombMaterial(burst_tev))) {
                            const auto half = burst_particle_history.Apply(frame, {
                                regs.texturing.texture0.GetPhysicalAddress(), regs.texturing.texture1.GetPhysicalAddress(),
                                regs.texturing.texture2.GetPhysicalAddress(), epoch, static_cast<u32>(quads->front().kind)}, *quads);
                            if (half && !fallback && !native_preview.load()) {
                                particle_inputs = replay.Inputs();
                                for (const auto& q : *half)
                                    for (unsigned v = 0; v < 4; ++v)
                                        for (unsigned a = 0; a < attributes; ++a)
                                            for (unsigned c = 0; c < 4; ++c)
                                                particle_inputs[q.indices[v]][a][c] = Pica::f24::FromFloat32(q.vertices[v][a][c]);
                            }
                        }
                    }
                    if(regs.pipeline.triangle_topology==Pica::PipelineRegs::TriangleTopology::Strip &&
                       regs.pipeline.num_vertices<=384 && pica.GetCpuVertexReplay().Inputs().size()<=257 &&
                       regs.vs.max_input_attribute_index==2 && regs.vs.GetRegisterForAttribute(0)==0 &&
                       regs.vs.GetRegisterForAttribute(1)==3 && regs.vs.GetRegisterForAttribute(2)==4 &&
                       pica.vs_setup.GetProgramCodeHash()==0x89b1ab98da3d9241ULL &&
                       pica.vs_setup.GetSwizzleDataHash()==0x6f0b398b1fc186a9ULL &&
                       blend.blend_enable && blend.src_color_blend_factor==BF::SourceAlpha &&
                       blend.dst_color_blend_factor==BF::OneMinusSourceAlpha &&
                       blend.color_blend_eq==Pica::FramebufferRegs::BlendEquation::Add && blend.color_write_mask==15 &&
                       pipeline_info.state.depth_stencil.depth_test_enable &&
                       !pipeline_info.state.depth_stencil.depth_write_enable &&
                       !pipeline_info.state.depth_stencil.stencil_test_enable && regs.texturing.main_config.texture0_enable &&
                       !regs.texturing.main_config.texture1_enable && !regs.texturing.main_config.texture2_enable) {
                        MM3D::SnowInterpolation::Tev tev{};
                        const auto stages=regs.texturing.GetTevStages();
                        for(unsigned i=0;i<stages.size();++i)
                            tev[i]={stages[i].sources_raw,stages[i].modifiers_raw,stages[i].ops_raw,
                                stages[i].const_color,stages[i].scales_raw};
                        if(MM3D::SnowInterpolation::Material(tev)) {
                            const auto& replay=pica.GetCpuVertexReplay();
                            std::vector<MM3D::SnowInterpolation::Vertex> inputs(replay.Inputs().size());
                            for(unsigned i=0;i<inputs.size();++i)for(unsigned a=0;a<3;++a)for(unsigned c=0;c<4;++c)
                                inputs[i][a][c]=replay.Inputs()[i][a][c].ToFloat32();
                            if(const auto quads=MM3D::SnowInterpolation::Decode(inputs,replay.Order())) {
                                const auto half=snow_history.Apply(frame,{regs.texturing.texture0.GetPhysicalAddress(),epoch},*quads);
                                if(half && !fallback && !native_preview.load()) {
                                    particle_inputs=replay.Inputs();
                                    for(const auto& q:*half)for(unsigned v=0;v<4;++v) {
                                        for(unsigned c=0;c<3;++c)
                                            particle_inputs[q.indices[v]][0][c]=Pica::f24::FromFloat32(q.vertices[v][0][c]);
                                        particle_inputs[q.indices[v]][1][3]=Pica::f24::FromFloat32(q.vertices[v][1][3]);
                                    }
                                }
                            }
                        }
                    }
                    if (regs.pipeline.triangle_topology == Pica::PipelineRegs::TriangleTopology::Strip &&
                        regs.pipeline.num_vertices <= 768 &&
                        pica.GetCpuVertexReplay().Inputs().size() <= 513 &&
                        regs.vs.max_input_attribute_index == 2 &&
                        regs.vs.GetRegisterForAttribute(0) == 0 &&
                        regs.vs.GetRegisterForAttribute(1) == 3 &&
                        regs.vs.GetRegisterForAttribute(2) == 4 &&
                        blend.blend_enable && blend.src_color_blend_factor == BF::SourceAlpha &&
                        blend.dst_color_blend_factor == BF::One &&
                        blend.color_blend_eq == Pica::FramebufferRegs::BlendEquation::Add &&
                        blend.color_write_mask == 15 && pipeline_info.state.depth_stencil.depth_test_enable &&
                        !pipeline_info.state.depth_stencil.stencil_test_enable) {
                        const auto& replay = pica.GetCpuVertexReplay();
                        std::vector<MM3D::ForestParticleInterpolation::Vertex> inputs(replay.Inputs().size());
                        for (unsigned i = 0; i < inputs.size(); ++i)
                            for (unsigned a = 0; a < 3; ++a)
                                for (unsigned c = 0; c < 4; ++c)
                                    inputs[i][a][c] = replay.Inputs()[i][a][c].ToFloat32();
                        std::optional<std::vector<MM3D::ForestParticleInterpolation::Quad>> half;
                        auto quads = MM3D::ForestParticleInterpolation::Decode(inputs, replay.Order());
                        if (!quads) quads = MM3D::ForestParticleInterpolation::Decode(inputs, replay.Order(), true);
                        if (quads) {
                            const auto& textures=regs.texturing.main_config;
                            const bool doubled_sparkle=MM3D::ForestParticleInterpolation::Kind(quads->front().vertices[0])>=3;
                            if(!doubled_sparkle || (textures.texture0_enable && !textures.texture1_enable &&
                               !textures.texture2_enable && !pipeline_info.state.depth_stencil.depth_write_enable))
                                half = forest_particle_history.Apply(frame,
                                    regs.texturing.texture0.GetPhysicalAddress(), epoch, *quads);
                        } else if (pica.vs_setup.GetProgramCodeHash() == 0x89b1ab98da3d9241ULL &&
                                   pica.vs_setup.GetSwizzleDataHash() == 0x6f0b398b1fc186a9ULL) {
                            const MM3D::WaterParticleInterpolation::Key key{
                                regs.texturing.texture0.GetPhysicalAddress(),
                                regs.texturing.texture1.GetPhysicalAddress(),
                                regs.texturing.texture2.GetPhysicalAddress(), epoch};
                            const auto& textures = regs.texturing.main_config;
                            const auto sparks = textures.texture0_enable && !textures.texture1_enable &&
                                !textures.texture2_enable && !pipeline_info.state.depth_stencil.depth_write_enable
                                ? MM3D::SparkInterpolation::Decode(inputs, replay.Order()) : std::nullopt;
                            const auto ribbon = textures.texture0_enable && !textures.texture1_enable &&
                                !textures.texture2_enable && !pipeline_info.state.depth_stencil.depth_write_enable
                                ? MM3D::SwordTrailInterpolation::Decode(inputs, replay.Order()) : std::nullopt;
                            const auto& tev0 = regs.texturing.tev_stage0;
                            const auto& tev1 = regs.texturing.tev_stage1;
                            const bool shockwave_material = tev0.modifiers_raw == 0 &&
                                ((tev0.sources_raw == 0x0ee00e30 && tev0.ops_raw == 0x10001 && tev0.scales_raw == 0) ||
                                 (tev0.sources_raw == 0x0ee00ee3 && tev0.ops_raw == 0 && tev0.scales_raw == 2 &&
                                  tev1.sources_raw == 0x0eee0efe && tev1.modifiers_raw == 0 &&
                                  tev1.ops_raw == 1 && tev1.scales_raw == 0));
                            const auto shockwaves = shockwave_material && textures.texture0_enable && !textures.texture1_enable &&
                                !textures.texture2_enable && !pipeline_info.state.depth_stencil.depth_write_enable
                                ? MM3D::ShockwaveInterpolation::Decode(inputs, replay.Order()) : std::nullopt;
                            const bool bubble_material = tev0.sources_raw == 0x0ee00ee3 &&
                                tev0.modifiers_raw == 0 && tev0.ops_raw == 0 && tev0.scales_raw == 2 &&
                                tev1.sources_raw == 0x0eee0efe && tev1.modifiers_raw == 0 &&
                                tev1.ops_raw == 1 && tev1.scales_raw == 0;
                            const auto bubbles = bubble_material && textures.texture0_enable && !textures.texture1_enable &&
                                !textures.texture2_enable && !pipeline_info.state.depth_stencil.depth_write_enable
                                ? MM3D::BubbleInterpolation::Decode(inputs, replay.Order()) : std::nullopt;
                            std::array<std::array<u32,5>,6> firework_tev{};
                            const auto stages=regs.texturing.GetTevStages();
                            for(unsigned i=0;i<stages.size();++i)
                                firework_tev[i]={stages[i].sources_raw,stages[i].modifiers_raw,stages[i].ops_raw,
                                    stages[i].const_color,stages[i].scales_raw};
                            const auto fireworks=MM3D::FireworkInterpolation::Material(firework_tev)&&
                                textures.texture0_enable&&!textures.texture1_enable&&!textures.texture2_enable&&
                                !pipeline_info.state.depth_stencil.depth_write_enable
                                ?MM3D::FireworkInterpolation::Decode(inputs,replay.Order()):std::nullopt;
                            const auto chest_particles=MM3D::ChestParticleInterpolation::Material(firework_tev)&&
                                textures.texture0_enable&&!textures.texture1_enable&&!textures.texture2_enable&&
                                !pipeline_info.state.depth_stencil.depth_write_enable
                                ?MM3D::ChestParticleInterpolation::Decode(inputs,replay.Order()):std::nullopt;
                            const auto fire_impact_kind=MM3D::FireImpactInterpolation::Material(firework_tev);
                            const auto fire_impact=textures.texture0_enable&&!textures.texture1_enable&&
                                !textures.texture2_enable&&!pipeline_info.state.depth_stencil.depth_write_enable
                                ?MM3D::FireImpactInterpolation::Decode(inputs,replay.Order(),fire_impact_kind):std::nullopt;
                            if(fire_impact) {
                                half=fire_impact_history.Apply(frame,regs.texturing.texture0.GetPhysicalAddress(),
                                    epoch,fire_impact_kind,*fire_impact);
                            } else if(fireworks) {
                                half=firework_history.Apply(frame,
                                    {regs.texturing.texture0.GetPhysicalAddress(),epoch},*fireworks);
                            } else if (chest_particles) {
                                half=chest_particle_history.Apply(frame,
                                    {regs.texturing.texture0.GetPhysicalAddress(),epoch},*chest_particles);
                            } else if (sparks) {
                                half = spark_history.Apply(frame,
                                    {regs.texturing.texture0.GetPhysicalAddress(), epoch}, *sparks);
                            } else if (bubbles) {
                                half = bubble_history.Apply(frame,
                                    {regs.texturing.texture0.GetPhysicalAddress(), epoch}, *bubbles);
                            } else if (shockwaves) {
                                half = shockwave_history.Apply(frame,
                                    {regs.texturing.texture0.GetPhysicalAddress(), epoch}, *shockwaves);
                            } else if (ribbon) {
                                auto model_view = Identity();
                                for (unsigned r = 0; r < 3; ++r) for (unsigned c = 0; c < 4; ++c)
                                    model_view[r][c] = pica.vs_setup.uniforms.f[20+r][c].ToFloat32();
                                const auto trail = sword_trail_history.Apply(frame,
                                    {regs.texturing.texture0.GetPhysicalAddress(), epoch}, *ribbon,
                                    MM3D::LinkPoseMath::Multiply(camera, model_view));
                                if (trail && !fallback && !native_preview.load() && !link_overrides[0]) {
                                    particle_inputs = replay.Inputs();
                                    for (unsigned i = 0; i < trail->indices.size(); ++i) {
                                        const auto index = trail->indices[i];
                                        for (unsigned c = 0; c < 3; ++c)
                                            particle_inputs[index][0][c] = Pica::f24::FromFloat32(trail->vertices[i][0][c]);
                                        particle_inputs[index][1][3] = Pica::f24::FromFloat32(trail->vertices[i][1][3]);
                                    }
                                }
                            } else if (const auto drops = MM3D::WaterParticleInterpolation::DecodeDrops(inputs, replay.Order())) {
                                half = water_particle_history.ApplyDrops(frame, key, *drops);
                            } else if (const auto rings = MM3D::WaterParticleInterpolation::DecodeRipples(inputs, replay.Order())) {
                                const auto mesh = water_particle_history.ApplyRipples(frame, key, *rings);
                                if (mesh && !fallback && !native_preview.load()) {
                                    particle_inputs = replay.Inputs();
                                    for (unsigned v = 0; v < rings->indices.size(); ++v) {
                                        const auto index = rings->indices[v];
                                        for (unsigned c = 0; c < 3; ++c)
                                            particle_inputs[index][0][c] = Pica::f24::FromFloat32(mesh->points[v][c]);
                                        particle_inputs[index][1][3] = Pica::f24::FromFloat32(mesh->colors[v][3]);
                                    }
                                }
                            }
                        }
                        const auto splash_tev=regs.texturing.GetTevStages();
                        if(regs.texturing.main_config.texture0_enable && !regs.texturing.main_config.texture1_enable &&
                           !regs.texturing.main_config.texture2_enable && !pipeline_info.state.depth_stencil.depth_write_enable &&
                           splash_tev[0].sources_raw==249564899 && splash_tev[0].modifiers_raw==2 &&
                           splash_tev[0].ops_raw==0 && splash_tev[0].scales_raw==2 &&
                           splash_tev[1].sources_raw==250482430 && splash_tev[1].ops_raw==1 &&
                           splash_tev[2].sources_raw==249564976 && splash_tev[2].modifiers_raw==32 && splash_tev[2].ops_raw==8) {
                            if(const auto splash=MM3D::SplashInterpolation::Decode(inputs,replay.Order())) {
                                const auto mid=splash_cpu_history.Apply(frame,regs.texturing.texture0.GetPhysicalAddress(),epoch,splash->sprite);
                                if(mid && !fallback && !native_preview.load()) {
                                    particle_inputs=replay.Inputs();
                                    for(unsigned i=0;i<4;++i) {
                                        const auto at=splash->indices[i];
                                        for(unsigned c=0;c<3;++c)particle_inputs[at][0][c]=Pica::f24::FromFloat32(mid->sprite.points[i][c]);
                                        particle_inputs[at][1][3]=Pica::f24::FromFloat32(mid->sprite.colors[i][3]);
                                    }
                                    if(mid->blend) {
                                        splash_old_inputs=particle_inputs;
                                        for(unsigned i=0;i<4;++i)for(unsigned c=0;c<2;++c)
                                            splash_old_inputs[splash->indices[i]][2][c]=Pica::f24::FromFloat32(mid->old_uv[i][c]);
                                    }
                                }
                            }
                        }
                        if (half && !fallback && !native_preview.load()) {
                            particle_inputs = replay.Inputs();
                            for (const auto& q : *half)
                                for (unsigned v = 0; v < 4; ++v)
                                    for (unsigned a = 0; a < 3; ++a)
                                        for (unsigned c = 0; c < 4; ++c)
                                            particle_inputs[q.indices[v]][a][c] =
                                                Pica::f24::FromFloat32(q.vertices[v][a][c]);
                        }
                    }
                    if(regs.pipeline.triangle_topology==Pica::PipelineRegs::TriangleTopology::Strip &&
                       regs.pipeline.num_vertices<=768 && pica.GetCpuVertexReplay().Inputs().size()<=513 &&
                       regs.vs.max_input_attribute_index==3 && regs.vs.GetRegisterForAttribute(0)==0 &&
                       regs.vs.GetRegisterForAttribute(1)==1 && regs.vs.GetRegisterForAttribute(2)==3 &&
                       regs.vs.GetRegisterForAttribute(3)==4 && blend.blend_enable &&
                       blend.src_color_blend_factor==BF::SourceAlpha && blend.dst_color_blend_factor==BF::OneMinusSourceAlpha &&
                       blend.color_blend_eq==Pica::FramebufferRegs::BlendEquation::Add && blend.color_write_mask==15 &&
                       pipeline_info.state.depth_stencil.depth_test_enable && !pipeline_info.state.depth_stencil.depth_write_enable &&
                       !pipeline_info.state.depth_stencil.stencil_test_enable && regs.texturing.main_config.texture0_enable &&
                       !regs.texturing.main_config.texture1_enable && !regs.texturing.main_config.texture2_enable) {
                        const auto& replay=pica.GetCpuVertexReplay();
                        std::vector<MM3D::LeafParticleInterpolation::Vertex> inputs(replay.Inputs().size());
                        for(unsigned i=0;i<inputs.size();++i)for(unsigned a=0;a<4;++a)for(unsigned c=0;c<4;++c)
                            inputs[i][a][c]=replay.Inputs()[i][a][c].ToFloat32();
                        if(const auto leaves=MM3D::LeafParticleInterpolation::Decode(inputs,replay.Order())) {
                            const auto half=leaf_particle_history.Apply(frame,
                                {regs.texturing.texture0.GetPhysicalAddress(),epoch},*leaves);
                            if(half && !fallback && !native_preview.load()) {
                                particle_inputs=replay.Inputs();
                                for(const auto& q:*half)for(unsigned k=0;k<4;++k)
                                    for(unsigned a=0;a<2;++a)for(unsigned c=0;c<3;++c)
                                        particle_inputs[q.indices[k]][a][c]=Pica::f24::FromFloat32(q.vertices[k][a][c]);
                            }
                        }
                    }
                    if(regs.pipeline.triangle_topology==Pica::PipelineRegs::TriangleTopology::Shader &&
                       regs.pipeline.num_vertices==12 && pica.GetCpuVertexReplay().Inputs().size()==6 &&
                       regs.vs.max_input_attribute_index==2 && regs.vs.GetRegisterForAttribute(0)==0 &&
                       regs.vs.GetRegisterForAttribute(1)==1 && regs.vs.GetRegisterForAttribute(2)==4 &&
                       blend.blend_enable && blend.src_color_blend_factor==BF::SourceAlpha &&
                       blend.dst_color_blend_factor==BF::OneMinusSourceAlpha &&
                       blend.color_blend_eq==Pica::FramebufferRegs::BlendEquation::Add && blend.color_write_mask==15 &&
                       pipeline_info.state.depth_stencil.depth_test_enable && !pipeline_info.state.depth_stencil.depth_write_enable &&
                       !pipeline_info.state.depth_stencil.stencil_test_enable && regs.texturing.main_config.texture0_enable &&
                       regs.texturing.main_config.texture1_enable && !regs.texturing.main_config.texture2_enable) {
                        const auto& replay=pica.GetCpuVertexReplay();
                        std::array<MM3D::MothInterpolation::Vertex,6> inputs{};
                        for(unsigned i=0;i<6;++i)for(unsigned a=0;a<3;++a)for(unsigned c=0;c<4;++c)
                            inputs[i][a][c]=replay.Inputs()[i][a][c].ToFloat32();
                        if(MM3D::MothInterpolation::Recognized(inputs,replay.Order())) {
                            auto model=Identity();
                            for(unsigned r=0;r<3;++r)for(unsigned c=0;c<4;++c)
                                model[r][c]=pica.vs_setup.uniforms.f[20+r][c].ToFloat32();
                            const auto half=moth_history.Apply(frame,{
                                regs.texturing.texture0.GetPhysicalAddress(),
                                regs.texturing.texture1.GetPhysicalAddress(),epoch},Multiply(camera,model));
                            // Projection supplies the midpoint camera. Keep the
                            // model in the current view to avoid applying it twice.
                            if(half && !fallback && !native_preview.load())
                                moth_override=Multiply(InverseRigid(camera),*half);
                        }
                    }
                    auto uniforms = pica.vs_setup.uniforms;
                    if (regs.pipeline.num_vertices == 6 &&
                        pica.vs_setup.GetProgramCodeHash() == 0x89b1ab98da3d9241ULL &&
                        pica.vs_setup.GetSwizzleDataHash() == 0x6f0b398b1fc186a9ULL &&
                        regs.pipeline.triangle_topology == Pica::PipelineRegs::TriangleTopology::Shader &&
                        regs.vs.max_input_attribute_index == 2 &&
                        regs.vs.GetRegisterForAttribute(0) == 0 &&
                        regs.vs.GetRegisterForAttribute(1) == 4 &&
                        regs.vs.GetRegisterForAttribute(2) == 1 &&
                        blend.blend_enable && blend.src_color_blend_factor == BF::SourceAlpha &&
                        blend.dst_color_blend_factor == BF::One &&
                        blend.color_blend_eq == Pica::FramebufferRegs::BlendEquation::Add &&
                        blend.color_write_mask == 15 && pipeline_info.state.depth_stencil.depth_test_enable &&
                        !pipeline_info.state.depth_stencil.stencil_test_enable) {
                        const auto& replay = pica.GetCpuVertexReplay();
                        if (replay.Inputs().size() == 4) {
                            std::array<MM3D::TorchInterpolation::Vertex, 4> inputs{};
                            for (unsigned i = 0; i < 4; ++i)
                                for (unsigned a = 0; a < 3; ++a)
                                    for (unsigned c = 0; c < 4; ++c)
                                        inputs[i][a][c] = replay.Inputs()[i][a][c].ToFloat32();
                            MM3D::TorchInterpolation::Values uv{};
                            for (unsigned r = 0; r < uv.size(); ++r)
                                for (unsigned c = 0; c < 4; ++c)
                                    uv[r][c] = uniforms.f[MM3D::TorchInterpolation::Rows[r]][c].ToFloat32();
                            if (MM3D::TorchInterpolation::Recognized(inputs, replay.Order(), uv)) {
                                // Palette zero is in view space; camera is the
                                // inverse view. Recover the stationary torch origin.
                                MM3D::TorchInterpolation::Point origin{};
                                for (unsigned r = 0; r < 3; ++r) {
                                    double position = camera[r][3];
                                    for (unsigned c = 0; c < 3; ++c)
                                        position += camera[r][c] * uniforms.f[20 + c][3].ToFloat32();
                                    origin[r] = static_cast<float>(position);
                                }
                                const auto half = torch_history.Apply(frame, {
                                    regs.texturing.texture0.GetPhysicalAddress(),
                                    regs.texturing.texture1.GetPhysicalAddress(),
                                    regs.texturing.texture2.GetPhysicalAddress(), epoch}, origin, uv[3][3]);
                                if (half && !fallback && !native_preview.load()) {
                                    uniforms.f[15][3] = Pica::f24::FromFloat32((*half)[0]);
                                    uniforms.f[18][3] = Pica::f24::FromFloat32((*half)[1]);
                                }
                            }
                        }
                    }
                    for (unsigned row = 0; row < 4; ++row)
                        for (unsigned col = 0; col < 4; ++col)
                            uniforms.f[row][col] = Pica::f24::FromFloat32(float((*midpoint_projection)[row][col]));
                    for (unsigned bone = 0; bone < link_overrides.size(); ++bone) {
                        if (!link_overrides[bone]) continue;
                        for (unsigned i = 0; i < 12; ++i)
                            uniforms.f[20 + bone * 3 + i / 4][i % 4] = Pica::f24::FromFloat32(
                                float((*link_overrides[bone])[i / 4][i % 4]));
                    }
                    if(moth_override)
                        for(unsigned r=0;r<3;++r)for(unsigned c=0;c<4;++c)
                            uniforms.f[20+r][c]=Pica::f24::FromFloat32(float((*moth_override)[r][c]));
                    if (song_overrides)
                        for (unsigned row = 0; row < MM3D::SongEffectInterpolation::Rows.size(); ++row)
                            uniforms.f[MM3D::SongEffectInterpolation::Rows[row]][3] =
                                Pica::f24::FromFloat32((*song_overrides)[row][3]);
                    auto& vertices = midpoint_cpu_vertices;
                    vertices.clear();
                    vertices.reserve(vertex_batch.size());
                    pica.ReplayCpuVertices(uniforms, [&](const auto& a, const auto& b, const auto& c) {
                        AppendTriangle(vertices, a, b, c);
                    }, particle_inputs);
                    if(map_trace && vertices.size()==vertex_batch.size() && !vertices.empty()) {
                        map_trace->flags|=8;
                        for(unsigned i=0;i<vertices.size();++i)for(unsigned c=0;c<4;++c)
                            map_trace->position_delta=std::max(map_trace->position_delta,
                                std::abs(vertices[i].position[c]-vertex_batch[i].position[c]));
                    }
                    midpoint_cpu_draw = upload_cpu_draw(vertices);
                    if(!splash_old_inputs.empty()) {
                        vertices.clear();
                        if(pica.ReplayCpuVertices(uniforms,[&](const auto& a,const auto& b,const auto& c){
                            AppendTriangle(vertices,a,b,c);
                        },splash_old_inputs))splash_old_cpu_draw=upload_cpu_draw(vertices);
                    }
                    use_midpoint_cpu_draw = true;
                }
                UploadUniforms(accelerate);
                const bool reverse=compare==CF::GreaterThan || compare==CF::GreaterThanOrEqual;
                {
                RenderManager::ReplayScope batching{renderpass_cache,
                    layer->CanBatch(std::max<unsigned>(draw_rect.right, viewport.width),
                                    std::max<unsigned>(draw_rect.top, viewport.height))};
                if(layer->Begin(std::max<unsigned>(draw_rect.right,viewport.width),
                                std::max<unsigned>(draw_rect.top,viewport.height),reverse?0.f:1.f,
                                midpoint_world_frame!=frame)) {
                    midpoint_world_frame=frame;
                    // Sky is perspective geometry too, but an early screen
                    // darkener belongs behind opaque actors/scenery drawn next.
                    const auto& native_blend=pipeline_info.state.blending;
                    using BF=Pica::FramebufferRegs::BlendFactor;
                    Matrix world_model=Identity();
                    for(unsigned row=0;row<3;++row)for(unsigned col=0;col<4;++col)
                        world_model[row][col]=pica.vs_setup.uniforms.f[20+row][col].ToFloat32();
                    const auto& world_textures=regs.texturing.main_config;
                    const unsigned world_texture_mask=unsigned(world_textures.texture0_enable)|
                        (unsigned(world_textures.texture1_enable)<<1)|(unsigned(world_textures.texture2_enable)<<2);
                    if(!OpaqueSkyDome(regs.pipeline.num_vertices,projection,world_model,world_texture_mask) &&
                       pipeline_info.state.depth_stencil.depth_test_enable &&
                       native_blend.color_write_mask==15 &&
                       (!native_blend.blend_enable ||
                        (native_blend.src_color_blend_factor==BF::One &&
                         native_blend.dst_color_blend_factor==BF::Zero &&
                         native_blend.color_blend_eq==Pica::FramebufferRegs::BlendEquation::Add)))
                        midpoint_opaque_world_frame=frame;
                    pipeline_info.state.attachments.color=VideoCore::PixelFormat::RGBA8;
                    pipeline_info.state.attachments.depth=VideoCore::PixelFormat::D24S8;
                    pipeline_info.state.attachments.sample_count=1;
                    pipeline_info.state.attachments.color_input=0;
                    const auto saved_midpoint_fs=pipeline_cache.ChosenFor(ProgramType::FS);
                    if(own_pixel!=0) {
                        pipeline_cache.UseFragmentShader(regs,user_config,depth_range.has_value(),
                            host_scissor,color_unused,rows_from_top,static_cast<u32>(flat_tables),
                            static_cast<u32>(flat_tables>>32),0,uses_atlas);
                    }
                    pipeline_info.dynamic_info.viewport={viewport.x,viewport.y,viewport.x+viewport.width,viewport.y+viewport.height};
                    pipeline_info.dynamic_info.scissor=draw_rect;
                    pipeline_cache.BindPipeline(pipeline_info,true);
                    const auto native_bindings=binding_offsets;
                    if(accelerate && ripple_offsets && !fallback && !native_preview.load()) {
                        binding_offsets[0]=(*ripple_offsets)[0];binding_offsets[1]=(*ripple_offsets)[1];
                    }
                    if(accelerate && splash_offsets && !fallback && !native_preview.load()) {
                        binding_offsets[0]=(*splash_offsets)[0];binding_offsets[1]=(*splash_offsets)[1];
                        if(splash_blend) {
                            binding_offsets[2]=(*splash_offsets)[2];draw_batch();
                            binding_offsets[2]=native_bindings[2];
                        }
                    }
                    draw_batch();
                    if(cpu_interpolation && splash_old_cpu_draw.count) {
                        const auto current=midpoint_cpu_draw;midpoint_cpu_draw=splash_old_cpu_draw;
                        draw_batch();midpoint_cpu_draw=current;
                    }
                    binding_offsets=native_bindings;
                    layer->x=viewport.x;layer->y=viewport.y;
                    layer->viewport_width=viewport.width;layer->viewport_height=viewport.height;
                    layer->End(false);++midpoint_copies;midpoint_last_draw_ms=now;
                    if(own_pixel!=0)pipeline_cache.RestoreShader(ProgramType::FS,saved_midpoint_fs);
                    if(map_trace)map_trace->flags|=16;
                    const auto& scene_fb=regs.framebuffer.framebuffer;
                    midpoint_scene_copies.Begin(frame,scene_fb.GetColorBufferPhysicalAddress(),
                        scene_fb.GetWidth(),scene_fb.GetHeight(),
                        scene_fb.color_format==Pica::FramebufferRegs::ColorFormat::RGBA8);
                    if(fallback)++midpoint_fallback;
                    else midpoint_frame_interpolated=true;
                    const auto bones=std::count_if(link_overrides.begin(),link_overrides.end(),
                        [](const auto& value){return value.has_value();});
                    if(bones) {
                        ++MM3D::LinkPoseCapture::replaced_draws;
                        MM3D::LinkPoseCapture::replaced_bones.fetch_add(unsigned(bones));
                    }
                }
                }
                pipeline_info=saved;midpoint_projection.reset();link_overrides={};song_overrides.reset();
                if(water_model_alpha_override){water_model_alpha_override.reset();fs_data_dirty=true;}
                if(moving_effect_colors){moving_effect_colors.reset();fs_data_dirty=true;}
                use_midpoint_cpu_draw = false;
                pica.vs_setup.uniforms_dirty=true;UploadUniforms(accelerate);
            }
        } else ++midpoint_rejected;
    }
    if(map_trace)MM3D::EffectCapture::ObserveMapReplay(*map_trace);
#endif

    // Replay verified UI draws using the same shader/uniforms/geometry. Guest target is untouched.
#ifdef ENABLE_MM3D_PRESENTATION
    for(const auto& match:mm3d_draw_profiles) {
        if(!match.atlas_selection || match.presentation) continue;
        MM3D::Atlas::Build(match,atlas_uniforms);
        fs_data_dirty=true; UploadUniforms(accelerate);
        pipeline_cache.UseFragmentShader(regs,user_config,depth_range.has_value(),host_scissor,
            color_unused,rows_from_top,static_cast<u32>(flat_tables),
            static_cast<u32>(flat_tables>>32),own_pixel,true);
        // Uniform uploads can submit command buffers and end the current pass.
        renderpass_cache.BeginRendering(framebuffer,draw_rect);
        pipeline_info.dynamic_info.viewport={viewport.x,viewport.y,viewport.x+viewport.width,viewport.y+viewport.height};
        pipeline_info.dynamic_info.scissor=draw_rect;
        transform_viewport(match);
        pipeline_cache.BindPipeline(pipeline_info,true);
        draw_batch();
    }
    for (const auto& panel : MM3D::Profiles::Panels()) {
        const bool source_matches = viewport.x==0 && viewport.y==0 && viewport.width>0 && viewport.height>0 &&
            (panel.source_top ? s64(viewport.width)*5==s64(viewport.height)*3 :
                                s64(viewport.width)*4==s64(viewport.height)*3);
        if (!source_matches) continue;
        const bool excluded = std::any_of(panel.exclusions.begin(),panel.exclusions.end(),[&](const auto& rule) {
            return std::find(panel_draw_identities.begin(),panel_draw_identities.end(),rule)!=panel_draw_identities.end();
        });
        if (!excluded) mm3d_draw_profiles.push_back(panel);
    }
    // Manual panel experiment: replay lower-screen UI into one transparent layer.
    // Full viewport only; other render targets and partial viewports are not inferred.
    if (MM3D::Notebook::detail_preview.load() && MM3D::Notebook::transparent_copy.load() &&
        viewport.x == 0 && viewport.y == 0 && viewport.width > 0 && viewport.height > 0 &&
        s64(viewport.width)*4 == s64(viewport.height)*3) {
        if (panel_excluded) ++MM3D::Notebook::excluded_draws;
        else {
            MM3D::Profiles::Profile panel;
            panel.id = "@notebook_panel";
            panel.presentation = true;
            mm3d_draw_profiles.push_back(panel);
        }
    }
    // Keep the map's lower-screen geometry and radar sprites in a transparent
    // layer. LayoutShader controls are excluded; presentation also requires the
    // exact radar texture to have appeared in this same frame.
    const auto map_viewport=regs.rasterizer.GetViewportRect();
    if(MM3D::Minimap::LegacyCopy && MM3D::Minimap::enabled.load() && !shadow_rendering &&
       map_viewport.GetWidth()==240 && map_viewport.GetHeight()==320 &&
       (MM3D::Minimap::marker_draw || pica.vs_setup.GetProgramCodeHash()!=0xed1d199d94013c51ULL)) {
        MM3D::Profiles::Profile map;
        map.id="@minimap"; map.presentation=true;
        mm3d_draw_profiles.push_back(map);
    }
    // Reuse the verified native screen cover, with native timing/color, in a
    // separate transparent layer. Never apply a camera transform to this quad.
    if(MM3D::CameraMidpoint::enabled.load() && replay_geometry && succeeded &&
       !shadow_rendering && using_color_fb && !write_depth_fb && !use_pause &&
       !pipeline_info.state.depth_stencil.stencil_test_enable && !guest_regions.info[0]) {
        const auto& textures=regs.texturing.main_config;
        const auto& merger=regs.framebuffer.output_merger;
        MM3D::CameraMidpoint::Matrix projection{};
        for(unsigned i=0;i<4;++i)for(unsigned j=0;j<4;++j)
            projection[i][j]=pica.vs_setup.uniforms.f[i][j].ToFloat32();
        const MM3D::WidescreenProbe::Draw candidate{
            pica.vs_setup.GetProgramCodeHash(),pica.vs_setup.GetSwizzleDataHash(),
            u32(regs.pipeline.num_vertices),unsigned(wide_viewport.GetWidth()),
            unsigned(wide_viewport.GetHeight()),
            unsigned(textures.texture0_enable)|(unsigned(textures.texture1_enable)<<1)|
                (unsigned(textures.texture2_enable)<<2),
            unsigned(merger.alpha_blending.factor_source_rgb.Value())|
                (unsigned(merger.alpha_blending.factor_dest_rgb.Value())<<4)|
                (unsigned(merger.alpha_blending.blend_equation_rgb.Value())<<8)|
                (unsigned(merger.alphablend_enable)<<16),u32(merger.depth_color_mask)};
        if(MM3D::CameraMidpoint::TransitionFade(candidate,projection)) {
            const auto frame=MM3D::RenderGuestFrames();
            if(midpoint_fade_frame!=frame) {
                if(const auto it=prompt_layers.find("@camera_midpoint_fade");it!=prompt_layers.end())
                    it->second->NextFrame();
                midpoint_fade_frame=frame;
            }
            MM3D::Profiles::Profile fade;
            fade.id="@camera_midpoint_fade";fade.presentation=true;fade.source_top=true;
            mm3d_draw_profiles.push_back(fade);
            // A fade-only frame can still cover the last captured scene.
            midpoint_last_draw_ms=std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now().time_since_epoch()).count();
        }
    }
    // Capture the reason, not just the aggregate fallback, during an explicit
    // timing trace. Limit each rejection category to one record per second.
    // Reasons: draw failed, stencil, unknown shader, layer limit, allocation, replay state.
    const auto reject_midpoint_hud = [&](unsigned reason) {
        midpoint_hud_failed=true;
        if(!MM3D::InputLatency::Active() &&
           !(MM3D::ScreenShrink::native_normalized.load() &&
             MM3D::ScreenShrink::presentation_scale.load()<1.f))return;
        const auto now=MM3D::InputLatency::Now();
        if(now-midpoint_rejection_logged[reason]<1000000)return;
        midpoint_rejection_logged[reason]=now;
        const auto& blend=pipeline_info.state.blending;
        LOG_INFO(Render_Vulkan,
            "Interpolation HUD rejection: reason={} shader={:016x} swizzle={:016x} "
            "vertices={} viewport={}x{} origin={},{} accelerated={} succeeded={} "
            "stencil={} blend={} src={} dst={} equation={} mask={} "
            "texture0={:08x} framebuffer={:08x} shrink={} normalized={} "
            "textures={} frame={} source_frame={} sources={:08x},{:08x},{:08x},{:08x} "
            "padded={:08x} texture_size={}x{} texture_format={} uv={},{},{},{}",
            reason,pica.vs_setup.GetProgramCodeHash(),pica.vs_setup.GetSwizzleDataHash(),
            u32(regs.pipeline.num_vertices),viewport.width,viewport.height,viewport.x,viewport.y,
            accelerate,succeeded,unsigned(pipeline_info.state.depth_stencil.stencil_test_enable),
            unsigned(blend.blend_enable),unsigned(blend.src_color_blend_factor.Value()),
            unsigned(blend.dst_color_blend_factor.Value()),unsigned(blend.color_blend_eq.Value()),
            unsigned(blend.color_write_mask),regs.texturing.texture0.GetPhysicalAddress(),
            regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress(),
            MM3D::ScreenShrink::presentation_scale.load(),MM3D::ScreenShrink::native_normalized.load(),
            unsigned(regs.texturing.main_config.texture0_enable)|
                (unsigned(regs.texturing.main_config.texture1_enable)<<1)|
                (unsigned(regs.texturing.main_config.texture2_enable)<<2),
            MM3D::RenderGuestFrames(),midpoint_scene_copies.frame,
            midpoint_scene_copies.addresses[0],midpoint_scene_copies.addresses[1],
            midpoint_scene_copies.addresses[2],midpoint_scene_copies.addresses[3],
            midpoint_scene_copies.padded_destination,u32(regs.texturing.texture0.width),
            u32(regs.texturing.texture0.height),unsigned(regs.texturing.texture0_format.Value()),
            native_uv_bounds?(*native_uv_bounds)[0]:-1.f,native_uv_bounds?(*native_uv_bounds)[1]:-1.f,
            native_uv_bounds?(*native_uv_bounds)[2]:-1.f,native_uv_bounds?(*native_uv_bounds)[3]:-1.f);
    };
    if(MM3D::CameraMidpoint::present_60.load() &&
       !shadow_rendering &&
       using_color_fb && (!use_pause || inventory_owner) &&
       MM3D::Widescreen::IsTopViewport(wide_viewport.GetWidth(),wide_viewport.GetHeight())) {
        const auto frame=MM3D::RenderGuestFrames();
        if(midpoint_hud_frame!=frame) {
            midpoint_hud_frame=frame;midpoint_hud_failed=false;
            if(const auto it=prompt_layers.find("@camera_midpoint_hud");it!=prompt_layers.end())
                it->second->NextFrame();
        }
        if(!replay_geometry || !succeeded)reject_midpoint_hud(0);
        const auto shader=pica.vs_setup.GetProgramCodeHash();
        const auto swizzle=pica.vs_setup.GetSwizzleDataHash();
        const bool world=shader==0x89b1ab98da3d9241ULL && swizzle==0x6f0b398b1fc186a9ULL;
        const bool ortho=world && pica.vs_setup.uniforms.f[3].x.ToFloat32()==0 &&
            pica.vs_setup.uniforms.f[3].y.ToFloat32()==0 &&
            pica.vs_setup.uniforms.f[3].z.ToFloat32()==0 &&
            pica.vs_setup.uniforms.f[3].w.ToFloat32()==1;
        const bool layout=shader==0x9b343fea686d98e0ULL && swizzle==0xac22b79e29209c01ULL;
        if(cpu_interpolation && world && !ortho && !midpoint_title_logo && !replay_world)
            reject_midpoint_hud(0); // Never silently omit unsupported CPU world geometry.
        const bool fade=std::any_of(mm3d_draw_profiles.begin(),mm3d_draw_profiles.end(),
            [](const auto& p){return p.id=="@camera_midpoint_fade";});
        const auto& blend=pipeline_info.state.blending;
        const auto& textures=regs.texturing.main_config;
        using BF=Pica::FramebufferRegs::BlendFactor;
        using BE=Pica::FramebufferRegs::BlendEquation;
        const unsigned texture_mask=unsigned(textures.texture0_enable)|
            (unsigned(textures.texture1_enable)<<1)|(unsigned(textures.texture2_enable)<<2);
        const bool opaque=blend.blend_enable && blend.src_color_blend_factor==BF::One &&
            blend.dst_color_blend_factor==BF::Zero && blend.color_blend_eq==BE::Add &&
            blend.color_write_mask==15;
        const bool scene_copy=MM3D::CameraMidpoint::NormalizedSceneCopy(
            MM3D::ScreenShrink::native_normalized.load(),
            midpoint_scene_copies.Contains(frame,regs.texturing.texture0.GetPhysicalAddress()) || padded_scene_copy,
            ortho,u32(regs.pipeline.num_vertices),
            texture_mask,opaque,
            pipeline_info.state.depth_stencil.stencil_test_enable);
        const auto color_address=regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress();
        const bool scene_clear=MM3D::CameraMidpoint::NormalizedSceneClear(
            MM3D::ScreenShrink::native_normalized.load(),
            midpoint_scene_copies.Contains(frame,color_address),
            ortho,u32(regs.pipeline.num_vertices),texture_mask,opaque,
            pipeline_info.state.depth_stencil.stencil_test_enable);
        if(midpoint_scene_clear.Observe(frame,color_address,scene_clear,scene_copy && succeeded))
            reject_midpoint_hud(5);
        // Accepted screen-space effects can cover an interpolated scene with a
        // native scene copy without producing a HUD rejection. Sample those
        // draws during an explicitly requested timing trace as well.
        if(MM3D::InputLatency::Active() && frame%10==0 && ortho &&
           regs.pipeline.num_vertices==4) {
            const auto& u=pica.vs_setup.uniforms.f;
            LOG_INFO(Render_Vulkan,
                "Interpolation screen quad: frame={} texture={:08x} framebuffer={:08x} "
                "scene_source={} blend={} src={} dst={} equation={} mask={} "
                "textures={} model={},{},{},{};{},{},{},{};{},{},{},{} color={},{},{},{}",
                frame,regs.texturing.texture0.GetPhysicalAddress(),
                regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress(),
                midpoint_scene_copies.Contains(frame,regs.texturing.texture0.GetPhysicalAddress()),
                unsigned(blend.blend_enable),unsigned(blend.src_color_blend_factor.Value()),
                unsigned(blend.dst_color_blend_factor.Value()),unsigned(blend.color_blend_eq.Value()),
                unsigned(blend.color_write_mask),
                unsigned(textures.texture0_enable)|(unsigned(textures.texture1_enable)<<1)|
                    (unsigned(textures.texture2_enable)<<2),
                u[20].x.ToFloat32(),u[20].y.ToFloat32(),u[20].z.ToFloat32(),u[20].w.ToFloat32(),
                u[21].x.ToFloat32(),u[21].y.ToFloat32(),u[21].z.ToFloat32(),u[21].w.ToFloat32(),
                u[22].x.ToFloat32(),u[22].y.ToFloat32(),u[22].z.ToFloat32(),u[22].w.ToFloat32(),
                u[8].x.ToFloat32(),u[8].y.ToFloat32(),u[8].z.ToFloat32(),u[8].w.ToFloat32());
        }
        // The compositor already fits the private world/HUD into the shrinking
        // rectangle. Copying the native scene here would cover that midpoint.
        // Preserve native screen-space draw order. Splitting bars/fades into
        // a final layer would place them above HUD drawn later by the game,
        // changing occlusion on every midpoint frame.
        // The lens mask can follow translucent sky draws. It still precedes
        // opaque scenery; sky alone must not disqualify the stencil pass.
        const bool lens_mask=lens_kind && *lens_kind<2 && midpoint_opaque_world_frame!=frame;
        if(lens_mask && replay_geometry && succeeded)midpoint_stencil_frame=frame;
        if((ortho || layout || fade || midpoint_title_logo) && !scene_copy && !scene_clear) {
            if(!replay_geometry || (pipeline_info.state.depth_stencil.stencil_test_enable &&
                              midpoint_stencil_frame!=frame && !midpoint_title_logo)) {
                reject_midpoint_hud(1);
            } else {
                MM3D::Profiles::Profile hud;
                // Background layouts and the death darkener precede opaque
                // world geometry, sometimes after perspective sky draws. Keep
                // them in the scene so later geometry covers them in native order.
                hud.id=midpoint_title_logo || (midpoint_opaque_world_frame==frame && midpoint_stencil_frame!=frame)?
                    "@camera_midpoint_hud":"@camera_midpoint";
                hud.presentation=true;hud.source_top=true;
                mm3d_draw_profiles.push_back(hud);
            }
        } else if(!world && !layout) {
            // Unknown top-screen draws must not silently vanish on alternate frames.
            reject_midpoint_hud(2);
        }
    }
    // Only the private midpoint HUD receives the animated MessageWindow plate.
    // Snapshot once per native draw, outside replay scopes; never write guest
    // uniforms or retain a "currently drawing dialogue" flag across GPU work.
    std::optional<MM3D::MessageInterpolation::Pose> message_half;
    std::optional<MM3D::MessageInterpolation::Source> message_source;
    CpuDraw message_cpu_draw{};
    if (MM3D::CameraMidpoint::present_60.load() && replay_geometry && succeeded &&
        !shadow_rendering && using_color_fb && !use_pause &&
        MM3D::Widescreen::IsTopViewport(wide_viewport.GetWidth(), wide_viewport.GetHeight()) &&
        MM3D::MessageInterpolation::Candidate(pica.vs_setup.GetProgramCodeHash(),
            pica.vs_setup.GetSwizzleDataHash(), regs.pipeline.num_vertices,
            pica.vs_setup.uniforms.f[10].w.ToFloat32(),true)) {
        const auto& blend = pipeline_info.state.blending;
        const auto& depth_state = pipeline_info.state.depth_stencil;
        const auto& textures = regs.texturing.main_config;
        using BF = Pica::FramebufferRegs::BlendFactor;
        if (blend.blend_enable && blend.src_color_blend_factor == BF::SourceAlpha &&
            blend.dst_color_blend_factor == BF::OneMinusSourceAlpha &&
            blend.color_blend_eq == Pica::FramebufferRegs::BlendEquation::Add &&
            blend.color_write_mask == 15 && !depth_state.depth_test_enable &&
            !depth_state.stencil_test_enable && textures.texture0_enable &&
            !textures.texture1_enable && !textures.texture2_enable) {
            MM3D::MessageInterpolation::Values values{};
            for (unsigned r = 0; r < values.size(); ++r)
                for (unsigned c = 0; c < 4; ++c)
                    values[r][c] = pica.vs_setup.uniforms.f[r][c].ToFloat32();
            message_source=MM3D::MessageInterpolation::SourceFor(MM3D::RenderGuestFrames(),
                MM3D::LinkPoseCapture::interpolation_generation.load(),values);
            message_half = message_history.Apply(MM3D::RenderGuestFrames(), {
                regs.texturing.texture0.GetPhysicalAddress(),
                regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress(),
                MM3D::LinkPoseCapture::interpolation_generation.load()}, values, message_source);
            if (MM3D::CameraMidpoint::native_preview.load() || (!midpoint_frame_interpolated && !inventory_owner))
                message_half.reset();
            if (message_half && cpu_interpolation) {
                auto uniforms = pica.vs_setup.uniforms;
                for (unsigned r = 0; r < MM3D::MessageInterpolation::Rows.size(); ++r)
                    for (unsigned c = 0; c < 4; ++c)
                        uniforms.f[MM3D::MessageInterpolation::Rows[r]][c] =
                            Pica::f24::FromFloat32((*message_half)[r][c]);
                auto& vertices = midpoint_cpu_vertices;
                vertices.clear();
                if (pica.ReplayCpuVertices(uniforms, [&](const auto& a, const auto& b, const auto& c) {
                        AppendTriangle(vertices, a, b, c);
                    }) && vertices.size() == vertex_batch.size())
                    message_cpu_draw = upload_cpu_draw(vertices);
            }
        }
    }
    std::optional<MM3D::ItemSlideInterpolation::Pose> item_slide_half;
    CpuDraw item_slide_cpu_draw{};
    if (MM3D::CameraMidpoint::present_60.load() && replay_geometry && succeeded &&
        !shadow_rendering && using_color_fb && !use_pause &&
        MM3D::Widescreen::IsTopViewport(wide_viewport.GetWidth(),wide_viewport.GetHeight()) &&
        !pipeline_info.state.depth_stencil.depth_test_enable &&
        !pipeline_info.state.depth_stencil.stencil_test_enable &&
        MM3D::ItemSlideInterpolation::Candidate(pica.vs_setup.GetProgramCodeHash(),
            pica.vs_setup.GetSwizzleDataHash(),regs.pipeline.num_vertices)) {
        MM3D::ItemSlideInterpolation::Values values{};
        for(unsigned r=0;r<values.size();++r)for(unsigned c=0;c<4;++c)
            values[r][c]=pica.vs_setup.uniforms.f[r][c].ToFloat32();
        const auto frame=MM3D::RenderGuestFrames();
        const auto generation=MM3D::LinkPoseCapture::interpolation_generation.load();
        item_slide_half=item_slide_history.Apply(frame,{
            regs.texturing.texture0.GetPhysicalAddress(),
            regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress(),generation},values,
            regs.pipeline.num_vertices,MM3D::ItemSlideInterpolation::Recent(frame,generation));
        if(MM3D::CameraMidpoint::native_preview.load()||!midpoint_frame_interpolated)
            item_slide_half.reset();
        if(item_slide_half&&cpu_interpolation) {
            auto uniforms=pica.vs_setup.uniforms;
            for(unsigned q=0;q<item_slide_half->count;++q)
                uniforms.f[11+q*4][0]=Pica::f24::FromFloat32(item_slide_half->x[q]);
            auto& vertices=midpoint_cpu_vertices;vertices.clear();
            if(pica.ReplayCpuVertices(uniforms,[&](const auto& a,const auto& b,const auto& c){
                    AppendTriangle(vertices,a,b,c);
                })&&vertices.size()==vertex_batch.size())
                item_slide_cpu_draw=upload_cpu_draw(vertices);
        }
    }
    std::optional<MM3D::FileSelectInterpolation::Pose> file_select_half;
    CpuDraw file_select_cpu_draw{};
    {
        const auto& blend=pipeline_info.state.blending;
        const auto& depth_state=pipeline_info.state.depth_stencil;
        const auto& textures=regs.texturing.main_config;
        const unsigned texture_mask=unsigned(textures.texture0_enable) |
            (unsigned(textures.texture1_enable)<<1) | (unsigned(textures.texture2_enable)<<2);
        if (MM3D::CameraMidpoint::present_60.load() && replay_geometry && succeeded &&
            !shadow_rendering && using_color_fb && !use_pause &&
            MM3D::Widescreen::IsTopViewport(wide_viewport.GetWidth(),wide_viewport.GetHeight()) &&
            !depth_state.depth_test_enable && !depth_state.stencil_test_enable && blend.color_write_mask==15 &&
            MM3D::FileSelectInterpolation::Candidate(pica.vs_setup.GetProgramCodeHash(),
                pica.vs_setup.GetSwizzleDataHash(),
                texture_mask,depth_state.depth_write_enable,blend.blend_enable,
                unsigned(blend.src_color_blend_factor.Value()),
                unsigned(blend.dst_color_blend_factor.Value()),
                unsigned(blend.color_blend_eq.Value()),regs.pipeline.num_vertices)) {
            MM3D::FileSelectInterpolation::Values values{};
            for(unsigned r=0;r<values.size();++r)for(unsigned c=0;c<4;++c)
                values[r][c]=pica.vs_setup.uniforms.f[r][c].ToFloat32();
            const auto frame=MM3D::RenderGuestFrames();
            const auto generation=MM3D::LinkPoseCapture::interpolation_generation.load();
            const auto owner=MM3D::FileSelectInterpolation::Owner(frame,generation);
            const bool credits=MM3D::FileSelectInterpolation::CreditsLayout(values,regs.pipeline.num_vertices);
            const auto history_owner=owner?owner:(credits?regs.texturing.texture0.GetPhysicalAddress():0u);
            MM3D::FileSelectInterpolation::Tev tev{};
            const auto stages=regs.texturing.GetTevStages();
            for(unsigned i=0;i<stages.size();++i)
                tev[i]={stages[i].sources_raw,stages[i].modifiers_raw,stages[i].ops_raw,
                    stages[i].const_color,stages[i].scales_raw};
            const MM3D::FileSelectInterpolation::Key layout_key{
                regs.texturing.texture0.GetPhysicalAddress(),
                regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress(),generation,history_owner};
            file_select_half=!owner && credits ? file_select_history.ApplyCredits(frame,layout_key,
                values,regs.pipeline.num_vertices,!MM3D::CameraMidpoint::native_preview.load()) :
                file_select_history.Apply(frame,layout_key,values,regs.pipeline.num_vertices,
                !MM3D::CameraMidpoint::native_preview.load(),
                owner?MM3D::FileSelectInterpolation::Motion(frame,generation,owner):std::vector<float>{},
                MM3D::FileSelectInterpolation::GlowAlpha(tev));
            if(file_select_half && cpu_interpolation) {
                auto uniforms=pica.vs_setup.uniforms;
                for(unsigned q=0;q<file_select_half->count;++q) {
                    uniforms.f[11+q*4][0]=Pica::f24::FromFloat32(file_select_half->x[q]);
                    uniforms.f[12+q*4][0]=Pica::f24::FromFloat32(file_select_half->y[q]);
                    if(file_select_half->rectangles)for(unsigned row=0;row<2;++row)for(unsigned c=0;c<4;++c)
                        uniforms.f[11+q*4+row][c]=Pica::f24::FromFloat32((*file_select_half->rectangles)[q*2+row][c]);
                }
                auto& vertices=midpoint_cpu_vertices;vertices.clear();
                if(pica.ReplayCpuVertices(uniforms,[&](const auto& a,const auto& b,const auto& c){
                        AppendTriangle(vertices,a,b,c);
                    })&&vertices.size()==vertex_batch.size())
                    file_select_cpu_draw=upload_cpu_draw(vertices);
            }
        }
    }
    std::optional<MM3D::InventoryInterpolation::Pose> inventory_half;
    CpuDraw inventory_cpu_draw{};
    const bool trace_layout=MM3D::EffectCapture::Recording(MM3D::RenderGuestFrames()) &&
        !shadow_rendering && using_color_fb &&
        MM3D::Widescreen::IsTopViewport(wide_viewport.GetWidth(),wide_viewport.GetHeight()) &&
        MM3D::FileSelectInterpolation::Layout(pica.vs_setup.GetProgramCodeHash(),
            pica.vs_setup.GetSwizzleDataHash(),regs.pipeline.num_vertices);
    MM3D::EffectCapture::LayoutReplay layout_trace{
        .frame=MM3D::RenderGuestFrames(),.texture=regs.texturing.texture0.GetPhysicalAddress(),
        .vertices=regs.pipeline.num_vertices,.owner=message_source?(*message_source)[0]:inventory_owner,
        .flags=(pica.CanReplayCpuVertices()?4u:0u)|(cpu_interpolation?32u:0u)|
            (use_pause?64u:0u)|(succeeded?128u:0u)|(message_source?256u:0u)|(message_half?512u:0u)};
    const auto banner_owner=MM3D::BannerInterpolation::Owner(MM3D::RenderGuestFrames(),
        MM3D::LinkPoseCapture::interpolation_generation.load());
    const auto magic_uv=[&](unsigned row) {
        MM3D::MagicMeterInterpolation::Row result{};
        for(unsigned c=0;c<4;++c)result[c]=pica.vs_setup.uniforms.f[row][c].ToFloat32();
        return result;
    };
    const bool magic_meter=MM3D::MagicMeterInterpolation::Candidate(
        pica.vs_setup.GetProgramCodeHash(),pica.vs_setup.GetSwizzleDataHash(),
        regs.pipeline.num_vertices,pica.vs_setup.uniforms.f[10].w.ToFloat32(),magic_uv(94),magic_uv(95));
    const bool heart_pulse=MM3D::HeartInterpolation::Candidate(
        pica.vs_setup.GetProgramCodeHash(),pica.vs_setup.GetSwizzleDataHash(),
        regs.pipeline.num_vertices,pica.vs_setup.uniforms.f[10].w.ToFloat32(),magic_uv(94),magic_uv(95));
    if((inventory_owner||banner_owner||magic_meter||heart_pulse) && MM3D::CameraMidpoint::present_60.load() && replay_geometry && succeeded &&
       !shadow_rendering && using_color_fb && !use_pause &&
       MM3D::Widescreen::IsTopViewport(wide_viewport.GetWidth(),wide_viewport.GetHeight())) {
        const auto& blend=pipeline_info.state.blending;
        const auto& depth_state=pipeline_info.state.depth_stencil;
        const auto& textures=regs.texturing.main_config;
        if(!depth_state.depth_test_enable && !depth_state.stencil_test_enable && blend.color_write_mask==15 &&
           MM3D::FileSelectInterpolation::Candidate(pica.vs_setup.GetProgramCodeHash(),
               pica.vs_setup.GetSwizzleDataHash(),unsigned(textures.texture0_enable)|
                   (unsigned(textures.texture1_enable)<<1)|(unsigned(textures.texture2_enable)<<2),
               depth_state.depth_write_enable,blend.blend_enable,unsigned(blend.src_color_blend_factor.Value()),
               unsigned(blend.dst_color_blend_factor.Value()),unsigned(blend.color_blend_eq.Value()),
               regs.pipeline.num_vertices)) {
            layout_trace.flags|=1;
            MM3D::InventoryInterpolation::Values values{};
            for(unsigned r=0;r<values.size();++r)for(unsigned c=0;c<4;++c)
                values[r][c]=pica.vs_setup.uniforms.f[r][c].ToFloat32();
            MM3D::InventoryInterpolation::Tev tev{};
            const auto stages=regs.texturing.GetTevStages();
            for(unsigned i=0;i<stages.size();++i)
                tev[i]={stages[i].sources_raw,stages[i].modifiers_raw,stages[i].ops_raw,
                    stages[i].const_color,stages[i].scales_raw};
            const MM3D::FileSelectInterpolation::Key key{
                regs.texturing.texture0.GetPhysicalAddress(),
                regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress(),
                MM3D::LinkPoseCapture::interpolation_generation.load(),inventory_owner?inventory_owner:banner_owner};
            if(heart_pulse) {
                inventory_half=heart_history.Apply(MM3D::RenderGuestFrames(),
                    {key[0],key[1],key[2]},values,regs.pipeline.num_vertices,tev);
            } else if(magic_meter) {
                inventory_half=magic_meter_history.Apply(MM3D::RenderGuestFrames(),
                    {key[0],key[1],key[2]},values,tev);
            } else {
                inventory_half=inventory_owner?
                    inventory_history.Apply(MM3D::RenderGuestFrames(),key,values,regs.pipeline.num_vertices,tev):
                    banner_history.Apply(MM3D::RenderGuestFrames(),key,values,regs.pipeline.num_vertices,tev);
            }
            if(inventory_half) {
                layout_trace.flags|=2;
                if(trace_layout)for(unsigned r=0;r<96;++r)if(inventory_half->rows[r])
                    for(unsigned c=0;c<4;++c)layout_trace.uniform_delta=std::max(
                        layout_trace.uniform_delta,std::abs(inventory_half->values[r][c]-values[r][c]));
            }
            if(MM3D::CameraMidpoint::native_preview.load())inventory_half.reset();
            if(inventory_half && cpu_interpolation) {
                auto uniforms=pica.vs_setup.uniforms;
                for(unsigned r=0;r<96;++r)if(inventory_half->rows[r])for(unsigned c=0;c<4;++c)
                    uniforms.f[r][c]=Pica::f24::FromFloat32(inventory_half->values[r][c]);
                auto& vertices=midpoint_cpu_vertices;vertices.clear();
                if(pica.ReplayCpuVertices(uniforms,[&](const auto& a,const auto& b,const auto& c){
                    AppendTriangle(vertices,a,b,c);
                }) && vertices.size()==vertex_batch.size()) {
                    inventory_cpu_draw=upload_cpu_draw(vertices);
                    layout_trace.flags|=8;
                    if(trace_layout)for(unsigned i=0;i<vertices.size();++i)for(unsigned c=0;c<4;++c)
                        layout_trace.position_delta=std::max(layout_trace.position_delta,
                            std::abs(vertices[i].position[c]-vertex_batch[i].position[c]));
                }
                else inventory_half.reset();
            }
        }
    }
    if((lens_kind || letterbox_kind) && MM3D::CameraMidpoint::present_60.load() && replay_geometry && succeeded && !use_pause) {
        if(lens_kind)inventory_half=lens_history.Apply(MM3D::RenderGuestFrames(),
            {regs.texturing.texture0.GetPhysicalAddress(),regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress(),
             MM3D::LinkPoseCapture::interpolation_generation.load()},*lens_kind,lens_values);
        else inventory_half=letterbox_history.Apply(MM3D::RenderGuestFrames(),
            {regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress(),
             MM3D::LinkPoseCapture::interpolation_generation.load()},*letterbox_kind,lens_values);
        if(MM3D::CameraMidpoint::native_preview.load())inventory_half.reset();
        if(inventory_half && cpu_interpolation) {
            auto uniforms=pica.vs_setup.uniforms;
            for(unsigned r=20;r<23;++r)for(unsigned c=0;c<4;++c)
                uniforms.f[r][c]=Pica::f24::FromFloat32(inventory_half->values[r][c]);
            auto& vertices=midpoint_cpu_vertices;vertices.clear();
            if(pica.ReplayCpuVertices(uniforms,[&](const auto& a,const auto& b,const auto& c){
                AppendTriangle(vertices,a,b,c);
            }) && vertices.size()==vertex_batch.size())inventory_cpu_draw=upload_cpu_draw(vertices);
            else inventory_half.reset();
        }
    }
    CpuDraw glare_cpu_draw{};
    std::optional<float> glare_half_alpha;
    if(glare_candidate && cpu_interpolation && succeeded && !use_pause) {
        MM3D::GlareInterpolation::ScreenSample sample;
        sample.alpha=fs_data.const_color[1].w;
        sample.vertices.resize(vertex_batch.size());
        for(unsigned i=0;i<vertex_batch.size();++i) {
            for(unsigned c=0;c<4;++c) {
                sample.vertices[i].position[c]=vertex_batch[i].position[c];
                sample.vertices[i].color[c]=vertex_batch[i].color[c];
            }
            for(unsigned c=0;c<2;++c)sample.vertices[i].uv[c]=vertex_batch[i].tex_coord0[c];
        }
        const auto half=glare_cpu_history.Apply(MM3D::RenderGuestFrames(),
            {regs.texturing.texture0.GetPhysicalAddress(),regs.framebuffer.framebuffer.GetColorBufferPhysicalAddress(),
             MM3D::CameraMidpoint::generation.load()},sample);
        if(half && !MM3D::CameraMidpoint::native_preview.load()) {
            auto& vertices=midpoint_cpu_vertices;vertices=vertex_batch;
            for(unsigned i=0;i<vertices.size();++i) {
                for(unsigned c=0;c<2;++c)vertices[i].position[c]=half->vertices[i].position[c];
                for(unsigned c=0;c<4;++c)vertices[i].color[c]=half->vertices[i].color[c];
            }
            glare_cpu_draw=upload_cpu_draw(vertices);glare_half_alpha=half->alpha;
        }
    }
    const float native_clip_x=vs_data.clip_scale_x,native_clip_y=vs_data.clip_scale_y;
    for (const auto& match : mm3d_draw_profiles) {
        if (!match.presentation) continue;
        // Initial atlas presentation supports the full, rotated 320x240 lower-screen viewport.
        // Do not accidentally replay top-screen uses of the same HUD atlas.
        if(match.atlas_selection && (viewport.width<=0 || viewport.height<=0 ||
            s64(viewport.width)*4!=s64(viewport.height)*3)) {++MM3D::prompt_unsupported;continue;}
        using BF = Pica::FramebufferRegs::BlendFactor;
        using BE = Pica::FramebufferRegs::BlendEquation;
        const auto& blend = pipeline_info.state.blending;
        const bool top_ui_source = match.source_top;
        const bool minimap=match.id=="@minimap";
        const bool scene_background=match.id=="@camera_midpoint";
        const bool midpoint_ui=scene_background || match.id=="@camera_midpoint_hud";
        MM3D::InterpolationPerformance::Scope performance_overlay{MM3D::InterpolationPerformance::Part::Replay,midpoint_ui};
        const bool stencil_scene=scene_background && midpoint_stencil_frame==MM3D::RenderGuestFrames();
        // Sun glare uses source-alpha additive color. Keep it in the ordered
        // HUD replay, with emission but no additional coverage of the world.
        const auto& texture_units=regs.texturing.main_config;
        const auto& projection_row=pica.vs_setup.uniforms.f[3];
        const bool bloom_additive=blend.src_color_blend_factor==BF::One &&
            MM3D::BloomSampling::MidpointComposite(pica.vs_setup.GetProgramCodeHash(),
                pica.vs_setup.GetSwizzleDataHash(),regs.pipeline.num_vertices,
                unsigned(texture_units.texture0_enable)|(unsigned(texture_units.texture1_enable)<<1)|
                    (unsigned(texture_units.texture2_enable)<<2),
                projection_row.x.ToFloat32()==0 && projection_row.y.ToFloat32()==0 &&
                projection_row.z.ToFloat32()==0 && projection_row.w.ToFloat32()==1);
        const bool additive=midpoint_ui && blend.blend_enable &&
            (blend.src_color_blend_factor==BF::SourceAlpha || bloom_additive) &&
            blend.dst_color_blend_factor==BF::One && blend.color_blend_eq==BE::Add;
        // Bounded, read-only vertex capture for the verified glare candidate.
        // Matrix captures show fixed transforms; motion lives in these buffers.
        if(additive && accelerate && MM3D::InputLatency::Active() &&
           regs.pipeline.num_vertices==72 &&
           pica.vs_setup.GetProgramCodeHash()==0x89b1ab98da3d9241ULL &&
           pica.vs_setup.GetSwizzleDataHash()==0x6f0b398b1fc186a9ULL) {
            const auto session=MM3D::InputLatency::session.load();
            if(glare_trace_session!=session) {
                glare_trace_session=session;glare_trace_samples=0;glare_trace_frame=0;
            }
            const auto frame=MM3D::RenderGuestFrames();
            if(glare_trace_frame!=frame && glare_trace_samples<120) {
                glare_trace_frame=frame;++glare_trace_samples;
                const auto& attributes=regs.pipeline.vertex_attributes;
                std::string formats;
                for(unsigned i=0;i<12;++i)
                    formats+=fmt::format(" {}:{}/{}/{}",i,unsigned(attributes.GetFormat(i)),
                        attributes.GetNumElements(i),regs.vs.GetRegisterForAttribute(i));
                unsigned slot=0;
                for(const auto& loader:attributes.attribute_loaders) {
                    const auto current_slot=slot++;
                    if(!loader.component_count || !loader.byte_count)continue;
                    const u64 address=u64(attributes.GetPhysicalBaseAddress())+loader.data_offset+
                        u64(vertex_info.vs_input_index_min)*loader.byte_count;
                    const u64 size=u64(vertex_info.vs_input_index_max-vertex_info.vs_input_index_min+1)*loader.byte_count;
                    if(address>0xffffffff || size>4096 || !size)continue;
                    const auto source=memory.GetPhysicalRef(static_cast<PAddr>(address));
                    if(source.GetSize()<size)continue;
                    std::string bytes,components;
                    for(unsigned i=0;i<loader.component_count && i<12;++i)
                        components+=fmt::format(" {},",loader.GetComponent(i));
                    for(u64 i=0;i<size;++i)bytes+=fmt::format("{:02x}",source.GetPtr()[i]);
                    LOG_INFO(Render_Vulkan,
                        "Glare vertices: session={} frame={} loader={} first={} last={} stride={} components={} formats={} bytes={}",
                        session,frame,current_slot,vertex_info.vs_input_index_min,vertex_info.vs_input_index_max,
                        u32(loader.byte_count),components,formats,bytes);
                }
            }
        }
        const bool supported = !shadow_rendering &&
            (minimap || top_ui_source || (!pipeline_info.state.depth_stencil.stencil_test_enable &&
             (!pipeline_info.state.depth_stencil.depth_test_enable ||
              pipeline_info.state.depth_stencil.depth_compare_op == Pica::FramebufferRegs::CompareFunc::Always))) &&
            (stencil_scene || additive || (minimap && !blend.blend_enable) || (blend.blend_enable && blend.src_color_blend_factor == BF::SourceAlpha &&
            blend.dst_color_blend_factor == BF::OneMinusSourceAlpha && blend.color_blend_eq == BE::Add)) &&
            (stencil_scene || (blend.color_write_mask & 7) == 7) &&
            viewport.x >= 0 && viewport.y >= 0 && viewport.width > 0 && viewport.height > 0;
        if (supported) {
            if (!prompt_layers.contains(match.id) && prompt_layers.size() >= 16) {
                MM3D::prompt_unsupported.fetch_add(1);
                if(midpoint_ui)reject_midpoint_hud(3);
                continue;
            }
            auto& prompt_layer = prompt_layers[match.id];
            if (!prompt_layer) prompt_layer = std::make_unique<MM3D::PromptLayer>(instance, scheduler, renderpass_cache,midpoint_ui);
            if(scene_background && midpoint_target_frame!=MM3D::RenderGuestFrames()) {
                prompt_layer->NextFrame(midpoint_background());midpoint_target_frame=MM3D::RenderGuestFrames();
                midpoint_frame_interpolated=false;
            }
            if(scene_background) {
                prompt_layer->profile.id="@camera_midpoint";
                prompt_layer->profile.source_top=true;
                prompt_layer->profile.scale=.42f;
                prompt_layer->profile.x=.26f;prompt_layer->profile.y=-.26f;
            } else {
                prompt_layer->profile = match;
            }
            // Replay copies are placed with their own preserved source aspect.
            // Applying the scene correction here too would squeeze them twice.
            const float copy_clip_x=midpoint_ui?native_clip_x:1.f;
            const float copy_clip_y=midpoint_ui?native_clip_y:1.f;
            if(vs_data.clip_scale_x!=copy_clip_x || vs_data.clip_scale_y!=copy_clip_y) {
                vs_data.clip_scale_x=copy_clip_x; vs_data.clip_scale_y=copy_clip_y; vs_data_dirty=true;
            }
            atlas_uniforms={};
            if(match.atlas_selection) MM3D::Atlas::Build(match,atlas_uniforms);
            inventory_override = midpoint_ui ? inventory_half : std::nullopt;
            if(midpoint_ui && use_pause)atlas_uniforms.pause=pause_draw;
            item_slide_override = midpoint_ui ? item_slide_half : std::nullopt;
            file_select_override = midpoint_ui ? file_select_half : std::nullopt;
            message_override = midpoint_ui ? message_half : std::nullopt;
            if (midpoint_ui && message_cpu_draw.count) {
                midpoint_cpu_draw = message_cpu_draw;
                use_midpoint_cpu_draw = true;
            }
            if(midpoint_ui && item_slide_cpu_draw.count) {
                midpoint_cpu_draw=item_slide_cpu_draw;
                use_midpoint_cpu_draw=true;
            }
            if(midpoint_ui && file_select_cpu_draw.count) {
                midpoint_cpu_draw=file_select_cpu_draw;
                use_midpoint_cpu_draw=true;
            }
            if(midpoint_ui && inventory_cpu_draw.count) {
                midpoint_cpu_draw=inventory_cpu_draw;
                use_midpoint_cpu_draw=true;
            }
            if(midpoint_ui && additive && glare_cpu_draw.count && midpoint_frame_interpolated) {
                midpoint_cpu_draw=glare_cpu_draw;use_midpoint_cpu_draw=true;
                glare_alpha_override=glare_half_alpha;
            }
            fs_data_dirty=true; UploadUniforms(accelerate);
            pipeline_cache.UseFragmentShader(regs,user_config,depth_range.has_value(),host_scissor,
                color_unused,rows_from_top,static_cast<u32>(flat_tables),
                static_cast<u32>(flat_tables>>32),0,match.atlas_selection || (midpoint_ui && use_pause));
            const unsigned w = std::max<unsigned>(draw_rect.right, viewport.x + viewport.width);
            const unsigned h = std::max<unsigned>(draw_rect.top, viewport.y + viewport.height);
            const bool title_depth=midpoint_ui && midpoint_title_logo;
            const auto depth_compare=regs.framebuffer.output_merger.depth_test_func.Value();
            using CF=Pica::FramebufferRegs::CompareFunc;
            const bool reverse_depth=depth_compare==CF::GreaterThan || depth_compare==CF::GreaterThanOrEqual;
            const bool reset_title_depth=title_depth && midpoint_title_depth_frame!=MM3D::RenderGuestFrames();
            if (prompt_layer->Begin(w, h,reverse_depth?0.f:1.f,reset_title_depth)) {
                if(title_depth)midpoint_title_depth_frame=MM3D::RenderGuestFrames();
                const auto saved = pipeline_info;
                pipeline_info.dynamic_info.viewport = {viewport.x,viewport.y,
                    viewport.x+viewport.width,viewport.y+viewport.height};
                pipeline_info.dynamic_info.scissor = draw_rect;
                pipeline_info.state.attachments.color = VideoCore::PixelFormat::RGBA8;
                pipeline_info.state.attachments.depth = midpoint_ui?VideoCore::PixelFormat::D24S8:VideoCore::PixelFormat::Invalid;
                pipeline_info.state.attachments.sample_count = 1;
                pipeline_info.state.attachments.color_input = 0;
                if(!stencil_scene && !title_depth)pipeline_info.state.depth_stencil.value = 0;
                auto& copy_blend = pipeline_info.state.blending;
                if(!stencil_scene)copy_blend.color_write_mask = 15;
                // Alpha stores accumulated coverage, not brightness. An additive
                // flare contributes RGB but preserves prior coverage. Later HUD
                // or bars still attenuate it in the game's submission order.
                if(!stencil_scene) {
                    copy_blend.src_alpha_blend_factor.Assign(additive?BF::Zero:BF::One);
                    copy_blend.dst_alpha_blend_factor.Assign(additive?BF::One:BF::OneMinusSourceAlpha);
                    copy_blend.alpha_blend_eq.Assign(BE::Add);
                }
                // Block on this small diagnostic pipeline rather than publishing a skipped draw.
                pipeline_cache.BindPipeline(pipeline_info, true);
                const auto native_position=binding_offsets[0];
                if(additive && glare_vertex_offset && midpoint_frame_interpolated &&
                   !MM3D::CameraMidpoint::native_preview.load())binding_offsets[0]=*glare_vertex_offset;
                const bool replay_submitted=draw_batch();
                if(midpoint_ui && replay_submitted && message_half &&
                   (!cpu_interpolation || (use_midpoint_cpu_draw && message_cpu_draw.count)))
                    layout_trace.flags|=1024;
                if(midpoint_ui && replay_submitted && inventory_half &&
                   (!cpu_interpolation || (use_midpoint_cpu_draw && inventory_cpu_draw.count))) {
                    layout_trace.flags|=16;
                    if(MM3D::CameraMidpoint::capture_menu_pair_at_us.load()) {
                        for(unsigned r=11;r<10+4*(regs.pipeline.num_vertices/6);r+=4) {
                            if(inventory_half->rows[r] && std::abs(inventory_half->values[r][0]-
                                pica.vs_setup.uniforms.f[r][0].ToFloat32())>1.f) {
                                MM3D::CameraMidpoint::capture_menu_motion_frame=MM3D::RenderGuestFrames();
                                break;
                            }
                        }
                    }
                }
                // Menus can establish the alternate frame without a moving
                // world camera. Keep the frozen scene alive on UI-only pages.
                if(midpoint_ui && inventory_owner) {
                    midpoint_generation=MM3D::CameraMidpoint::generation.load();
                    midpoint_last_draw_ms=std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch()).count();
                }
                if(midpoint_ui && ((file_select_half && (!cpu_interpolation || file_select_cpu_draw.count)) ||
                    inventory_half || (inventory_owner && message_half && (!cpu_interpolation || message_cpu_draw.count))))
                    midpoint_frame_interpolated=true;
                binding_offsets[0]=native_position;
                prompt_layer->x = viewport.x; prompt_layer->y = viewport.y;
                prompt_layer->viewport_width = viewport.width;
                prompt_layer->viewport_height = viewport.height;
                prompt_layer->End(!midpoint_ui);
                pipeline_info = saved;
                if(minimap) ++MM3D::Minimap::draws;
                MM3D::prompt_replays.fetch_add(1);
            } else {
                MM3D::prompt_unsupported.fetch_add(1);
                if(midpoint_ui)reject_midpoint_hud(4);
            }
        } else {
            MM3D::prompt_unsupported.fetch_add(1);
            if(midpoint_ui)reject_midpoint_hud(5);
        }
        use_midpoint_cpu_draw = false;
        if(glare_alpha_override) {glare_alpha_override.reset();fs_data_dirty=true;UploadUniforms(accelerate);}
        if (message_override || item_slide_override || file_select_override || inventory_override) {
            if(inventory_override)fs_data_dirty=true;
            inventory_override.reset();
            if(file_select_override&&file_select_override->alpha)fs_data_dirty=true;
            file_select_override.reset();
            item_slide_override.reset();
            message_override.reset();
            pica.vs_setup.uniforms_dirty = true;
            UploadUniforms(accelerate);
        }
    }
    if(trace_layout)MM3D::EffectCapture::ObserveLayoutReplay(layout_trace);
#endif
    vertex_batch.clear();
    CITRA_FRAME_DUMP_GPU_TIME_OF_DRAW(scheduler);
    return succeeded;
}

void RasterizerVulkan::SyncTextureUnits(const Framebuffer* framebuffer,
                                        const Common::Rectangle<u32>& draw_rect,
                                        bool overwrites_color, u32 own_pixel_units,
                                        const VideoCore::DrawTexelBounds* texel_bounds) {
    using TextureType = Pica::TexturingRegs::TextureConfig::TextureType;
#ifdef ENABLE_MM3D_PRESENTATION
    pause_draw={};
#endif
    // The view the colour surface is drawn to through, before and after it changed images
    const vk::ImageView color_view = framebuffer->ImageView(SurfaceType::Color);
    vk::ImageView swapped_color_view{};
    vk::ImageView swapped_sample_view{};
    const bool may_swap =
        overwrites_color && framebuffer->Samples() == 1 && framebuffer->color_level == 0 &&
        !pipeline_info.state.blending.rgb_blend_emulation &&
        !pipeline_info.state.blending.alpha_blend_emulation;

    const auto pica_textures = regs.texturing.GetTextures();
    rows_from_top = 0;
    own_pixel = 0;
    draw_reads.clear();
    // (The image a surface is in when the draw samples it; a cube's faces are not gathered)
    const auto reads_image = [this](vk::Image image) {
        if (draw_reads.size() == draw_reads.capacity()) {
            draw_reads_known = false;
        } else {
            draw_reads.push_back(image);
        }
    };
    const auto reads = [&reads_image](const Surface& surface) { reads_image(surface.RawImage()); };
    const bool native_blur_dst =
        framebuffer->color_id && [&] {
            const Surface& color_target = res_cache.GetSurface(framebuffer->color_id);
            return color_target.res_scale.IsNative() &&
                   res_cache.IsNativeScaleBlurTarget(color_target);
        }();

    // What each binding of the set is to hold is gathered first. Most draws ask for what the
    // draw before them had, and then that draw's set is used again instead of a new one being
    // taken and written; the writing alone was 2% of the emulation thread in one game. Not
    // with a cube in unit 0, which fills its bindings itself and needs the set for that.
    const bool cube =
        pica_textures[0].enabled && (pica_textures[0].config.type == TextureType::ShadowCube ||
                                     pica_textures[0].config.type == TextureType::TextureCube);
    std::array<TextureBinding, 4> wanted{};
    bool reusable = !cube;
    draw_reads_known = !cube;
    vk::DescriptorSet texture_set{};
    if (cube) {
        texture_set = pipeline_cache.Acquire(DescriptorHeapType::Texture);
    }
    const auto bind = [&](u32 binding, vk::ImageView view, vk::Sampler sampler) {
        if (cube) {
            update_queue.AddImageSampler(texture_set, binding, 0, view, sampler);
        } else {
            wanted[binding] = TextureBinding{view, sampler};
        }
    };

    for (u32 texture_index = 0; texture_index < pica_textures.size(); ++texture_index) {
        const auto& texture = pica_textures[texture_index];

        // If the texture unit is disabled bind a null surface to it. (With the null sampler: a
        // surface id is no sampler id, though both are slot ids. The cube's, 1, named a sampler
        // a fresh cache has not made yet, and what its slot held went to the driver as one,
        // right after a save state was loaded: Fire Emblem Awakening, which leaves a cube in
        // a unit it switches off.)
        if (!texture.enabled) {
            const Sampler& null_sampler = res_cache.GetSampler(VideoCore::NULL_SAMPLER_ID);
            switch (texture.config.type.Value()) {
            case TextureType::TextureCube:
            case TextureType::ShadowCube: {
                if (instance.IsNullDescriptorSupported()) {
                    bind(texture_index, vk::ImageView{}, null_sampler.Handle());
                } else {
                    Surface& null_surface = res_cache.GetSurface(VideoCore::NULL_SURFACE_CUBE_ID);
                    bind(texture_index, null_surface.ImageView(), null_sampler.Handle());
                }
                break;
            }
            default: {
                if (instance.IsNullDescriptorSupported()) {
                    bind(texture_index, vk::ImageView{}, null_sampler.Handle());
                } else {
                    Surface& null_surface = res_cache.GetSurface(VideoCore::NULL_SURFACE_ID);
                    bind(texture_index, null_surface.ImageView(), null_sampler.Handle());
                }
                break;
            }
            }
            continue;
        }

        // Handle special tex0 configurations
        if (texture_index == 0) {
            switch (texture.config.type.Value()) {
            case TextureType::Shadow2D: {
                Surface& surface = res_cache.GetTextureSurface(texture);
                // The shader looks the shadow map up by texel, and is told its size
                const auto shadow_extent = surface.RealExtent();
                const Common::Vec4f shadow_size{static_cast<f32>(shadow_extent.width),
                                                static_cast<f32>(shadow_extent.height),
                                                1.f / static_cast<f32>(shadow_extent.width),
                                                1.f / static_cast<f32>(shadow_extent.height)};
                if (fs_data.tex_size[texture_index] != shadow_size) {
                    fs_data.tex_size[texture_index] = shadow_size;
                    fs_data_dirty = true;
                }
                // The shader gathers the texels, which hold depths as integers: a sampler
                // that filters has no business with those
                Sampler& sampler = res_cache.GetSampler(texture.config, true);
                surface.flags |= VideoCore::SurfaceFlagBits::ShadowSource;
                bind(texture_index, surface.StorageView(), sampler.Handle());
                reads(surface);
                continue;
            }
            case TextureType::ShadowCube: {
                BindShadowCube(texture, texture_set);
                continue;
            }
            case TextureType::TextureCube: {
                BindTextureCube(texture, texture_set);
                continue;
            }
            default:
                break;
            }
        }

        // Bind the texture provided by the rasterizer cache
        Surface& surface = res_cache.GetTextureSurface(texture);
        auto sample_config = texture.config;
#ifdef ENABLE_MM3D_PRESENTATION
        if (MM3D::ApplyHudTextureSampling(surface, sample_config)) {
            static bool reported_hud_sampling = false;
            if (!reported_hud_sampling) {
                LOG_INFO(Render_Vulkan, "ReMasked HUD atlas {:016X}: linear filtering active",
                         surface.material->hash);
                reported_hud_sampling = true;
            }
        }
#endif
        Sampler& sampler = res_cache.GetSampler(sample_config);
        if (Common::Hitches::IsEnabled()) [[unlikely]] {
            const u32 summary = Common::Hitches::SummaryNumber();
            const bool first = surface.sampled_in_summary != summary;
            surface.sampled_in_summary = summary;
            const u64 pixels = u64{surface.width} * surface.height;
            Common::Hitches::NoteTextureSampled(
                static_cast<u32>(surface.pixel_format),
                VideoCore::PixelFormatAsString(surface.pixel_format),
                surface.keeps_etc_blocks ? pixels / 2
                                         : u64{surface.GetScaledWidth()} *
                                               surface.GetScaledHeight() *
                                               surface.GetInternalBytesPerPixel(),
                pixels * VideoCore::GetFormatBpp(surface.pixel_format) / 8, first);
        }
        // The fragment shader works the level of detail out from the size of the host texture,
        // which it is told instead of asking the texture for it at every fragment
        const auto extent = surface.RealExtent();
        const Common::Vec4f tex_size{static_cast<f32>(extent.width),
                                     static_cast<f32>(extent.height), 0.f, 0.f};
        if (fs_data.tex_size[texture_index] != tex_size) {
            fs_data.tex_size[texture_index] = tex_size;
            fs_data_dirty = true;
        }
        const vk::ImageView surface_view = surface.FramebufferView();
        vk::ImageView texture_view;
        if ((Common::TraceMarkers::Experiments4() & Common::TraceMarkers::SkipEtcTextures) &&
            (surface.pixel_format == VideoCore::PixelFormat::ETC1 ||
             surface.pixel_format == VideoCore::PixelFormat::ETC1A4)) [[unlikely]] {
            Surface& null_surface = res_cache.GetSurface(VideoCore::NULL_SURFACE_ID);
            bind(texture_index, null_surface.ImageView(), sampler.Handle());
            continue;
        }
        if ((Common::TraceMarkers::Experiments4() & Common::TraceMarkers::SkipNarrowTextures) &&
            (surface.pixel_format == VideoCore::PixelFormat::IA8 ||
             surface.pixel_format == VideoCore::PixelFormat::RG8 ||
             surface.pixel_format == VideoCore::PixelFormat::I8 ||
             surface.pixel_format == VideoCore::PixelFormat::A8 ||
             surface.pixel_format == VideoCore::PixelFormat::IA4 ||
             surface.pixel_format == VideoCore::PixelFormat::I4 ||
             surface.pixel_format == VideoCore::PixelFormat::A4)) [[unlikely]] {
            Surface& null_surface = res_cache.GetSurface(VideoCore::NULL_SURFACE_ID);
            bind(texture_index, null_surface.ImageView(), sampler.Handle());
            continue;
        }
        if (surface.keeps_etc_blocks) {
            // Its rows go from the top: the fragment shader chosen for the draw turns t over
            // for this unit (FSConfig's rows_from_top)
            rows_from_top |= 1u << texture_index;
        }
        if (swapped_color_view && surface_view == swapped_color_view) {
            // Another unit samples the colour target as well
            texture_view = swapped_sample_view;
        } else if (surface_view != color_view) {
            using Filter = Pica::TexturingRegs::TextureConfig::TextureFilter;
            bool native_bloom = false;
#ifdef ENABLE_MM3D_PRESENTATION
            native_bloom = MM3D::BloomSampling::enabled.load() && !surface.IsCustom() &&
                texture.config.type == TextureType::Texture2D &&
                MM3D::BloomSampling::Matches({pica.vs_setup.GetProgramCodeHash(),
                    pica.vs_setup.GetSwizzleDataHash(), unsigned(regs.pipeline.num_vertices),
                    texture.config.width, texture.config.height, unsigned(texture.format),
                    u32(regs.rasterizer.viewport_size_x), u32(regs.rasterizer.viewport_size_y),
                    regs.framebuffer.output_merger.alphablend_enable != 0, false});
#endif
            const bool wants_averaged =
                (native_blur_dst || native_bloom) && !surface.res_scale.IsNative() && surface.levels == 1 &&
                surface.type == VideoCore::SurfaceType::Color && surface.sample_count == 1 &&
                !surface.keeps_etc_blocks && (native_bloom || texture.config.min_filter == Filter::Linear) &&
                instance.GetTraits(surface.pixel_format).blit_support;
            if (wants_averaged) [[unlikely]] {
                (void)surface.ImageView();
                vk::Image averaged_image{};
                texture_view = runtime.AveragedSampleView(surface, averaged_image);
                const Common::Vec4f averaged_size{static_cast<f32>(surface.width),
                                                  static_cast<f32>(surface.height), 0.f, 0.f};
                if (fs_data.tex_size[texture_index] != averaged_size) {
                    fs_data.tex_size[texture_index] = averaged_size;
                    fs_data_dirty = true;
                }
                bind(texture_index, texture_view, sampler.Handle());
                reads_image(averaged_image);
                continue;
            }
            if (surface.HasPartsLeftBehind() && texel_bounds != nullptr &&
                texel_bounds->known[texture_index] &&
                surface.addr == texture.config.GetPhysicalAddress() &&
                surface.width == texture.config.width && surface.height == texture.config.height)
                [[unlikely]] {
                // A target that left its image to whoever shows the picture (Surface::HandOver)
                // and has not fetched what was beside the picture: the draw has said where its
                // texels lie, and only the parts they can be in are fetched (Monster Hunter 4
                // Ultimate copies the scene out of its target with such a draw, which reads
                // the picture and none of the rows and columns beside it: 1.56 million pixels
                // a frame at 7x). A filtered sample takes in the texel next to it as well.
                using Filter = Pica::TexturingRegs::TextureConfig::TextureFilter;
                const VideoCore::DrawTexelBounds& bounds = *texel_bounds;
                const f32 scale_x =
                    static_cast<f32>(surface.GetScaledWidth()) / static_cast<f32>(surface.width);
                const f32 scale_y =
                    static_cast<f32>(surface.GetScaledHeight()) / static_cast<f32>(surface.height);
                const f32 margin = texture.config.mag_filter != Filter::Nearest ||
                                           texture.config.min_filter != Filter::Nearest
                                       ? 1.f
                                       : 0.f;
                const auto low = [margin](f32 texel, f32 scale) {
                    return static_cast<u32>(std::max(std::floor(texel * scale) - margin, 0.f));
                };
                const auto high = [margin](f32 texel, f32 scale) {
                    return static_cast<u32>(std::max(std::ceil(texel * scale) + margin, 0.f));
                };
                const Common::Rectangle<u32> within{low(bounds.x0[texture_index], scale_x),
                                                    high(bounds.y1[texture_index], scale_y),
                                                    high(bounds.x1[texture_index], scale_x),
                                                    low(bounds.y0[texture_index], scale_y)};
                texture_view = surface.ImageView(ViewType::Sample, Type::Current, &within);
            } else {
                texture_view = surface.ImageView();
            }
        } else if (((own_pixel_units >> texture_index) & 1) != 0) {
            // The draw takes what it draws to, at the pixel each fragment is written to: its
            // shader reads the framebuffer for this unit (FSConfig's own_pixel) and samples
            // nothing, so nothing of the target is bound
            CITRA_FRAME_DUMP("  vk tex{} is the colour target at the fragment's own pixel: read "
                             "from the framebuffer",
                             texture_index);
            own_pixel |= 1u << texture_index;
            if (instance.IsNullDescriptorSupported()) {
                bind(texture_index, vk::ImageView{}, sampler.Handle());
            } else {
                Surface& null_surface = res_cache.GetSurface(VideoCore::NULL_SURFACE_ID);
                bind(texture_index, null_surface.ImageView(), sampler.Handle());
            }
            continue;
        } else if (may_swap && surface.CanSwapForOverwrite()) {
            // The draw samples what it draws to and leaves nothing of it in the rectangle it
            // is confined to: a full-screen effect done in place. Instead of copying all of
            // the target for it to sample, it draws to the target's second image.
            CITRA_FRAME_DUMP("  vk tex{} is the colour target, all overwritten: the target moves "
                             "to its other image",
                             texture_index);
            reusable = false;
            swapped_sample_view = surface.SwapForOverwrite(draw_rect);
            swapped_color_view = surface.FramebufferView();
            texture_view = swapped_sample_view;
        } else {
            CITRA_FRAME_DUMP("  vk tex{} is the colour target: sampling a copy", texture_index);
            reusable = false;
            texture_view = surface.CopyImageView();
        }
        const bool is_feedback_loop = color_view == surface_view;
#ifdef ENABLE_MM3D_PRESENTATION
        if(MM3D::PauseCapture::enabled.load()&&!is_feedback_loop&&texture.config.width==512&&
           texture.config.height==256&&texture.format==Pica::TexturingRegs::TextureFormat::RGB565&&
           texture.config.type==TextureType::Texture2D) {
            for(unsigned eye=0;eye<2;++eye) {
                if(!pause_textures[eye]||pause_textures[eye]!=texture.config.GetPhysicalAddress())continue;
                const auto& image=pause_images[eye]?pause_images[eye]:pause_images[0];
                if(image){texture_view=image->ImageView();pause_draw[texture_index]=int(pause_orientation[eye]);}
                break;
            }
        }
#endif
#ifdef ENABLE_MM3D_PRESENTATION
        const auto texture_key = MM3D::Textures::Key(texture.config.GetPhysicalAddress(),
            texture.config.width, texture.config.height, unsigned(texture.format));
#ifndef ENABLE_MM3D_GAME_FOLDER
        // Unlike content identities, this session-only probe follows animated buffers.
        // Include feedback reads; skip their consumer draw without modifying the image.
        if (MM3D::Textures::hide_by_address.load() && MM3D::Textures::Matches(texture_key))
            MM3D::Textures::hide_current_draw = true;
#endif
        const u32 match_width = texture.config.width;
        const u32 match_height = texture.config.height;
        if (!is_feedback_loop && !surface.IsCustom() &&
            (MM3D::Minimap::Candidate(match_width,match_height) || MM3D::Textures::WantsDetail(texture_key) || MM3D::Profiles::Candidate(match_width, match_height, unsigned(texture.format)) ||
             MM3D::Notebook::ExclusionCandidate(match_width, match_height, unsigned(texture.format)))) {
            const u64 size = u64(match_width) * match_height * surface.GetFormatBpp() / 8;
            if (match_width % 8 == 0 && match_height % 8 == 0 && size > 0 && size <= 4 * 1024 * 1024) {
                if (surface.mm3d_hash_tick != surface.ModificationTick() ||
                    surface.mm3d_hash_key != texture_key) {
                    renderpass_cache.EndRendering();
                    MM3D::InterpolationPerformance::ReadbackScope readback{
                        "presentation texture identity",texture.config.GetPhysicalAddress(),size};
                    res_cache.FlushRegion(texture.config.GetPhysicalAddress(), static_cast<u32>(size));
                    scheduler.Finish();
                    const auto ref = memory.GetPhysicalRef(texture.config.GetPhysicalAddress());
                    surface.mm3d_hash = ref && ref.GetSize() >= size
                        ? MM3D::Textures::ContentHash(ref.GetReadBytes<u8>(size)) : std::string{};
                    surface.mm3d_hash_tick = surface.ModificationTick();
                    surface.mm3d_hash_key = texture_key;
                }
                const auto map_viewport=regs.rasterizer.GetViewportRect();
                if(MM3D::Minimap::Candidate(match_width,match_height) &&
                   map_viewport.GetWidth()==240 && map_viewport.GetHeight()==320 &&
                   surface.mm3d_hash==MM3D::Minimap::RadarHash) {
                    MM3D::Minimap::marker_draw=true;
                    MM3D::Minimap::marker_seen=true;
                }
                const auto context = fmt::format(
                    "unit={} shader={:016x} swizzle={:016x} vertices={} blend={} viewport_raw={},{}",
                    texture_index, pica.vs_setup.GetProgramCodeHash(), pica.vs_setup.GetSwizzleDataHash(),
                    regs.pipeline.num_vertices, unsigned(regs.framebuffer.output_merger.alphablend_enable),
                    u32(regs.rasterizer.viewport_size_x), u32(regs.rasterizer.viewport_size_y));
                const MM3D::Profiles::Rule identity{match_width,match_height,unsigned(texture.format),surface.mm3d_hash,context};
                MM3D::Profiles::Observe(texture_key,identity);
                std::array<float,7> fade_alpha{};
                const auto fade_stages=regs.texturing.GetTevStages();
                for(size_t stage=0;stage<fade_stages.size();++stage)
                    fade_alpha[stage]=float(fade_stages[stage].const_a.Value())/255.f;
                fade_alpha[6]=float((regs.framebuffer.output_merger.blend_const.raw>>24)&255)/255.f;
                MM3D::Profiles::ObserveFade(identity,fade_alpha);
                panel_excluded |= MM3D::Notebook::Excluded(identity);
                panel_draw_identities.push_back(identity);
                if(!surface.mm3d_hash.empty() && MM3D::Textures::WantsDetail(texture_key,surface.mm3d_hash)) {
                    renderpass_cache.EndRendering();
                    MM3D::Textures::Capture(instance,scheduler,surface.Image(Type::Base),
                        instance.GetTraits(surface.pixel_format).native,surface.GetWidth(),surface.GetHeight(),
                        texture_key,vk::ImageLayout::eGeneral,true);
                }
                MM3D::Textures::hide_current_draw |= MM3D::Profiles::Hidden(identity);
                for (const auto& match : MM3D::Profiles::Match(identity))
                    if (std::none_of(mm3d_draw_profiles.begin(),mm3d_draw_profiles.end(),
                        [&](const auto& p){return p.id==match.id;})) {
                        mm3d_draw_profiles.push_back(match);
                        if (match.presentation) MM3D::prompt_matches.fetch_add(1);
                    }
            }
        }
        if (MM3D::Textures::RecordingKey(texture_key)) {
            std::span<const u8> bytes;
            const u32 width = texture.config.width;
            const u32 height = texture.config.height;
            const u64 size = u64(width) * height * surface.GetFormatBpp() / 8;
            if (MM3D::Textures::NeedsRecordingHash(texture_key) && !is_feedback_loop &&
                width % 8 == 0 && height % 8 == 0 && size > 0 && size <= 4 * 1024 * 1024) {
                MM3D::InterpolationPerformance::ReadbackScope readback{
                    "diagnostic texture recording",texture.config.GetPhysicalAddress(),size};
                // Read current guest encoded bytes, not a scaled/replaced GPU thumbnail.
                renderpass_cache.EndRendering();
                res_cache.FlushRegion(texture.config.GetPhysicalAddress(), static_cast<u32>(size));
                scheduler.Finish();
                const auto ref = memory.GetPhysicalRef(texture.config.GetPhysicalAddress());
                if (ref && ref.GetSize() >= size) bytes = ref.GetReadBytes<u8>(size);
            }
            const auto& fb = regs.framebuffer.framebuffer;
            MM3D::Textures::RecordBinding(texture_key, bytes, fmt::format(
                "size={}x{} format={} unit={} shader={:016x} swizzle={:016x} vertices={} "
                "target={:08x} depth={:08x} blend={} viewport_raw={},{} feedback={} "
                "surface={}x{} scale={} address_hide={}",
                width, height, unsigned(texture.format), texture_index,
                pica.vs_setup.GetProgramCodeHash(), pica.vs_setup.GetSwizzleDataHash(),
                regs.pipeline.num_vertices, fb.GetColorBufferPhysicalAddress(), fb.GetDepthBufferPhysicalAddress(),
                unsigned(regs.framebuffer.output_merger.alphablend_enable),
                u32(regs.rasterizer.viewport_size_x), u32(regs.rasterizer.viewport_size_y), is_feedback_loop,
                surface.GetWidth(), surface.GetHeight(), surface.GetResScale(),
                MM3D::Textures::hide_by_address.load() && MM3D::Textures::Matches(texture_key)));
        }
        if (!is_feedback_loop && surface.Aspect() == vk::ImageAspectFlagBits::eColor &&
            MM3D::Textures::Wants(texture_key)) {
            renderpass_cache.EndRendering();
            MM3D::Textures::Capture(instance, scheduler, surface.Image(Type::Base),
                instance.GetTraits(surface.pixel_format).native,
                surface.GetWidth(), surface.GetHeight(), texture_key);
        }
#endif
        bind(texture_index, texture_view, sampler.Handle());
        reads(surface);
    }

    if ((pipeline_info.state.blending.rgb_blend_emulation ||
         pipeline_info.state.blending.alpha_blend_emulation) &&
        framebuffer->color_id) {
        const Sampler& null_sampler = res_cache.GetSampler(VideoCore::NULL_SAMPLER_ID);
        Surface& color_surface = res_cache.GetSurface(framebuffer->color_id);
        reusable = false;
        CITRA_FRAME_DUMP("  vk blend emulation: shader reads a copy of the colour target");
        bind(3, color_surface.CopyImageView(), null_sampler.Handle());
    }
    if (cube) {
        last_texture_set.valid = false;
    } else {
        const u64 tick = scheduler.CurrentTick();
        const bool same =
            reusable && last_texture_set.valid && last_texture_set.tick == tick &&
            last_texture_set.bindings == wanted;
        if (!same) {
            texture_set = pipeline_cache.Acquire(DescriptorHeapType::Texture);
            for (u32 binding = 0; binding < 3; binding++) {
                update_queue.AddImageSampler(texture_set, binding, 0, wanted[binding].view,
                                             wanted[binding].sampler);
            }
            if (wanted[3].sampler) {
                update_queue.AddImageSampler(texture_set, 3, 0, wanted[3].view, wanted[3].sampler);
            }
            last_texture_set = LastTextureSet{wanted, tick, reusable};
        }
    }
}

void RasterizerVulkan::SyncUtilityTextures(const Framebuffer* framebuffer) {
    const bool shadow_writing = regs.framebuffer.IsShadowRendering();
    const auto utility_set = pipeline_cache.Acquire(DescriptorHeapType::Utility);

    // Only a shader that renders a shadow map declares this image. Lighting that reads a shadow
    // samples the texture unit the selector names, which is bound with the others: asking that
    // texture for a storage view here, as was done, gave its images storage usage for nothing
    // (an Adreno compresses none with it), and an ETC1 texture kept in its blocks has none to
    // give (Luigi's Mansion: Dark Moon's lighting reads its shadow from one).
    if (shadow_writing) {
        update_queue.AddStorageImage(utility_set, 0, framebuffer->ImageView(SurfaceType::Color));
    } else {
        if (instance.IsNullDescriptorSupported()) {
            update_queue.AddStorageImage(utility_set, 0, vk::ImageView{});
        } else {
            Surface& null_surface = res_cache.GetSurface(VideoCore::NULL_SURFACE_ID);
            update_queue.AddStorageImage(utility_set, 0, null_surface.StorageView());
        }
    }
    if (own_pixel != 0) {
        // The colour attachment, for a shader that reads the pixel it writes to
        update_queue.AddInputAttachment(utility_set, 2, framebuffer->ImageView(SurfaceType::Color));
    }
}

void RasterizerVulkan::BindShadowCube(const Pica::TexturingRegs::FullTextureConfig& texture,
                                      vk::DescriptorSet texture_set) {
    using CubeFace = Pica::TexturingRegs::CubeFace;
    auto info = Pica::Texture::TextureInfo::FromPicaRegister(texture.config, texture.format);
    constexpr std::array faces = {
        CubeFace::PositiveX, CubeFace::NegativeX, CubeFace::PositiveY,
        CubeFace::NegativeY, CubeFace::PositiveZ, CubeFace::NegativeZ,
    };

    Sampler& sampler = res_cache.GetSampler(texture.config);

    for (CubeFace face : faces) {
        const u32 binding = static_cast<u32>(face);
        info.physical_address = regs.texturing.GetCubePhysicalAddress(face);

        const VideoCore::SurfaceId surface_id = res_cache.GetTextureSurface(info);
        Surface& surface = res_cache.GetSurface(surface_id);
        surface.flags |= VideoCore::SurfaceFlagBits::ShadowSource;
        update_queue.AddImageSampler(texture_set, 0, binding, surface.StorageView(),
                                     sampler.Handle());
    }
}

void RasterizerVulkan::BindTextureCube(const Pica::TexturingRegs::FullTextureConfig& texture,
                                       vk::DescriptorSet texture_set) {
    using CubeFace = Pica::TexturingRegs::CubeFace;
    const VideoCore::TextureCubeConfig config = {
        .px = regs.texturing.GetCubePhysicalAddress(CubeFace::PositiveX),
        .nx = regs.texturing.GetCubePhysicalAddress(CubeFace::NegativeX),
        .py = regs.texturing.GetCubePhysicalAddress(CubeFace::PositiveY),
        .ny = regs.texturing.GetCubePhysicalAddress(CubeFace::NegativeY),
        .pz = regs.texturing.GetCubePhysicalAddress(CubeFace::PositiveZ),
        .nz = regs.texturing.GetCubePhysicalAddress(CubeFace::NegativeZ),
        .width = texture.config.width,
        .levels = texture.config.lod.max_level + 1,
        .format = texture.format,
    };

    Surface& surface = res_cache.GetTextureCube(config);
    Sampler& sampler = res_cache.GetSampler(texture.config);
    update_queue.AddImageSampler(texture_set, 0, 0, surface.ImageView(), sampler.Handle());
}

#ifdef ENABLE_MM3D_PRESENTATION
void RasterizerVulkan::ResetPause() {
    pause_textures={};pause_orientation={};pause_draw={};
    MM3D::PauseCapture::captured_scale=0;MM3D::PauseCapture::bound_textures=0;
}
void RasterizerVulkan::CapturePause(u32 address,unsigned eye) {
    if(eye>1)return;
    if(!MM3D::PauseCapture::enabled.load(std::memory_order_relaxed) ||
       MM3D::MemoryPolicy::LowRamMode()) {
        if(eye==0) { ResetPause(); scheduler.Finish(); pause_images={}; }
        return;
    }
    if(eye==0) {
        ResetPause();
        // Retire the previous frozen images only after all queued draws finish.
        scheduler.Finish();pause_images={};
    }
    VideoCore::SurfaceParams params;
    params.addr=address;params.width=params.stride=240;params.height=400;
    params.pixel_format=VideoCore::PixelFormat::RGB8;params.is_tiled=false;params.UpdateParams();
    const auto [id,rect]=res_cache.GetSurfaceSubRect(params,VideoCore::ScaleMatch::Ignore,true);
    if(!id)return;
    Surface& source=res_cache.GetSurface(id);
    const auto scale=source.GetResScale();
    const u32 width = 240 * scale.Steps() / Common::ResolutionScale::STEPS;
    const u32 height = 400 * scale.Steps() / Common::ResolutionScale::STEPS;
    const u32 max_dim = instance.MaxImageDimension2D();
    if (scale.IsNative() || source.IsCustom() || rect.GetWidth() != width ||
        rect.GetHeight() != height || width > max_dim || height > max_dim) return;
    params.addr=0;params.res_scale=scale;params.UpdateParams();
    auto image=std::make_unique<Surface>(runtime,params);
    const VideoCore::TextureCopy copy{
        .src_level=source.LevelOf(address),.dst_level=0,
        .src_offset={rect.left,rect.bottom},.dst_offset={0,0},
        .extent={width,height},
    };
    if(!runtime.CopyTextures(source,*image,copy)){runtime.Finish();return;}
    pause_images[eye]=std::move(image);MM3D::PauseCapture::captured_scale=scale.RoundedUp();
}
void RasterizerVulkan::BindPause(u32 texture,unsigned eye,const MM3D::PauseCapture::Probes& probes) {
    if(eye>1||!(pause_images[eye]||pause_images[0]))return;
    const auto data=memory.GetPhysicalRef(texture);
    if(!data||data.GetSize()<0x40000)return;
    const auto bytes=data.GetReadBytes<u8>(0x40000);
    const auto orientation=MM3D::PauseCapture::Orientation([&](u32 off)->std::optional<u32>{
        return u32(bytes[off])|(u32(bytes[off+1])<<8);
    },probes);
    if(!orientation)return;
    pause_textures[eye]=texture;pause_orientation[eye]=orientation;
    MM3D::PauseCapture::bound_textures=unsigned(pause_textures[0]!=0)+unsigned(pause_textures[1]!=0);
}
#endif

void RasterizerVulkan::FlushAll() {
#ifdef ENABLE_MM3D_PRESENTATION
    MM3D::InterpolationPerformance::ReadbackScope readback{"flush all"};
#endif
    CHECKED_GPU_SIDE("RasterizerVulkan::FlushAll");
    res_cache.FlushAll();
}

void RasterizerVulkan::SubmitPendingWork() {
    // For the GPU to have something to do early, and something more when that is done. While it
    // has both, what is recorded by now is kept, and what comes next for the same target goes on
    // in the render pass that is open. A submission ends the pass, and the one after it has to
    // load all that was stored. A game that draws its scene with a dozen command lists and more,
    // one after the other, paid that for each of them.
    if (!scheduler.HasUnsentWork() || !scheduler.IsGpuRunningOut()) {
        return;
    }
    scheduler.Flush();
}

void RasterizerVulkan::FlushRegion(PAddr addr, u32 size) {
#ifdef ENABLE_MM3D_PRESENTATION
    MM3D::InterpolationPerformance::ReadbackScope readback{"external memory read",addr,size};
#endif
    CHECKED_GPU_SIDE("RasterizerVulkan::FlushRegion");
    if (!reading_draw_data) {
        in_place_data.OnRead(addr, size);
        if ((Common::TraceMarkers::Experiments2() & Common::TraceMarkers::MeasureCommandLists) !=
                0 &&
            res_cache.HoldsNewer(addr, size)) [[unlikely]] {
            Common::Hitches::NoteGpuCall(Common::Hitches::GpuCall::MemoryReadNewer);
        }
        res_cache.NoteCpuRead(addr, size);
        res_cache.NoteReadbackForGame(addr, size);
        CITRA_FRAME_DUMP(
            "game reads {:08X}+{}: the GPU holds newer there {}, on its page {}", addr, size,
            res_cache.HoldsNewer(addr, size),
            res_cache.HoldsNewer(addr & ~Memory::CITRA_PAGE_MASK, Memory::CITRA_PAGE_SIZE));
    }
    res_cache.FlushRegion(addr, size);
}

bool RasterizerVulkan::MayReadInPlace(PAddr addr, u32 size) {
    if (Common::TraceMarkers::Experiments3() & Common::TraceMarkers::CopiedVertexData)
        [[unlikely]] {
        return false;
    }
    return in_place_data.Use(addr, size, scheduler.CurrentTick());
}

void RasterizerVulkan::WaitForDataInPlace(PAddr addr, u32 size) {
    const u64 tick =
        in_place_data.OnWrite(addr, size, scheduler.GetMasterSemaphore()->KnownGpuTick());
    if (tick == 0) {
        return;
    }
    // A draw the GPU is not through with reads what is about to be written, where it is
    const auto start = std::chrono::steady_clock::now();
    scheduler.Wait(tick);
    in_place_data.NoteWait(std::chrono::steady_clock::now() - start);
}

void RasterizerVulkan::WriteBackForCheck(PAddr addr, u32 size) {
    CHECKED_GPU_SIDE("RasterizerVulkan::WriteBackForCheck");
    // (Not FlushRegion: the game reads nothing here, and what goes by its reads, the watch
    // over unseen work and the pages read in place, is to stay as it is)
    res_cache.WriteBack(addr, size);
}

void RasterizerVulkan::InvalidateRegion(PAddr addr, u32 size) {
#ifdef ENABLE_MM3D_PRESENTATION
    midpoint_scene_copies.InvalidatePadded(addr,u64(addr)+size);
    midpoint_color_clears.Invalidate(addr,u64(addr)+size);
    MM3D::InterpolationPerformance::ReadbackScope readback{"memory invalidation",addr,size};
#endif
    CHECKED_GPU_SIDE("RasterizerVulkan::InvalidateRegion");
    bound_target.valid = false;
    if ((Common::TraceMarkers::Experiments2() & Common::TraceMarkers::MeasureCommandLists) != 0 &&
        res_cache.TouchesSurface(addr, size)) [[unlikely]] {
        Common::Hitches::NoteGpuCall(Common::Hitches::GpuCall::MemoryWriteSurface);
    }
    WaitForDataInPlace(addr, size);
    res_cache.InvalidateRegion(addr, size);
}

void RasterizerVulkan::FlushAndInvalidateRegion(PAddr addr, u32 size) {
#ifdef ENABLE_MM3D_PRESENTATION
    midpoint_scene_copies.InvalidatePadded(addr,u64(addr)+size);
    midpoint_color_clears.Invalidate(addr,u64(addr)+size);
    MM3D::InterpolationPerformance::ReadbackScope readback{"external memory read/write",addr,size};
#endif
    CHECKED_GPU_SIDE("RasterizerVulkan::FlushAndInvalidateRegion");
    bound_target.valid = false;
    WaitForDataInPlace(addr, size);
    res_cache.FlushRegion(addr, size);
    res_cache.InvalidateRegion(addr, size);
}

void RasterizerVulkan::ClearAll(bool flush) {
#ifdef ENABLE_MM3D_PRESENTATION
    midpoint_scene_copies={};
    midpoint_color_clears.Reset();
    ResetPause();
    midpoint_history.Reset();world_map_history.Reset();glare_cpu_history.Reset();forest_particle_history.Reset();snow_history.Reset();fire_impact_history.Reset();leaf_particle_history.Reset();moth_history.Reset();message_history.Reset();message_override.reset();item_slide_history.Reset();item_slide_override.reset();file_select_history.Reset();file_select_override.reset();inventory_history.Reset();banner_history.Reset();magic_meter_history.Reset();heart_history.Reset();lens_history.Reset();letterbox_history.Reset();inventory_override.reset();torch_history.Reset();water_particle_history.Reset();water_model_history.Reset();moving_effect_history.Reset();splash_cpu_history.Reset();burst_particle_history.Reset();spark_history.Reset();firework_history.Reset();chest_particle_history.Reset();sword_trail_history.Reset();shockwave_history.Reset();bubble_history.Reset();link_history.Reset();song_history.Reset();song_overrides.reset();link_frame.reset();link_overrides={};
    midpoint_scene_clear.Reset();
    midpoint_target_frame.reset();midpoint_world_frame.reset();midpoint_opaque_world_frame.reset();midpoint_stencil_frame.reset();midpoint_fade_frame.reset();midpoint_title_depth_frame.reset();
    for(const auto id : {"@camera_midpoint","@camera_midpoint_fade","@camera_midpoint_hud"})
        if(const auto it=prompt_layers.find(id);it!=prompt_layers.end())it->second->NextFrame();
#endif
    CHECKED_GPU_SIDE("RasterizerVulkan::ClearAll");
    renderpass_cache.ResetForStateLoad();
    bound_target.valid = false;
    res_cache.ClearAll(flush);
    in_place_data.Reset();
}

void RasterizerVulkan::ResetHeuristics() {
    CHECKED_GPU_SIDE("RasterizerVulkan::ResetHeuristics");
#ifdef ENABLE_MM3D_PRESENTATION
    MM3D::GlareDepth::mailbox.Reset();
    visibility_downloads = {};
    visibility_frame = 0;
#endif
    if (depth_first) {
        depth_first->policy.Reset();
    }
    for (DrawSite& entry : draw_sites) {
        entry.filled = false;
    }
    last_texture_set = {};
    bound_target = {};
    target_use.clear();
    target_use_frame = 0;
    target_redrawn = false;
}

bool RasterizerVulkan::AccelerateDisplayTransfer(const Pica::DisplayTransferConfig& config) {
    CHECKED_GPU_SIDE("RasterizerVulkan::AccelerateDisplayTransfer");
    bound_target.valid = false;
    CITRA_FRAME_DUMP_GPU_TIME(scheduler, "what came before this transfer");
    const bool result=res_cache.AccelerateDisplayTransfer(config);
    CITRA_FRAME_DUMP_GPU_TIME(scheduler, "transfer");
#ifdef ENABLE_MM3D_PRESENTATION
    if(MM3D::ScreenShrink::native_normalized.load() &&
       MM3D::ScreenShrink::presentation_scale.load()<1.f) {
        const auto now=MM3D::InputLatency::Now();
        auto& stamp=midpoint_transfer_logged[0];
        if(now-stamp>=1000000) {
            stamp=now;
            LOG_INFO(Render_Vulkan,"Interpolation shrink DisplayTransfer: success={} input={:08x} output={:08x} frame={} source_frame={} source={:08x}",
                result,config.GetPhysicalInputAddress(),config.GetPhysicalOutputAddress(),
                MM3D::RenderGuestFrames(),midpoint_scene_copies.frame,midpoint_scene_copies.addresses[0]);
        }
    }
    midpoint_scene_copies.Transfer(MM3D::RenderGuestFrames(),
        result?config.GetPhysicalInputAddress():0,config.GetPhysicalOutputAddress());
#endif
    return result;
}

bool RasterizerVulkan::AccelerateTextureCopy(const Pica::DisplayTransferConfig& config) {
    CHECKED_GPU_SIDE("RasterizerVulkan::AccelerateTextureCopy");
    bound_target.valid = false;
    CITRA_FRAME_DUMP_GPU_TIME(scheduler, "what came before this texture copy");
    const bool result=res_cache.AccelerateTextureCopy(config);
    CITRA_FRAME_DUMP_GPU_TIME(scheduler, "texture copy");
#ifdef ENABLE_MM3D_PRESENTATION
    if(MM3D::ScreenShrink::native_normalized.load() &&
       MM3D::ScreenShrink::presentation_scale.load()<1.f) {
        const auto now=MM3D::InputLatency::Now();
        auto& stamp=midpoint_transfer_logged[1];
        if(now-stamp>=1000000) {
            stamp=now;
            LOG_INFO(Render_Vulkan,"Interpolation shrink TextureCopy: success={} input={:08x} output={:08x} frame={} source_frame={} source={:08x} size={} input_width={} input_gap={} output_width={} output_gap={}",
                result,config.GetPhysicalInputAddress(),config.GetPhysicalOutputAddress(),
                MM3D::RenderGuestFrames(),midpoint_scene_copies.frame,midpoint_scene_copies.addresses[0],
                config.texture_copy.size&~15U,u32(config.texture_copy.input_width)*16,
                u32(config.texture_copy.input_gap)*16,u32(config.texture_copy.output_width)*16,
                u32(config.texture_copy.output_gap)*16);
        }
    }
    midpoint_scene_copies.TextureTransfer(MM3D::RenderGuestFrames(),
        config.GetPhysicalInputAddress(),config.GetPhysicalOutputAddress(),
        config.texture_copy.size&~15U,config.texture_copy.input_width*16,
        config.texture_copy.input_gap*16,config.texture_copy.output_width*16,
        config.texture_copy.output_gap*16,result);
#endif
    return result;
}

bool RasterizerVulkan::AccelerateFill(const Pica::MemoryFillConfig& config) {
#ifdef ENABLE_MM3D_PRESENTATION
    midpoint_scene_copies.InvalidatePadded(config.GetStartAddress(),config.GetEndAddress());
    if(MM3D::CameraMidpoint::enabled.load())
        midpoint_color_clears.Observe(MM3D::RenderGuestFrames(),config.GetStartAddress(),
            config.GetEndAddress(),config.value_32bit,config.fill_32bit?4u:config.fill_24bit?3u:2u);
    MM3D::EffectCapture::ObserveFill({.frame=MM3D::RenderGuestFrames(),
        .start=config.GetStartAddress(),.end=config.GetEndAddress(),.value=config.value_32bit,
        .bytes=config.fill_32bit?4u:config.fill_24bit?3u:2u});
#endif
    CHECKED_GPU_SIDE("RasterizerVulkan::AccelerateFill");
    bound_target.valid = false;
    CITRA_FRAME_DUMP_GPU_TIME(scheduler, "what came before this fill");
    const bool result=res_cache.AccelerateFill(config);
    CITRA_FRAME_DUMP_GPU_TIME(scheduler, "fill");
    return result;
}

bool RasterizerVulkan::AccelerateDisplay(const Pica::FramebufferConfig& config,
                                         PAddr framebuffer_addr, u32 pixel_stride,
                                         ScreenInfo& screen_info) {
    CHECKED_GPU_SIDE("RasterizerVulkan::AccelerateDisplay");
    if (framebuffer_addr == 0) [[unlikely]] {
        return false;
    }

    VideoCore::SurfaceParams src_params;
    src_params.addr = framebuffer_addr;
    src_params.width = std::min(config.width.Value(), pixel_stride);
    src_params.height = config.height;
    src_params.stride = pixel_stride;
    src_params.is_tiled = false;
    src_params.pixel_format = VideoCore::PixelFormatFromGPUPixelFormat(config.color_format);
    src_params.UpdateParams();

    const auto [src_surface_id, src_rect] =
        res_cache.GetSurfaceSubRect(src_params, VideoCore::ScaleMatch::Ignore, true);

    if (!src_surface_id) {
        return false;
    }

    Surface& src_surface = res_cache.GetSurface(src_surface_id);
    if (const auto shown = runtime.ShownThroughBlit(src_surface, src_rect)) {
        // The picture is still where it was rendered, and the copy of it into this buffer
        // still waits: shown from there (TextureRuntime::ShownThroughBlit)
        const auto& rect = shown->rect;
        const f32 width = static_cast<f32>(shown->width);
        const f32 height = static_cast<f32>(shown->height);
        screen_info.texcoords = Common::Rectangle<f32>(
            static_cast<f32>(rect.bottom) / height, static_cast<f32>(rect.left) / width,
            static_cast<f32>(rect.top) / height, static_cast<f32>(rect.right) / width);
        screen_info.image_view = shown->view;
        screen_info.image_width = shown->width;
        screen_info.image_height = shown->height;
        screen_info.image = shown->image;
        screen_info.format = shown->format;
        if ((Common::TraceMarkers::Experiments6() & Common::TraceMarkers::PassLog) != 0)
            [[unlikely]] {
            LOG_INFO(Render_Vulkan,
                     "PassLog: screen buffer @{:08X} shown from image {:X} (the picture's own, its "
                     "copy waits), frame {}",
                     framebuffer_addr,
                     reinterpret_cast<u64>(static_cast<VkImage>(shown->image)), frame_count);
        }
        return true;
    }
    const u32 scaled_width = src_surface.GetScaledWidth();
    const u32 scaled_height = src_surface.GetScaledHeight();

    screen_info.texcoords = Common::Rectangle<f32>(
        (float)src_rect.bottom / (float)scaled_height, (float)src_rect.left / (float)scaled_width,
        (float)src_rect.top / (float)scaled_height, (float)src_rect.right / (float)scaled_width);

    screen_info.image_view = src_surface.ImageView();
    screen_info.image_width = scaled_width;
    screen_info.image_height = scaled_height;
    screen_info.image = src_surface.Image();
    screen_info.format = src_surface.traits.native;
    if ((Common::TraceMarkers::Experiments6() & Common::TraceMarkers::PassLog) != 0) [[unlikely]] {
        LOG_INFO(Render_Vulkan,
                 "PassLog: screen buffer @{:08X} shown from image {:X} (its surface's), frame {}",
                 framebuffer_addr,
                 reinterpret_cast<u64>(static_cast<VkImage>(src_surface.Image())), frame_count);
    }

    return true;
}

void RasterizerVulkan::MakeSoftwareVertexLayout() {
    constexpr std::array sizes = {4, 4, 2, 2, 2, 1, 4, 3};

    software_layout = VertexLayout{
        .binding_count = 1,
        .attribute_count = 8,
    };

    for (u32 i = 0; i < software_layout.binding_count; i++) {
        VertexBinding& binding = software_layout.bindings[i];
        binding.binding.Assign(i);
        binding.fixed.Assign(0);
        binding.byte_count.Assign(sizeof(HardwareVertex));
    }

    u32 offset = 0;
    for (u32 i = 0; i < 8; i++) {
        VertexAttribute& attribute = software_layout.attributes[i];
        attribute.binding.Assign(0);
        attribute.location.Assign(i);
        attribute.offset.Assign(offset);
        attribute.type.Assign(Pica::PipelineRegs::VertexAttributeFormat::FLOAT);
        attribute.size.Assign(sizes[i]);
        offset += sizes[i] * sizeof(float);
    }
}

void RasterizerVulkan::NoteFragmentShaderChange(const Pica::Shader::FSConfig& fs) {
    if (!census_fs_previous) {
        census_fs_previous.emplace(fs);
        return;
    }
    const Pica::Shader::FSConfig& before = *census_fs_previous;
    const auto same = [](const auto& a, const auto& b) {
        return std::memcmp(&a, &b, sizeof(a)) == 0;
    };
    // The parts of the key, as counted (FragmentShaderChanges)
    constexpr u32 SINGLE_LEVEL = 0x7u << 17;
    constexpr u32 ROWS_FROM_TOP = 0x7u << 21;
    constexpr u32 HARDWARE_LOD = 1u << 20;
    constexpr u16 ZERO_BITS = 0x7C00; // specular 0, specular 1, diffuse, ambient zero; spot one
    std::array<bool, FragmentShaderChanges::PARTS> differs{};
    differs[0] = !same(fs.framebuffer, before.framebuffer);
    differs[1] = ((fs.texture.raw ^ before.texture.raw) &
                  ~(SINGLE_LEVEL | ROWS_FROM_TOP | HARDWARE_LOD)) != 0;
    differs[2] = ((fs.texture.raw ^ before.texture.raw) & SINGLE_LEVEL) != 0;
    differs[3] = ((fs.texture.raw ^ before.texture.raw) & ROWS_FROM_TOP) != 0;
    differs[4] = !same(fs.texture.texture_border_color, before.texture.texture_border_color) ||
                 !same(fs.texture.requested_wrap, before.texture.requested_wrap);
    differs[5] = !same(fs.texture.tev_stages, before.texture.tev_stages);
    const auto& l = fs.lighting;
    const auto& lb = before.lighting;
    differs[6] = l.raw != lb.raw || !same(l.lut_d0, lb.lut_d0) || !same(l.lut_d1, lb.lut_d1) ||
                 !same(l.lut_sp, lb.lut_sp) || !same(l.lut_fr, lb.lut_fr) ||
                 !same(l.lut_rr, lb.lut_rr) || !same(l.lut_rg, lb.lut_rg) ||
                 !same(l.lut_rb, lb.lut_rb);
    for (u32 i = 0; i < l.lights.size(); i++) {
        differs[7] = differs[7] || ((l.lights[i].raw ^ lb.lights[i].raw) & ~ZERO_BITS) != 0;
        differs[8] = differs[8] || ((l.lights[i].raw ^ lb.lights[i].raw) & ZERO_BITS) != 0;
    }
    differs[9] = !same(fs.proctex, before.proctex);
    differs[10] = ((fs.texture.raw ^ before.texture.raw) & HARDWARE_LOD) != 0;
    const u32 count = static_cast<u32>(std::ranges::count(differs, true));
    fs_changes.changes++;
    for (u32 part = 0; part < differs.size(); part++) {
        if (differs[part]) {
            fs_changes.differs[part]++;
            if (count == 1) {
                fs_changes.only[part]++;
            }
        }
    }
    census_fs_previous.emplace(fs);
}

void RasterizerVulkan::CountLightingLookups(u64 pixels) {
    using Sampler = Pica::LightingRegs::LightingSampler;
    const auto& regs = pica.regs.internal.lighting;
    // The lookups the shader makes: what flat tables leave of them too
    Pica::Shader::LightConfig lighting{regs};
    lighting.FoldFlatTables(lut_flat_zero, lut_flat_one);
    using LutConfig = Pica::Shader::LutConfig;
    const auto supported = [&](Sampler sampler) {
        return Pica::LightingRegs::IsLightingSamplerSupported(lighting.config, sampler);
    };
    // The tables as counted: D0, D1, SP, FR, RB, RG, RR, DA
    enum Table : u32 { D0, D1, SP, FR, RB, RG, RR, DA };
    auto& counts = lighting_lookups;
    counts.lit_draws++;
    counts.lit_pixels += pixels;
    std::array<u32, 64> light_free;
    light_free.fill(~0u);
    u32 light_free_count = 0;
    for (u32 light_index = 0; light_index < lighting.src_num; ++light_index) {
        const auto& light = lighting.lights[light_index];
        const u32 num = light.num;
        const bool spec0 = !light.specular_0_zero;
        const bool spec1 = !light.specular_1_zero;
        const bool used = spec0 || spec1 || !light.diffuse_zero || !light.ambient_zero;
        struct Lookup {
            Table table;
            u32 lut;
            const LutConfig* config{};
        };
        std::array<Lookup, 8> lookups;
        u32 count = 0;
        const auto looked_up = [&](const LutConfig& lut, Sampler sampler) {
            return lut.enable && supported(sampler) && lut.flat == LutConfig::FlatNone;
        };
        const bool fresnel = light_index == lighting.src_num - 1 &&
                             looked_up(lighting.lut_fr, Sampler::Fresnel) &&
                             (lighting.enable_primary_alpha || lighting.enable_secondary_alpha);
        if (fresnel) {
            lookups[count++] = {FR, static_cast<u32>(Sampler::Fresnel), &lighting.lut_fr};
        }
        const u32 light_first = count;
        if (used && light.dist_atten_enable) {
            lookups[count++] = {
                DA, static_cast<u32>(Pica::LightingRegs::DistanceAttenuationSampler(num))};
        }
        if (used && light.spot_atten_enable && !light.spot_one &&
            supported(Sampler::SpotlightAttenuation)) {
            lookups[count++] = {
                SP, static_cast<u32>(Pica::LightingRegs::SpotlightAttenuationSampler(num)),
                &lighting.lut_sp};
        }
        const u32 spec0_first = count;
        if (spec0 && looked_up(lighting.lut_d0, Sampler::Distribution0)) {
            lookups[count++] = {D0, static_cast<u32>(Sampler::Distribution0), &lighting.lut_d0};
        }
        const u32 spec1_first = count;
        if (spec1 && looked_up(lighting.lut_rr, Sampler::ReflectRed)) {
            lookups[count++] = {RR, static_cast<u32>(Sampler::ReflectRed), &lighting.lut_rr};
        }
        if (spec1 && looked_up(lighting.lut_rg, Sampler::ReflectGreen)) {
            lookups[count++] = {RG, static_cast<u32>(Sampler::ReflectGreen), &lighting.lut_rg};
        }
        if (spec1 && looked_up(lighting.lut_rb, Sampler::ReflectBlue)) {
            lookups[count++] = {RB, static_cast<u32>(Sampler::ReflectBlue), &lighting.lut_rb};
        }
        if (spec1 && looked_up(lighting.lut_d1, Sampler::Distribution1)) {
            lookups[count++] = {D1, static_cast<u32>(Sampler::Distribution1), &lighting.lut_d1};
        }
        const auto zero = [&](u32 i) { return lut_flat_value[lookups[i].lut] == 0; };
        // A flat zero in an attenuation zeroes the whole light, in D0 the first specular
        // term, in D1 (or in the red reflection where green and blue take it) the second
        bool light_zero = false;
        for (u32 i = light_first; i < spec0_first; i++) {
            light_zero = light_zero || zero(i);
        }
        bool spec1_zero = false;
        for (u32 i = spec1_first; i < count; i++) {
            const Table table = lookups[i].table;
            spec1_zero = spec1_zero || (zero(i) && (table == D1 || (table == RR &&
                                                    !lighting.lut_rg.enable &&
                                                    !lighting.lut_rb.enable)));
        }
        for (u32 i = 0; i < count; i++) {
            const Lookup& lookup = lookups[i];
            counts.lookups += pixels;
            counts.by_table[lookup.table] += pixels;
            if (lut_flat_value[lookup.lut] >= 0) {
                counts.flat += pixels;
                counts.flat_by_table[lookup.table] += pixels;
            }
            counts.by_pieces[lut_pieces[lookup.lut] & 3] += pixels;
            const bool needless = (i >= light_first && light_zero) ||
                                  (i >= spec0_first && i < spec1_first && zero(i)) ||
                                  (i >= spec1_first && spec1_zero);
            if (needless) {
                counts.needless += pixels;
            }
            // By what the table is looked up; normal and view alone give every light the
            // same value of a shared table: a lookup made again for a later light is a repeat
            const u32 input =
                lookup.config ? static_cast<u32>(lookup.config->type.Value()) : 7;
            counts.by_input[std::min<u32>(input, 7)] += pixels;
            if (input == static_cast<u32>(Pica::LightingRegs::LightingLutInput::NV)) {
                const bool abs = lookup.config->abs_input != 0;
                const u32 key = lookup.lut | (abs ? 0x100 : 0) |
                                (abs && light.two_sided_diffuse ? 0x200 : 0);
                if (std::ranges::find(light_free, key) != light_free.end()) {
                    counts.repeated += pixels;
                } else if (light_free_count < light_free.size()) {
                    light_free[light_free_count++] = key;
                }
            }
        }
    }
}

void RasterizerVulkan::SyncAndUploadLUTsLF() {
    constexpr std::size_t max_size =
        sizeof(Common::Vec2f) * 256 * Pica::LightingRegs::NumLightingSampler +
        sizeof(Common::Vec2f) * 128; // fog

    if (!pica.lighting.lut_dirty && !pica.fog.lut_dirty) {
        return;
    }

    std::size_t bytes_used = 0;
    auto [buffer, offset, invalidate] = texture_lf_buffer.Map(max_size, sizeof(Common::Vec4f));

    if (invalidate) {
        pica.lighting.lut_dirty = pica.lighting.LutAllDirty;
        pica.fog.lut_dirty = true;
    }

    // Sync the lighting luts
    while (pica.lighting.lut_dirty) {
        u32 index = std::countr_zero(pica.lighting.lut_dirty);
        pica.lighting.lut_dirty &= ~(1 << index);

        Common::Vec2f* new_data = reinterpret_cast<Common::Vec2f*>(buffer + bytes_used);
        const auto& source_lut = pica.lighting.luts[index];
        bool flat = true;
        for (u32 i = 0; i < source_lut.size(); i++) {
            new_data[i] = {source_lut[i].ToFloat(), source_lut[i].DiffToFloat()};
            flat = flat && source_lut[i].difference == 0 &&
                   source_lut[i].value == source_lut[0].value;
        }
        lut_flat_value[index] = flat ? static_cast<s32>(source_lut[0].value.Value()) : -1;
        // (Census: an entry goes on the piece of the one before it where it has its slope and
        // begins where that one ends, to half a step of the table's values)
        // (From the table itself: what was written to the upload buffer is not read back)
        u32 pieces = 1;
        for (u32 i = 1; i < source_lut.size() && pieces <= 3; i++) {
            const float reached = source_lut[i - 1].ToFloat() + source_lut[i - 1].DiffToFloat();
            if (source_lut[i].DiffToFloat() != source_lut[i - 1].DiffToFloat() ||
                std::abs(source_lut[i].ToFloat() - reached) > 0.5f / 4095.f) {
                pieces++;
            }
        }
        lut_pieces[index] = static_cast<u8>(pieces <= 3 ? pieces : 0);
        const u32 bit = 1u << index;
        lut_flat_zero = flat && source_lut[0].value == 0 ? lut_flat_zero | bit
                                                         : lut_flat_zero & ~bit;
        lut_flat_one = flat && source_lut[0].value == 4095 ? lut_flat_one | bit
                                                           : lut_flat_one & ~bit;
        fs_data.lighting_lut_offset[index / 4][index % 4] =
            static_cast<int>((offset + bytes_used) / sizeof(Common::Vec2f));
        fs_data_dirty = true;
        bytes_used += source_lut.size() * sizeof(Common::Vec2f);
    }

    // Sync the fog lut
    if (pica.fog.lut_dirty) {
        Common::Vec2f* new_data = reinterpret_cast<Common::Vec2f*>(buffer + bytes_used);
        for (u32 i = 0; i < pica.fog.lut.size(); i++) {
            new_data[i] = {pica.fog.lut[i].ToFloat(), pica.fog.lut[i].DiffToFloat()};
        }
        fs_data.fog_lut_offset = static_cast<int>((offset + bytes_used) / sizeof(Common::Vec2f));
        fs_data_dirty = true;
        bytes_used += pica.fog.lut.size() * sizeof(Common::Vec2f);
        pica.fog.lut_dirty = false;
    }

    texture_lf_buffer.Commit(static_cast<u32>(bytes_used));
}

void RasterizerVulkan::SyncAndUploadLUTs() {
    const auto& proctex = pica.proctex;
    constexpr std::size_t max_size =
        sizeof(Common::Vec2f) * 128 * 3 + // proctex: noise + color + alpha
        sizeof(Common::Vec4f) * 256 +     // proctex
        sizeof(Common::Vec4f) * 256;      // proctex diff

    if (!pica.proctex.table_dirty) {
        return;
    }

    std::size_t bytes_used = 0;
    auto [buffer, offset, invalidate] = texture_buffer.Map(max_size, sizeof(Common::Vec4f));

    if (invalidate) {
        pica.proctex.table_dirty = pica.proctex.TableAllDirty;
    }

    // helper function for SyncProcTexNoiseLUT/ColorMap/AlphaMap
    const auto sync_proctex_value_lut =
        [&](const std::array<Pica::PicaCore::ProcTex::ValueEntry, 128>& lut, int& lut_offset) {
            Common::Vec2f* new_data = reinterpret_cast<Common::Vec2f*>(buffer + bytes_used);
            for (u32 i = 0; i < lut.size(); i++) {
                new_data[i] = {lut[i].ToFloat(), lut[i].DiffToFloat()};
            }
            lut_offset = static_cast<int>((offset + bytes_used) / sizeof(Common::Vec2f));
            fs_data_dirty = true;
            bytes_used += lut.size() * sizeof(Common::Vec2f);
        };

    // Sync the proctex noise lut
    if (pica.proctex.noise_lut_dirty) {
        sync_proctex_value_lut(proctex.noise_table, fs_data.proctex_noise_lut_offset);
    }

    // Sync the proctex color map
    if (pica.proctex.color_map_dirty) {
        sync_proctex_value_lut(proctex.color_map_table, fs_data.proctex_color_map_offset);
    }

    // Sync the proctex alpha map
    if (pica.proctex.alpha_map_dirty) {
        sync_proctex_value_lut(proctex.alpha_map_table, fs_data.proctex_alpha_map_offset);
    }

    // Sync the proctex lut
    if (pica.proctex.color_lut_dirty) {
        Common::Vec4f* new_data = reinterpret_cast<Common::Vec4f*>(buffer + bytes_used);
        for (u32 i = 0; i < proctex.color_table.size(); i++) {
            new_data[i] = proctex.color_table[i].ToVector() / 255.0f;
        }
        fs_data.proctex_lut_offset =
            static_cast<int>((offset + bytes_used) / sizeof(Common::Vec4f));
        fs_data_dirty = true;
        bytes_used += proctex.color_table.size() * sizeof(Common::Vec4f);
    }

    // Sync the proctex difference lut
    if (pica.proctex.color_diff_lut_dirty) {
        Common::Vec4f* new_data = reinterpret_cast<Common::Vec4f*>(buffer + bytes_used);
        for (u32 i = 0; i < proctex.color_diff_table.size(); i++) {
            new_data[i] = proctex.color_diff_table[i].ToVector() / 255.0f;
        }
        fs_data.proctex_diff_lut_offset =
            static_cast<int>((offset + bytes_used) / sizeof(Common::Vec4f));
        fs_data_dirty = true;
        bytes_used += proctex.color_diff_table.size() * sizeof(Common::Vec4f);
    }

    pica.proctex.table_dirty = 0;

    texture_buffer.Commit(static_cast<u32>(bytes_used));
}

void RasterizerVulkan::UploadUniforms(bool accelerate_draw) {
    const bool sync_vs_pica = accelerate_draw && (pica.vs_setup.uniforms_dirty
#ifdef ENABLE_MM3D_PRESENTATION
        || midpoint_projection.has_value() || message_override.has_value() || item_slide_override.has_value()
        || file_select_override.has_value() || inventory_override.has_value()
#endif
    );
    if (!sync_vs_pica && !vs_data_dirty && !fs_data_dirty) {
        return;
    }

    const u32 uniform_size =
        uniform_size_aligned_vs_pica + uniform_size_aligned_vs + uniform_size_aligned_fs;
    auto [uniforms, offset, invalidate] =
        uniform_buffer.Map(uniform_size, uniform_buffer_alignment);

    u32 used_bytes = 0;

    if (vs_data_dirty || invalidate) {
        std::memcpy(uniforms + used_bytes, &vs_data, sizeof(vs_data));
        pipeline_cache.UpdateRange(1, offset + used_bytes);
        vs_data_dirty = false;
        used_bytes += uniform_size_aligned_vs;
    }

    if (fs_data_dirty || invalidate) {
#ifdef ENABLE_MM3D_PRESENTATION
        // Patch only the uploaded midpoint copy. Native combiner state remains
        // intact for the original draw and all later HUD/scene submissions.
        if(moving_effect_colors) {
            auto midpoint_fs=fs_data;
            for(unsigned stage=0;stage<6;++stage)for(unsigned c=0;c<4;++c)
                midpoint_fs.const_color[stage][c]=(*moving_effect_colors)[stage][c];
            std::memcpy(uniforms + used_bytes,&midpoint_fs,sizeof(midpoint_fs));
        } else if(water_model_alpha_override) {
            auto midpoint_fs=fs_data;
            midpoint_fs.const_color[water_model_alpha_override->first].w=water_model_alpha_override->second;
            std::memcpy(uniforms + used_bytes,&midpoint_fs,sizeof(midpoint_fs));
        } else if(glare_alpha_override) {
            auto midpoint_fs=fs_data;
            midpoint_fs.const_color[1].w=*glare_alpha_override;
            std::memcpy(uniforms + used_bytes,&midpoint_fs,sizeof(midpoint_fs));
        } else if(inventory_override) {
            auto midpoint_fs=fs_data;
            midpoint_fs.const_color[0].w=inventory_override->alpha;
            std::memcpy(uniforms + used_bytes,&midpoint_fs,sizeof(midpoint_fs));
        } else if(file_select_override&&file_select_override->alpha) {
            auto midpoint_fs=fs_data;
            midpoint_fs.const_color[0].w=*file_select_override->alpha;
            std::memcpy(uniforms + used_bytes,&midpoint_fs,sizeof(midpoint_fs));
        } else
#endif
        std::memcpy(uniforms + used_bytes, &fs_data, sizeof(fs_data));
#ifdef ENABLE_MM3D_PRESENTATION
        std::memcpy(uniforms + used_bytes + sizeof(fs_data), &atlas_uniforms, sizeof(atlas_uniforms));
#endif
        pipeline_cache.UpdateRange(2, offset + used_bytes);
        fs_data_dirty = false;
        used_bytes += uniform_size_aligned_fs;
    }

    if (sync_vs_pica || invalidate) {
        VSPicaUniformData vs_uniforms;
        vs_uniforms.SetFromRegs(pica.vs_setup);
#ifdef ENABLE_MM3D_PRESENTATION
        if(midpoint_projection)for(unsigned i=0;i<4;++i)for(unsigned j=0;j<4;++j)
            vs_uniforms.f[i][j]=float((*midpoint_projection)[i][j]);
        if(midpoint_projection && song_overrides)for(unsigned row=0;row<MM3D::SongEffectInterpolation::Rows.size();++row)
            vs_uniforms.f[MM3D::SongEffectInterpolation::Rows[row]][3]=(*song_overrides)[row][3];
        if(item_slide_override)for(unsigned q=0;q<item_slide_override->count;++q)
            vs_uniforms.f[11+q*4][0]=item_slide_override->x[q];
        if(file_select_override)for(unsigned q=0;q<file_select_override->count;++q) {
            vs_uniforms.f[11+q*4][0]=file_select_override->x[q];
            vs_uniforms.f[12+q*4][0]=file_select_override->y[q];
            if(file_select_override->rectangles)for(unsigned row=0;row<2;++row)for(unsigned c=0;c<4;++c)
                vs_uniforms.f[11+q*4+row][c]=(*file_select_override->rectangles)[q*2+row][c];
        }
        if(inventory_override)for(unsigned r=0;r<96;++r)if(inventory_override->rows[r])
            for(unsigned c=0;c<4;++c)vs_uniforms.f[r][c]=inventory_override->values[r][c];
        if(message_override)for(unsigned r=0;r<MM3D::MessageInterpolation::Rows.size();++r)
            for(unsigned c=0;c<4;++c)
                vs_uniforms.f[MM3D::MessageInterpolation::Rows[r]][c]=(*message_override)[r][c];
        if(midpoint_projection)for(unsigned bone=0;bone<10;++bone)if(link_overrides[bone])
            for(unsigned i=0;i<12;++i)
                vs_uniforms.f[20+bone*3+i/4][i%4]=float((*link_overrides[bone])[i/4][i%4]);
#endif
        std::memcpy(uniforms + used_bytes, &vs_uniforms, sizeof(vs_uniforms));
        pipeline_cache.UpdateRange(0, offset + used_bytes);
        pica.vs_setup.uniforms_dirty = false;
        used_bytes += uniform_size_aligned_vs_pica;
    }

    uniform_buffer.Commit(used_bytes);
}

bool RasterizerVulkan::DiskResourcesLoadCrashed(u64 title_id) {
    return pipeline_cache.LoadCacheCrashed(title_id);
}

void RasterizerVulkan::SwitchDiskResources(u64 title_id) {
#ifdef ENABLE_MM3D_PRESENTATION
    midpoint_color_clears.Reset();
    ResetPause();
    midpoint_history.Reset();world_map_history.Reset();glare_cpu_history.Reset();forest_particle_history.Reset();snow_history.Reset();fire_impact_history.Reset();leaf_particle_history.Reset();moth_history.Reset();message_history.Reset();message_override.reset();item_slide_history.Reset();item_slide_override.reset();file_select_history.Reset();file_select_override.reset();inventory_history.Reset();banner_history.Reset();magic_meter_history.Reset();heart_history.Reset();lens_history.Reset();letterbox_history.Reset();inventory_override.reset();torch_history.Reset();water_particle_history.Reset();water_model_history.Reset();moving_effect_history.Reset();splash_cpu_history.Reset();burst_particle_history.Reset();spark_history.Reset();firework_history.Reset();chest_particle_history.Reset();sword_trail_history.Reset();shockwave_history.Reset();bubble_history.Reset();link_history.Reset();song_history.Reset();song_overrides.reset();link_frame.reset();link_overrides={};
    midpoint_target_frame.reset();midpoint_world_frame.reset();midpoint_opaque_world_frame.reset();midpoint_stencil_frame.reset();midpoint_fade_frame.reset();midpoint_title_depth_frame.reset();
    for(const auto id : {"@camera_midpoint","@camera_midpoint_fade","@camera_midpoint_hud"})
        if(const auto it=prompt_layers.find(id);it!=prompt_layers.end())it->second->NextFrame();
#endif
    std::atomic_bool stop_loading = false;

    if (switch_disk_resources_callback) {
        switch_disk_resources_callback(VideoCore::LoadCallbackStage::Prepare, 0, 0, "");
    }

    pipeline_cache.SetAccurateMul(accurate_mul);
    pipeline_cache.SwitchCache(title_id, stop_loading, switch_disk_resources_callback);

    if (switch_disk_resources_callback) {
        switch_disk_resources_callback(VideoCore::LoadCallbackStage::Complete, 0, 0, "");
    }
}

} // namespace Vulkan
