#ifndef TERREATE_INTEGRATION_ASSET_GRAPHICS_UPLOAD_SUBMIT_HOOK_HPP
#define TERREATE_INTEGRATION_ASSET_GRAPHICS_UPLOAD_SUBMIT_HOOK_HPP

#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <system_error>
#include <type_traits>

#include <terreate/core/result.hpp>
#include <terreate/graphics/command_buffer.hpp>
#include <terreate/graphics/completion.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/synchronization.hpp>

/// The optional submit hook of the blocking upload helpers (#520): `uploadMeshBlocking`,
/// `uploadImageBlocking` and `uploadCompressedImageBlocking` take one as their last argument.
///
/// Why it exists. The blocking helpers submit to a `graphics::Queue` themselves, and Vulkan
/// requires `vkQueueSubmit2` on one `VkQueue` to be externally synchronized. An application that
/// shares the queue between threads would otherwise have to hold its queue lock for the whole
/// helper call, the fence wait included. With a hook the helper hands the one submit to the
/// application's callable, which takes the application's lock, submits and releases it; the helper
/// then waits on its private fence with no lock held by anyone on its behalf.
///
/// What the hook is. A small, non-owning, synchronous view of an application callable, the same
/// pattern as `graphics::ShaderCompilerView` and `asset::ResourceResolverView`: bind it to an
/// object lvalue that outlives every call; binding allocates nothing. The default-constructed
/// (unbound) view means "no hook": the helper calls `graphics::submitFenced` itself, exactly as it
/// did before the hook existed. This is a documented choice of the field, not a hidden policy:
/// every helper still takes only what you give it, and it never takes a lock of its own.
namespace terreate::integration::asset_graphics {

/// The failures that belong to the hook mechanism itself. Values start at 1; new values are
/// appended. An error that the hook RETURNS (for example a `graphics::SubmissionError`) is
/// propagated unchanged, not wrapped in one of these.
enum class UploadSubmitHookError : std::uint8_t {
  /// The bound callable threw an exception. The helper treats it like a returned error: nothing
  /// was submitted (see `UploadSubmitHookView`), the helper's own resources are destroyed and the
  /// error is returned. The what() text of a std::exception is in the detail.
  hook_threw = 1,
};

/// The category of UploadSubmitHookError codes (name
/// "terreate.integration.asset_graphics.upload_submit_hook").
[[nodiscard]] auto upload_submit_hook_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of an UploadSubmitHookError.
[[nodiscard]] auto make_error_code(UploadSubmitHookError error) noexcept -> std::error_code;

/// Everything the one submit needs, borrowed for the duration of the hook call. It is exactly
/// the arguments of `graphics::submitFenced`: the hook normally forwards them (see
/// `submitUploadRequest`) under the application's lock.
struct UploadSubmitRequest {
  /// The device and queue the helper was called with.
  const graphics::Device &device;
  graphics::Queue queue;
  /// The helper's private, unsignaled fence. It must be the fence of the submit, and nothing
  /// else may use it.
  const graphics::Fence &fence;
  /// The identity the completion of this submit must carry.
  graphics::CompletionIdentity identity;
  /// The one ended command buffer to submit (the helper records no semaphores).
  std::span<const graphics::CommandBuffer *const> command_buffers;
};

/// Performs the submit the request describes: `graphics::submitFenced` with the request's
/// fields. A hook that only needs to add a lock calls this between lock and unlock.
[[nodiscard]] auto submitUploadRequest(const UploadSubmitRequest &request)
    -> terreate::Result<graphics::SubmissionReceipt>;

/// A small, non-owning, synchronous view of the application's submit callable.
///
/// The bound target (an object with `operator()` or any callable object) is borrowed: it must
/// outlive this view and every call. Binding takes an object lvalue (not a temporary, not a const
/// object). The target is called as
/// `Result<SubmissionReceipt>(const UploadSubmitRequest &)` on the thread that called the helper,
/// once per helper call, after the command buffer has been ended and before the fence wait.
///
/// The contract of the callable:
/// - It performs the submit of the request, exactly once, through `graphics::submit` or
///   `graphics::submitFenced` (a `SubmissionReceipt` can only come from `submit`), and returns that
///   receipt. It takes whatever lock the application uses for the queue before the call and
///   releases it before it returns: it must NOT keep the lock held, because the helper waits
///   after it returns and the wait can be long. It must not call any helper of this component
///   and must not touch the request's fence or command buffer other than through the submit.
/// - It returns an error only if NOTHING was submitted. On a returned error or an exception the
///   helper destroys everything it created (fence, command pool, command buffer, image or
///   buffers, staging), which is right only because the GPU never saw the work; it returns the
///   error unchanged (an exception becomes `UploadSubmitHookError::hook_threw`). A hook that
///   submits and then reports an error leaves the GPU using resources that are destroyed, which
///   is undefined behavior the library cannot detect. The same holds for a hook that submits and
///   then throws (for example from its own logging): an exception is treated as "nothing was
///   submitted", so throw only before the submit, and catch everything after it. After a hook error
///   the caller owns nothing of the upload: no image, no buffers, no fence; the Queue is as the
///   hook left it.
/// - It must not run the fence wait; the helper does, outside the hook, with no lock held on its
///   behalf.
class UploadSubmitHookView {
private:
  using Callback = terreate::Result<graphics::SubmissionReceipt> (*)(const UploadSubmitRequest &,
                                                                     void *);

  constexpr UploadSubmitHookView(Callback callback, void *state) noexcept
      : callback_(callback), state_(state) {}

  template <typename Target>
  static auto invoke(const UploadSubmitRequest &request, void *state)
      -> terreate::Result<graphics::SubmissionReceipt> {
    return std::invoke(*static_cast<Target *>(state), request);
  }

  Callback callback_ = nullptr;
  void *state_ = nullptr;

public:
  /// An unbound view: "no hook", the helper submits directly (the behavior before #520).
  constexpr UploadSubmitHookView() noexcept = default;

  template <typename Target>
    requires std::is_object_v<Target> && std::is_same_v<Target, std::remove_cv_t<Target>> &&
             std::is_invocable_r_v<terreate::Result<graphics::SubmissionReceipt>, Target &,
                                   const UploadSubmitRequest &>
  [[nodiscard]] static constexpr UploadSubmitHookView bind(Target &target) noexcept {
    return UploadSubmitHookView{&invoke<Target>, static_cast<void *>(std::addressof(target))};
  }

  [[nodiscard]] constexpr explicit operator bool() const noexcept { return callback_ != nullptr; }

  /// What the helpers call: the bound hook (an exception becomes `hook_threw`), or, unbound,
  /// `submitUploadRequest` directly.
  [[nodiscard]] auto submit(const UploadSubmitRequest &request) const
      -> terreate::Result<graphics::SubmissionReceipt>;
};

} // namespace terreate::integration::asset_graphics

namespace std {
template <>
struct is_error_code_enum<terreate::integration::asset_graphics::UploadSubmitHookError>
    : true_type {};
} // namespace std

#endif // TERREATE_INTEGRATION_ASSET_GRAPHICS_UPLOAD_SUBMIT_HOOK_HPP
