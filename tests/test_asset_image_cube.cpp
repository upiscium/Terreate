// #324: CPU cubemap conversion of Asset. This test links Terreate::Asset alone; it needs no
// Vulkan, no Graphics, no Platform, no display and no OS- or linker-specific mechanism. The
// expected values below were computed by hand (or, where marked, with an independent calculation
// using libm) from the conventions documented in image_cube.hpp and
// docs/architecture/asset.md "Cubemap conversion".
#include <terreate/asset/image_cube.hpp>
#include <terreate/asset/mip_chain.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <limits>
#include <map>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace terreate::asset;

const char *test_name = "asset.image_cube";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

template <typename T, typename Code> bool hasError(const terreate::Result<T> &result, Code error) {
  return !result && result.error().code() == make_error_code(error);
}

#if defined(VK_VERSION_1_0) || defined(VULKAN_HPP_H) || defined(GLFW_VERSION_MAJOR)
#error "Asset public headers must not pull in Vulkan or GLFW"
#endif

using Bytes = std::vector<std::uint8_t>;
using F32 = std::vector<float>;
using Dir = std::array<double, 3>;

constexpr auto kLinear = ColorInterpretation::linear;
constexpr auto kSrgb = ColorInterpretation::srgb;
constexpr double kPi = 3.14159265358979323846;

constexpr CubeFace kAllFaces[] = {CubeFace::positive_x, CubeFace::negative_x, CubeFace::positive_y,
                                  CubeFace::negative_y, CubeFace::positive_z, CubeFace::negative_z};
constexpr ResizeFilter kFilters[] = {ResizeFilter::nearest,  ResizeFilter::box,
                                     ResizeFilter::triangle, ResizeFilter::catmull_rom,
                                     ResizeFilter::mitchell, ResizeFilter::lanczos3};

const char *filterName(ResizeFilter filter) {
  switch (filter) {
  case ResizeFilter::nearest:
    return "nearest";
  case ResizeFilter::box:
    return "box";
  case ResizeFilter::triangle:
    return "triangle";
  case ResizeFilter::catmull_rom:
    return "catmull_rom";
  case ResizeFilter::mitchell:
    return "mitchell";
  case ResizeFilter::lanczos3:
    return "lanczos3";
  }
  return "?";
}

// A valid, tightly packed single-level image whose pixels are `values`.
template <typename T>
ImageData make(PixelFormat format, ColorInterpretation interpretation, AlphaMode alpha,
               ImageExtent extent, const std::vector<T> &values, std::uint32_t layers = 1) {
  ImageData image;
  image.format = format;
  image.interpretation = interpretation;
  image.alpha = alpha;
  image.extent = extent;
  image.array_layers = layers;
  auto layout = terreate::unwrap(packedLayout(format, extent, 1, layers));
  image.data.resize(layout.byte_size);
  if (values.size() * sizeof(T) != layout.byte_size)
    std::fprintf(stderr, "%s: bad fixture: %zu bytes for %zu\n", test_name,
                 values.size() * sizeof(T), layout.byte_size);
  std::memcpy(image.data.data(), values.data(),
              std::min(image.data.size(), values.size() * sizeof(T)));
  image.subresources = std::move(layout.subresources);
  return image;
}

template <typename T>
std::vector<T> level(const ImageData &image, std::uint32_t mip = 0, std::uint32_t layer = 0) {
  auto bytes = image.bytes(mip, layer);
  std::vector<T> out;
  if (!bytes)
    return out;
  out.resize(bytes->size() / sizeof(T));
  std::memcpy(out.data(), bytes->data(), out.size() * sizeof(T));
  return out;
}

struct Seed {
  std::uint32_t value;
};

Bytes noise(std::size_t count, Seed seed) {
  Bytes out(count);
  std::uint32_t state = seed.value;
  for (auto &b : out) {
    state = state * 1664525U + 1013904223U;
    b = static_cast<std::uint8_t>(state >> 24);
  }
  return out;
}

std::uint64_t fnv1a(const std::vector<std::byte> &data) {
  std::uint64_t hash = 14695981039346656037ULL;
  for (std::byte b : data) {
    hash ^= static_cast<std::uint8_t>(b);
    hash *= 1099511628211ULL;
  }
  return hash;
}

template <typename Result> auto must(Result &&result, const char *what) {
  if (!result) {
    check(false, std::string("unexpected error: ") + what + ": " + result.error().code().message());
    return std::remove_cvref_t<decltype(*result)>{};
  }
  return std::move(*result);
}

// A cube whose face f is filled with the constant f + 1 (r8, linear).
ImageData constantFaces(std::uint32_t n, std::uint32_t cubes = 1) {
  Bytes bytes;
  for (std::uint32_t c = 0; c < cubes; ++c)
    for (std::uint32_t f = 0; f < 6; ++f)
      bytes.insert(bytes.end(), static_cast<std::size_t>(n) * n,
                   static_cast<std::uint8_t>(c * 6 + f + 1));
  return make(PixelFormat::r8, kLinear, AlphaMode::none, {n, n, 1}, bytes, cubes * 6);
}

// ------------------------------------------------------------------------------------------

EquirectToCubeOptions toCube(std::uint32_t face, ResizeFilter filter) {
  EquirectToCubeOptions options;
  options.face_size = face;
  options.filter = filter;
  return options;
}

CubeToEquirectOptions toEquirect(const ImageExtent &size, ResizeFilter filter) {
  CubeToEquirectOptions options;
  options.width = size.width;
  options.height = size.height;
  options.filter = filter;
  return options;
}

