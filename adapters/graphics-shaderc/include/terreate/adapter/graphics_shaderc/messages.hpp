#ifndef TERREATE_ADAPTER_GRAPHICS_SHADERC_MESSAGES_HPP
#define TERREATE_ADAPTER_GRAPHICS_SHADERC_MESSAGES_HPP

#include <cstddef>
#include <span>
#include <string_view>
#include <vector>

#include <terreate/graphics/shader_compiler.hpp>

namespace terreate::adapter::graphics_shaderc {

/// The bounds of parseShadercMessages.
struct ShadercMessageLimits {
  /// The most diagnostics returned (at least 1). Errors are kept first: when there are more, every
  /// error up to the cap is kept, the rest of the room is filled with the others, all in text
  /// order; the diagnostics that did not fit are counted in `dropped`.
  std::size_t max_diagnostics = 256;
  /// The longest `message` or `raw_text` kept, in bytes; a longer text is cut and ends with "...".
  std::size_t max_text_bytes = 8192;
};

/// What parseShadercMessages found.
struct ParsedShadercMessages {
  std::vector<graphics::ShaderCompileDiagnostic> diagnostics{};
  /// True when `dropped` is not zero.
  bool truncated = false;
  /// The diagnostics that were recognized but did not fit `max_diagnostics`.
  std::size_t dropped = 0;
};

/// Parses the message text that shaderc returns for a compile (glslang's messages in shaderc's
/// form) into structured diagnostics. Pure text work: it needs no shaderc, never reads a file and
/// never throws except std::bad_alloc; hostile text (very long lines, NUL bytes, binary garbage,
/// thousands of lines) takes time linear in its size and memory bounded by `limits`.
///
/// Recognized, line by line: `source:line: error: message`, `source:line:column: error: message`,
/// `source: error: message` (no line), `error: message` (no location), the severities error,
/// warning and note (also `fatal error`, `internal error`, `unknown error`, `info`, `remark`, in
/// any letter case), and shaderc's summary lines (`2 errors generated.`, which are dropped). A
/// line that is none of these continues the previous diagnostic (its text is appended to
/// `message` after a newline); with no previous diagnostic it becomes a `note`. `source` may
/// contain ':' and spaces: the names in `known_sources` (the primary source name and the identities
/// of the resolved includes) are tried first, longest first; for any other name the leftmost
/// `: <severity>:` splits the line and up to two trailing `:digits` groups are the line and the
/// column. A number that does not fit 32 bits is 0 (unknown). `column` is 0 for every message
/// glslang prints, as it prints none. `raw_text` is the diagnostic's own lines exactly as shaderc
/// wrote them; `message_includes_location` is false (`message` is the text after the severity).
/// `code` stays empty: shaderc and glslang print no stable code.
[[nodiscard]] auto parseShadercMessages(std::string_view text,
                                        std::span<const std::string_view> known_sources,
                                        const ShadercMessageLimits &limits = {})
    -> ParsedShadercMessages;

} // namespace terreate::adapter::graphics_shaderc

#endif // TERREATE_ADAPTER_GRAPHICS_SHADERC_MESSAGES_HPP
