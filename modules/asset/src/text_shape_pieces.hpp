#ifndef TERREATE_ASSET_TEXT_SHAPE_PIECES_HPP
#define TERREATE_ASSET_TEXT_SHAPE_PIECES_HPP

// Internal (not installed): the shaping loop that shapeText and shapeBidiText share. A piece is a
// font run with the direction and the bidi level its ShapedRun gets.
#include <cstdint>
#include <span>

#include <terreate/asset/text_itemize.hpp>
#include <terreate/asset/text_shape.hpp>
#include <terreate/asset/text_shaper.hpp>
#include <terreate/core/result.hpp>

namespace terreate::asset::detail {

struct ShapePiece {
  TextRun run;
  Direction direction;
  std::uint8_t level;
};

// Shapes each piece in order with `shaper` (the request's script, language and features, the
// piece's direction), builds the runs and validates the whole result. May throw std::bad_alloc.
[[nodiscard]] auto shapePieces(const ShapeRequest &request, const FontSet &set, ShaperView shaper,
                               const ShapeLimits &limits,
                               std::span<const DecodedCodepoint> codepoints,
                               std::span<const ShapePiece> pieces) -> terreate::Result<ShapeResult>;

} // namespace terreate::asset::detail

#endif // TERREATE_ASSET_TEXT_SHAPE_PIECES_HPP