void faceTable() {
  const auto at = [](double x, double y, double z) { return cubeFaceCoordinate(x, y, z); };
  const auto is = [](const std::optional<CubeFaceCoordinate> &c, CubeFace face, double u,
                     double v) {
    return c && c->face == face && std::fabs(c->u - u) < 1e-15 && std::fabs(c->v - v) < 1e-15;
  };
  // Hand computed from the Vulkan table: s = (sc / |ma| + 1) / 2, t = (tc / |ma| + 1) / 2.
  // +X: sc = -z, tc = -y.
  check(is(at(1, 0, 0), CubeFace::positive_x, 0.5, 0.5), "+X centre");
  check(is(at(1, 0.5, -0.5), CubeFace::positive_x, 0.75, 0.25), "+X (1, .5, -.5): u 3/4, v 1/4");
  check(is(at(2, -1, 1), CubeFace::positive_x, 0.25, 0.75), "+X (2, -1, 1): sc -.5, tc .5");
  // -X: sc = z, tc = -y.
  check(is(at(-1, 0.5, 0.5), CubeFace::negative_x, 0.75, 0.25), "-X (-1, .5, .5)");
  check(is(at(-4, 0, -4), CubeFace::negative_x, 0.0, 0.5), "-X left edge (-4, 0, -4)");
  // +Y: sc = x, tc = z.
  check(is(at(0.5, 1, 0.5), CubeFace::positive_y, 0.75, 0.75), "+Y (.5, 1, .5)");
  check(is(at(-1, 2, 0), CubeFace::positive_y, 0.25, 0.5), "+Y (-1, 2, 0)");
  // -Y: sc = x, tc = -z.
  check(is(at(0.25, -1, -0.5), CubeFace::negative_y, 0.625, 0.75), "-Y (.25, -1, -.5)");
  // +Z: sc = x, tc = -y.
  check(is(at(0.5, 0.25, 1), CubeFace::positive_z, 0.75, 0.375), "+Z (.5, .25, 1)");
  check(is(at(0, 0, 3), CubeFace::positive_z, 0.5, 0.5), "+Z centre");
  // -Z: sc = -x, tc = -y.
  check(is(at(0.5, -0.25, -2), CubeFace::negative_z, 0.375, 0.5625), "-Z (.5, -.25, -2)");
  // Ties prefer x, then y, then z; the positive face when the component is not negative.
  check(is(at(1, 1, 1), CubeFace::positive_x, 0.0, 0.0), "tie x = y = z is +X, u 0 v 0");
  check(is(at(-1, -1, -1), CubeFace::negative_x, 0.0, 1.0),
        "tie of negatives is -X (sc = z = -1, tc = -y = 1)");
  check(is(at(0, 1, 1), CubeFace::positive_y, 0.5, 1.0),
        "tie y = z is +Y (sc = x = 0, tc = z = 1)");
  check(is(at(0, -1, -1), CubeFace::negative_y, 0.5, 1.0), "tie of negative y and z is -Y");
  check(is(at(0, 0, -1), CubeFace::negative_z, 0.5, 0.5), "-Z centre");
  check(!at(0, 0, 0) && !at(std::nan(""), 0, 1) &&
            !at(std::numeric_limits<double>::infinity(), 0, 0) && !at(0, std::nan(""), 0),
        "the zero vector and non-finite directions have no face");
  // Layer order.
  check(static_cast<int>(CubeFace::positive_x) == 0 &&
            static_cast<int>(CubeFace::negative_x) == 1 &&
            static_cast<int>(CubeFace::positive_y) == 2 &&
            static_cast<int>(CubeFace::negative_y) == 3 &&
            static_cast<int>(CubeFace::positive_z) == 4 &&
            static_cast<int>(CubeFace::negative_z) == 5,
        "face order is +X -X +Y -Y +Z -Z");
  // cubeDirection inverts it on a grid of positions.
  bool inverse = true;
  for (CubeFace face : kAllFaces) {
    for (int i = 1; i < 16; ++i) {
      for (int j = 1; j < 16; ++j) {
        const double u = i / 16.0;
        const double v = j / 16.0;
        const Dir d = cubeDirection(face, u, v);
        const auto back = cubeFaceCoordinate(d[0], d[1], d[2]);
        inverse = inverse && back && back->face == face && std::fabs(back->u - u) < 1e-12 &&
                  std::fabs(back->v - v) < 1e-12;
      }
    }
  }
  check(inverse, "cubeDirection is the inverse of cubeFaceCoordinate");
  // The face axis is +-1 and the face of the direction is the face.
  check((cubeDirection(CubeFace::positive_x, 0.5, 0.5) == Dir{1.0, 0.0, 0.0}),
        "cubeDirection +X centre");
  check((cubeDirection(CubeFace::negative_z, 0.0, 0.0) == Dir{1.0, 1.0, -1.0}),
        "-Z top left corner is the direction (1, 1, -1): sc = -x = -1, tc = -y = -1");
}

// ------------------------------------------------------------------------------------------

// One face of a pure rearrangement fixture: the pixels of face f of cube c in an r8 N x N image
// are distinct bytes.
struct CubeShape {
  std::uint32_t face_size;
  std::uint32_t cubes;
};

ImageData numberedCube(const CubeShape &shape, PixelFormat format) {
  const std::uint32_t n = shape.face_size;
  const std::uint32_t cubes = shape.cubes;
  ImageData cube;
  cube.format = format;
  cube.interpretation = format == PixelFormat::rgba8 ? kSrgb : kLinear;
  cube.alpha = format == PixelFormat::rgba8 ? AlphaMode::straight : AlphaMode::none;
  cube.extent = {n, n, 1};
  cube.array_layers = cubes * 6;
  auto layout = terreate::unwrap(packedLayout(format, cube.extent, 1, cube.array_layers));
  cube.data.resize(layout.byte_size);
  cube.subresources = std::move(layout.subresources);
  const Bytes raw = noise(cube.data.size(), Seed{1234});
  for (std::size_t i = 0; i < cube.data.size(); ++i)
    cube.data[i] = static_cast<std::byte>(raw[i]);
  // Floats: make every value finite so that equality of bytes is also equality of values.
  if (isFloat(format))
    for (std::size_t i = 0; i < cube.data.size(); i += 4)
      cube.data[i + 3] = std::byte{0x3F};
  return cube;
}

void sameLevel0(const ImageData &a, const ImageData &b, const std::string &what) {
  bool same = a.array_layers == b.array_layers && a.extent == b.extent && a.format == b.format;
  for (std::uint32_t layer = 0; same && layer < a.array_layers; ++layer) {
    const auto x = a.bytes(0, layer);
    const auto y = b.bytes(0, layer);
    same = x && y && x->size() == y->size() && std::equal(x->begin(), x->end(), y->begin());
  }
  check(same, what);
}

