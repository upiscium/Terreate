#ifndef TERREATE_ADAPTER_ASSET_FREETYPE_FREETYPE_BACKEND_HPP
#define TERREATE_ADAPTER_ASSET_FREETYPE_FREETYPE_BACKEND_HPP

// The ONLY place that includes FreeType headers (the include-boundary test enforces it). The
// includes use the direct forms below, never the FT_FREETYPE_H macro forms, so the boundary check
// can see them. Nothing here is part of the public API.
#include <freetype/freetype.h>
#include <freetype/fterrors.h>
#include <freetype/ftfntfmt.h>
#include <freetype/ftmodapi.h>
#include <freetype/ftoutln.h>
#include <freetype/ftsystem.h>
#include <freetype/tttables.h>
#include <ft2build.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <memory>

namespace terreate::adapter::asset_freetype::backend {

/// The allocator handed to FT_New_Library: it counts the bytes FreeType holds at once and fails an
/// allocation that would exceed the limit. Each block carries a 16-byte header with its size, so
/// frees and reallocations are exact. The object must outlive the library that uses it and must not
/// move (FreeType keeps a pointer to the record inside it).
class MemoryBudget {
public:
  explicit MemoryBudget(std::uint64_t limit) noexcept : limit_(limit) {
    record_.user = this;
    record_.alloc = &MemoryBudget::allocate;
    record_.free = &MemoryBudget::release;
    record_.realloc = &MemoryBudget::reallocate<>;
  }
  MemoryBudget(const MemoryBudget &) = delete;
  MemoryBudget &operator=(const MemoryBudget &) = delete;
  MemoryBudget(MemoryBudget &&) = delete;
  MemoryBudget &operator=(MemoryBudget &&) = delete;
  ~MemoryBudget() = default;

  /// The record to pass to FT_New_Library.
  [[nodiscard]] auto memory() noexcept -> FT_Memory { return &record_; }
  /// Whether any allocation was refused (by the limit or by the system).
  [[nodiscard]] auto exceeded() const noexcept -> bool { return exceeded_; }
  /// The bytes held right now.
  [[nodiscard]] auto live() const noexcept -> std::uint64_t { return live_; }
  /// The bytes that may still be allocated before the limit is reached.
  [[nodiscard]] auto remaining() const noexcept -> std::uint64_t {
    return live_ < limit_ ? limit_ - live_ : 0;
  }
  /// Forgets a refused allocation, so that the next operation reports only its own. A refusal is
  /// sticky until then: `exceeded()` stays true.
  void resetExceeded() noexcept { exceeded_ = false; }

private:
  static constexpr std::size_t header_size = 16;

  static auto self(FT_Memory memory) noexcept -> MemoryBudget * {
    return static_cast<MemoryBudget *>(memory->user);
  }

  static auto allocate(FT_Memory memory, long size) noexcept -> void * {
    return self(memory)->take(size);
  }

  static void release(FT_Memory memory, void *block) noexcept { self(memory)->give(block); }

  // FreeType fixes this signature (two adjacent longs); distinct template parameters keep the
  // two sizes from being swappable by mistake.
  template <typename CurrentSize = long, typename NewSize = long>
  static auto reallocate(FT_Memory memory, CurrentSize current_size, NewSize new_size,
                         void *block) noexcept -> void * {
    (void)current_size; // the block header is the truth about the old size
    return self(memory)->resize(new_size, block);
  }

  [[nodiscard]] auto take(long size) noexcept -> void * {
    if (size <= 0) {
      return nullptr;
    }
    const auto bytes = static_cast<std::uint64_t>(size);
    if (bytes > limit_ || live_ > limit_ - bytes) {
      exceeded_ = true;
      return nullptr;
    }
    auto *raw =
        static_cast<unsigned char *>(std::malloc(header_size + static_cast<std::size_t>(bytes)));
    if (raw == nullptr) {
      exceeded_ = true;
      return nullptr;
    }
    std::memcpy(raw, &bytes, sizeof bytes);
    live_ += bytes;
    return raw + header_size;
  }

  void give(void *block) noexcept {
    if (block == nullptr) {
      return;
    }
    auto *raw = static_cast<unsigned char *>(block) - header_size;
    std::uint64_t bytes = 0;
    std::memcpy(&bytes, raw, sizeof bytes);
    live_ -= bytes;
    std::free(raw);
  }

  [[nodiscard]] auto resize(long new_size, void *block) noexcept -> void * {
    if (block == nullptr) {
      return take(new_size);
    }
    if (new_size <= 0) {
      give(block);
      return nullptr;
    }
    auto *raw = static_cast<unsigned char *>(block) - header_size;
    std::uint64_t old_bytes = 0;
    std::memcpy(&old_bytes, raw, sizeof old_bytes);
    const auto bytes = static_cast<std::uint64_t>(new_size);
    const std::uint64_t others = live_ - old_bytes;
    if (bytes > limit_ || others > limit_ - bytes) {
      exceeded_ = true;
      return nullptr; // the old block stays valid, as realloc does
    }
    auto *grown = static_cast<unsigned char *>(
        std::realloc(raw, header_size + static_cast<std::size_t>(bytes)));
    if (grown == nullptr) {
      exceeded_ = true;
      return nullptr;
    }
    std::memcpy(grown, &bytes, sizeof bytes);
    live_ = others + bytes;
    return grown + header_size;
  }

  FT_MemoryRec_ record_{};
  std::uint64_t limit_ = 0;
  std::uint64_t live_ = 0;
  bool exceeded_ = false;
};

/// Releases a library (and the modules and faces still in it).
struct LibraryDeleter {
  void operator()(FT_Library library) const noexcept {
    if (library != nullptr) {
      (void)FT_Done_Library(library);
    }
  }
};

/// Releases a face.
struct FaceDeleter {
  void operator()(FT_Face face) const noexcept {
    if (face != nullptr) {
      (void)FT_Done_Face(face);
    }
  }
};

using LibraryHandle = std::unique_ptr<FT_LibraryRec_, LibraryDeleter>;
using FaceHandle = std::unique_ptr<FT_FaceRec_, FaceDeleter>;

} // namespace terreate::adapter::asset_freetype::backend

#endif // TERREATE_ADAPTER_ASSET_FREETYPE_FREETYPE_BACKEND_HPP
