#ifndef TERREATE_ADAPTER_ASSET_FREETYPE_RASTERIZER_HPP
#define TERREATE_ADAPTER_ASSET_FREETYPE_RASTERIZER_HPP

#include <cstdint>
#include <memory>
#include <system_error>

#include <terreate/asset/decode.hpp>
#include <terreate/asset/font.hpp>
#include <terreate/core/result.hpp>

/// The FreeType Adapter (#527): opens one TrueType or OpenType face from application-provided bytes
/// and describes it as an `asset::FontFace`. It implements the font contracts of Asset
/// (`asset::FontSource`, `asset::FontFace`, `asset::FontLimits`, `asset::DecodeLimits`) with one
/// backend, FreeType, which is a private implementation detail: no public header includes it and
/// a consumer of Asset alone needs no FreeType.
///
/// The Adapter reads only the bytes it is given. It never opens a file, creates no thread, keeps no
/// global state and reads no environment variable (in particular not FreeType's
/// `FREETYPE_PROPERTIES`). Glyph metrics and glyph rasterization are not part of this header yet.
///
/// FreeType is NOT sandboxed and has no time bound. This Adapter is a baseline decoder, not a
/// hardened one: fonts from untrusted sources should be processed in a separate, restricted
/// process. See the architecture page (asset_freetype.md).
namespace terreate::adapter::asset_freetype {

/// The failures of this Adapter. Values start at 1; new values are appended, never reordered.
/// A size failure of the input is the shared `asset::DecodeError::input_too_large`, a failure
/// of the resulting description is the Asset `asset::FontError`; both are returned unchanged.
enum class FreetypeError : std::uint8_t {
  /// The bytes are not a valid font: too short, truncated or corrupt for their container.
  malformed_font = 1,
  /// The container is not one this Adapter opens (WOFF, WOFF2 and unrecognized signatures; the
  /// message names it).
  unsupported_container,
  /// The face is not a scalable outline face (for example a bitmap-only font).
  unsupported_font_kind,
  /// A glyph cannot be represented (reserved for glyph access; not produced by `open`).
  unsupported_glyph,
  /// `FontSource::face_index` is not a face of the container, or selects a named instance
  /// (a nonzero upper 16 bits).
  invalid_face_index,
  /// `FontSource::container` names a container that the bytes contradict.
  container_mismatch,
  /// An option is not allowed (the `FontOpenOptions::id` is 0).
  invalid_option,
  /// The backend's memory budget (`FreetypeLimits::max_memory_bytes`) or an allocation failed.
  out_of_memory,
  /// A count of the font is above a `asset::FontLimits` value the Adapter checks while reading (the
  /// number of faces of a collection, the number of coverage ranges); the message names it.
  limit_exceeded,
  /// FreeType reported an error that has no more specific name; the FreeType error code is in the
  /// message (the raw code is never part of the API).
  backend_failure,
  /// The FreeType library loaded at run time is not the release of the headers the Adapter was
  /// built with.
  backend_version_mismatch,
  /// A FontRasterizer that was moved from was used (checked by `FontRasterizer::check`).
  invalid_rasterizer,
};

/// The category of FreetypeError codes (name "terreate.adapter.asset_freetype").
[[nodiscard]] auto freetype_error_category() noexcept -> const std::error_category &;
/// Makes the std::error_code of a FreetypeError.
[[nodiscard]] auto make_error_code(FreetypeError error) noexcept -> std::error_code;

/// The bounds this Adapter puts on the backend itself (the bounds of the font description are
/// `asset::FontLimits`, those of the input `asset::DecodeLimits`). Like them, a value-initialized
/// FreetypeLimits holds the conservative numbers below and `defaultFreetypeLimits()` returns them.
/// Fields are appended when later work needs them.
struct FreetypeLimits {
  /// The most memory FreeType may hold at once for one FontRasterizer, counted by the allocator
  /// the Adapter gives it (the copy of the input is not part of it): 64 MiB. Exceeding it makes
  /// the allocation fail and the operation report `FreetypeError::out_of_memory`.
  std::uint64_t max_memory_bytes = 64ULL * 1024 * 1024;
  /// The longest family, style or PostScript name kept in the description, in bytes: 256. A
  /// longer name is cut at a UTF-8 character boundary and the cut is recorded in a custom entry.
  std::uint32_t max_name_bytes = 256;
};

/// The conservative default limits (a value-initialized FreetypeLimits).
[[nodiscard]] auto defaultFreetypeLimits() noexcept -> FreetypeLimits;

/// What the first bytes of a font file say about its container.
struct FontContainerInfo {
  /// The container recognized from the signature: `ttf` (0x00010000 or `true`), `otf` (`OTTO`),
  /// `ttc` (`ttcf`), `woff` (`wOFF`), `woff2` (`wOF2`), or `unknown`.
  asset::FontContainer container = asset::FontContainer::unknown;
  /// The faces the container announces: the number in the header of a `ttc`, 1 for the other
  /// recognized containers, 0 for `unknown`.
  std::uint32_t face_count = 0;
};

/// Reads the signature (and, for a collection, the face count) of font bytes. It looks at the
/// first 4 (collection: 12) bytes only and calls no backend function, so it needs no FreeType at
/// run time and it does not validate the font.
///
/// Fails with `FreetypeError::malformed_font` for fewer than 4 bytes, or for a collection with
/// fewer than 12 bytes or a face count of 0. An unrecognized signature is not an error:
/// `container` is `unknown`.
[[nodiscard]] auto inspectFontContainer(asset::ByteView bytes)
    -> terreate::Result<FontContainerInfo>;

/// The options of one open. Plain data with documented defaults, except for the id.
struct FontOpenOptions {
  /// The identity of the opened face in the application's FontSet; required and not 0
  /// (`FreetypeError::invalid_option` otherwise).
  asset::FontId id{};
  /// The limits of the input (`max_input_bytes` is the one used). Inputs of 2 GiB and more are
  /// always refused, whatever the limit says, because FreeType takes a 32-bit-safe length.
  asset::DecodeLimits limits{};
  /// The limits of the description (`max_faces`, `max_glyphs_per_face`, `max_coverage_ranges`).
  asset::FontLimits font_limits{};
  /// The limits of the backend.
  FreetypeLimits ft_limits{};
};

/// One open font face: a move-only owner of ONE FreeType library and ONE face, plus a private copy
/// of the font bytes (FreeType reads them for as long as the face lives).
///
/// The library is created with an allocator that counts bytes against
/// `FreetypeLimits::max_memory_bytes`, with the default module set minus the Type 1, CID, PFR,
/// Type 42, Windows FNT, PCF and BDF drivers and the auto-hinter, and never reads the environment.
///
/// Threading: one FontRasterizer is for one thread at a time. Its methods are not safe for
/// concurrent calls, not even const ones, and it has no internal lock. Parallel use means one
/// FontRasterizer per thread (each is independent: FreeType keeps no process-wide state here).
///
/// A FontRasterizer that was moved from owns nothing: `valid()` is false, `check()` fails with
/// `FreetypeError::invalid_rasterizer`, and `face()` returns an empty description (id 0).
class FontRasterizer {
public:
  /// Opens the face `source.face_index` of `source.bytes`.
  ///
  /// The order is fixed and every step that can reject does so before the next allocates: the
  /// options (`invalid_option`), the input size (`asset::DecodeError::input_too_large` against
  /// `options.limits`, and always at 2 GiB), the signature (`malformed_font` for fewer than 4
  /// bytes, `container_mismatch` when `source.container` is not `unknown` and differs from it,
  /// `unsupported_container` for WOFF, WOFF2 and unrecognized signatures), the face index
  /// (`invalid_face_index` for a nonzero upper 16 bits, `limit_exceeded` for a collection of more
  /// than `font_limits.max_faces` faces, `invalid_face_index` for an index not below the face
  /// count), then the backend (library creation, the version check `backend_version_mismatch`, the
  /// face: `malformed_font`, `out_of_memory`, `backend_failure`), the kind (`unsupported_font_kind`
  /// unless scalable) and the description, which is checked with
  /// `asset::validate(FontFace, font_limits)` before it is returned (its `asset::FontError` is
  /// returned unchanged). A truncated, corrupt or hostile input fails with a named error; the
  /// Adapter never reads outside `source.bytes`. FreeType itself is not hardened (see above).
  ///
  /// `source.bytes` is copied; the caller may free it after the call. Bitmap strikes are never
  /// loaded.
  [[nodiscard]] static auto open(const asset::FontSource &source, const FontOpenOptions &options)
      -> terreate::Result<FontRasterizer>;