void layouts() {
  // Hand-checked placement: N = 2, every face a constant f + 1 (+X 1, -X 2, +Y 3, -Y 4, +Z 5, -Z
  // 6).
  const auto cube = constantFaces(2);
  const auto cross = must(cubeToFaces(cube, CubeLayout::cross_horizontal), "cross h");
  check(cross.extent == ImageExtent{8, 6, 1} && cross.array_layers == 1 && cross.mip_levels == 1,
        "horizontal cross is 4N x 3N");
  check(
      level<std::uint8_t>(cross) == Bytes{0, 0, 3, 3, 0, 0, 0, 0, //
                                          0, 0, 3, 3, 0, 0, 0, 0, //
                                          2, 2, 5, 5, 1, 1, 6, 6, //
                                          2, 2, 5, 5, 1, 1, 6, 6, //
                                          0, 0, 4, 4, 0, 0, 0, 0, //
                                          0, 0, 4, 4, 0, 0, 0, 0},
      "horizontal cross: +Y above +Z, -X +Z +X -Z in the middle row, -Y below, unused cells zero");
  const auto vcross = must(cubeToFaces(cube, CubeLayout::cross_vertical), "cross v");
  check(vcross.extent == ImageExtent{6, 8, 1}, "vertical cross is 3N x 4N");
  check(level<std::uint8_t>(vcross) == Bytes{0, 0, 3, 3, 0, 0, //
                                             0, 0, 3, 3, 0, 0, //
                                             2, 2, 5, 5, 1, 1, //
                                             2, 2, 5, 5, 1, 1, //
                                             0, 0, 4, 4, 0, 0, //
                                             0, 0, 4, 4, 0, 0, //
                                             0, 0, 6, 6, 0, 0, //
                                             0, 0, 6, 6, 0, 0},
        "vertical cross: -Y then -Z below +Z");
  const auto hstrip = must(cubeToFaces(cube, CubeLayout::strip_horizontal), "strip h");
  check(hstrip.extent == ImageExtent{12, 2, 1} &&
            level<std::uint8_t>(hstrip) ==
                Bytes{1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6},
        "horizontal strip in layer order");
  const auto vstrip = must(cubeToFaces(cube, CubeLayout::strip_vertical), "strip v");
  check(vstrip.extent == ImageExtent{2, 12, 1} &&
            level<std::uint8_t>(vstrip) ==
                Bytes{1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 6, 6, 6, 6},
        "vertical strip in layer order");
  // The -Z face of the vertical cross is rotated by 180 degrees: face pixels 1 2 / 3 4 become 4 3 /
  // 2 1.
  Bytes face_bytes;
  for (std::uint8_t f = 0; f < 6; ++f) {
    if (f == 5) {
      face_bytes.insert(face_bytes.end(), {1, 2, 3, 4});
    } else {
      face_bytes.insert(face_bytes.end(), 4, static_cast<std::uint8_t>(10 + f));
    }
  }
  const auto numbered = make(PixelFormat::r8, kLinear, AlphaMode::none, {2, 2, 1}, face_bytes, 6);
  const auto rotated = must(cubeToFaces(numbered, CubeLayout::cross_vertical), "rotated");
  const auto rotated_bytes = level<std::uint8_t>(rotated);
  check(rotated_bytes.size() == 48 && rotated_bytes[6 * 6 + 2] == 4 &&
            rotated_bytes[6 * 6 + 3] == 3 && rotated_bytes[7 * 6 + 2] == 2 &&
            rotated_bytes[7 * 6 + 3] == 1,
        "the -Z cell of the vertical cross is rotated by 180 degrees");
  // The horizontal cross keeps -Z as it is.
  const auto unrotated =
      level<std::uint8_t>(must(cubeToFaces(numbered, CubeLayout::cross_horizontal), "h"));
  check(unrotated[2 * 8 + 6] == 1 && unrotated[2 * 8 + 7] == 2 && unrotated[3 * 8 + 6] == 3 &&
            unrotated[3 * 8 + 7] == 4,
        "the horizontal cross does not rotate -Z");

  // Byte-exact round trips: every layout, a cube array, three format families, a non-square N.
  const CubeLayout all_layouts[] = {CubeLayout::cross_horizontal, CubeLayout::cross_vertical,
                                    CubeLayout::strip_horizontal, CubeLayout::strip_vertical};
  const PixelFormat formats[] = {PixelFormat::rgba8, PixelFormat::rg16, PixelFormat::rgb8,
                                 PixelFormat::rgba32f};
  for (PixelFormat format : formats) {
    const auto source = numberedCube({5, 2}, format); // two cubes, 5 x 5 faces
    for (CubeLayout layout : all_layouts) {
      const auto image = must(cubeToFaces(source, layout), "round trip out");
      const bool counts = image.array_layers == 2 && image.mip_levels == 1;
      const auto back = must(facesToCube(image, layout), "round trip back");
      check(counts && back.array_layers == 12, "a cube array gives one layout image per cube");
      sameLevel0(source, back, "cube -> layout -> cube is byte exact");
      check(back.interpretation == source.interpretation && back.alpha == source.alpha &&
                back.format == source.format,
            "properties are carried over");
    }
  }
  // List form.
  const auto source = numberedCube({3, 2}, PixelFormat::rgba8);
  const auto list = must(cubeToFaces(source), "list");
  check(list.size() == 12 && list[0].array_layers == 1 && list[7].extent == ImageExtent{3, 3, 1},
        "twelve single-layer faces");
  sameLevel0(source, must(facesToCube(std::span<const ImageData>(list)), "from list"),
             "cube -> faces -> cube is byte exact");
  check(level<std::uint8_t>(list[7]) == level<std::uint8_t>(source, 0, 7),
        "list[6c + f] is layer 6c + f");

  // Padded pitch input: a 6 x 1 strip of 2 x 2 faces... as 12 x 2 with a padded row pitch.
  ImageData padded;
  padded.format = PixelFormat::r8;
  padded.interpretation = kLinear;
  padded.extent = {12, 2, 1};
  padded.data.assign(32, std::byte{0xEE});
  for (std::size_t y = 0; y < 2; ++y)
    for (std::size_t x = 0; x < 12; ++x)
      padded.data[y * 16 + x] = static_cast<std::byte>(x / 2 + 1);
  padded.subresources = {ImageSubresource{0, 0, 0, 16, 32}};
  check(validate(padded).has_value(), "padded strip fixture validates");
  const auto from_padded = must(facesToCube(padded, CubeLayout::strip_horizontal), "padded");
  sameLevel0(from_padded, constantFaces(2), "padding is skipped when rearranging");
  check(from_padded.subresources[0].row_pitch == 2, "the result is tight");

  // Mips of a layout image are dropped; properties are kept.
  ImageData mipped =
      make(PixelFormat::r8, kLinear, AlphaMode::none, {6, 1, 1}, Bytes{1, 2, 3, 4, 5, 6});
  mipped.custom.push_back({"k", std::string("v")});
  const auto one = must(facesToCube(mipped, CubeLayout::strip_horizontal), "1x1 faces");
  check(one.extent == ImageExtent{1, 1, 1} && one.array_layers == 6 &&
            one.custom == mipped.custom && level<std::uint8_t>(one, 0, 4) == Bytes{5},
        "1 x 1 faces, custom entries kept");
}

// The same single-level image with padded rows (7 bytes) and a gap before every layer.
ImageData padded(const ImageData &in) {
  ImageData out = in;
  out.data.clear();
  out.subresources.clear();
  const std::size_t pitch = static_cast<std::size_t>(in.extent.width) * byteSize(in.format) + 7;
  for (std::uint32_t layer = 0; layer < in.array_layers; ++layer) {
    const std::size_t offset = out.data.size() + 5;
    out.data.resize(offset + pitch * in.extent.height, std::byte{0xEE});
    const auto tight = in.bytes(0, layer);
    const std::size_t row = static_cast<std::size_t>(in.extent.width) * byteSize(in.format);
    for (std::size_t y = 0; y < in.extent.height; ++y)
      std::memcpy(out.data.data() + offset + y * pitch, tight->data() + y * row, row);
    out.subresources.push_back({0, layer, offset, pitch, pitch * in.extent.height});
  }
  return out;
}

void paddedInputs() {
  const auto cube = numberedCube({6, 2}, PixelFormat::rgba8);
  const auto padded_cube = padded(cube);
  check(validate(padded_cube).has_value(), "padded cube fixture validates");
  for (CubeLayout layout :
       {CubeLayout::cross_horizontal, CubeLayout::cross_vertical, CubeLayout::strip_vertical}) {
    const auto a = must(cubeToFaces(cube, layout), "tight");
    const auto b = must(cubeToFaces(padded_cube, layout), "padded");
    check(a.data == b.data, "cubeToFaces ignores padding (also the rotated -Z cell)");
    check(must(facesToCube(padded(a), layout), "padded back").data == cube.data,
          "facesToCube reads a padded layout image with several layers");
  }
  check(must(cubeToFaces(padded_cube), "list").size() == 12, "list of a padded cube");
  const auto fcube = numberedCube({6, 2}, PixelFormat::rgba32f);
  for (ResizeFilter filter : {ResizeFilter::triangle, ResizeFilter::lanczos3}) {
    const auto a = must(cubeToEquirectangular(fcube, toEquirect({16, 8, 1}, filter)), "tight pano");
    const auto b =
        must(cubeToEquirectangular(padded(fcube), toEquirect({16, 8, 1}, filter)), "padded pano");
    check(a.data == b.data, "cubeToEquirectangular ignores padding");
  }
  const auto pano = make(PixelFormat::rgba8, kSrgb, AlphaMode::straight, {16, 8, 1},
                         noise(std::size_t{16} * 8 * 4, Seed{3}), 1);
  const auto a = must(equirectangularToCube(pano, toCube(5, ResizeFilter::catmull_rom)), "tight");
  const auto b =
      must(equirectangularToCube(padded(pano), toCube(5, ResizeFilter::catmull_rom)), "padded");
  check(a.data == b.data, "equirectangularToCube ignores padding");
}

