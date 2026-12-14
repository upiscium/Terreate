#include <terreate/integration/asset_graphics/upload_submit_hook.hpp>

#include <exception>
#include <functional>
#include <new>
#include <string>

namespace terreate::integration::asset_graphics {
namespace {

class UploadSubmitHookErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override {
    return "terreate.integration.asset_graphics.upload_submit_hook";
  }
  std::string message(int value) const override {
    switch (static_cast<UploadSubmitHookError>(value)) {
    case UploadSubmitHookError::hook_threw:
      return "the upload submit hook threw an exception";
    }
    return "unknown upload submit hook error";
  }
};

// Error construction allocates; on exhaustion a code-only Error is returned.
terreate::Error hookThrew(const std::string &detail) {
  const auto code = make_error_code(UploadSubmitHookError::hook_threw);
  try {
    return terreate::Error{code, "UploadSubmitHookView::submit", detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{code};
  }
}

} // namespace

auto upload_submit_hook_error_category() noexcept -> const std::error_category & {
  static const UploadSubmitHookErrorCategory category;
  return category;
}

auto make_error_code(UploadSubmitHookError error) noexcept -> std::error_code {
  return {static_cast<int>(error), upload_submit_hook_error_category()};
}

auto submitUploadRequest(const UploadSubmitRequest &request)
    -> terreate::Result<graphics::SubmissionReceipt> {
  return graphics::submitFenced(request.device, request.queue, request.fence, request.identity,
                                {.command_buffers = request.command_buffers});
}

auto UploadSubmitHookView::submit(const UploadSubmitRequest &request) const
    -> terreate::Result<graphics::SubmissionReceipt> {
  if (callback_ == nullptr)
    return submitUploadRequest(request);
  try {
    return callback_(request, state_);
  } catch (const std::exception &exception) {
    return std::unexpected(hookThrew(exception.what()));
  } catch (...) {
    return std::unexpected(hookThrew("the hook threw an exception that is not a std::exception"));
  }
}

} // namespace terreate::integration::asset_graphics
