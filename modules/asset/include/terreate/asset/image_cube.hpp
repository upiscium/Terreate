#ifndef TERREATE_ASSET_IMAGE_CUBE_HPP
#define TERREATE_ASSET_IMAGE_CUBE_HPP

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

#include <terreate/asset/decode.hpp>
#include <terreate/asset/image_data.hpp>
#include <terreate/asset/image_process.hpp>
#include <terreate/asset/image_resize.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset {

/// The six faces of a cube map in the order of the layers of an ImageData, of KTX2 and of Vulkan:
/// the layer index of face `f` of cube `c` is `c * 6 + f`.
enum class CubeFace : std::uint8_t {
  /// Layer 0.
  positive_x,
  /// Layer 1.
  negative_x,
  /// Layer 2.
  positive_y,
  /// Layer 3.
  negative_y,
  /// Layer 4.
  positive_z,
  /// Layer 5.
  negative_z,
};

/// A position on a face: `u` runs along the rows of the face image from the left edge (0) to the
/// right edge (1), `v` along the columns from the TOP row (0) to the bottom row (1). Pixel `(x, y)`
/// of an N x N face has its centre at `u = (x + 0.5) / N`, `v = (y + 0.5) / N`.
struct CubeFaceCoordinate {
  /// The face.
  CubeFace face = CubeFace::positive_x;
  /// The horizontal coordinate in [0, 1].
  double u = 0.0;
  /// The vertical coordinate in [0, 1], top first.
  double v = 0.0;
};

/// The face and position that the direction `(x, y, z)` selects, by the cube map face selection
/// of the Vulkan specification (the table is in docs/architecture/asset.md "Cubemap conversion"):
/// the face of the component with the largest magnitude, ties preferring x, then y, then z, and
/// the positive face when that component is not negative. The direction needs no normalization.
/// `nullopt` for the zero vector or a direction with a NaN or infinite component.
[[nodiscard]] auto cubeFaceCoordinate(double x, double y, double z) noexcept
    -> std::optional<CubeFaceCoordinate>;

/// The direction `(x, y, z)` of position `(u, v)` on `face` (the inverse of `cubeFaceCoordinate`):
/// the component of the face's own axis is +1 or -1, the other two are in [-1, 1] for `u` and `v`
/// in [0, 1] (they are not normalized). `u` and `v` outside [0, 1] give a point of the plane of
/// the face beyond its edge.
[[nodiscard]] auto cubeDirection(CubeFace face, double u, double v) noexcept
    -> std::array<double, 3>;

/// How the six faces of one cube lie in one image (see docs/architecture/asset.md "Cubemap
/// conversion" for the exact cells). Every face keeps the orientation of its layer: no face is
/// flipped or rotated, except the `negative_z` face of `cross_vertical`, which is rotated by 180
/// degrees (as every tool writes it).
enum class CubeLayout : std::uint8_t {
  /// 4 x 3 cells: `+Y` above `+Z`, `-X +Z +X -Z` in the middle row, `-Y` below `+Z`.
  cross_horizontal,
  /// 3 x 4 cells: `+Y`, then `-X +Z +X`, then `-Y`, then `-Z` rotated by 180 degrees.
  cross_vertical,
  /// 6 x 1 cells in layer order `+X -X +Y -Y +Z -Z`.
  strip_horizontal,
  /// 1 x 6 cells in layer order `+X -X +Y -Y +Z -Z`.
  strip_vertical,
};

/// Rearranges an image in a cross or strip layout into a cube: the result has the format,
/// interpretation, alpha mode, `custom` and `unsupported` of `image`, extent `N x N x 1`
/// (the cell size), `6 * image.array_layers` layers (cube `c` is layer `c` of the input, its
/// face `f` is layer `6 c + f`) and ONE mip level (only level 0 is read). A pure rearrangement:
/// the bytes of every pixel are copied, nothing is filtered or converted. The cells that a cross
/// does not use are ignored.
///
/// Errors: the `ImageDataError` of `validate(image)`; `ImageProcessError::unsupported_volume`
/// (depth above 1); `invalid_layout` (a layout that is not an enumerator, or an extent that is
/// not `4N x 3N`, `3N x 4N`, `6N x N` or `N x 6N` of the layout); `ImageDataError::size_overflow`
/// or `ImageProcessError::size_overflow` (a dimension above 2^30). Failure is reported before the
/// result is allocated.
[[nodiscard]] auto facesToCube(const ImageData &image, CubeLayout layout)
    -> terreate::Result<ImageData>;

/// Assembles a cube from separate face images: `faces` holds a positive multiple of 6 images;
/// cube c consists of the images 6c to 6c + 5 in the order +X, -X, +Y, -Y, +Z, -Z. Every
/// image must be a single 2D image (one layer, depth 1; only level 0 is read), square, and have
/// the format, interpretation, alpha mode and extent of the first image. The result is as in the
/// layout overload (a pure rearrangement; `custom` and `unsupported` come from the first image).
///
/// Errors: the `ImageDataError` of `validate` of any image; `invalid_cube_layers` (not a positive
/// multiple of 6); `unsupported_volume`; `cube_not_square`; `face_mismatch` (images that differ,
/// or with more than one layer); `ImageDataError::size_overflow` or
/// `ImageProcessError::size_overflow` (a dimension above 2^30).
[[nodiscard]] auto facesToCube(std::span<const ImageData> faces) -> terreate::Result<ImageData>;