void layoutErrors() {
  const auto cube = constantFaces(2);
  // An extent that is no cross.
  const auto wide = make(PixelFormat::r8, kLinear, AlphaMode::none, {9, 6, 1}, Bytes(54));
  check(
      hasError(facesToCube(wide, CubeLayout::cross_horizontal), ImageProcessError::invalid_layout),
      "9 x 6 is no horizontal cross");
  const auto skew = make(PixelFormat::r8, kLinear, AlphaMode::none, {8, 3, 1}, Bytes(24));
  check(
      hasError(facesToCube(skew, CubeLayout::cross_horizontal), ImageProcessError::invalid_layout),
      "8 x 3: cells are not square");
  const auto strip = make(PixelFormat::r8, kLinear, AlphaMode::none, {12, 2, 1}, Bytes(24));
  check(hasError(facesToCube(strip, CubeLayout::strip_vertical), ImageProcessError::invalid_layout),
        "a horizontal strip is no vertical strip");
  CubeLayout bogus = CubeLayout::cross_horizontal;
  const std::uint8_t raw = 200;
  std::memcpy(&bogus, &raw, sizeof bogus);
  check(hasError(facesToCube(strip, bogus), ImageProcessError::invalid_layout) &&
            hasError(cubeToFaces(cube, bogus), ImageProcessError::invalid_layout),
        "an unknown layout is invalid_layout");
  // Cube shape errors.
  const auto five = make(PixelFormat::r8, kLinear, AlphaMode::none, {2, 2, 1}, Bytes(20), 5);
  check(hasError(cubeToFaces(five, CubeLayout::cross_horizontal),
                 ImageProcessError::invalid_cube_layers) &&
            hasError(cubeToFaces(five), ImageProcessError::invalid_cube_layers) &&
            hasError(cubeToEquirectangular(
                         five, {.width = 4, .height = 2, .filter = ResizeFilter::nearest}),
                     ImageProcessError::invalid_cube_layers),
        "5 layers are no cube");
  const auto flat = make(PixelFormat::r8, kLinear, AlphaMode::none, {2, 3, 1}, Bytes(36), 6);
  check(hasError(cubeToFaces(flat, CubeLayout::strip_horizontal),
                 ImageProcessError::cube_not_square) &&
            hasError(cubeToFaces(flat), ImageProcessError::cube_not_square),
        "non-square faces are cube_not_square");
  ImageData volume = make(PixelFormat::r8, kLinear, AlphaMode::none, {2, 2, 2}, Bytes(8));
  check(hasError(cubeToFaces(volume, CubeLayout::strip_horizontal),
                 ImageProcessError::unsupported_volume) &&
            hasError(facesToCube(volume, CubeLayout::strip_horizontal),
                     ImageProcessError::unsupported_volume),
        "3D images are unsupported_volume");
  ImageData broken = cube;
  broken.data.clear();
  check(hasError(cubeToFaces(broken, CubeLayout::strip_horizontal),
                 ImageDataError::data_out_of_bounds) &&
            hasError(facesToCube(broken, CubeLayout::strip_horizontal),
                     ImageDataError::data_out_of_bounds),
        "an invalid input is its ImageDataError");
  // Lists.
  auto faces = must(cubeToFaces(cube), "faces");
  check(hasError(facesToCube(std::span<const ImageData>(faces.data(), 5)),
                 ImageProcessError::invalid_cube_layers) &&
            hasError(facesToCube(std::span<const ImageData>()),
                     ImageProcessError::invalid_cube_layers),
        "a list of 5 or 0 faces is invalid_cube_layers");
  auto mismatched = faces;
  mismatched[3].format = PixelFormat::r16;
  mismatched[3].data.resize(8);
  mismatched[3].subresources =
      terreate::unwrap(packedLayout(PixelFormat::r16, {2, 2, 1}, 1, 1)).subresources;
  check(hasError(facesToCube(std::span<const ImageData>(mismatched)),
                 ImageProcessError::face_mismatch),
        "faces of different formats are face_mismatch");
  mismatched = faces;
  mismatched[2].interpretation = kSrgb;
  check(hasError(facesToCube(std::span<const ImageData>(mismatched)),
                 ImageProcessError::face_mismatch),
        "faces of different interpretations are face_mismatch");
  mismatched = faces;
  mismatched[0] = make(PixelFormat::r8, kLinear, AlphaMode::none, {3, 3, 1}, Bytes(9));
  check(hasError(facesToCube(std::span<const ImageData>(mismatched)),
                 ImageProcessError::face_mismatch),
        "faces of different sizes are face_mismatch");
  mismatched = faces;
  mismatched[1] = make(PixelFormat::r8, kLinear, AlphaMode::none, {2, 2, 1}, Bytes(8), 2);
  check(hasError(facesToCube(std::span<const ImageData>(mismatched)),
                 ImageProcessError::face_mismatch),
        "a face with two layers is face_mismatch");
  mismatched = faces;
  mismatched[0] = make(PixelFormat::r8, kLinear, AlphaMode::none, {2, 3, 1}, Bytes(6));
  check(hasError(facesToCube(std::span<const ImageData>(mismatched)),
                 ImageProcessError::cube_not_square),
        "non-square faces are cube_not_square");
  const auto code = make_error_code(ImageProcessError::face_mismatch);
  check(std::string(code.category().name()) == "terreate.asset.image_process" &&
            !code.message().empty(),
        "the category is named");
  for (auto e : {ImageProcessError::invalid_cube_layers, ImageProcessError::cube_not_square,
                 ImageProcessError::invalid_layout, ImageProcessError::face_mismatch})
    check(make_error_code(e).message() != "unknown image processing error",
          "cube errors have messages");
}

// ------------------------------------------------------------------------------------------

void equirectMapping() {
  // Cube -> panorama, nearest, every face a constant (+X 1, -X 2, +Y 3, -Y 4, +Z 5, -Z 6). W = 8,
  // H = 3. Row 1 is the equator (b = 0): lambda = pi * (2x - 7) / 8 = -157.5, -112.5, -67.5, -22.5,
  // 22.5, 67.5, 112.5, 157.5 degrees; the face of (sin l, 0, cos l) is -Z, -X, -X, +Z, +Z, +X, +X,
  // -Z. Rows 0 and 2 are at +-60 degrees latitude: |y| = .866 beats .5: +Y and -Y everywhere.
  const auto out = must(
      cubeToEquirectangular(constantFaces(4), toEquirect({8, 3, 1}, ResizeFilter::nearest)), "map");
  check(out.extent == ImageExtent{8, 3, 1} && out.array_layers == 1 && out.mip_levels == 1,
        "the panorama has the requested size and one layer");
  check(level<std::uint8_t>(out) ==
            Bytes{3, 3, 3, 3, 3, 3, 3, 3, 6, 2, 2, 5, 5, 1, 1, 6, 4, 4, 4, 4, 4, 4, 4, 4},
        "panorama of constant faces: centre +Z, right +X, left -X, edges -Z, top +Y, bottom -Y");

  // Panorama -> cube, N = 1, nearest, 7 x 3 image whose pixel value is y * 7 + x. The one pixel
  // of every face looks along its axis. +Z: lambda 0, phi 0: u 1/2, v 1/2: p = 3, q = 1: (3, 1)
  // = 10. +X: u = 3/4: p = 4.75: floor(5.25) = 5: (5, 1) = 12. -X: u = 1/4: p = 1.25: (1, 1) = 8.
  // -Z: u = 1: p = 6.5: floor(7.0) = 7 wraps to 0: (0, 1) = 7. +Y: phi = 90: q = -0.5: row 0, u =
  // 1/2: (3, 0) = 3. -Y: q = 2.5: floor(3.0) = 3 clamps to 2: (3, 2) = 17.
  Bytes pano(21);
  for (std::size_t i = 0; i < pano.size(); ++i)
    pano[i] = static_cast<std::uint8_t>(i);
  const auto image = make(PixelFormat::r8, kLinear, AlphaMode::none, {7, 3, 1}, pano);
  const auto cube = must(equirectangularToCube(image, toCube(1, ResizeFilter::nearest)), "cube");
  check(cube.extent == ImageExtent{1, 1, 1} && cube.array_layers == 6 && cube.mip_levels == 1 &&
            cube.format == image.format,
        "six 1 x 1 faces");
  const Bytes expected{12, 8, 3, 17, 10, 7}; // +X -X +Y -Y +Z -Z
  for (std::uint32_t face = 0; face < 6; ++face)
    check(level<std::uint8_t>(cube, 0, face) == Bytes{expected[face]},
          "face " + std::to_string(face) + " of the 7 x 3 panorama");

  // Bilinear at non-grid positions, W = 4, H = 2, float, values [1 2 3 40 / 5 6 7 80], N = 1.
  // +Z: p = 1.5, q = 0.5: the mean of (1,0) (2,0) (1,1) (2,1) = (2 + 3 + 6 + 7) / 4 = 4.5.
  // -Z: lambda = pi: p = 3.5: x taps 3 and 4 -> 0 (wrap): (40 + 1 + 80 + 5) / 4 = 31.5.
  // +Y: q = -0.5: both y taps clamp to row 0: (2 + 3) / 2 = 2.5. -Y: q = 1.5: row 1: (6 + 7) / 2
  // = 6.5. +X: lambda = pi / 2: p = 0.75 * 4 - 0.5 = 2.5: x taps 2, 3: (3 + 40 + 7 + 80) / 4
  // = 32.5. -X: p = 0.5: x taps 0, 1: (1 + 2 + 5 + 6) / 4 = 3.5.
  const auto fl =
      make(PixelFormat::r32f, kLinear, AlphaMode::none, {4, 2, 1}, F32{1, 2, 3, 40, 5, 6, 7, 80});
  const auto bilinear =
      must(equirectangularToCube(fl, toCube(1, ResizeFilter::triangle)), "bilinear");
  const F32 expected_values{32.5F, 3.5F, 2.5F, 6.5F, 4.5F, 31.5F};
  bool same = true;
  for (std::uint32_t face = 0; face < 6; ++face)
    same = same && level<float>(bilinear, 0, face) == F32{expected_values[face]};
  check(same, "bilinear sampling with wrap-around in longitude and clamping at the poles");

  // Libm oracle for N = 2, 8 x 4 panorama, nearest, away from ties.
  std::vector<std::uint8_t> values(32);
  for (std::size_t i = 0; i < values.size(); ++i)
    values[i] = static_cast<std::uint8_t>(i + 1);
  const auto pano2 = make(PixelFormat::r8, kLinear, AlphaMode::none, {8, 4, 1}, values);
  const auto cube2 = must(equirectangularToCube(pano2, toCube(3, ResizeFilter::nearest)), "cube 3");
  bool oracle = true;
  for (std::uint32_t face = 0; face < 6; ++face) {
    const auto pixels = level<std::uint8_t>(cube2, 0, face);
    for (std::uint32_t y = 0; y < 3; ++y) {
      for (std::uint32_t x = 0; x < 3; ++x) {
        const Dir d = cubeDirection(kAllFaces[face], (x + 0.5) / 3.0, (y + 0.5) / 3.0);
        const double lambda = std::atan2(d[0], d[2]);
        const double phi = std::atan2(d[1], std::hypot(d[0], d[2]));
        const double p = (lambda / (2 * kPi) + 0.5) * 8 - 0.5;
        const double q = (0.5 - phi / kPi) * 4 - 0.5;
        const double fp = p + 0.5 - std::floor(p + 0.5);
        const double fq = q + 0.5 - std::floor(q + 0.5);
        if (fp < 1e-9 || fp > 1.0 - 1e-9 || fq < 1e-9 || fq > 1.0 - 1e-9)
          continue; // a tie between two pixels: either is right
        const std::int64_t ix = ((static_cast<std::int64_t>(std::floor(p + 0.5)) % 8) + 8) % 8;
        const std::int64_t iy =
            std::clamp<std::int64_t>(static_cast<std::int64_t>(std::floor(q + 0.5)), 0, 3);
        oracle = oracle && pixels[y * 3 + x] == values[static_cast<std::size_t>(iy * 8 + ix)];
      }
    }
  }
  check(oracle, "equirectangularToCube (nearest) matches an atan2 oracle");
}

