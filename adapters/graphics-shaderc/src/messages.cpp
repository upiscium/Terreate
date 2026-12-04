#include <terreate/adapter/graphics_shaderc/messages.hpp>

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>

namespace terreate::adapter::graphics_shaderc {
namespace {

using graphics::ShaderCompileDiagnostic;
using graphics::ShaderDiagnosticSeverity;

// A severity word is short ("internal error" is the longest); a longer prefix is not one.
constexpr std::size_t max_severity_word = 24;

bool isDigit(char c) noexcept { return c >= '0' && c <= '9'; }
bool isSpace(char c) noexcept { return c == ' ' || c == '\t'; }

char lower(char c) noexcept {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool equalsLower(std::string_view text, std::string_view lowercase_word) noexcept {
  return text.size() == lowercase_word.size() &&
         std::ranges::equal(text, lowercase_word,
                            [](char a, char b) noexcept { return lower(a) == b; });
}

std::string_view trim(std::string_view text) noexcept {
  while (!text.empty() && isSpace(text.front()))
    text.remove_prefix(1);
  while (!text.empty() && (isSpace(text.back()) || text.back() == '\r'))
    text.remove_suffix(1);
  return text;
}

/// The severity a word names; false for any other word.
bool severityOf(std::string_view word, ShaderDiagnosticSeverity &severity) noexcept {
  word = trim(word);
  if (equalsLower(word, "error") || equalsLower(word, "fatal error") ||
      equalsLower(word, "internal error") || equalsLower(word, "unknown error")) {
    severity = ShaderDiagnosticSeverity::error;
    return true;
  }
  if (equalsLower(word, "warning")) {
    severity = ShaderDiagnosticSeverity::warning;
    return true;
  }
  if (equalsLower(word, "note") || equalsLower(word, "info") || equalsLower(word, "remark")) {
    severity = ShaderDiagnosticSeverity::note;
    return true;
  }
  return false;
}

/// A decimal number at the start of `text` (removed from it). A number of more than 9 digits is
/// consumed but unknown (0): a position never overflows. False when there is no digit.
bool takeNumber(std::string_view &text, std::uint32_t &value) noexcept {
  std::size_t digits = 0;
  while (digits < text.size() && isDigit(text[digits]))
    ++digits;
  if (digits == 0)
    return false;
  std::uint32_t parsed = 0;
  if (digits <= 9) {
    for (std::size_t i = 0; i < digits; ++i)
      parsed = (parsed * 10U) + static_cast<std::uint32_t>(text[i] - '0');
  }
  text.remove_prefix(digits);
  value = digits <= 9 ? parsed : 0U;
  return true;
}

/// A recognized message header and where it was found.
struct Header {
  ShaderDiagnosticSeverity severity = ShaderDiagnosticSeverity::error;
  std::uint32_t line = 0;
  std::uint32_t column = 0;
  std::string_view source{};
  std::string_view message{};
};

/// `rest` follows `source:` (or is the whole line for a message without a source): an optional
/// line, an optional column, then the severity word and a colon.
bool parseAfterSource(std::string_view rest, Header &header) noexcept {
  std::uint32_t line = 0;
  std::uint32_t column = 0;
  std::string_view cursor = rest;
  const bool has_line = takeNumber(cursor, line);
  if (has_line) {
    if (cursor.size() >= 2 && cursor.front() == ':' && isDigit(cursor[1])) {
      cursor.remove_prefix(1);
      takeNumber(cursor, column);
    }
    if (cursor.empty() || cursor.front() != ':')
      return false;
    cursor.remove_prefix(1);
  }
  while (!cursor.empty() && isSpace(cursor.front()))
    cursor.remove_prefix(1);
  const std::size_t colon = cursor.find(':');
  if (colon == std::string_view::npos || colon > max_severity_word)
    return false;
  ShaderDiagnosticSeverity severity = ShaderDiagnosticSeverity::error;
  if (!severityOf(cursor.substr(0, colon), severity))
    return false;
  header.severity = severity;
  header.line = line;
  header.column = column;
  header.message = trim(cursor.substr(colon + 1));
  return true;
}

/// The names in `known` first (the longest first); then a line that starts with a severity word;
/// then the leftmost `:` after which a header follows (the text before it is the source).
bool parseHeader(std::string_view line, std::span<const std::string_view> known,
                 Header &header) noexcept {
  for (const std::string_view name : known) {
    if (line.size() <= name.size() || line[name.size()] != ':' || !line.starts_with(name))
      continue;
    if (parseAfterSource(line.substr(name.size() + 1), header)) {
      header.source = name;
      return true;
    }
  }
  const std::size_t first = line.find(':');
  if (first == std::string_view::npos)
    return false;
  ShaderDiagnosticSeverity severity = ShaderDiagnosticSeverity::error;
  if (first <= max_severity_word && severityOf(line.substr(0, first), severity)) {
    header = Header{};
    header.severity = severity;
    header.message = trim(line.substr(first + 1));
    return true;
  }
  for (std::size_t colon = first; colon != std::string_view::npos;
       colon = line.find(':', colon + 1)) {
    if (colon == 0)
      continue;
    if (parseAfterSource(line.substr(colon + 1), header)) {
      header.source = line.substr(0, colon);
      return true;
    }
  }
  return false;
}

/// shaderc's summary line: "2 errors generated.", "1 warning generated.".
bool isSummary(std::string_view line) noexcept {
  if (line.empty() || !isDigit(line.front()))
    return false;
  if (line.ends_with('.'))
    line.remove_suffix(1);
  return line.ends_with(" generated") && (line.find("error") != std::string_view::npos ||
                                          line.find("warning") != std::string_view::npos);
}

std::string cut(std::string_view text, std::size_t limit) {
  if (text.size() <= limit)
    return std::string{text};
  std::string result{text.substr(0, limit)};
  result += "...";
  return result;
}

/// One recognized diagnostic before it is built: the header and where its lines are in the text.
struct Entry {
  std::size_t ordinal = 0;
  Header header{};
  /// The offsets of the first line and of the end of the last line that belongs to it.
  std::size_t begin = 0;
  std::size_t first_end = 0;
  std::size_t last_end = 0;
};

ShaderCompileDiagnostic build(std::string_view text, const Entry &entry, std::size_t text_limit) {
  ShaderCompileDiagnostic diagnostic;
  diagnostic.severity = entry.header.severity;
  diagnostic.location.source = std::string{entry.header.source};
  diagnostic.location.line = entry.header.line;
  diagnostic.location.column = entry.header.column;
  std::string message{entry.header.message};
  // The continuation lines: the text after the first line.
  std::size_t position = entry.first_end;
  while (position < entry.last_end && message.size() <= text_limit) {
    ++position; // the newline
    std::size_t end = text.find('\n', position);
    if (end == std::string_view::npos || end > entry.last_end)
      end = entry.last_end;
    const std::string_view one = trim(text.substr(position, end - position));
    if (!one.empty()) {
      message += '\n';
      message.append(one);
    }
    position = end;
  }
  const std::string_view first_line = trim(text.substr(entry.begin, entry.first_end - entry.begin));
  if (message.empty())
    message = std::string{first_line};
  if (message.empty())
    message = "(no message)";
  diagnostic.message = cut(message, text_limit);
  std::string_view raw = text.substr(entry.begin, entry.last_end - entry.begin);
  while (!raw.empty() && (raw.back() == '\r' || raw.back() == '\n'))
    raw.remove_suffix(1);
  diagnostic.raw_text = cut(raw, text_limit);
  return diagnostic;
}

} // namespace

auto parseShadercMessages(std::string_view text, std::span<const std::string_view> known_sources,
                          const ShadercMessageLimits &limits) -> ParsedShadercMessages {
  ParsedShadercMessages parsed;
  const std::size_t cap = std::max<std::size_t>(limits.max_diagnostics, 1);

  std::vector<std::string_view> known;
  known.reserve(known_sources.size());
  for (const std::string_view name : known_sources) {
    if (!name.empty() && std::ranges::find(known, name) == known.end())
      known.push_back(name);
  }
  std::ranges::stable_sort(
      known, [](std::string_view a, std::string_view b) noexcept { return a.size() > b.size(); });

  // Only `cap` errors and `cap` others are ever stored; the rest is counted, so hostile text cannot
  // grow the memory beyond the cap.
  enum class Where : std::uint8_t { none, errors, others, dropped };
  std::vector<Entry> errors;
  std::vector<Entry> others;
  std::size_t recognized = 0;
  Where current = Where::none;

  std::size_t position = 0;
  while (position < text.size()) {
    std::size_t end = text.find('\n', position);
    if (end == std::string_view::npos)
      end = text.size();
    const std::size_t begin = position;
    position = end + 1;
    const std::string_view line = trim(text.substr(begin, end - begin));
    if (line.empty() || isSummary(line))
      continue;

    Header header;
    if (parseHeader(line, known, header)) {
      ++recognized;
      auto &list = header.severity == ShaderDiagnosticSeverity::error ? errors : others;
      if (list.size() < cap) {
        list.push_back(Entry{recognized, header, begin, end, end});
        current =
            header.severity == ShaderDiagnosticSeverity::error ? Where::errors : Where::others;
      } else {
        current = Where::dropped;
      }
      continue;
    }
    if (current == Where::errors) {
      errors.back().last_end = end;
    } else if (current == Where::others) {
      others.back().last_end = end;
    } else if (current == Where::none) {
      // Text before any header: a note without a location.
      ++recognized;
      if (others.size() < cap) {
        Header note;
        note.severity = ShaderDiagnosticSeverity::note;
        note.message = line;
        others.push_back(Entry{recognized, note, begin, end, end});
        current = Where::others;
      } else {
        current = Where::dropped;
      }
    }
  }

  const std::size_t keep_errors = errors.size();
  const std::size_t keep_others = std::min(others.size(), cap - keep_errors);
  std::vector<const Entry *> kept;
  kept.reserve(keep_errors + keep_others);
  for (std::size_t i = 0; i < keep_errors; ++i)
    kept.push_back(&errors[i]);
  for (std::size_t i = 0; i < keep_others; ++i)
    kept.push_back(&others[i]);
  std::ranges::sort(
      kept, [](const Entry *a, const Entry *b) noexcept { return a->ordinal < b->ordinal; });
  parsed.diagnostics.reserve(kept.size());
  for (const Entry *entry : kept)
    parsed.diagnostics.push_back(build(text, *entry, limits.max_text_bytes));
  parsed.dropped = recognized - kept.size();
  parsed.truncated = parsed.dropped != 0;
  return parsed;
}

} // namespace terreate::adapter::graphics_shaderc
