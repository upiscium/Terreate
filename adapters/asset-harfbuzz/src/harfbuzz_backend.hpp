#ifndef TERREATE_ADAPTER_ASSET_HARFBUZZ_HARFBUZZ_BACKEND_HPP
#define TERREATE_ADAPTER_ASSET_HARFBUZZ_HARFBUZZ_BACKEND_HPP

// The ONLY place that includes HarfBuzz headers (the include-boundary test enforces it). The
// includes use the direct forms below (`<hb.h>`, `<hb-ot.h>`) so the boundary check can see them.
// Nothing here is part of the public API.
#include <hb-ot.h>
#include <hb.h>

#include <memory>

namespace terreate::adapter::asset_harfbuzz::backend {

/// Deleters for the HarfBuzz reference-counted objects: each owner holds exactly one reference and
/// drops it. HarfBuzz objects are never shared between owners here.
struct BlobDeleter {
  void operator()(hb_blob_t *blob) const noexcept { hb_blob_destroy(blob); }
};
struct FaceDeleter {
  void operator()(hb_face_t *face) const noexcept { hb_face_destroy(face); }
};
struct FontDeleter {
  void operator()(hb_font_t *font) const noexcept { hb_font_destroy(font); }
};
struct BufferDeleter {
  void operator()(hb_buffer_t *buffer) const noexcept { hb_buffer_destroy(buffer); }
};

using Blob = std::unique_ptr<hb_blob_t, BlobDeleter>;
using Face = std::unique_ptr<hb_face_t, FaceDeleter>;
using Font = std::unique_ptr<hb_font_t, FontDeleter>;
using Buffer = std::unique_ptr<hb_buffer_t, BufferDeleter>;

} // namespace terreate::adapter::asset_harfbuzz::backend

#endif // TERREATE_ADAPTER_ASSET_HARFBUZZ_HARFBUZZ_BACKEND_HPP