// Smooth data: four channels of the unit direction, sampled at the pixel centres of a cube.
ImageData smoothCube(std::uint32_t n) {
  F32 values;
  for (CubeFace face : kAllFaces) {
    for (std::uint32_t y = 0; y < n; ++y) {
      for (std::uint32_t x = 0; x < n; ++x) {
        const Dir d = cubeDirection(face, (x + 0.5) / n, (y + 0.5) / n);
        const double len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
        const double nx = d[0] / len;
        const double ny = d[1] / len;
        const double nz = d[2] / len;
        values.push_back(static_cast<float>(nx));
        values.push_back(static_cast<float>(ny));
        values.push_back(static_cast<float>(nz));
        values.push_back(static_cast<float>(0.5 + 0.5 * nx * nz));
      }
    }
  }
  return make(PixelFormat::rgba32f, kLinear, AlphaMode::none, {n, n, 1}, values, 6);
}

// The largest difference between a panorama and the smooth function of its pixel directions.
double smoothError(const ImageData &pano) {
  const auto values = level<float>(pano);
  const std::uint32_t w = pano.extent.width;
  const std::uint32_t h = pano.extent.height;
  double worst = 0.0;
  for (std::uint32_t y = 0; y < h; ++y) {
    for (std::uint32_t x = 0; x < w; ++x) {
      const double lambda = kPi * (2.0 * x + 1.0 - w) / w;
      const double phi = kPi * (h - 2.0 * y - 1.0) / (2.0 * h);
      const double nx = std::sin(lambda) * std::cos(phi);
      const double ny = std::sin(phi);
      const double nz = std::cos(lambda) * std::cos(phi);
      const std::size_t at = (static_cast<std::size_t>(y) * w + x) * 4;
      worst = std::max({worst, std::fabs(values[at] - nx), std::fabs(values[at + 1] - ny),
                        std::fabs(values[at + 2] - nz),
                        std::fabs(values[at + 3] - (0.5 + 0.5 * nx * nz))});
    }
  }
  return worst;
}

