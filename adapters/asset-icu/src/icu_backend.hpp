#ifndef TERREATE_ADAPTER_ASSET_ICU_ICU_BACKEND_HPP
#define TERREATE_ADAPTER_ASSET_ICU_ICU_BACKEND_HPP

// The ONLY place that includes ICU headers (the include-boundary test enforces it). The includes
// use the `<unicode/...>` form so the boundary check can see them. Nothing here is part of the
// public API. Only ICU's C API is used (no icu:: C++ type, no U_USING_ICU_NAMESPACE).
#include <unicode/ubidi.h>
#include <unicode/ubrk.h>
#include <unicode/uchar.h>
#include <unicode/uloc.h>
#include <unicode/utext.h>
#include <unicode/utypes.h>
#include <unicode/uversion.h>

#include <memory>

namespace terreate::adapter::asset_icu::backend {

/// Deleters for the ICU objects: each owner holds exactly one and closes it.
struct BreakIteratorDeleter {
  void operator()(UBreakIterator *iterator) const noexcept { ubrk_close(iterator); }
};
struct TextDeleter {
  void operator()(UText *text) const noexcept { utext_close(text); }
};
struct BidiDeleter {
  void operator()(UBiDi *bidi) const noexcept { ubidi_close(bidi); }
};

using BreakIterator = std::unique_ptr<UBreakIterator, BreakIteratorDeleter>;
using Text = std::unique_ptr<UText, TextDeleter>;
using Bidi = std::unique_ptr<UBiDi, BidiDeleter>;

} // namespace terreate::adapter::asset_icu::backend

#endif // TERREATE_ADAPTER_ASSET_ICU_ICU_BACKEND_HPP
