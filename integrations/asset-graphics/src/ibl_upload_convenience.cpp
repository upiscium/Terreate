#include <terreate/integration/asset_graphics/ibl_upload_convenience.hpp>

#include <array>
#include <atomic>
#include <exception>
#include <new>
#include <optional>
#include <utility>

#include <terreate/graphics/barriers.hpp>
#include <terreate/graphics/command_pool.hpp>

namespace terreate::integration::asset_graphics {
namespace {

// Everything the GPU may still be using after a failed or timed-out wait. It is declared in the
// order of dependence, so it would be destroyed in a valid order.
struct Helpers {
  graphics::Fence fence;
  graphics::CommandPool pool;
  graphics::CommandBuffer command;
  std::optional<IblUploadSubmission> submission;
  Helpers *next = nullptr;
};

// The head of the list of abandoned helpers. Nothing ever frees them: this is the deliberate,
// visible leak of a timed-out upload.
std::atomic<Helpers *> abandoned{nullptr};

void abandon(Helpers *helpers) noexcept {
  helpers->next = abandoned.load(std::memory_order_relaxed);
  while (!abandoned.compare_exchange_weak(helpers->next, helpers, std::memory_order_release,
                                          std::memory_order_relaxed)) {
  }
}

// The barrier that moves every subresource of `plan` from eUndefined to the copy layout.
graphics::ImageBarrierDescription toCopyBarrier(const ImageUploadPlan &plan) {
  graphics::ImageBarrierDescription to_copy;
  to_copy.src_stage = vk::PipelineStageFlagBits2::eTopOfPipe;
  to_copy.dst_stage = vk::PipelineStageFlagBits2::eTransfer;
  to_copy.dst_access = vk::AccessFlagBits2::eTransferWrite;
  to_copy.old_layout = vk::ImageLayout::eUndefined;
  to_copy.new_layout = plan.copy_layout;
  to_copy.subresource_range = vk::ImageSubresourceRange{
      vk::ImageAspectFlagBits::eColor, 0, plan.image.mip_levels, 0, plan.image.array_layers};
  return to_copy;
}

// The views and samplers of the environment, built from the plan and the images.
terreate::Result<IblGpu> makeGpu(const graphics::Device &device, IblImages &&images,
                                 const IblUploadPlan &plan) {
  auto specular_view =
      graphics::createImageView(device, images.specular, iblSpecularViewDescription(plan));
  if (!specular_view)
    return std::unexpected(specular_view.error());
  std::optional<graphics::ImageView> irradiance_view;
  if (const auto description = iblIrradianceViewDescription(plan);
      images.irradiance && description) {
    auto view = graphics::createImageView(device, *images.irradiance, *description);
    if (!view)
      return std::unexpected(view.error());
    irradiance_view.emplace(std::move(*view));
  }
  auto brdf_view = graphics::createImageView(device, images.brdf_lut, iblBrdfViewDescription(plan));
  if (!brdf_view)
    return std::unexpected(brdf_view.error());
  auto specular_sampler = graphics::createSampler(device, iblSpecularSamplerDescription(plan));
  if (!specular_sampler)
    return std::unexpected(specular_sampler.error());
  std::optional<graphics::Sampler> irradiance_sampler;
  if (const auto description = iblIrradianceSamplerDescription(plan);
      images.irradiance && description) {
    auto sampler = graphics::createSampler(device, *description);
    if (!sampler)
      return std::unexpected(sampler.error());
    irradiance_sampler.emplace(std::move(*sampler));
  }
  auto brdf_sampler = graphics::createSampler(device, iblBrdfSamplerDescription(plan));
  if (!brdf_sampler)
    return std::unexpected(brdf_sampler.error());
  return IblGpu{std::move(images),
                std::move(*specular_view),
                std::move(irradiance_view),
                std::move(*brdf_view),
                std::move(*specular_sampler),
                std::move(irradiance_sampler),
                std::move(*brdf_sampler),
                plan.irradiance_sh,
                plan.specular_mip_count,
                plan.roughness_mapping,
                plan.intensity,
                plan.rotation};
}

} // namespace

auto toIblUploadDescription(const IblUploadConvenienceDescription &description)
    -> IblUploadDescription {
  IblUploadDescription result;
  result.extra_usage = description.extra_usage;
  result.allocation = description.allocation;
  result.layout_transition = description.layout_transition;
  result.consumer_stages = description.consumer_stages;
  return result;
}

auto submitIblUpload(const graphics::Device &device, const graphics::Allocator &allocator,
                     graphics::Queue queue, graphics::CommandBuffer &command,
                     const graphics::Fence &fence, graphics::CompletionIdentity identity,
                     const asset::IblData &data, const IblUploadConvenienceDescription &description)
    -> terreate::Result<IblUploadSubmission> {
  auto plan = planIblUpload(data, toIblUploadDescription(description));
  if (!plan)
    return std::unexpected(plan.error());
  auto made = createIblImages(allocator, *plan);
  if (!made)
    return std::unexpected(made.error());
  // The views and samplers are made before anything is recorded or submitted, so that a failure
  // here destroys objects the GPU has never seen.
  auto gpu = makeGpu(device, std::move(*made), *plan);
  if (!gpu)
    return std::unexpected(gpu.error());
  const IblImages *images = &gpu->images;
  auto items = iblUploadItems(*plan, data, *images);
  if (!items)
    return std::unexpected(items.error());
  auto staging =
      graphics::prepareUploadBatch(allocator, graphics::UploadBatchDescription{.images = *items});
  if (!staging)
    return std::unexpected(staging.error());

  // The images are created in eUndefined and the upload batch records no transition: move every
  // subresource into the copy layout first. The images have no earlier use, so nothing needs to
  // be made available.
  if (auto barrier = graphics::recordImageBarrier(device, command, images->specular,
                                                  toCopyBarrier(plan->specular));
      !barrier)
    return std::unexpected(barrier.error());
  if (images->irradiance && plan->irradiance) {
    if (auto barrier = graphics::recordImageBarrier(device, command, *images->irradiance,
                                                    toCopyBarrier(*plan->irradiance));
        !barrier)
      return std::unexpected(barrier.error());
  }
  if (auto barrier = graphics::recordImageBarrier(device, command, images->brdf_lut,
                                                  toCopyBarrier(plan->brdf_lut));
      !barrier)
    return std::unexpected(barrier.error());
  if (auto recorded = graphics::recordUploadBatch(device, command, *staging); !recorded)
    return std::unexpected(recorded.error());
  if (plan->specular.layout_transition != LayoutTransition::none) {
    if (auto moved = recordIblUploadTransition(device, command, *plan, *images); !moved)
      return std::unexpected(moved.error());
  }
  if (auto ended = command.end(); !ended)
    return std::unexpected(ended.error());
  const std::array<const graphics::CommandBuffer *, 1> commands{&command};
  auto receipt =
      graphics::submitFenced(device, queue, fence, identity, {.command_buffers = commands});
  if (!receipt)
    return std::unexpected(receipt.error());
  return IblUploadSubmission{std::move(*plan), std::move(*gpu), std::move(*staging), *receipt};
}

auto uploadIblBlocking(const graphics::Device &device, const graphics::Allocator &allocator,
                       graphics::Queue queue, const asset::IblData &data, std::uint64_t timeout_ns,
                       const IblUploadConvenienceDescription &description)
    -> terreate::Result<IblUploadResult> {
  auto fence = graphics::createFence(device, {});
  if (!fence)
    return std::unexpected(fence.error());
  graphics::CommandPoolDescription pool_description;
  pool_description.queue_family_index = static_cast<std::uint32_t>(queue.familyIndex());
  auto pool = graphics::createCommandPool(device, pool_description);
  if (!pool)
    return std::unexpected(pool.error());
  auto command = pool->allocatePrimary();
  if (!command)
    return std::unexpected(command.error());
  if (auto begun = command->begin(vk::CommandBufferUsageFlagBits::eOneTimeSubmit); !begun)
    return std::unexpected(begun.error());

  // The identity only has to be valid and unique for this private fence.
  static constexpr int domain = 0;
  auto submission =
      submitIblUpload(device, allocator, queue, *command, *fence, {&domain, 1}, data, description);
  if (!submission)
    return std::unexpected(submission.error());

  auto waited = fence->wait(timeout_ns);
  if (!waited || *waited != graphics::WaitStatus::satisfied) {
    // The GPU may still read the staging memory and write the images, and the command buffer and
    // fence are still in use: destroying any of them would be undefined behavior. They are
    // deliberately leaked.
    // Failing to allocate here must not destroy what the GPU uses: terminate instead.
    auto *leaked = new (std::nothrow)
        Helpers{std::move(*fence), std::move(*pool), std::move(*command), std::move(*submission)};
    if (leaked == nullptr)
      std::terminate();
    abandon(leaked);
    if (!waited)
      return std::unexpected(waited.error());
    return std::unexpected(terreate::Error{make_error_code(IblUploadError::wait_timeout),
                                           "uploadIblBlocking",
                                           "the fence did not signal in time"});
  }
  // Complete: the staging, command buffer, pool and fence are destroyed here.
  return IblUploadResult{std::move(submission->plan), std::move(submission->gpu)};
}

} // namespace terreate::integration::asset_graphics