void seams() {
  // A smooth function on the sphere sampled into the faces comes back smooth, also at all edges
  // and corners: with a wrong neighbour mapping the error at a seam is of the size of the data
  // (about 1), not of the interpolation (measured below). N = 32.
  const auto smooth = smoothCube(32);
  const double bounds[] = {0.0, 0.0, 0.008, 0.006, 0.007, 0.006}; // per filter, measured below
  std::string measured;
  for (std::size_t i = 2; i < 6; ++i) {
    const auto pano =
        must(cubeToEquirectangular(smooth, toEquirect({256, 128, 1}, kFilters[i])), "smooth");
    const double error = smoothError(pano);
    measured += std::string(filterName(kFilters[i])) + "=" + std::to_string(error) + " ";
    check(error < bounds[i], std::string("smooth cube -> panorama error of ") +
                                 filterName(kFilters[i]) + ": " + std::to_string(error));
  }
  std::printf("%s: smooth cube -> panorama max error: %s\n", test_name, measured.c_str());

  // Seam continuity with data that is NOT continuous: every face has its own offset and its own
  // gradient, so a sampler that clamped to the face edge would jump by the offset difference
  // (at least 0.2) between two output pixels on either side of an edge. A sampler that reads the
  // neighbouring face moves smoothly. For each of the 12 edges the largest step between adjacent
  // output pixels that lie on the two faces of the edge is measured.
  const std::uint32_t n = 32;
  F32 values;
  const double offset[] = {0.0, 0.2, 0.4, 0.6, 0.8, 1.0};
  const double gx[] = {0.02, -0.02, 0.01, -0.01, 0.02, -0.02};
  const double gy[] = {-0.02, 0.01, 0.02, -0.01, -0.02, 0.02};
  for (std::size_t face = 0; face < 6; ++face)
    for (std::uint32_t y = 0; y < n; ++y)
      for (std::uint32_t x = 0; x < n; ++x)
        values.push_back(static_cast<float>(offset[face] + gx[face] * x / n + gy[face] * y / n));
  const auto steps = make(PixelFormat::r32f, kLinear, AlphaMode::none, {n, n, 1}, values, 6);
  const std::uint32_t w = 1536;
  const std::uint32_t h = 768;
  struct Where {
    int face = -1;
    bool near_vertex = false; // within 4 texels of a cube corner in both face coordinates
  };
  const auto whereIs = [&](std::uint32_t x, std::uint32_t y) {
    const double lambda = kPi * (2.0 * x + 1.0 - w) / w;
    const double phi = kPi * (h - 2.0 * y - 1.0) / (2.0 * h);
    const auto c = cubeFaceCoordinate(std::sin(lambda) * std::cos(phi), std::sin(phi),
                                      std::cos(lambda) * std::cos(phi));
    Where where;
    if (c) {
      where.face = static_cast<int>(c->face);
      const double edge = 1.0 - 2.0 * 4.0 / n;
      where.near_vertex = std::fabs(2.0 * c->u - 1.0) > edge && std::fabs(2.0 * c->v - 1.0) > edge;
    }
    return where;
  };
  std::vector<Where> places(static_cast<std::size_t>(w) * h);
  for (std::uint32_t y = 0; y < h; ++y)
    for (std::uint32_t x = 0; x < w; ++x)
      places[static_cast<std::size_t>(y) * w + x] = whereIs(x, y);
  for (std::size_t i = 2; i < 6; ++i) {
    const auto pano =
        must(cubeToEquirectangular(steps, toEquirect({w, h, 1}, kFilters[i])), "steps");
    const auto pixels = level<float>(pano);
    std::map<std::pair<int, int>, double> far_edges;
    double near_edges = 0.0;
    const auto visit = [&](std::size_t from, std::size_t to) {
      const Where &a = places[from];
      const Where &b = places[to];
      const double step =
          std::fabs(static_cast<double>(pixels[from]) - static_cast<double>(pixels[to]));
      const bool near_vertex = a.near_vertex || b.near_vertex;
      if (near_vertex) {
        near_edges = std::max(near_edges, step);
      } else if (a.face != b.face) {
        // The step as a fraction of the jump of the data across this edge.
        const double jump = std::fabs(offset[a.face] - offset[b.face]);
        double &entry = far_edges[{std::min(a.face, b.face), std::max(a.face, b.face)}];
        entry = std::max(entry, step / jump);
      }
    };
    for (std::uint32_t y = 0; y < h; ++y)
      for (std::uint32_t x = 0; x < w; ++x) {
        const std::size_t at = static_cast<std::size_t>(y) * w + x;
        visit(at, static_cast<std::size_t>(y) * w + (x + 1) % w);
        if (y + 1 < h)
          visit(at, at + w);
      }
    double largest = 0.0;
    for (const auto &entry : far_edges)
      largest = std::max(largest, entry.second);
    check(far_edges.size() == 12, std::string("all 12 edges are crossed away from the corners (") +
                                      std::to_string(far_edges.size()) +
                                      "): " + filterName(kFilters[i]));
    check(largest < 0.25,
          std::string("seam step of ") + filterName(kFilters[i]) + " is " +
              std::to_string(largest) +
              " away from the corners of the jump (a face-edge clamp would be 1 or more)");
    check(near_edges < 0.3, std::string("near a corner the step of ") + filterName(kFilters[i]) +
                                " is " + std::to_string(near_edges));
    std::printf("%s: seam step %s: largest step %.5f of the jump away from the corners, %.5f of "
                "the data range within 4 texels of a corner\n",
                test_name, filterName(kFilters[i]), largest, near_edges);
  }
}

void neighbourTaps() {
  // Hand-computed use of the neighbour table. N = 2 cube whose texels are all different; the
  // panorama pixel (2, 0) of a 4 x 1 panorama is at lambda = 45 degrees, phi = 0: the direction
  // (sin 45, 0, cos 45) is the tie +X / +Z, which selects +X, at its left edge (u = 0), v = 1/2,
  // so p = -0.5, q = 0.5. Bilinear: x taps -1, 0; y taps 0, 1; all weights 1/2. The tap x = -1 is
  // across the left edge of +X: the texel (N-1, y) of +Z. Result: the mean of +Z(1,0), +Z(1,1),
  // +X(0,0), +X(0,1).
  F32 values(std::size_t{6} * 4);
  for (std::size_t i = 0; i < values.size(); ++i)
    values[i] = static_cast<float>((i + 1) * (i + 1)); // distinct, so no mix-up cancels
  const auto cube = make(PixelFormat::r32f, kLinear, AlphaMode::none, {2, 2, 1}, values, 6);
  const auto pano =
      must(cubeToEquirectangular(cube, toEquirect({4, 1, 1}, ResizeFilter::triangle)), "taps");
  const auto out = level<float>(pano);
  const auto face_texel = [&](std::size_t face, std::size_t x, std::size_t y) {
    return values[face * 4 + y * 2 + x];
  };
  const float expected = 0.25F * (face_texel(4, 1, 0) + face_texel(4, 1, 1) + face_texel(0, 0, 0) +
                                  face_texel(0, 0, 1));
  check(out.size() == 4 && std::fabs(out[2] - expected) < 1e-3F * expected,
        "the tap across the +X left edge reads the +Z right column (expected " +
            std::to_string(expected) + ", got " + std::to_string(out.size() == 4 ? out[2] : -1.0F) +
            ")");
  // The same position approached from the +Z side: pixel (1, 0) is lambda = -45 degrees... that is
  // the tie -X / +Z: it selects -X (x preferred): taps across the -X right edge read +Z's left
  // column: the mean of -X(1,0), -X(1,1), +Z(0,0), +Z(0,1)? Reading across the right edge of -X
  // gives the texel (0, y) of +Z.
  const float expected_left = 0.25F * (face_texel(1, 1, 0) + face_texel(1, 1, 1) +
                                       face_texel(4, 0, 0) + face_texel(4, 0, 1));
  // Pixel (1, 0): lambda = pi * (2 - 4 + 1... a = (2 * 1 + 1 - 4) / 4 = -0.25: lambda = -45
  // degrees.
  check(std::fabs(out[1] - expected_left) < 1e-3F * expected_left,
        "the tap across the -X right edge reads the +Z left column (expected " +
            std::to_string(expected_left) + ", got " + std::to_string(out[1]) + ")");
}

void roundTrips() {
  // A smooth panorama -> cube -> panorama, with the error measured and bounded.
  const std::uint32_t w = 128;
  const std::uint32_t h = 64;
  F32 values(static_cast<std::size_t>(w) * h * 4);
  for (std::uint32_t y = 0; y < h; ++y) {
    for (std::uint32_t x = 0; x < w; ++x) {
      const double lambda = kPi * (2.0 * x + 1.0 - w) / w;
      const double phi = kPi * (h - 2.0 * y - 1.0) / (2.0 * h);
      const double nx = std::sin(lambda) * std::cos(phi);
      const double ny = std::sin(phi);
      const double nz = std::cos(lambda) * std::cos(phi);
      const std::size_t at = (static_cast<std::size_t>(y) * w + x) * 4;
      values[at] = static_cast<float>(nx);
      values[at + 1] = static_cast<float>(ny);
      values[at + 2] = static_cast<float>(nz);
      values[at + 3] = static_cast<float>(0.5 + 0.5 * nx * nz);
    }
  }
  const auto pano = make(PixelFormat::rgba32f, kLinear, AlphaMode::none, {w, h, 1}, values);
  const struct {
    ResizeFilter filter;
    double bound;
  } cases[] = {{ResizeFilter::triangle, 0.02},
               {ResizeFilter::catmull_rom, 0.01},
               {ResizeFilter::lanczos3, 0.01}};
  for (const auto &c : cases) {
    const auto cube = must(equirectangularToCube(pano, toCube(64, c.filter)), "round trip cube");
    const auto back =
        must(cubeToEquirectangular(cube, toEquirect({w, h, 1}, c.filter)), "round trip back");
    const double error = smoothError(back);
    std::printf("%s: round trip %s: max error %.6f\n", test_name, filterName(c.filter), error);
    check(error < c.bound, std::string("panorama -> cube -> panorama error of ") +
                               filterName(c.filter) + " is " + std::to_string(error) + " (bound " +
                               std::to_string(c.bound) + ")");
  }
  // Nearest keeps the data range exactly: no new values appear (an 8-bit panorama).
  const auto grey =
      make(PixelFormat::r8, kLinear, AlphaMode::none, {16, 8, 1}, noise(128, Seed{9}));
  const auto cube =
      must(equirectangularToCube(grey, toCube(8, ResizeFilter::nearest)), "nearest cube");
  std::vector<bool> present(256, false);
  for (std::uint8_t v : level<std::uint8_t>(grey))
    present[v] = true;
  bool subset = true;
  for (std::uint32_t layer = 0; layer < 6; ++layer)
    for (std::uint8_t v : level<std::uint8_t>(cube, 0, layer))
      subset = subset && present[v];
  check(subset, "nearest sampling only produces source values");
}