/// The inverse of `facesToCube(image, layout)`: writes every cube of `cube` into one image of
/// the layout (a cube array gives an image with one layer per cube, in order). The cells that a
/// cross does not use are filled with zero bytes. The result has the format, interpretation,
/// alpha mode, `custom` and `unsupported` of `cube` and ONE mip level. Round trips are byte
/// exact: `facesToCube(cubeToFaces(c, l), l)` has the pixels of level 0 of `c`.
///
/// Errors: the `ImageDataError` of `validate(cube)`; `unsupported_volume`; `invalid_cube_layers`
/// (the layer count is not a positive multiple of 6); `cube_not_square`; `invalid_layout`;
/// `ImageDataError::size_overflow` or `ImageProcessError::size_overflow` (a dimension above 2^30)
/// (before allocation; the result has at most twice the pixels of the cube).
[[nodiscard]] auto cubeToFaces(const ImageData &cube, CubeLayout layout)
    -> terreate::Result<ImageData>;

/// Splits a cube (array) into separate face images: `6n` single-layer images in the order of the
/// layers (`result[6c + f]` is face `f` of cube `c`), each with the properties of `cube`, ONE mip
/// level and its own `custom` and `unsupported` copies. Errors as the layout overload without
/// `invalid_layout`.
[[nodiscard]] auto cubeToFaces(const ImageData &cube) -> terreate::Result<std::vector<ImageData>>;

/// What `equirectangularToCube` produces. `face_size` and `filter` have no usable default.
struct EquirectToCubeOptions {
  /// The side of every face in pixels (at least 1; 0 is `ImageProcessError::invalid_extent`).
  std::uint32_t face_size = 0;
  /// The filter, as for `resizeImage` but evaluated at a point (see the documentation): required,
  /// empty is `ImageProcessError::filter_not_selected`, a non-enumerator is `invalid_filter`.
  std::optional<ResizeFilter> filter;
  /// As `ResizeOptions::renormalize_normals` (the vectors are resampled, not rotated).
  bool renormalize_normals = true;
  /// As `ResizeOptions::filter_in_stored_space`.
  bool filter_in_stored_space = false;
  /// `face_size` (both dimensions, depth 1) is checked with `checkImageSize` before anything is
  /// allocated. Defaults are those of `DecodeLimits`.
  DecodeLimits limits{};
  /// The largest result in bytes (all faces of all cubes), checked before allocation; above it
  /// `ImageProcessError::output_too_large`. Default 1 GiB.
  std::uint64_t max_output_bytes = 1ULL << 30;
};

/// What `cubeToEquirectangular` produces. `width`, `height` and `filter` have no usable default.
struct CubeToEquirectOptions {
  /// The width of the result in pixels (at least 1; 0 is `invalid_extent`).
  std::uint32_t width = 0;
  /// The height of the result in pixels (at least 1; 0 is `invalid_extent`).
  std::uint32_t height = 0;
  /// The filter: required, as in `EquirectToCubeOptions`.
  std::optional<ResizeFilter> filter;
  /// As `ResizeOptions::renormalize_normals`.
  bool renormalize_normals = true;
  /// As `ResizeOptions::filter_in_stored_space`.
  bool filter_in_stored_space = false;
  /// `width` and `height` are checked with `checkImageSize` before anything is allocated.
  DecodeLimits limits{};
  /// The largest result in bytes, checked before allocation. Default 1 GiB.
  std::uint64_t max_output_bytes = 1ULL << 30;
};

/// Resamples an equirectangular (latitude-longitude) panorama into a cube. `image` is any
/// valid 2D image of any size and layer count (a panorama need not be 2:1); the result has the
/// format, interpretation, alpha mode, `custom` and `unsupported` of the input, extent
/// `face_size x face_size x 1`, `6 * array_layers` layers (cube `c` from layer `c`) and ONE mip
/// level (only level 0 is read).
///
/// Exactly one sample per output pixel, taken at the pixel centre: the direction of the centre
/// (the Vulkan face table) is converted to longitude and latitude (`+Z` is the centre of the
/// panorama, `+X` is to its right, `+Y` is up; the table is in docs/architecture/asset.md) and the
/// panorama is evaluated there with the filter, point-evaluated and without area scaling, with
/// wrap-around in longitude and clamping at the poles. Float data is never clamped. There is no
/// supersampling and no prefiltering (irradiance and specular environment filtering are IBL work,
/// not part of this function).
///
/// Errors: the `ImageDataError` of `validate(image)`; `filter_not_selected`, `invalid_filter`,
/// `invalid_extent`, `unsupported_volume`; `DecodeError::dimension_exceeded` /
/// `pixel_count_exceeded`; `size_overflow` (a dimension above 2^30);
/// `ImageDataError::size_overflow` or `ImageProcessError::size_overflow` (a dimension above 2^30);
/// `output_too_large`. All before the result is allocated.
[[nodiscard]] auto equirectangularToCube(const ImageData &image,
                                         const EquirectToCubeOptions &options)
    -> terreate::Result<ImageData>;

/// The inverse: resamples a cube (array) into `width x height` equirectangular panoramas, one per
/// cube, by the same direction convention: one sample per output pixel centre at the continuous
/// position of the cube given by the direction, the filter point-evaluated on the face, taps
/// beyond a face edge read from the neighbouring faces (the addressing table in
/// docs/architecture/asset.md), so seams are continuous. `cube` must be 2D, square, with a
/// positive multiple of 6 layers; the result has `array_layers / 6` layers and ONE mip level
/// (only level 0 of each face is read).
///
/// Errors: as `equirectangularToCube`, plus `invalid_cube_layers` and `cube_not_square`.
[[nodiscard]] auto cubeToEquirectangular(const ImageData &cube,
                                         const CubeToEquirectOptions &options)
    -> terreate::Result<ImageData>;

} // namespace terreate::asset

#endif // TERREATE_ASSET_IMAGE_CUBE_HPP
