# Explicit Synchronization2 and transfer command recording (Issue #264)

This module provides caller-triggered recording helpers under
`terreate/graphics/transfer_commands.hpp`. No implicit frame loop, queue
selection, submission, wait, memory allocation, staging or layout tracking exists.
Application code calls `CommandBuffer::begin()`, records these commands, then
`end()` and explicitly submits through #258 (or native Vulkan). #259 governs
completion-based resource retirement; neither recording nor CPU-observed
`CommandBufferState::executable` is evidence that GPU execution has finished.

## Vulkan-native descriptions and effective behavior

`recordBarriers(device, command, description)` consumes explicit borrowed
spans of native Vulkan 1.3 `VkMemoryBarrier2`, `VkBufferMemoryBarrier2` and
`VkImageMemoryBarrier2`, and a native `VkDependencyFlags`. It maps those
descriptions to precisely one `VkDependencyInfo` and records
`vkCmdPipelineBarrier2`; masks, old/new layouts, queue-family release/acquire
indices, and subresource ranges are not invented or silently rewritten.

`recordCopyBuffer`, `recordCopyImage`, `recordCopyBufferToImage` and
`recordCopyImageToBuffer` take caller-specified `Vk*Copy2` regions and
explicit image layouts and record exactly one corresponding Vulkan 1.3
`vkCmd*2` call each. These are native low-level inputs by design, not a
promise to abstract all Vulkan-valid formats/layouts/offsets; Vulkan-Hpp
`vk::Buffer`, `vk::Image`, layouts and command-buffer handles remain
reachable through the existing resource APIs and native escape hatches.

The wrappers validate a live Device and recording CommandBuffer, matching
CommandBuffer Device handle, actually enabled synchronization2 for barriers,
non-empty regions, null `pNext` and correct `sType`, required transfer usage
and basic Buffer offsets/sizes, and Image subresource/mip/layer/extent bounds.
Image parent Device correlation is checked through `Image::nativeDevice()`.
`Buffer` does **not** expose its parent logical Device, so its provenance
cannot be proven by this helper: callers guarantee that all buffers belong
to the selected Device. A `Result<void>` success establishes only that the
preconditions tested by Terreate passed and a native `vkCmd*` call was
recorded. Vulkan `vkCmd*` has no execution success/failure return.

## Caller preconditions / limits

- **No implicit image state:** caller supplies true old and desired new layouts,
  stage/access scopes, explicit queue-family ownership release/acquire barriers,
  and valid layout usage. Multi-queue transfers may require different commands
  submitted on the source and target queues; a single helper call is not a
  cross-queue ownership protocol.
- **Native Vulkan validity remains in force:** proper stage/access support for
  the selected queue, flags and access/layout relationships, subresource aspect
  and format compatibility, block compression/multiplanar plane rules,
  alignment, non-overlapping forbidden copies, and image-buffer row/slice
  footprints (including actual byte coverage, format block size and offsets).
  `bufferOffset < Buffer::configuration()->size` is only a *minimal* check
  for buffer/image copies: this does **not** prove that the full data footprint
  fits the Buffer. The caller must validate complete native region bounds.
- `vk::Image` and Buffer/Image owners must be alive through every GPU use.
  The caller keeps CommandPool, Device, Allocator and sync handles alive, and
  externally synchronizes command recording and native use. Copying one
  resource does not establish that other in-flight uses have completed.
- Native `pNext` extension chains in barrier/region descriptions are rejected
  by this narrow helper; advanced callers may record arbitrary Vulkan-native
  commands through the borrowed `CommandBuffer::nativeHandle()`.
- Vulkan 1.3 is mandatory for the Copy2 commands. Synchronization2 is
  **separately enabled** for `vkCmdPipelineBarrier2`; support alone is not
  sufficient. Copy2 does not silently enable synchronization2, and its
  availability is determined by the Vulkan 1.3 native API version.
- No implicit `vkQueueSubmit2`, `vkWaitForFences`, `vkDeviceWaitIdle`,
  barriers, implicit buffer mapping, host cache flush/invalidate or retry.

## Verification scope

The standalone `graphics.transfer_commands` headless test creates real
VMA Buffers and optimal Images, records explicit transitions and all four
Copy2 operations, submits one executable primary command buffer through #258,
waits on a real fence, and verifies Buffer→Buffer and
Buffer→Image→Image→Buffer bytes after explicit host invalidation. GNU linker
wrappers count real `vkCmd*` entry points and confirm invalid preconditions
never record commands; the test checks that no implicit device-idle wait occurs.
The test must report **BLOCKED** instead of pretending to PASS if the required
Vulkan 1.3/format/memory conditions cannot be exercised. The build/package
gate checks that the installed public API is linkable from an external consumer.
This document is a design/test contract and is not itself proof of any run.

## Image barrier builders (#437)