void sampleOptions() {
  // Cube arrays: each cube on its own, layer order kept.
  const auto two = constantFaces(4, 2);
  const auto pano2 =
      must(cubeToEquirectangular(two, toEquirect({8, 4, 1}, ResizeFilter::triangle)), "two cubes");
  check(pano2.array_layers == 2, "a cube array gives one panorama per cube");
  Bytes first(96);
  std::memcpy(first.data(), two.data.data(), 96);
  const auto single = make(PixelFormat::r8, kLinear, AlphaMode::none, {4, 4, 1}, first, 6);
  const auto pano1 = must(
      cubeToEquirectangular(single, toEquirect({8, 4, 1}, ResizeFilter::triangle)), "one cube");
  check(level<std::uint8_t>(pano2, 0, 0) == level<std::uint8_t>(pano1),
        "cube 0 of the array equals the single cube");
  // Panorama layers: layer c gives cube c (layers 6c..6c+5).
  const auto layered = make(PixelFormat::r8, kLinear, AlphaMode::none, {4, 2, 1},
                            Bytes{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16}, 2);
  const auto cubes =
      must(equirectangularToCube(layered, toCube(2, ResizeFilter::nearest)), "layered");
  const auto cube_a = must(equirectangularToCube(make(PixelFormat::r8, kLinear, AlphaMode::none,
                                                      {4, 2, 1}, Bytes{1, 2, 3, 4, 5, 6, 7, 8}),
                                                 toCube(2, ResizeFilter::nearest)),
                           "a");
  const auto cube_b =
      must(equirectangularToCube(make(PixelFormat::r8, kLinear, AlphaMode::none, {4, 2, 1},
                                      Bytes{9, 10, 11, 12, 13, 14, 15, 16}),
                                 toCube(2, ResizeFilter::nearest)),
           "b");
  bool same = cubes.array_layers == 12;
  for (std::uint32_t f = 0; f < 6; ++f)
    same = same && level<std::uint8_t>(cubes, 0, f) == level<std::uint8_t>(cube_a, 0, f) &&
           level<std::uint8_t>(cubes, 0, 6 + f) == level<std::uint8_t>(cube_b, 0, f);
  check(same, "panorama layer c gives cube c");

  // Colour handling as in resize: a constant sRGB straight-alpha panorama stays constant (decode
  // and encode round trip), for every filter and in both directions; the metadata is kept.
  Bytes constant;
  for (int i = 0; i < 8 * 4; ++i)
    constant.insert(constant.end(), {200, 100, 50, 128});
  const auto srgb = make(PixelFormat::rgba8, kSrgb, AlphaMode::straight, {8, 4, 1}, constant);
  for (ResizeFilter filter : kFilters) {
    const auto cube = must(equirectangularToCube(srgb, toCube(4, filter)), "srgb cube");
    const auto back = must(cubeToEquirectangular(cube, toEquirect({8, 4, 1}, filter)), "srgb back");
    bool all_same = cube.interpretation == kSrgb && cube.alpha == AlphaMode::straight &&
                    back.interpretation == kSrgb && back.alpha == AlphaMode::straight;
    for (std::uint32_t f = 0; f < 6; ++f)
      for (std::size_t i = 0; i < std::size_t{4} * 4; ++i)
        all_same = all_same && std::equal(constant.begin(), constant.begin() + 4,
                                          level<std::uint8_t>(cube, 0, f).begin() +
                                              static_cast<std::ptrdiff_t>(i * 4));
    all_same = all_same && level<std::uint8_t>(back) == constant;
    check(all_same,
          std::string("a constant sRGB straight image stays constant: ") + filterName(filter));
  }
  // Linear light: a two-colour sRGB panorama blends in linear light with a smooth filter.
  const auto two_tone = make(PixelFormat::r8, kSrgb, AlphaMode::none, {2, 1, 1}, Bytes{0, 255});
  const auto blended =
      must(equirectangularToCube(two_tone, toCube(1, ResizeFilter::triangle)), "blend");
  // +X: lambda = 90 degrees: u = 3/4: p = 1.0: exactly the second pixel; +Z: p = 0.5: half and half
  // in linear light: encode(0.5) = 188.
  check(level<std::uint8_t>(blended, 0, 4) == Bytes{188} &&
            level<std::uint8_t>(blended, 0, 0) == Bytes{255},
        "sRGB blends in linear light (188), exact positions keep the code (255)");
  EquirectToCubeOptions stored = toCube(1, ResizeFilter::triangle);
  stored.filter_in_stored_space = true;
  check(level<std::uint8_t>(must(equirectangularToCube(two_tone, stored), "stored"), 0, 4) ==
            Bytes{128},
        "filter_in_stored_space blends the codes (128)");

  // Floats are not clamped (HDR) and overshoot of cubic filters stays.
  const auto hdr = make(PixelFormat::r32f, kLinear, AlphaMode::none, {8, 1, 1},
                        F32{0, 0, 0, 0, 100, 100, 100, 100});
  const auto hdr_cube =
      must(equirectangularToCube(hdr, toCube(8, ResizeFilter::catmull_rom)), "hdr");
  float lowest = 0.0F;
  float highest = 0.0F;
  for (std::uint32_t f = 0; f < 6; ++f)
    for (float v : level<float>(hdr_cube, 0, f)) {
      lowest = std::min(lowest, v);
      highest = std::max(highest, v);
    }
  check(lowest < 0.0F && highest > 100.0F, "float results are not clamped (overshoot kept)");
  // NaN and infinity: nearest copies them to the pixels that map to them and nowhere else.
  const float nan = std::numeric_limits<float>::quiet_NaN();
  const float inf = std::numeric_limits<float>::infinity();
  const auto odd = make(PixelFormat::r32f, kLinear, AlphaMode::none, {7, 3, 1},
                        F32{1, 1, 1, 1, 1, 1, 1, 1, 1, 1, nan, 1, 1, 1, 1, 1, 1, inf, 1, 1, 1});
  const auto special =
      must(equirectangularToCube(odd, toCube(1, ResizeFilter::nearest)), "special");
  // Pixel (3, 1) is +Z (index 4 -> value of (3,1) = 1); the NaN is at (3, 1)? index 10 is (3, 1):
  check(std::isnan(level<float>(special, 0, 4)[0]) && level<float>(special, 0, 0)[0] == 1.0F &&
            std::isinf(level<float>(special, 0, 3)[0]),
        "nearest copies NaN (+Z centre) and infinity (-Y pole pixel) only where they map");
}

