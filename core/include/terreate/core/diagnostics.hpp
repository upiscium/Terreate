#ifndef TERREATE_CORE_DIAGNOSTICS_HPP
#define TERREATE_CORE_DIAGNOSTICS_HPP

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <type_traits>
#include <vector>

namespace terreate {

/// The severity assigned by the producer of a diagnostic.
enum class DiagnosticSeverity : std::uint8_t {
  verbose,
  info,
  warning,
  error,
};

/// A machine-readable diagnostic code owned by the event.
struct DiagnosticCode {
  std::string name{};
  std::int64_t value = 0;
};

/// An object referenced by a diagnostic.
///
/// `id` is an owning backend-neutral identifier (for example, `object-42`).
/// `type` is a stable backend-neutral spelling supplied by the translating
/// backend (for example, `resource`). Core deliberately does not depend on a
/// backend object enum or handle representation.
struct DiagnosticObject {
  std::string id{};
  std::string type{};
  std::string name{};
};

/// A structured, backend-neutral diagnostic event.
///
/// Every field in an event is an owning value.  In particular, an event can be
/// copied, moved, or retained by a sink after the producer callback returns;
/// it contains no spans, string views, callback user data, or other borrowed
/// producer state.  Category names are backend-neutral strings supplied by the
/// producer; Core does not prescribe a category vocabulary or ordering.
struct DiagnosticEvent {
  DiagnosticSeverity severity = DiagnosticSeverity::info;
  std::vector<std::string> categories{};
  std::string source{};
  std::string operation{};
  std::optional<DiagnosticCode> code{};
  std::string message{};
  std::string context{};
  std::vector<DiagnosticObject> objects{};
};

/// A small, non-owning synchronous diagnostic destination.
///
/// The bound target is borrowed.  It must outlive this view and every call to
/// emit().  Copying a view copies only its state pointer and callback; it never
/// copies or owns the target.  Binding performs no allocation and is available
/// only for an object lvalue target whose event call is non-throwing.  Delivery
/// occurs immediately on the calling thread, and reentrant emissions are
/// ordinary recursive calls.
///
/// Threading: the view is a plain value of two pointers with no shared state;
/// emit() takes no lock, queues nothing and orders nothing, so two threads that
/// emit through copies of one view run the target concurrently.  Whether that is
/// safe is the target's property, not the view's: a target that can be reached
/// from more than one thread must be safe to call concurrently, or the
/// application must make sure only one thread emits.  The producers that call
/// emit() are the Graphics Debug Utils messenger callback and the Platform GLFW
/// error callback; they run on the thread that raised the message, which
/// Terreate does not choose (see docs/architecture/diagnostics.md, "Threads").
class DiagnosticSinkView {
private:
  using Callback = void (*)(const DiagnosticEvent &, void *) noexcept;

  constexpr DiagnosticSinkView(Callback callback, void *state) noexcept
      : callback_(callback), state_(state) {}

  template <typename Target>
  static void invoke(const DiagnosticEvent &event, void *state) noexcept {
    std::invoke(*static_cast<Target *>(state), event);
  }

  Callback callback_ = nullptr;
  void *state_ = nullptr;

public:
  constexpr DiagnosticSinkView() noexcept = default;

  /// Bind a borrowed callable without allocating or taking ownership of it.
  template <typename Target>
    requires std::is_object_v<Target> && std::is_same_v<Target, std::remove_cv_t<Target>> &&
             std::is_nothrow_invocable_r_v<void, Target &, const DiagnosticEvent &>
  [[nodiscard]] static constexpr DiagnosticSinkView bind(Target &target) noexcept {
    return DiagnosticSinkView{&invoke<Target>, static_cast<void *>(std::addressof(target))};
  }

  [[nodiscard]] constexpr explicit operator bool() const noexcept { return callback_ != nullptr; }

  void emit(const DiagnosticEvent &event) const noexcept {
    if (callback_ != nullptr) {
      callback_(event, state_);
    }
  }
};

} // namespace terreate

#endif // TERREATE_CORE_DIAGNOSTICS_HPP
