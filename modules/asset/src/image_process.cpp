#include <terreate/asset/image_process.hpp>

#include <string>

namespace terreate::asset {
namespace {

class ImageProcessErrorCategory final : public std::error_category {
public:
  const char *name() const noexcept override { return "terreate.asset.image_process"; }
  std::string message(int value) const override {
    switch (static_cast<ImageProcessError>(value)) {
    case ImageProcessError::invalid_extent:
      return "the requested extent has a zero dimension";
    case ImageProcessError::invalid_filter:
      return "the filter is not a known filter";
    case ImageProcessError::filter_not_selected:
      return "no filter was selected; the application must choose one";
    case ImageProcessError::unsupported_format:
      return "the pixel format is not supported by this operation";
    case ImageProcessError::unsupported_volume:
      return "the operation does not process 3D images";
    case ImageProcessError::intermediate_too_large:
      return "the temporary memory of the operation exceeds its limit";
    case ImageProcessError::size_overflow:
      return "a size computation of the operation overflows";
    case ImageProcessError::format_not_selected:
      return "no target format was selected; the application must choose one";
    case ImageProcessError::invalid_target:
      return "the target format, interpretation or alpha mode is not a known value";
    case ImageProcessError::fill_not_selected:
      return "components are added and no fill rule was selected; the application must choose one";
    case ImageProcessError::invalid_fill:
      return "the fill rule for added components is not a known value";
    case ImageProcessError::unsupported_conversion:
      return "the conversion between these interpretations is not defined";
    case ImageProcessError::output_too_large:
      return "the converted image would exceed the output size limit";
    case ImageProcessError::invalid_cube_layers:
      return "the number of cube layers or faces is not a positive multiple of 6";
    case ImageProcessError::cube_not_square:
      return "a cube face is not square";
    case ImageProcessError::invalid_layout:
      return "the image extent does not match the cube layout";
    case ImageProcessError::face_mismatch:
      return "the cube face images differ or are not single 2D images";
    }
    return "unknown image processing error";
  }
};

} // namespace

auto image_process_error_category() noexcept -> const std::error_category & {
  static const ImageProcessErrorCategory category;
  return category;
}

auto make_error_code(ImageProcessError error) noexcept -> std::error_code {
  return {static_cast<int>(error), image_process_error_category()};
}

} // namespace terreate::asset