void optionErrors() {
  const auto cube = constantFaces(2);
  const auto pano = make(PixelFormat::r8, kLinear, AlphaMode::none, {4, 2, 1}, Bytes(8));
  check(hasError(cubeToEquirectangular(cube, {.width = 4, .height = 2}),
                 ImageProcessError::filter_not_selected) &&
            hasError(equirectangularToCube(pano, {.face_size = 2}),
                     ImageProcessError::filter_not_selected),
        "the filter is required");
  check(hasError(cubeToEquirectangular(cube, {.filter = ResizeFilter::box}),
                 ImageProcessError::invalid_extent) &&
            hasError(equirectangularToCube(pano, {.filter = ResizeFilter::box}),
                     ImageProcessError::invalid_extent) &&
            hasError(cubeToEquirectangular(cube, {.width = 4, .filter = ResizeFilter::box}),
                     ImageProcessError::invalid_extent),
        "an unset size is invalid_extent");
  ResizeFilter bogus = ResizeFilter::box;
  const std::uint8_t raw = 200;
  std::memcpy(&bogus, &raw, sizeof bogus);
  check(hasError(cubeToEquirectangular(cube, toEquirect({4, 2, 1}, bogus)),
                 ImageProcessError::invalid_filter) &&
            hasError(equirectangularToCube(pano, toCube(2, bogus)),
                     ImageProcessError::invalid_filter),
        "an unknown filter is invalid_filter");
  // Limits, before allocation.
  check(hasError(equirectangularToCube(pano, toCube(20000, ResizeFilter::nearest)),
                 DecodeError::dimension_exceeded) &&
            hasError(cubeToEquirectangular(cube, toEquirect({20000, 2, 1}, ResizeFilter::nearest)),
                     DecodeError::dimension_exceeded),
        "a dimension above the limit is dimension_exceeded");
  check(hasError(equirectangularToCube(pano, toCube(10000, ResizeFilter::nearest)),
                 DecodeError::pixel_count_exceeded) &&
            hasError(
                cubeToEquirectangular(cube, toEquirect({10000, 10000, 1}, ResizeFilter::nearest)),
                DecodeError::pixel_count_exceeded),
        "a pixel count above the limit is pixel_count_exceeded");
  auto raised = toEquirect({10, 10, 1}, ResizeFilter::nearest);
  raised.max_output_bytes = 99;
  check(hasError(cubeToEquirectangular(cube, raised), ImageProcessError::output_too_large),
        "output_too_large");
  raised.max_output_bytes = 100;
  check(cubeToEquirectangular(cube, raised).has_value(), "a result at the limit succeeds");
  auto cube_limit = toCube(4, ResizeFilter::nearest);
  cube_limit.max_output_bytes = 95;
  check(hasError(equirectangularToCube(pano, cube_limit), ImageProcessError::output_too_large),
        "output_too_large (6 x 16 bytes need 96)");
  cube_limit.limits.max_dimension = 3;
  cube_limit.max_output_bytes = 1000;
  check(hasError(equirectangularToCube(pano, cube_limit), DecodeError::dimension_exceeded),
        "limits are the caller's DecodeLimits");
  const auto volume = make(PixelFormat::r8, kLinear, AlphaMode::none, {2, 2, 2}, Bytes(8));
  check(hasError(equirectangularToCube(volume, toCube(2, ResizeFilter::box)),
                 ImageProcessError::unsupported_volume) &&
            hasError(cubeToEquirectangular(volume, toEquirect({2, 2, 1}, ResizeFilter::box)),
                     ImageProcessError::unsupported_volume),
        "3D input is unsupported_volume");
  ImageData broken = pano;
  broken.data.clear();
  check(hasError(equirectangularToCube(broken, toCube(2, ResizeFilter::box)),
                 ImageDataError::data_out_of_bounds),
        "an invalid input is its ImageDataError");
  check(hasError(cubeToEquirectangular(
                     make(PixelFormat::r8, kLinear, AlphaMode::none, {2, 3, 1}, Bytes(36), 6),
                     toEquirect({4, 2, 1}, ResizeFilter::box)),
                 ImageProcessError::cube_not_square),
        "a non-square cube is cube_not_square");
  // Mips of the input are dropped: only level 0 is read.
  const auto chain = must(generateMipChain(constantFaces(4)), "chain");
  const auto from_chain = must(
      cubeToEquirectangular(chain, toEquirect({8, 4, 1}, ResizeFilter::triangle)), "chain pano");
  const auto from_base =
      must(cubeToEquirectangular(constantFaces(4), toEquirect({8, 4, 1}, ResizeFilter::triangle)),
           "base pano");
  check(chain.mip_levels == 3 && from_chain.mip_levels == 1 && from_chain.data == from_base.data,
        "an input with mip levels is read at level 0 and the result has one level");
  const auto faces_of_chain = must(cubeToFaces(chain, CubeLayout::strip_horizontal), "chain strip");
  check(faces_of_chain.mip_levels == 1 && faces_of_chain.extent == ImageExtent{24, 4, 1},
        "rearranging drops mip levels");
}

void determinism() {
  // Golden hashes: the bytes are the same on every platform and compiler (taken from the Nix GCC
  // build, they must hold on Debian GCC, Clang and other platforms). 8-bit sRGB straight alpha
  // panorama -> cube -> panorama and a float one, for each filter.
  const auto image = make(PixelFormat::rgba8, kSrgb, AlphaMode::straight, {64, 32, 1},
                          noise(std::size_t{64} * 32 * 4, Seed{77}));
  F32 floats(std::size_t{24} * 12);
  const Bytes raw = noise(floats.size(), Seed{5});
  for (std::size_t i = 0; i < floats.size(); ++i)
    floats[i] = static_cast<float>(raw[i]) * 0.0078125F - 0.5F;
  const auto fimage = make(PixelFormat::r32f, kLinear, AlphaMode::none, {24, 12, 1}, floats);
  struct Golden {
    std::uint64_t srgb;
    std::uint64_t flt;
  };
  const Golden golden[] = {
      {0xd31dbbf116c9ff70ULL, 0xc334347b51238b38ULL},
      {0xd31dbbf116c9ff70ULL, 0xc334347b51238b38ULL},
      {0xd99bc837603c41d6ULL, 0x5f324112c468ca13ULL},
      {0xfbe3cea9c5d0e15aULL, 0x625494ded60acb39ULL},
      {0xa83c2fc3aac49304ULL, 0x7175a8e5cfe9d00aULL},
      {0xedefb7d56b5a48ceULL, 0xbcc9982abe6eef74ULL},
  };
  std::size_t index = 0;
  for (ResizeFilter filter : kFilters) {
    const auto cube = must(equirectangularToCube(image, toCube(13, filter)), "golden cube");
    const auto again = must(equirectangularToCube(image, toCube(13, filter)), "golden cube 2");
    check(!cube.data.empty() && cube.data == again.data,
          std::string("two runs are identical: ") + filterName(filter));
    const auto back =
        must(cubeToEquirectangular(cube, toEquirect({40, 20, 1}, filter)), "golden back");
    const std::uint64_t h = fnv1a(cube.data) * 31U + fnv1a(back.data);
    if (!check(h == golden[index].srgb,
               std::string("golden hash (8-bit) of ") + filterName(filter)))
      std::fprintf(stderr, "  actual 0x%016llxULL\n", static_cast<unsigned long long>(h));
    const auto fcube = must(equirectangularToCube(fimage, toCube(9, filter)), "golden fcube");
    const auto fback =
        must(cubeToEquirectangular(fcube, toEquirect({17, 7, 1}, filter)), "golden fback");
    const std::uint64_t fh = fnv1a(fcube.data) * 31U + fnv1a(fback.data);
    if (!check(fh == golden[index].flt,
               std::string("golden hash (float) of ") + filterName(filter)))
      std::fprintf(stderr, "  actual 0x%016llxULL\n", static_cast<unsigned long long>(fh));
    ++index;
  }
}

void inputUnchanged() {
  const auto cube = constantFaces(4);
  const auto copy = constantFaces(4);
  (void)must(cubeToEquirectangular(cube, toEquirect({8, 4, 1}, ResizeFilter::lanczos3)),
             "unchanged");
  (void)must(cubeToFaces(cube, CubeLayout::cross_horizontal), "unchanged 2");
  check(cube.data == copy.data && cube.subresources == copy.subresources, "the input is only read");
}

} // namespace

int main() {
  faceTable();
  layouts();
  layoutErrors();
  paddedInputs();
  equirectMapping();
  neighbourTaps();
  seams();
  roundTrips();
  sampleOptions();
  optionErrors();
  determinism();
  inputUnchanged();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: image-cube=PASS\n", test_name);
  return EXIT_SUCCESS;
}