  FontRasterizer(const FontRasterizer &) = delete;
  FontRasterizer &operator=(const FontRasterizer &) = delete;
  /// Takes over the library, face and bytes; `other` becomes invalid.
  FontRasterizer(FontRasterizer &&other) noexcept;
  /// Releases the current face and library and takes over those of `other`.
  FontRasterizer &operator=(FontRasterizer &&other) noexcept;
  /// Releases the face and the library.
  ~FontRasterizer();

  /// Whether this object owns a face (false after it was moved from).
  [[nodiscard]] auto valid() const noexcept -> bool;
  /// Succeeds when `valid()`; otherwise fails with `FreetypeError::invalid_rasterizer`.
  [[nodiscard]] auto check() const -> terreate::Result<void>;

  /// The description of the face: an owning value read once at open and valid under
  /// `asset::validate(FontFace, FontLimits)`. The same bytes and options give the same value.
  ///
  /// The reference is valid as long as this object is not destroyed or moved from.
  ///
  /// Mapping (font units, y up): `units` is `units_per_EM`; `metrics.ascender`/`descender` are the
  /// face's; `line_gap` is `max(0, height - (ascender - descender))` (a clamp is recorded in the
  /// custom entry `freetype.line_gap_clamped`); `cap_height` and `x_height` come from the OS/2
  /// table when its version is at least 2 and the value is not negative, else they are empty; the
  /// underline values are the face's (a negative thickness is empty); `glyph_count` is the glyph
  /// count; `flags.scalable` is true, `flags.color` is `FT_HAS_COLOR` (with an `unsupported` entry
  /// `color_glyphs`: color glyphs are not rendered), `flags.variable` is `FT_HAS_MULTIPLE_MASTERS`
  /// (with an `unsupported` entry `variable_axes`: the default instance is described, no axis is
  /// ever set) and `flags.vertical` is `FT_HAS_VERTICAL`. `coverage` is the Unicode character map
  /// as merged ranges (none: empty, with an `unsupported` entry `cmap.no_unicode`). Custom entries,
  /// in this order: `freetype.version` (the library's release), `freetype.format`,
  /// `freetype.container` (`ttf`, `otf` or `ttc`), `freetype.face_index`, `freetype.num_faces`,
  /// `freetype.postscript_name` (when the face has one), and `freetype.line_gap_clamped`,
  /// `freetype.family_truncated`, `freetype.style_truncated`, `freetype.postscript_name_truncated`
  /// when they apply.
  [[nodiscard]] auto face() const noexcept -> const asset::FontFace &;

private:
  struct Impl;
  explicit FontRasterizer(std::unique_ptr<Impl> impl) noexcept;
  std::unique_ptr<Impl> impl_;
};

} // namespace terreate::adapter::asset_freetype

namespace std {
/// Lets FreetypeError convert to std::error_code.
template <>
struct is_error_code_enum<terreate::adapter::asset_freetype::FreetypeError> : true_type {};
} // namespace std

#endif // TERREATE_ADAPTER_ASSET_FREETYPE_RASTERIZER_HPP
