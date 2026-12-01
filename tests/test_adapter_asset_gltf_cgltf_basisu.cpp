// #325 step 4, #476: the cgltf Adapter and the Basis Universal Adapter composed. The glTF Adapter
// depends on neither the Basis Adapter nor Basis Universal: it only parses the KTX2 container of a
// `KHR_texture_basisu` texture and keeps it in `ModelData::compressed_images`. The application then
// transcodes it with the Basis Adapter, which this test does to show the whole CPU path. It links
// both Adapters (and so Asset) and nothing else: no Vulkan, no Graphics, no file system. The KTX2
// files are real `basisu` output (tests/basisu_fixtures.hpp). No image decoder is bound: the
// textures have no PNG/JPEG source, and the file is required to use `KHR_texture_basisu`.
#include <terreate/adapter/asset_basisu/transcoder.hpp>
#include <terreate/adapter/asset_gltf_cgltf/decoder.hpp>

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "basisu_fixtures.hpp"

namespace {
namespace asset = terreate::asset;
namespace gltf = terreate::adapter::asset_gltf_cgltf;
namespace bu = terreate::adapter::asset_basisu;

const char *test_name = "adapter.asset_gltf_cgltf_basisu";
int failures = 0;

bool check(bool condition, const std::string &message) {
  if (!condition) {
    ++failures;
    std::fprintf(stderr, "%s: assertion=FAIL: %s\n", test_name, message.c_str());
  }
  return condition;
}

using Bytes = std::vector<std::byte>;

template <typename Array> Bytes bytesOf(const Array &array) {
  Bytes out(array.size());
  std::memcpy(out.data(), array.data(), array.size());
  return out;
}

std::string base64(const Bytes &bytes) {
  static constexpr std::string_view alphabet =
      "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  for (std::size_t i = 0; i < bytes.size(); i += 3) {
    const std::size_t left = bytes.size() - i;
    std::uint32_t chunk = static_cast<std::uint32_t>(bytes[i]) << 16U;
    if (left > 1)
      chunk |= static_cast<std::uint32_t>(bytes[i + 1]) << 8U;
    if (left > 2)
      chunk |= static_cast<std::uint32_t>(bytes[i + 2]);
    out.push_back(alphabet[(chunk >> 18U) & 63U]);
    out.push_back(alphabet[(chunk >> 12U) & 63U]);
    out.push_back(left > 1 ? alphabet[(chunk >> 6U) & 63U] : '=');
    out.push_back(left > 2 ? alphabet[chunk & 63U] : '=');
  }
  return out;
}

// A glTF whose two textures are KHR_texture_basisu sources only: a base color (the sRGB RGBA
// ETC1S fixture) and a normal map (the linear UASTC fixture). The triangle's 36 bytes of
// geometry are zeros.
std::string document(const Bytes &color, const Bytes &normal) {
  const std::string zeros = base64(Bytes(36, std::byte{0}));
  return R"({"asset":{"version":"2.0"},"scene":0,"scenes":[{"nodes":[0]}],"nodes":[{"mesh":0}],)"
         R"("meshes":[{"primitives":[{"attributes":{"POSITION":0}}]}],)"
         R"("accessors":[{"bufferView":0,"componentType":5126,"count":3,"type":"VEC3"}],)"
         R"("bufferViews":[{"buffer":0,"byteLength":36}],)"
         R"("buffers":[{"byteLength":36,"uri":"data:application/octet-stream;base64,)" +
         zeros +
         R"("}],"extensionsUsed":["KHR_texture_basisu"],"extensionsRequired":["KHR_texture_basisu"],)"
         R"("materials":[{"pbrMetallicRoughness":{"baseColorTexture":{"index":0}},)"
         R"("normalTexture":{"index":1}}],)"
         R"("textures":[{"extensions":{"KHR_texture_basisu":{"source":0}}},)"
         R"({"extensions":{"KHR_texture_basisu":{"source":1}}}],)"
         R"("images":[{"mimeType":"image/ktx2","uri":"data:image/ktx2;base64,)" +
         base64(color) + R"("},{"mimeType":"image/ktx2","uri":"data:image/ktx2;base64,)" +
         base64(normal) + R"("}]})";
}

