#include <terreate/adapter/asset_harfbuzz/shaper.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <new>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "harfbuzz_backend.hpp"

namespace terreate::adapter::asset_harfbuzz {
namespace {

namespace hb = terreate::adapter::asset_harfbuzz::backend;

constexpr std::uint64_t two_gib = 1ULL << 31U;
// The code points of the text on either side of a run that HarfBuzz gets as context (HarfBuzz
// itself looks at no more than 5).
constexpr std::size_t context_codepoints = 5;
// The longest language tag handed to HarfBuzz (ShapeLimits::max_language_bytes is 35 by default).
constexpr std::size_t max_language_bytes = 255;

// Error construction allocates; on exhaustion a code-only Error is returned, which does not
// allocate.
template <typename Code>
auto makeError(Code code, const char *operation, const std::string &detail) -> terreate::Error {
  try {
    return terreate::Error{make_error_code(code), operation, detail};
  } catch (const std::bad_alloc &) {
    return terreate::Error{make_error_code(code)};
  }
}

auto readBe32(asset::ByteView bytes, std::size_t offset) -> std::uint32_t {
  std::uint32_t value = 0;
  for (std::size_t i = 0; i < 4; ++i) {
    value =
        (value << 8U) | static_cast<std::uint32_t>(std::to_integer<unsigned>(bytes[offset + i]));
  }
  return value;
}

constexpr std::uint32_t magic_truetype = 0x00010000U;
constexpr std::uint32_t magic_true = 0x74727565U;  // 'true'
constexpr std::uint32_t magic_otto = 0x4F54544FU;  // 'OTTO'
constexpr std::uint32_t magic_ttcf = 0x74746366U;  // 'ttcf'
constexpr std::uint32_t magic_woff = 0x774F4646U;  // 'wOFF'
constexpr std::uint32_t magic_woff2 = 0x774F4632U; // 'wOF2'

auto containerName(asset::FontContainer container) -> std::string_view {
  switch (container) {
  case asset::FontContainer::unknown:
    return "unknown";
  case asset::FontContainer::ttf:
    return "ttf";
  case asset::FontContainer::otf:
    return "otf";
  case asset::FontContainer::ttc:
    return "ttc";
  case asset::FontContainer::woff:
    return "woff";
  case asset::FontContainer::woff2:
    return "woff2";
  case asset::FontContainer::bdf:
    return "bdf";
  case asset::FontContainer::custom:
    return "custom";
  }
  return "unknown";
}

struct Signature {
  asset::FontContainer container = asset::FontContainer::unknown;
  std::uint32_t face_count = 0;
};

// What the first bytes say; the caller has checked that there are at least 4.
auto readSignature(asset::ByteView bytes) -> terreate::Result<Signature> {
  Signature signature;
  switch (readBe32(bytes, 0)) {
  case magic_truetype:
  case magic_true:
    signature.container = asset::FontContainer::ttf;
    signature.face_count = 1;
    break;
  case magic_otto:
    signature.container = asset::FontContainer::otf;
    signature.face_count = 1;
    break;
  case magic_woff:
    signature.container = asset::FontContainer::woff;
    break;
  case magic_woff2:
    signature.container = asset::FontContainer::woff2;
    break;
  case magic_ttcf:
    if (bytes.size() < 12) {
      return std::unexpected(makeError(HarfbuzzError::malformed_font, "HarfbuzzShaper::addFace",
                                       "a font collection header needs 12 bytes"));
    }
    signature.container = asset::FontContainer::ttc;
    signature.face_count = readBe32(bytes, 8);
    if (signature.face_count == 0) {
      return std::unexpected(makeError(HarfbuzzError::malformed_font, "HarfbuzzShaper::addFace",
                                       "a font collection announces 0 faces"));
    }
    break;
  default:
    break;
  }
  return signature;
}

// One face: the private copy of the bytes, then the HarfBuzz objects made from it. Members are
// destroyed in reverse order, so the bytes outlive the blob, face and font that read them.
struct FaceEntry {
  asset::FontId id{};
  std::vector<std::byte> bytes{};
  hb::Blob blob{};
  hb::Face face{};
  hb::Font font{};
};

// The shape of one run's HarfBuzz request, kept so a second attempt (see shapeRun) repeats it.
struct RunRequest {
  hb_direction_t direction = HB_DIRECTION_LTR;
  hb_script_t script = HB_SCRIPT_COMMON;
  hb_language_t language = HB_LANGUAGE_INVALID;
  unsigned flags = 0;
  std::size_t window_begin = 0;
  std::size_t item_offset = 0;
  std::size_t item_length = 0;
};

} // namespace

struct HarfbuzzShaper::Impl {
  HarfbuzzLimits limits{};
  hb::Buffer buffer{};
  std::vector<std::unique_ptr<FaceEntry>> faces{};
  // Scratch storage reused between runs.
  std::vector<hb_codepoint_t> window{};
  std::vector<hb_feature_t> features{};

