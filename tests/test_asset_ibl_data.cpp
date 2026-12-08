// #290 part 4: the consumption contract of image-based lighting in Asset (`IblData`, its
// `validate` and the convenience `buildIblData`). This test links Terreate::Asset alone; it needs
// no Vulkan, no Graphics, no Platform and no display, and includes public headers only. Every
// rule of `validate` has a positive and a negative case; `buildIblData` is compared with the
// three functions it forwards to.
#include <terreate/asset/ibl_brdf.hpp>
#include <terreate/asset/ibl_data.hpp>
#include <terreate/asset/ibl_sh.hpp>
#include <terreate/asset/ibl_specular.hpp>
#include <terreate/asset/image_cube.hpp>

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <span>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {
using namespace terreate::asset;

const char *test_name = "asset.ibl_data";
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

constexpr double kPi = 3.14159265358979323846;

// The members of IblData are plain data; the type itself is not default constructible so that
// intensity and rotation are always stated.
static_assert(!std::is_default_constructible_v<IblData>);
static_assert(!std::is_default_constructible_v<IblBuildOptions>);
static_assert(std::is_copy_constructible_v<IblData>);

// ---- Building images ----

// An image of `format` with `mips` levels and `layers` layers, filled with `value` as float
// components (any float format); 8-bit formats are zero-filled.
struct Shape {
  std::uint32_t side;
  std::uint32_t mips;
  std::uint32_t layers;
};

ImageData makeImage(PixelFormat format, const Shape &shape, float value) {
  const auto [side, mips, layers] = shape;
  ImageData image;
  image.format = format;
  image.interpretation = isFloat(format) ? ColorInterpretation::linear : ColorInterpretation::srgb;
  image.alpha = AlphaMode::none;
  image.extent = {side, side, 1};
  image.array_layers = layers;
  image.mip_levels = mips;
  auto layout = terreate::unwrap(packedLayout(format, image.extent, mips, layers));
  image.data.assign(layout.byte_size, std::byte{0});
  image.subresources = std::move(layout.subresources);
  if (isFloat(format)) {
    for (std::size_t i = 0; i + sizeof(float) <= image.data.size(); i += sizeof(float))
      std::memcpy(image.data.data() + i, &value, sizeof(float));
  }
  return image;
}

ImageData makeCube(std::uint32_t side, std::uint32_t mips) {
  return makeImage(PixelFormat::rgba32f, {side, mips, 6}, 0.5F);
}

ImageData makeLut(std::uint32_t side) { return makeImage(PixelFormat::rg32f, {side, 1, 1}, 0.25F); }

Sh9Coefficients someSh() {
  Sh9Coefficients sh;
  for (std::size_t k = 0; k < 9; ++k)
    for (std::size_t c = 0; c < 3; ++c)
      sh.rgb[k][c] = static_cast<double>(k) * 0.5 - static_cast<double>(c);
  return sh;
}

// A valid value: a 4x4 specular cube with 3 levels, SH irradiance, a 4x4 LUT.
IblData validData() {
  IblData data(makeCube(4, 3), RoughnessMipMapping::linear_in_mip, makeLut(4), 1.0,
               kIdentityRotation);
  data.irradiance_sh = someSh();
  return data;
}

struct Where {
  std::uint32_t mip;
  std::uint32_t layer;
  std::size_t component;
};

void setFloatAt(ImageData &image, const Where &where, float value) {
  const auto [mip, layer, component] = where;
  const ImageSubresource *sub = image.find(mip, layer);
  std::memcpy(image.data.data() + sub->offset + component * sizeof(float), &value, sizeof value);
}

// ---- The constructor and the identity ----

void construction() {
  const IblData data = validData();
  check(data.specular_mip_count == 3, "the constructor takes specular_mip_count from the cube");
  check(data.intensity == 1.0 && data.rotation == kIdentityRotation,
        "the constructor stores intensity and rotation as given");
  check(data.roughness_mapping == RoughnessMipMapping::linear_in_mip,
        "the constructor stores the roughness mapping");
  check(data.irradiance_sh.has_value() && !data.irradiance_cube.has_value(),
        "the diffuse members start empty");
  check(kIdentityRotation == std::array<double, 9>{1, 0, 0, 0, 1, 0, 0, 0, 1},
        "kIdentityRotation is the row-major identity");
  check(bool(validate(data)), "the reference value is valid");
  const IblData fresh(makeCube(4, 3), RoughnessMipMapping::linear_in_mip, makeLut(4), 1.0,
                      kIdentityRotation);
  check(hasError(validate(fresh), IblError::missing_irradiance),
        "a value without a diffuse term is refused until one is set");
}

// ---- The rotation convention ----

void rotationConvention() {
  // Row-major: out[i] = sum_j m[3 i + j] v[j]. The rotation by +90 degrees about z maps x to y.
  const std::array<double, 9> about_z{0, -1, 0, 1, 0, 0, 0, 0, 1};
  const auto mapped = rotateDirection(about_z, {1.0, 0.0, 0.0});
  check(mapped[0] == 0.0 && mapped[1] == 1.0 && mapped[2] == 0.0,
        "rotateDirection applies the row-major matrix to the column vector (x goes to y)");
  const auto back = rotateDirection(about_z, {0.0, 1.0, 0.0});
  check(back[0] == -1.0 && back[1] == 0.0 && back[2] == 0.0, "y goes to -x");
  const auto id = rotateDirection(kIdentityRotation, {0.25, -0.5, 2.0});
  check(id[0] == 0.25 && id[1] == -0.5 && id[2] == 2.0, "the identity keeps a direction");
  // The first row alone produces the first output component.
  const std::array<double, 9> rows{1, 2, 3, 4, 5, 6, 7, 8, 9};
  const auto r = rotateDirection(rows, {1.0, 10.0, 100.0});
  check(r[0] == 321.0 && r[1] == 654.0 && r[2] == 987.0, "rows are rows (not columns)");
}

void rotationValidity() {
  const auto with = [](const std::array<double, 9> &rotation) {
    IblData data = validData();
    data.rotation = rotation;
    return validate(data);
  };
  check(bool(with(kIdentityRotation)), "the identity is valid");
  check(bool(with({0, -1, 0, 1, 0, 0, 0, 0, 1})), "a 90 degree rotation about z is valid");
  const double c = 0.8;
  const double s = 0.6;
  check(bool(with({c, 0, s, 0, 1, 0, -s, 0, c})), "a 3-4-5 rotation about y is valid");
  // A rotation stored in float (error about 6e-8) is within the tolerance.
  const auto f = [](double v) { return static_cast<double>(static_cast<float>(v)); };
  check(bool(with({f(0.36), f(0.48), f(-0.8), f(-0.8), f(0.6), f(0.0), f(0.48), f(0.64), f(0.6)})),
        "a rotation rounded to float is valid");
  check(bool(with({1.0 + 4e-7, 0, 0, 0, 1, 0, 0, 0, 1})),
        "an error inside kRotationTolerance is valid");
  check(hasError(with({1.0 + 1e-5, 0, 0, 0, 1, 0, 0, 0, 1}), IblError::invalid_rotation),
        "an error above kRotationTolerance is refused");
  check(hasError(with({2, 0, 0, 0, 2, 0, 0, 0, 2}), IblError::invalid_rotation),
        "a scaled rotation is refused");
  check(hasError(with({0, 0, 0, 0, 0, 0, 0, 0, 0}), IblError::invalid_rotation),
        "the zero matrix is refused");
  check(hasError(with({1, 0, 0, 0, 1, 0, 0, 0, -1}), IblError::invalid_rotation),
        "a mirror (determinant -1) is refused");
  check(hasError(with({1, 1, 0, 0, 1, 0, 0, 0, 1}), IblError::invalid_rotation),
        "a shear is refused");
  check(hasError(with({1, 0, 0, 0, 1, 0, 0, 0, std::nan("")}), IblError::invalid_rotation),
        "a NaN entry is refused");
  check(hasError(with({1, 0, 0, 0, 1, 0, 0, 0, std::numeric_limits<double>::infinity()}),
                 IblError::invalid_rotation),
        "an infinite entry is refused");
  // Orthonormal rows that are a permutation with an odd number of swaps: a mirror.
  check(hasError(with({0, 1, 0, 1, 0, 0, 0, 0, 1}), IblError::invalid_rotation),
        "a permutation with determinant -1 is refused");
}

void intensityValidity() {
  const auto with = [](double intensity) {
    IblData data = validData();
    data.intensity = intensity;
    return validate(data);
  };
  check(bool(with(0.0)), "intensity 0 is valid");
  check(bool(with(1.0)), "intensity 1 is valid");
  check(bool(with(1e30)), "a large finite intensity is valid");
  check(hasError(with(-1e-9), IblError::invalid_intensity), "a negative intensity is refused");
  check(hasError(with(std::nan("")), IblError::invalid_intensity), "NaN intensity is refused");
  check(hasError(with(std::numeric_limits<double>::infinity()), IblError::invalid_intensity),
        "infinite intensity is refused");
}

// ---- The specular cube ----

void specularRules() {
  const auto with = [](ImageData cube) {
    IblData data = validData();
    data.specular_mip_count = cube.mip_levels;
    data.specular_cube = std::move(cube);
    return validate(data);
  };
  check(bool(with(makeCube(8, 4))), "a full mip chain of an 8x8 cube is valid");
  check(bool(with(makeCube(8, 1))), "a single level is valid (only the mirror level)");
  check(bool(with(makeCube(5, 3))), "a non-power-of-two cube is valid");
  check(hasError(with(makeImage(PixelFormat::rgba32f, {4, 1, 5}, 0.5F)), IblError::invalid_cube),
        "five layers are not a cube");
  check(hasError(with(makeImage(PixelFormat::rgba32f, {4, 1, 12}, 0.5F)), IblError::invalid_cube),
        "a cube array is not one cube");
  {
    ImageData wide = makeCube(4, 1);
    wide.extent = {8, 4, 1};
    auto layout = terreate::unwrap(packedLayout(wide.format, wide.extent, 1, 6));
    wide.data.assign(layout.byte_size, std::byte{0});
    wide.subresources = std::move(layout.subresources);
    check(hasError(with(std::move(wide)), IblError::invalid_cube), "faces must be square");
  }
  check(
      hasError(with(makeImage(PixelFormat::rgba8, {4, 1, 6}, 0.0F)), IblError::unsupported_format),
      "rgba8 is not accepted");
  check(hasError(with(makeImage(PixelFormat::r32f, {4, 1, 6}, 0.0F)), IblError::unsupported_format),
        "r32f is not accepted");
  {
    ImageData broken = makeCube(4, 1);
    broken.extent = {0, 0, 1};
    check(hasError(with(std::move(broken)), ImageDataError::zero_extent),
          "an invalid image is its ImageDataError");
  }
  {
    // A float image can only be linear, so the interpretation rule is a second line of defence;
    // an image that validate(ImageData) accepts as srgb is an 8-bit one and fails the format rule
    // first.
    ImageData srgb = makeImage(PixelFormat::rgba8, {4, 1, 6}, 0.0F);
    check(srgb.interpretation == ColorInterpretation::srgb, "the 8-bit test image is srgb");
    check(hasError(with(std::move(srgb)), IblError::unsupported_format),
          "an sRGB 8-bit cube is refused as a format");
  }
  {
    IblData data = validData();
    data.specular_mip_count = 2;
    check(hasError(validate(data), IblError::mip_count_mismatch),
          "a count below the levels is refused");
    data.specular_mip_count = 4;
    check(hasError(validate(data), IblError::mip_count_mismatch),
          "a count above the levels is refused");
    data.specular_mip_count = 0;
    check(hasError(validate(data), IblError::mip_count_mismatch), "a count of 0 is refused");
  }
  {
    IblData data = validData();
    data.roughness_mapping = RoughnessMipMapping{};
    check(hasError(validate(data), IblError::invalid_option),
          "an unset roughness mapping is refused");
  }
}

// ---- The diffuse term ----

void diffuseRules() {
  {
    IblData data = validData();
    data.irradiance_sh.reset();
    data.irradiance_cube = makeCube(4, 1);
    check(bool(validate(data)), "an irradiance cube alone is valid");
    data.irradiance_cube = makeCube(4, 3);
    check(bool(validate(data)), "an irradiance cube with mips is valid (kept as given)");
    data.irradiance_sh = someSh();
    check(bool(validate(data)), "both diffuse terms together are valid");
    data.irradiance_sh.reset();
    data.irradiance_cube.reset();
    check(hasError(validate(data), IblError::missing_irradiance),
          "neither diffuse term is refused");
  }
  {
    IblData data = validData();
    data.irradiance_cube = makeImage(PixelFormat::rgba32f, {4, 1, 5}, 0.5F);
    check(hasError(validate(data), IblError::invalid_cube), "an irradiance cube needs six layers");
    data.irradiance_cube = makeImage(PixelFormat::rgba8, {4, 1, 6}, 0.0F);
    check(hasError(validate(data), IblError::unsupported_format),
          "an irradiance cube must be rgba32f");
    const auto refused = validate(data);
    check(refused.error().detail().find("irradiance_cube") != std::string::npos,
          "the detail names the irradiance cube");
  }
  {
    IblData data = validData();
    {
      auto bad_sh = someSh();
      bad_sh.rgb[4][1] = std::nan("");
      data.irradiance_sh = bad_sh;
    }
    check(hasError(validate(data), IblError::non_finite_input), "a NaN coefficient is refused");
    data.irradiance_sh = someSh();
    data.irradiance_sh->rgb[8][2] = std::numeric_limits<double>::infinity();
    check(hasError(validate(data), IblError::non_finite_input),
          "an infinite coefficient is refused");
    data.irradiance_sh = someSh();
    data.irradiance_sh->rgb[0][0] = -3.0;
    check(bool(validate(data)), "a negative coefficient is valid (the band-limited form dips)");
  }
}

// ---- The BRDF LUT ----

void lutRules() {
  const auto with = [](ImageData lut) {
    IblData data = validData();
    data.brdf_lut = std::move(lut);
    return validate(data);
  };
  check(bool(with(makeLut(1))), "a 1x1 LUT is valid");
  check(bool(with(makeLut(32))), "a 32x32 LUT is valid");
  check(
      hasError(with(makeImage(PixelFormat::rgba32f, {4, 1, 1}, 0.5F)), IblError::invalid_brdf_lut),
      "an rgba32f LUT is refused");
  check(hasError(with(makeImage(PixelFormat::r32f, {4, 1, 1}, 0.5F)), IblError::invalid_brdf_lut),
        "an r32f LUT is refused");
  check(hasError(with(makeImage(PixelFormat::rg8, {4, 1, 1}, 0.0F)), IblError::invalid_brdf_lut),
        "an 8-bit LUT is refused");
  check(hasError(with(makeImage(PixelFormat::rg32f, {4, 2, 1}, 0.5F)), IblError::invalid_brdf_lut),
        "a LUT with two levels is refused");
  check(hasError(with(makeImage(PixelFormat::rg32f, {4, 1, 2}, 0.5F)), IblError::invalid_brdf_lut),
        "a LUT with two layers is refused");
  {
    ImageData wide = makeLut(4);
    wide.extent = {8, 4, 1};
    auto layout = terreate::unwrap(packedLayout(wide.format, wide.extent, 1, 1));
    wide.data.assign(layout.byte_size, std::byte{0});
    wide.subresources = std::move(layout.subresources);
    check(hasError(with(std::move(wide)), IblError::invalid_brdf_lut),
          "a non-square LUT is refused");
  }
  {
    ImageData broken = makeLut(4);
    broken.data.resize(3);
    check(hasError(with(std::move(broken)), ImageDataError::data_out_of_bounds),
          "an invalid LUT image is its ImageDataError");
  }
}

// ---- Non-finite texels ----

void texelFiniteness() {
  const auto nan = std::numeric_limits<float>::quiet_NaN();
  const auto inf = std::numeric_limits<float>::infinity();
  {
    IblData data = validData();
    setFloatAt(data.specular_cube, {0, 0, 0}, nan);
    check(hasError(validate(data), IblError::non_finite_input),
          "a NaN texel of the specular cube level 0 is refused");
  }
  {
    IblData data = validData();
    setFloatAt(data.specular_cube, {2, 5, 3}, -inf);
    check(hasError(validate(data), IblError::non_finite_input),
          "an infinite alpha of the last mip of the last face is refused");
  }
  {
    IblData data = validData();
    data.irradiance_cube = makeCube(4, 2);
    setFloatAt(*data.irradiance_cube, {1, 3, 2}, inf);
    check(hasError(validate(data), IblError::non_finite_input),
          "an infinite texel of the irradiance cube is refused");
  }
  {
    IblData data = validData();
    setFloatAt(data.brdf_lut, {0, 0, 5}, nan);
    check(hasError(validate(data), IblError::non_finite_input),
          "a NaN texel of the LUT is refused");
  }
  {
    // Padding between rows is not data: a NaN there is not a texel. A 3x3 LUT with a row pitch of
    // 8 floats (the tight pitch is 6).
    ImageData lut = makeLut(3);
    const std::size_t pitch = 8 * sizeof(float);
    lut.subresources[0].row_pitch = pitch;
    lut.data.assign(pitch * 3, std::byte{0});
    const float one = 1.0F;
    for (std::size_t y = 0; y < 3; ++y) {
      for (std::size_t c = 0; c < 6; ++c)
        std::memcpy(lut.data.data() + y * pitch + c * sizeof(float), &one, sizeof one);
      for (std::size_t c = 6; c < 8; ++c)
        std::memcpy(lut.data.data() + y * pitch + c * sizeof(float), &nan, sizeof nan);
    }
    IblData data = validData();
    data.brdf_lut = std::move(lut);
    check(bool(validate(data)), "NaN in row padding is not a texel (padded pitch is read by row)");
    // The same NaN inside the row is refused.
    const float bad = nan;
    std::memcpy(data.brdf_lut.data.data() + pitch + 2 * sizeof(float), &bad, sizeof bad);
    check(hasError(validate(data), IblError::non_finite_input),
          "NaN inside a padded row is refused");
  }
}

// ---- The order of the checks ----

void checkOrder() {
  // The specular cube first, then the count, then the mapping, the diffuse term, the LUT, the
  // numbers, and the texel scan last.
  IblData data = validData();
  setFloatAt(data.specular_cube, {0, 0, 0}, std::nanf(""));
  data.rotation = {2, 0, 0, 0, 2, 0, 0, 0, 2};
  data.intensity = -1.0;
  data.brdf_lut = makeImage(PixelFormat::r32f, {4, 1, 1}, 0.0F);
  data.irradiance_sh.reset();
  data.roughness_mapping = RoughnessMipMapping{};
  data.specular_mip_count = 99;
  check(hasError(validate(data), IblError::mip_count_mismatch), "the count is checked first");
  data.specular_mip_count = 3;
  check(hasError(validate(data), IblError::invalid_option), "then the mapping");
  data.roughness_mapping = RoughnessMipMapping::linear_in_mip;
  check(hasError(validate(data), IblError::missing_irradiance), "then the diffuse term");
  data.irradiance_sh = someSh();
  check(hasError(validate(data), IblError::invalid_brdf_lut), "then the LUT");
  data.brdf_lut = makeLut(4);
  check(hasError(validate(data), IblError::invalid_intensity), "then the intensity");
  data.intensity = 1.0;
  check(hasError(validate(data), IblError::invalid_rotation), "then the rotation");
  data.rotation = kIdentityRotation;
  check(hasError(validate(data), IblError::non_finite_input), "the texel scan is last");
}

// ---- buildIblData ----

struct Fixture {
  std::vector<std::uint32_t> counts{0, 8, 8};
  ImageData environment;
};

IblBuildOptions buildOptions(const Fixture &fixture, double intensity,
                             const std::array<double, 9> &rotation) {
  IrradianceSh9Options sh(std::nullopt, DecodeLimits{});
  SpecularPrefilterOptions specular(std::nullopt, DecodeLimits{});
  specular.mip_count = 3;
  specular.base_face_size = 4;
  specular.sample_counts = std::span<const std::uint32_t>(fixture.counts);
  specular.roughness_mapping = RoughnessMipMapping::linear_in_mip;
  specular.max_output_bytes = 1ULL << 20;
  specular.max_total_samples = 1ULL << 20;
  BrdfLutOptions brdf;
  brdf.size = 8;
  brdf.sample_count = 16;
  return IblBuildOptions(sh, specular, brdf, intensity, rotation);
}

bool sameBytes(const ImageData &a, const ImageData &b) {
  return a.format == b.format && a.extent.width == b.extent.width &&
         a.extent.height == b.extent.height && a.array_layers == b.array_layers &&
         a.mip_levels == b.mip_levels && a.data == b.data;
}

void building() {
  Fixture fixture;
  fixture.environment = makeImage(PixelFormat::rgba32f, {8, 1, 6}, 2.0F);
  const auto options = buildOptions(fixture, 1.5, kIdentityRotation);
  auto built = buildIblData(fixture.environment, options);
  if (!check(bool(built), "buildIblData of a uniform environment: " +
                              (built ? std::string() : built.error().code().message())))
    return;
  check(bool(validate(*built)), "the built value passes validate");
  check(built->specular_mip_count == 3 && built->specular_cube.mip_levels == 3 &&
            built->specular_cube.extent.width == 4,
        "the specular cube has the requested levels and size");
  check(built->roughness_mapping == RoughnessMipMapping::linear_in_mip,
        "the mapping of the options is recorded");
  check(!built->irradiance_cube.has_value() && built->irradiance_sh.has_value(),
        "the diffuse term is the SH");
  check(built->brdf_lut.format == PixelFormat::rg32f && built->brdf_lut.extent.width == 8,
        "the LUT has the requested size");
  check(built->intensity == 1.5 && built->rotation == kIdentityRotation,
        "intensity and rotation are forwarded as given");
  // It forwards: the same bytes as calling the three functions.
  const auto radiance = terreate::unwrap(projectRadianceSh9(fixture.environment, options.sh));
  const Sh9Coefficients irradiance = convolveCosineSh9(radiance);
  check(built->irradiance_sh.value_or(Sh9Coefficients{}).rgb == irradiance.rgb,
        "irradiance_sh is the convolved projection");
  const auto specular = terreate::unwrap(prefilterSpecular(fixture.environment, options.specular));
  check(sameBytes(built->specular_cube, specular), "specular_cube is prefilterSpecular's result");
  const auto lut = terreate::unwrap(integrateBrdfLut(options.brdf));
  check(sameBytes(built->brdf_lut, lut), "brdf_lut is integrateBrdfLut's result");
  // A uniform environment L has the irradiance E = pi L: the SH member is E, not E / pi and not L.
  const auto e = terreate::unwrap(
      evaluateSh9(built->irradiance_sh.value_or(Sh9Coefficients{}), {0.0, 1.0, 0.0}));
  check(std::fabs(e[0] - 2.0 * kPi) < 1e-6 && std::fabs(e[1] - 2.0 * kPi) < 1e-6,
        "irradiance_sh evaluates to pi * L for a uniform environment of radiance L = 2");
  // A rotation is stored, not applied: the data of a rotated build equals the unrotated one.
  const std::array<double, 9> about_z{0, -1, 0, 1, 0, 0, 0, 0, 1};
  auto rotated = buildIblData(fixture.environment, buildOptions(fixture, 1.5, about_z));
  check(rotated && rotated->rotation == about_z &&
            sameBytes(rotated->specular_cube, built->specular_cube) &&
            rotated->irradiance_sh.value_or(Sh9Coefficients{}).rgb ==
                built->irradiance_sh.value_or(Sh9Coefficients{}).rgb,
        "a rotation is recorded and does not change any data");
}

void buildingErrors() {
  Fixture fixture;
  fixture.environment = makeImage(PixelFormat::rgba32f, {8, 1, 6}, 2.0F);
  check(hasError(buildIblData(fixture.environment, buildOptions(fixture, -1.0, kIdentityRotation)),
                 IblError::invalid_intensity),
        "a negative intensity is refused");
  check(hasError(buildIblData(fixture.environment,
                              buildOptions(fixture, 1.0, {1, 0, 0, 0, 1, 0, 0, 0, 2})),
                 IblError::invalid_rotation),
        "a scaled rotation is refused");
  {
    // The numbers are checked before the expensive steps: an environment that would fail later
    // does not hide the intensity error.
    const ImageData not_a_cube = makeImage(PixelFormat::rgba32f, {8, 1, 5}, 1.0F);
    check(hasError(buildIblData(not_a_cube, buildOptions(fixture, -1.0, kIdentityRotation)),
                   IblError::invalid_intensity),
          "intensity is checked before the environment");
    check(hasError(buildIblData(not_a_cube, buildOptions(fixture, 1.0, kIdentityRotation)),
                   IblError::invalid_cube),
          "an environment error is the unchanged IblError");
  }
  {
    const ImageData rgba8 = makeImage(PixelFormat::rgba8, {8, 1, 6}, 0.0F);
    check(hasError(buildIblData(rgba8, buildOptions(fixture, 1.0, kIdentityRotation)),
                   IblError::invalid_interpretation),
          "an sRGB 8-bit environment is the unchanged IblError of the first step (interpretation)");
  }
  {
    // An option error of a forwarded step is returned unchanged.
    auto options = buildOptions(fixture, 1.0, kIdentityRotation);
    options.specular.mip_count = 0;
    check(hasError(buildIblData(fixture.environment, options), IblError::invalid_mip_count),
          "a prefilter option error is returned unchanged");
    options = buildOptions(fixture, 1.0, kIdentityRotation);
    options.brdf.size = 0;
    check(!buildIblData(fixture.environment, options) &&
              buildIblData(fixture.environment, options).error().code() ==
                  make_error_code(BrdfLutError::invalid_size),
          "a LUT option error is returned unchanged");
  }
}

void errorValues() {
  // The values of IblError are append-only; the new ones follow sample_limit_exceeded.
  check(static_cast<int>(IblError::invalid_cube) == 1, "invalid_cube is 1");
  check(static_cast<int>(IblError::sample_limit_exceeded) == 11, "sample_limit_exceeded is 11");
  check(static_cast<int>(IblError::missing_irradiance) == 12, "missing_irradiance is 12");
  check(static_cast<int>(IblError::mip_count_mismatch) == 13, "mip_count_mismatch is 13");
  check(static_cast<int>(IblError::invalid_brdf_lut) == 14, "invalid_brdf_lut is 14");
  check(static_cast<int>(IblError::invalid_intensity) == 15, "invalid_intensity is 15");
  check(static_cast<int>(IblError::invalid_rotation) == 16, "invalid_rotation is 16");
  for (int value = 12; value <= 16; ++value) {
    const std::string message = make_error_code(static_cast<IblError>(value)).message();
    check(!message.empty() && message != "unknown image-based lighting error",
          "the new values have messages");
  }
}

} // namespace

int main() {
  construction();
  rotationConvention();
  rotationValidity();
  intensityValidity();
  specularRules();
  diffuseRules();
  lutRules();
  texelFiniteness();
  checkOrder();
  building();
  buildingErrors();
  errorValues();
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: ibl-data=PASS\n", test_name);
  return EXIT_SUCCESS;
}