void composition() {
  const Bytes color = bytesOf(basisu_fixtures::etc1s_rgba_16x16);
  const Bytes normal = bytesOf(basisu_fixtures::uastc_rgb_16x16);
  const std::string text = document(color, normal);
  Bytes storage(text.size());
  std::memcpy(storage.data(), text.data(), text.size());
  const asset::DecodeInput input{storage, asset::makeSourceIdentity("assets/basisu.gltf")};

  // No resolver, no image decoder: the adapter only parses.
  const auto decoded = gltf::decodeGltf(input, {}, {}, {});
  if (!check(decoded.has_value(),
             "a required KHR_texture_basisu decodes without an image decoder: " +
                 (decoded ? std::string{} : decoded.error().detail())))
    return;
  const asset::ModelData &model = decoded->model;
  check(asset::validate(model).has_value(), "the decoded model validates");
  check(model.images.empty() && model.compressed_images.size() == 2 && model.textures.size() == 2 &&
            !model.textures[0].image && model.textures[0].compressed_image == 0 &&
            !model.textures[1].image && model.textures[1].compressed_image == 1,
        "two textures, two compressed images, no ImageData");
  check(std::ranges::none_of(decoded->diagnostics,
                             [](const asset::DecodeDiagnostic &d) {
                               return d.severity == asset::DecodeSeverity::warning;
                             }) &&
            model.unsupported.empty(),
        "no warning and nothing unsupported (the interpretations agree)");

  // The kept source equals what the parser says about the same bytes.
  asset::DecodeInput direct;
  direct.bytes = color;
  const auto parsed = asset::parseKtx2(direct);
  if (!check(parsed.has_value(), "the fixture parses"))
    return;
  const asset::CompressedImageSource &kept = model.compressed_images[0];
  check(kept.vk_format == parsed->vk_format && kept.extent == parsed->extent &&
            kept.levels == parsed->levels && kept.layers == parsed->layers &&
            kept.faces == parsed->faces && kept.supercompression == parsed->supercompression &&
            kept.color_model == parsed->color_model &&
            kept.transfer_function == parsed->transfer_function && kept.data == parsed->data,
        "compressed_images[0] matches the parse of the fixture");

  // The application's step: transcode, here to a BC format and to rgba8.
  asset::TranscodeRequest request;
  request.target = asset::CompressedFormat::bc7_rgba;
  const auto bc7 = bu::transcodeKtx2(kept, request);
  if (check(bc7.has_value(), "transcoding the kept source to BC7") && bc7)
    check(asset::validate(*bc7).has_value() && bc7->format == asset::CompressedFormat::bc7_rgba &&
              bc7->extent.width == 16 && bc7->levels.size() == 5,
          "the BC7 result validates");
  request.target = asset::CompressedFormat::rgba8;
  const auto rgba = bu::transcodeKtx2(model.compressed_images[1], request);
  if (check(rgba.has_value(), "transcoding the second source to rgba8") && rgba)
    check(asset::validate(*rgba).has_value() && rgba->format == asset::CompressedFormat::rgba8,
          "the rgba8 result validates");
}

} // namespace

int main() noexcept {
  try {
    composition();
  } catch (...) {
    std::fprintf(stderr, "%s: assertion=FAIL: an exception escaped a test\n", test_name);
    return EXIT_FAILURE;
  }
  if (failures != 0) {
    std::fprintf(stderr, "%s: assertion=FAIL: %d check(s) failed\n", test_name, failures);
    return EXIT_FAILURE;
  }
  std::printf("%s: gltf-basisu=PASS\n", test_name);
  return EXIT_SUCCESS;
}