  [[nodiscard]] auto find(asset::FontId id) const noexcept -> FaceEntry * {
    for (const auto &face : faces) {
      if (face->id == id) {
        return face.get();
      }
    }
    return nullptr;
  }
};

namespace {

// The code points of `window` that HarfBuzz sees: the item range in context.
auto fillBuffer(hb_buffer_t *buffer, const std::vector<hb_codepoint_t> &window,
                const RunRequest &request) -> bool {
  hb_buffer_reset(buffer);
  hb_buffer_set_direction(buffer, request.direction);
  hb_buffer_set_script(buffer, request.script);
  hb_buffer_set_language(buffer, request.language);
  hb_buffer_set_cluster_level(buffer, HB_BUFFER_CLUSTER_LEVEL_MONOTONE_CHARACTERS);
  hb_buffer_set_flags(buffer, static_cast<hb_buffer_flags_t>(request.flags));
  hb_buffer_add_codepoints(buffer, window.data(), static_cast<int>(window.size()),
                           static_cast<unsigned>(request.item_offset),
                           static_cast<int>(request.item_length));
  return hb_buffer_allocation_successful(buffer) != 0;
}

// Converts the HarfBuzz features of the hints to the run: `features` is cleared and filled.
void collectFeatures(std::span<const asset::ShapeFeature> hints,
                     std::span<const asset::DecodedCodepoint> codepoints, const asset::TextRun &run,
                     std::size_t window_begin, std::vector<hb_feature_t> &features) {
  features.clear();
  const auto run_codepoints = codepoints.subspan(run.cp_begin, run.cp_end - run.cp_begin);
  for (const asset::ShapeFeature &feature : hints) {
    // The code points whose first byte is in [start, end), as indices of the whole text.
    const auto first = std::ranges::lower_bound(run_codepoints, feature.start, {},
                                                &asset::DecodedCodepoint::byte_offset);
    const auto last = std::ranges::lower_bound(run_codepoints, feature.end, {},
                                               &asset::DecodedCodepoint::byte_offset);
    if (first >= last) {
      continue; // no code point of the run
    }
    hb_feature_t out{};
    out.tag = HB_TAG(feature.tag[0], feature.tag[1], feature.tag[2], feature.tag[3]);
    out.value = feature.value;
    if (first == run_codepoints.begin() && last == run_codepoints.end()) {
      out.start = HB_FEATURE_GLOBAL_START;
      out.end = HB_FEATURE_GLOBAL_END;
    } else {
      out.start =
          static_cast<unsigned>(run.cp_begin + (first - run_codepoints.begin()) - window_begin);
      out.end =
          static_cast<unsigned>(run.cp_begin + (last - run_codepoints.begin()) - window_begin);
    }
    features.push_back(out);
  }
}

} // namespace

auto HarfbuzzShaper::create(const HarfbuzzLimits &limits) -> terreate::Result<HarfbuzzShaper> {
  constexpr const char *operation = "HarfbuzzShaper::create";
  try {
    if (limits.max_faces == 0 || limits.max_run_glyphs == 0) {
      return std::unexpected(makeError(HarfbuzzError::invalid_option, operation,
                                       "HarfbuzzLimits members must not be 0"));
    }
    // The library loaded at run time must be at least the release of the headers.
    if (hb_version_atleast(HB_VERSION_MAJOR, HB_VERSION_MINOR, HB_VERSION_MICRO) == 0) {
      return std::unexpected(makeError(HarfbuzzError::backend_version_mismatch, operation,
                                       std::string("the loaded HarfBuzz is ") +
                                           hb_version_string() + ", the headers are " +
                                           HB_VERSION_STRING));
    }
    auto impl = std::make_unique<Impl>();
    impl->limits = limits;
    impl->buffer.reset(hb_buffer_create());
    if (hb_buffer_allocation_successful(impl->buffer.get()) == 0) {
      return std::unexpected(
          makeError(HarfbuzzError::out_of_memory, operation, "hb_buffer_create"));
    }
    return HarfbuzzShaper{std::move(impl)};
  } catch (const std::bad_alloc &) {
    return std::unexpected(terreate::Error{make_error_code(HarfbuzzError::out_of_memory)});
  }
}

HarfbuzzShaper::HarfbuzzShaper(std::unique_ptr<Impl> impl) noexcept : impl_(std::move(impl)) {}
HarfbuzzShaper::HarfbuzzShaper(HarfbuzzShaper &&other) noexcept = default;
HarfbuzzShaper &HarfbuzzShaper::operator=(HarfbuzzShaper &&other) noexcept = default;
HarfbuzzShaper::~HarfbuzzShaper() = default;

auto HarfbuzzShaper::backendVersion() noexcept -> std::string_view { return hb_version_string(); }

auto HarfbuzzShaper::valid() const noexcept -> bool { return impl_ != nullptr; }

auto HarfbuzzShaper::faceCount() const noexcept -> std::size_t {
  return impl_ ? impl_->faces.size() : 0;
}

auto HarfbuzzShaper::addFace(const asset::FontSource &source, const FaceOptions &options)
    -> terreate::Result<void> {
  constexpr const char *operation = "HarfbuzzShaper::addFace";
  try {
    if (!impl_) {
      return std::unexpected(makeError(HarfbuzzError::invalid_shaper, operation, "moved from"));
    }
    if (!options.id.valid()) {
      return std::unexpected(
          makeError(HarfbuzzError::invalid_option, operation, "FaceOptions::id must not be 0"));
    }
    if (impl_->find(options.id) != nullptr) {
      return std::unexpected(
          makeError(HarfbuzzError::invalid_option, operation,
                    "font " + std::to_string(options.id.value) + " was added before"));
    }
    if (impl_->faces.size() >= impl_->limits.max_faces) {
      return std::unexpected(
          makeError(HarfbuzzError::limit_exceeded, operation,
                    "more than " + std::to_string(impl_->limits.max_faces) + " faces"));
    }
    if (auto size = asset::checkInputSize(source.bytes, options.limits); !size) {
      return std::unexpected(size.error());
    }
    if (source.bytes.size() >= two_gib) {
      return std::unexpected(makeError(asset::DecodeError::input_too_large, operation,
                                       "font input of 2 GiB or more is always refused"));
    }
    if (source.bytes.size() < 4) {
      return std::unexpected(makeError(HarfbuzzError::malformed_font, operation,
                                       "fewer than 4 bytes: no font signature"));
    }
    const auto signature = readSignature(source.bytes);
    if (!signature) {
      return std::unexpected(signature.error());
    }
    if (source.container != asset::FontContainer::unknown &&
        source.container != signature->container) {
      return std::unexpected(
          makeError(HarfbuzzError::container_mismatch, operation,
                    "FontSource::container is " + std::string(containerName(source.container)) +
                        " but the bytes are " + std::string(containerName(signature->container))));
    }
    if (signature->container == asset::FontContainer::unknown ||
        signature->container == asset::FontContainer::woff ||
        signature->container == asset::FontContainer::woff2) {
      return std::unexpected(
          makeError(HarfbuzzError::unsupported_container, operation,
                    "the container is " + std::string(containerName(signature->container)) +
                        "; only TrueType, OpenType/CFF and collections of them are opened"));
    }
    if ((source.face_index >> 16U) != 0) {
      return std::unexpected(makeError(HarfbuzzError::invalid_face_index, operation,
                                       "the upper 16 bits of the face index select a named "
                                       "instance, which is not supported"));
    }
    if (source.face_index >= signature->face_count) {
      return std::unexpected(makeError(HarfbuzzError::invalid_face_index, operation,
                                       "face index " + std::to_string(source.face_index) +
                                           " is not below the face count " +
                                           std::to_string(signature->face_count)));
    }

    auto entry = std::make_unique<FaceEntry>();
    entry->id = options.id;
    entry->bytes.assign(source.bytes.begin(), source.bytes.end());
    entry->blob.reset(hb_blob_create(reinterpret_cast<const char *>(entry->bytes.data()),
                                     static_cast<unsigned>(entry->bytes.size()),
                                     HB_MEMORY_MODE_READONLY, nullptr, nullptr));
    if (hb_blob_get_length(entry->blob.get()) != entry->bytes.size()) {
      return std::unexpected(makeError(HarfbuzzError::out_of_memory, operation, "hb_blob_create"));
    }
    entry->face.reset(hb_face_create(entry->blob.get(), source.face_index));
    if (hb_face_get_glyph_count(entry->face.get()) == 0) {
      return std::unexpected(makeError(HarfbuzzError::malformed_font, operation,
                                       "HarfBuzz found no glyph in the face"));
    }
    entry->font.reset(hb_font_create(entry->face.get()));
    // Advances and offsets in the font's own units: the scale is the units per em.
    const int upem = static_cast<int>(hb_face_get_upem(entry->face.get()));
    hb_font_set_scale(entry->font.get(), upem, upem);
    hb_ot_font_set_funcs(entry->font.get());
    impl_->faces.push_back(std::move(entry));
    return {};
  } catch (const std::bad_alloc &) {
    return std::unexpected(terreate::Error{make_error_code(HarfbuzzError::out_of_memory)});
  }
}

auto HarfbuzzShaper::operator()(const asset::TextRun &run,
                                std::span<const asset::DecodedCodepoint> codepoints,
                                const asset::RunShapeHints &hints, asset::ShapedRunOut &out)
    -> terreate::Result<void> {
  constexpr const char *operation = "HarfbuzzShaper::operator()";
  const std::size_t before = out.glyphs.size();
  try {
    if (!impl_) {
      return std::unexpected(makeError(HarfbuzzError::invalid_shaper, operation, "moved from"));
    }
    if (run.cp_begin >= run.cp_end || run.cp_end > codepoints.size() ||
        run.text_begin != codepoints[run.cp_begin].byte_offset) {
      return std::unexpected(makeError(
          asset::TextShapeError::invalid_run, operation,
          "the run is not a non-empty code point range inside the decoded text, or its text_begin "
          "is not the byte offset of its first code point"));
    }
    FaceEntry *face = impl_->find(run.font);
    if (face == nullptr) {
      return std::unexpected(
          makeError(asset::TextShapeError::unknown_font, operation,
                    "no face was added for font " + std::to_string(run.font.value)));
    }
    if (hints.direction != asset::Direction::ltr && hints.direction != asset::Direction::rtl) {
      return std::unexpected(makeError(asset::TextShapeError::unsupported_direction, operation,
                                       "only left to right and right to left are shaped"));
    }
    if (!hints.script.valid()) {
      return std::unexpected(makeError(asset::TextShapeError::unsupported_script, operation,
                                       "the script is not an ISO 15924 code"));
    }
    if (hints.language.size() > max_language_bytes) {
      return std::unexpected(makeError(asset::TextShapeError::invalid_language, operation,
                                       "the language tag is longer than 255 bytes"));
    }
    const bool rtl = hints.direction == asset::Direction::rtl;

    // The run and its context as one array of code points; a HarfBuzz cluster is the index in it.
    Impl &impl = *impl_;
    const std::size_t window_begin =
        run.cp_begin > context_codepoints ? run.cp_begin - context_codepoints : 0;
    const std::size_t window_end = std::min(codepoints.size(), run.cp_end + context_codepoints);
    impl.window.clear();
    impl.window.reserve(window_end - window_begin);
    for (std::size_t i = window_begin; i < window_end; ++i) {
      impl.window.push_back(static_cast<hb_codepoint_t>(codepoints[i].cp));
    }
    collectFeatures(hints.features, codepoints, run, window_begin, impl.features);

    RunRequest request;
    request.direction = rtl ? HB_DIRECTION_RTL : HB_DIRECTION_LTR;
    request.script = hb_script_from_iso15924_tag(static_cast<hb_tag_t>(hints.script.value));
    // An empty language stays HB_LANGUAGE_INVALID. hb_buffer_guess_segment_properties is never
    // called, so HarfBuzz's default language (the locale's) is never consulted.
    request.language = hints.language.empty()
                           ? HB_LANGUAGE_INVALID
                           : hb_language_from_string(hints.language.data(),
                                                     static_cast<int>(hints.language.size()));
    request.flags = HB_BUFFER_FLAG_DO_NOT_INSERT_DOTTED_CIRCLE;
    if (run.cp_begin == 0) {
      request.flags |= HB_BUFFER_FLAG_BOT;
    }
    if (run.cp_end == codepoints.size()) {
      request.flags |= HB_BUFFER_FLAG_EOT;
    }
    request.window_begin = window_begin;
    request.item_offset = run.cp_begin - window_begin;
    request.item_length = run.cp_end - run.cp_begin;

    // The "ot" shaper only: no fallback or Graphite shaper, whatever the build of HarfBuzz has.
    static constexpr const char *shaper_list[] = {"ot", nullptr};
    unsigned count = 0;
    for (int attempt = 0; attempt < 2; ++attempt) {
      // A run whose every code point HarfBuzz removed (default ignorables in a face without a space
      // glyph) is shaped again with those code points preserved, so a run has glyphs.
      if (attempt == 1) {
        request.flags |= HB_BUFFER_FLAG_PRESERVE_DEFAULT_IGNORABLES;
      }
      if (!fillBuffer(impl.buffer.get(), impl.window, request)) {
        return std::unexpected(
            makeError(HarfbuzzError::out_of_memory, operation, "the HarfBuzz buffer"));
      }
      if (hb_shape_full(face->font.get(), impl.buffer.get(), impl.features.data(),
                        static_cast<unsigned>(impl.features.size()), shaper_list) == 0 ||
          hb_buffer_allocation_successful(impl.buffer.get()) == 0) {
        return std::unexpected(
            makeError(HarfbuzzError::backend_failure, operation, "hb_shape_full refused the run"));
      }
      count = hb_buffer_get_length(impl.buffer.get());
      if (count != 0) {
        break;
      }
    }
    if (count == 0) {
      return std::unexpected(makeError(HarfbuzzError::backend_failure, operation,
                                       "HarfBuzz produced no glyph for the run"));
    }
    if (count > impl.limits.max_run_glyphs) {
      return std::unexpected(makeError(HarfbuzzError::limit_exceeded, operation,
                                       std::to_string(count) + " glyphs for one run, more than " +
                                           std::to_string(impl.limits.max_run_glyphs)));
    }

    const hb_glyph_info_t *infos = hb_buffer_get_glyph_infos(impl.buffer.get(), nullptr);
    const hb_glyph_position_t *positions =
        hb_buffer_get_glyph_positions(impl.buffer.get(), nullptr);
    out.glyphs.reserve(before + count);
    for (unsigned i = 0; i < count; ++i) {
      const hb_glyph_info_t &info = infos[i];
      const hb_glyph_position_t &position = positions[i];
      if (info.cluster >= window_end - window_begin || window_begin + info.cluster < run.cp_begin ||
          window_begin + info.cluster >= run.cp_end) {
        out.glyphs.resize(before);
        return std::unexpected(
            makeError(HarfbuzzError::backend_failure, operation,
                      "glyph " + std::to_string(i) + " has a cluster outside the run"));
      }
      if (position.x_advance < 0 || position.y_advance != 0 ||
          position.y_offset == std::numeric_limits<std::int32_t>::min()) {
        out.glyphs.resize(before);
        return std::unexpected(
            makeError(HarfbuzzError::unrepresentable_output, operation,
                      "glyph " + std::to_string(i) + " of the run has x_advance " +
                          std::to_string(position.x_advance) + " and y_advance " +
                          std::to_string(position.y_advance) +
                          " (the contract needs a non-negative x_advance and a y_advance of 0)"));
      }
      asset::ShapedGlyph glyph;
      glyph.glyph = asset::GlyphKey{run.font, asset::GlyphId{info.codepoint}};
      glyph.x_advance = position.x_advance;
      glyph.y_advance = 0;
      glyph.x_offset = position.x_offset;
      glyph.y_offset = -position.y_offset; // HarfBuzz is y up, the contract y down
      glyph.cluster = codepoints[window_begin + info.cluster].byte_offset;
      glyph.flags = asset::ShapedGlyphFlags::none;
      if ((hb_glyph_info_get_glyph_flags(&info) & HB_GLYPH_FLAG_UNSAFE_TO_BREAK) != 0) {
        glyph.flags = glyph.flags | asset::ShapedGlyphFlags::unsafe_to_break;
      }
      if (info.codepoint == 0) {
        glyph.flags = glyph.flags | asset::ShapedGlyphFlags::notdef;
      }
      out.glyphs.push_back(glyph);
    }

    // The contract's cluster rules; HarfBuzz's monotone cluster level already guarantees them, so
    // a violation is a backend fault and never repaired here.
    bool clusters_ok = true;
    for (std::size_t g = before + 1; g < out.glyphs.size() && clusters_ok; ++g) {
      clusters_ok = rtl ? out.glyphs[g].cluster <= out.glyphs[g - 1].cluster
                        : out.glyphs[g].cluster >= out.glyphs[g - 1].cluster;
    }
    const std::uint32_t first_logical = (rtl ? out.glyphs.back() : out.glyphs[before]).cluster;
    if (!clusters_ok || first_logical != run.text_begin) {
      out.glyphs.resize(before);
      return std::unexpected(makeError(HarfbuzzError::backend_failure, operation,
                                       "the clusters of HarfBuzz's output are not monotone or do "
                                       "not start at the run's first byte"));
    }
    return {};
  } catch (const std::bad_alloc &) {
    out.glyphs.resize(std::min(before, out.glyphs.size()));
    return std::unexpected(terreate::Error{make_error_code(HarfbuzzError::out_of_memory)});
  }
}

} // namespace terreate::adapter::asset_harfbuzz