`<terreate/graphics/barriers.hpp>` removes the boilerplate of the raw structs without
changing the contract above: nothing is inferred, remembered or tracked.

- `imageBarrier(image, description)` builds a `VkImageMemoryBarrier2` for an `Image` or
  a `SwapchainImage`. `ImageBarrierDescription` holds exactly the stage and access masks,
  both layouts, the subresource range and the two queue family indices; the defaults are
  Vulkan's neutral values (empty masks, `eUndefined`, `VK_QUEUE_FAMILY_IGNORED`) and the
  range has no default aspect. It only builds a value: nothing is recorded and no native
  function is called. A moved-from `Image` or an empty `SwapchainImage` gives a barrier
  with a null image, which `recordBarriers` refuses with `invalid_native_structure`.
- `recordImageBarrier(device, command, image, description)` records exactly one image
  barrier by calling `recordBarriers` with it: the same preconditions and refusals. To put
  several transitions (or a memory or buffer barrier) into one call, build them with
  `imageBarrier` and pass them to `recordBarriers`.
- There are no presets for common transitions and no layout tracking: choosing the right
  stages, accesses and layouts stays the application's job.
- `SwapchainImage::nativeHandle()` returns the same `vk::Image` as `nativeImage()`, under
  the name `Image::nativeHandle()` uses.

What the tests of the builders do and do not show: `graphics.barriers.cpu` and
`graphics.barriers` check that every description field reaches the right native member (with
distinct values, so a swapped field is caught), that a moved-from `Image` and an empty
`SwapchainImage` give a null image and are refused, that a command buffer that is not recording
is refused, and that what was recorded is submitted without a validation message. That
`recordImageBarrier` makes exactly one native call holds by construction (it passes a
one-element span to `recordBarriers`, which makes one call); no test counts native calls,
because the tests avoid linker-specific call counting. A non-empty `SwapchainImage` is covered
only through the Swapchain tests that use the examples' path, not by a unit test here.

## Image blit recording (#481)

`recordBlitImage(device, command, src, src_layout, dst, dst_layout, regions, filter)` records
exactly one `vkCmdBlitImage2` with caller-specified `VkImageBlit2` regions. It is the scaling
counterpart of `recordCopyImage` and has the same contract: no barriers, no layout tracking, no
submission, no waits; the barriers between the levels of a mip chain are the application's.

- **Regions:** null `pNext`, correct `sType`, matching source and destination aspect and layer
  count, valid subresources, and two native offsets per axis that differ (swapping them mirrors the
  box) and lie inside the level. The boxes may differ in size: that is the scaling.
- **Filter:** `vk::Filter::eNearest` or `eLinear`. Any other value (the cubic filters need an
  extension) gives `TransferCommandError::invalid_filter`, as does `eLinear` on a depth or stencil
  aspect.
- **Usage and samples:** transfer-src on the source, transfer-dst on the destination, one sample
  each; a missing usage gives `missing_usage`.
- **Format support is the caller's check.** The helper has no physical device, so it cannot query the
  format. Ask first: `queryFormatProperties(...)->supportsBlit(tiling, filter)` is true when the
  format has blit-src and blit-dst and, for `eLinear`, the linear sampling filter. For a blit between
  two formats, check each side with `FormatProperties::supports`. A format that fails the check is
  invalid usage of the native command.
- **Queue:** `vkCmdBlitImage2` needs a queue family with graphics capability; a transfer-only queue
  cannot record it. The helper does not check this.
- **sRGB:** blitting a `*_SRGB` format filters in linear space in hardware (decode, filter, encode),
  which is not what a filter on the stored sRGB values does. This matters for the later mip
  generation built on this command.

`graphics.blit_image` records an identity nearest blit (bit-exact) and a linear 4x4 to 2x2 blit on a
graphics queue, submits through a real fence, and compares the readback: the identity blit must be
bit-exact and the halving blit must equal the 2x2 block average with a tolerance of 1 per channel.
Rejected calls never reach Vulkan (counted by a linker wrapper) and no device-idle wait occurs. It
reports **BLOCKED** when the device lacks a graphics queue or a linear-blit format.

## Threading

No thread affinity, no lock and no state of the recorders' own. Each `record*` function here (copies, blits, barriers) reads the
`CommandBuffer` wrapper state, validates against the Device's immutable plan and issues one `vkCmd*` call. Vulkan marks the
command buffer and its pool as externally synchronized for that call, and so does Terreate: **externally synchronized** means the
application serializes every call on one command buffer and its pool, including `begin`, `end`, `reset`, moves and destruction
([command lifecycle](command_lifecycle.md#thread-use-and-host-synchronization)). Recorders on buffers of different pools may
overlap. The Buffers, Images and descriptions passed in are only read (checked in the source, not tested concurrently), so
they may be shared by recorders on different threads; destroying or moving them must not overlap those reads. The barrier
builders are pure functions that return values.
