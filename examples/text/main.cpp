// Text drawn with the baseline glyph renderer (#344): hand-placed glyphs from baked atlases, in a
// window. It shows that ONE distance-field bake is drawn sharply at several sizes while a
// coverage raster of the same shapes blurs when it is stretched, and it is the reference for the
// walk-through "Drawing text with a baked atlas" in docs/architecture/asset_graphics_glyph.md.
//
// What is drawn, top to bottom, in a mid-grey window (so a wrong blend state shows):
//   warm lines   a signed distance field baked at 32 px per em, drawn at 32, 64 and 96 px;
//   blue lines   a coverage raster baked at 32 px per em: 32 px (exact, one texel per pixel), then
//                stretched to 64 and 96 px (the `scale` policy: blurry by design);
//   pink line    the frame number in binary (a bar is 1, a ring is 0), rebuilt every frame in a
//                buffer leased from a TransientBufferPool: the dynamic-text recipe.
// By default the "glyphs" are five hand-built analytic shapes (bar, ring, disc, square, triangle)
// composed into words: no font file, no FreeType. With the FreeType Adapter built, `--font <file>`
// draws the ASCII string "Terreate" from a font file instead (an msdf generated from the
// outlines; the pen moves by the font's advances: this is NOT shaping, see text_font.hpp).
//
// The file is one application: a window, a Swapchain and an application-owned frame loop, as in
// examples/triangle and examples/textured_quad (which this file follows: the same options, output
// and error conventions). The glyph work is in text_scene.hpp (shared with an offscreen CTest that
// draws the same scene without a window) and text_content.hpp.
//
// Native calls this file still makes (see examples/textured_quad/README.md, G7):
//   - vkQueueWaitIdle where no present fence proves the presents are done: a generation dropped
//     behind an out_of_date present or on a device without present fences, a pipeline rebuild after
//     a format change, and shutdown, plus the Queue::nativeHandle it needs;
//   - glfwSetWindowSize on Window::nativeHandle (scripted resize only).
// The image layout transitions use recordImageBarrier. The glyph renderer itself
// needs none of them: the atlas is left in shader-read-only layout by the upload, and the instance
// buffers are written by the host before the submission.
//
// Modes: no arguments runs until the window is closed. For tests:
//   --frames N            present N frames, then exit
//   --resize-at K         ask the window system to resize the window at frame K
//   --require-validation  fail unless the validation layer is present and silent
//   --require-resize      needs --resize-at; reports SKIP, never PASS, when the window system does
//                         not resize the window
//   --font <file>         (only with the FreeType Adapter) draw "Terreate" from a font file; with
//                         --text, up to two: the first is the requested font, the second its
//                         fallback for the code points the first does not cover
//   --text "<utf8>"       (needs --font) shape the string with SimpleShaper (one glyph per code
//                         point: no kerning, ligatures, bidi or complex scripts; HarfBuzz is a
//                         later part of #301) and draw it through placeShaped; text_shaped.hpp
//   --em <px>             the draw size of --text or --bidi (default 48)
//   --script <tag>        the declared script of --text (default Latn); a script SimpleShaper
//                         does not serve is rejected with a named error (unsupported_script)
//   --bidi                (needs --font; only with the FreeType, HarfBuzz and ICU Adapters) draw a
//                         bidirectional paragraph (#560): ICU levels, HarfBuzz shaping, ICU line
//                         breaks, layoutBidiLines at --width, placeBidiLayout; text_bidi.hpp. The
//                         text is --text or a built-in Hebrew, Arabic, Latin and digits paragraph.
//                         Not justified; no caret or selection mapping. --em sets the msdf size
//                         and the second --font is a fallback, as with --text; --script is refused
//                         (the script is detected)
//   --width <px>          (needs --bidi) the wrap width and alignment box (default 600)
//   --rtl                 (needs --bidi) force a right to left paragraph (default: the direction of
//                         the first strong character)
//   --ui                  (needs the Asset-Ui Integration; no --font) lay a small UI out with
//                         Terreate::Ui, measure its text through the Asset-Ui bridge (#590) and
//                         draw the text inside the rectangles Ui assigned; the rectangles are
//                         printed. Hand-built shapes only; text_ui.hpp. Without --frames (and with
//                         the Platform-Ui Integration) it also takes live input (#618): Platform
//                         events go through the Integration to Ui's interaction, and every
//                         interaction event, committed character and the text input capabilities
//                         are printed as lines (text_ui_input.hpp)
#include <terreate/graphics/allocator.hpp>
#include <terreate/graphics/barriers.hpp>
#include <terreate/graphics/command_buffer.hpp>
#include <terreate/graphics/command_pool.hpp>
#include <terreate/graphics/completion.hpp>
#include <terreate/graphics/device.hpp>
#include <terreate/graphics/instance.hpp>
#include <terreate/graphics/physical_device.hpp>
#include <terreate/graphics/pipeline_commands.hpp>
#include <terreate/graphics/presentation.hpp>
#include <terreate/graphics/rendering_commands.hpp>
#include <terreate/graphics/submission.hpp>
#include <terreate/graphics/surface.hpp>
#include <terreate/graphics/swapchain.hpp>
#include <terreate/graphics/swapchain_frame.hpp>
#include <terreate/graphics/swapchain_retirement.hpp>
#include <terreate/graphics/synchronization.hpp>
#include <terreate/integration/platform_graphics/surface.hpp>
#include <terreate/platform/events.hpp>
#include <terreate/platform/runtime.hpp>
#include <terreate/platform/window.hpp>

#include "text_content.hpp"
#include "text_scene.hpp"
#if defined(TERREATE_EXAMPLE_TEXT_FREETYPE)
#include "text_font.hpp"
#include "text_shaped.hpp"
#endif
#if defined(TERREATE_EXAMPLE_TEXT_BIDI)
#include "text_bidi.hpp"
#endif
#if defined(TERREATE_EXAMPLE_TEXT_UI)
#include "text_ui.hpp"
#endif
#if defined(TERREATE_EXAMPLE_TEXT_UI_INPUT)
#include "text_ui_input.hpp"
#endif

#define GLFW_INCLUDE_NONE
#include <GLFW/glfw3.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <limits>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>
#include <variant>
#include <vector>

namespace {
namespace graphics = terreate::graphics;
namespace platform = terreate::platform;
namespace integration = terreate::integration::platform_graphics;

struct Options {
  bool require_validation = false;
  bool require_resize = false;
  std::optional<std::size_t> frames{};
  std::optional<std::size_t> resize_at{};
  /// `--font <file>`, once or twice (the second is the fallback font of `--text`).
  std::vector<std::string> fonts{};
  /// `--text "<utf8>"`: shape this string (needs `--font`).
  std::optional<std::string> text{};
  /// `--em <px>`: the draw size of the shaped text.
  float em = 48.0F;
  /// `--script <tag>`: the declared script of `--text`, an ISO 15924 code (default `Latn`).
  std::string script = "Latn";
  bool em_given = false;
  bool script_given = false;
  /// `--bidi`: draw a bidirectional paragraph (`--text`, or the built-in one).
  bool bidi = false;
  /// `--width <px>`: the wrap width of `--bidi`.
  float width = 600.0F;
  bool width_given = false;
  /// `--rtl`: force a right to left paragraph.
  bool rtl = false;
  /// `--ui`: draw a UI laid out by Ui, its text measured by the Asset-Ui bridge.
  bool ui = false;
};

int fail(std::string_view what) {
  std::cerr << "example.text: error: " << what << '\n';
  return 1;
}

template <typename T> int fail(std::string_view what, const terreate::Result<T> &result) {
  std::cerr << "example.text: error: " << what << ": " << result.error().code().message()
            << (result.error().context().empty() ? "" : " in ") << result.error().context() << '\n';
  return 1;
}

bool hasName(const std::vector<std::string> &names, std::string_view wanted) {
  return std::ranges::any_of(names, [&](const auto &name) { return name == wanted; });
}

// Counts validation warnings and errors and prints them.
struct ValidationSink {
  std::atomic<std::size_t> messages{0};
  void operator()(const terreate::DiagnosticEvent &event) noexcept {
    if (event.severity != terreate::DiagnosticSeverity::warning &&
        event.severity != terreate::DiagnosticSeverity::error)
      return;
    for (const auto &category : event.categories) {
      if (category == "VALIDATION") {
        std::cerr << "example.text: validation: " << event.message << '\n';
        messages.fetch_add(1, std::memory_order_relaxed);
        break;
      }
    }
  }
};

// What the run actually did, counted where each path is taken (nothing is
// inferred), and printed on one line at the end so a green run says what it covered.
struct Paths {
  std::size_t acquire_out_of_date = 0;
  std::size_t acquire_suboptimal = 0;
  std::size_t acquire_no_image = 0; // timeout or not_ready
  std::size_t present_out_of_date = 0;
  std::size_t present_suboptimal = 0;
  std::size_t zero_size_waits = 0;
  std::size_t deferred_zero_extent = 0;
  std::size_t recreations = 0;
  std::size_t retired_via_queue = 0;
  std::size_t retired_via_queue_idle = 0;
};

struct Outcome {
  std::size_t presented = 0;
  // --require-resize was given and the window system did not resize the window.
  bool resize_skipped = false;
};

// Everything that belongs to one Swapchain generation. It is dropped (or handed
// to the retirement queue) as a whole when the Swapchain is recreated. The text needs nothing
// else of the Swapchain's extent: the viewport is set every frame from the acquired image, and
// the pipelines depend on the format only.
struct Generation {
  /// One present semaphore per image index: reused only when that index is
  /// acquired again from this same Swapchain.
  std::vector<graphics::Semaphore> render_done{};
  /// One present fence per image index (VK_KHR_swapchain_maintenance1 only).
  std::vector<graphics::Fence> present_fences{};
  /// Which present fences were handed to a present that succeeded.
  std::vector<bool> armed{};
  /// A present returned an error or out_of_date: its fence may never signal, so
  /// this generation is dropped behind a queue idle instead.
  bool tainted = false;
  /// Declared last, so it is destroyed first: before the semaphores and fences
  /// of its images.
  graphics::Swapchain swapchain;
};

// What stays alive behind a Swapchain that went to the retirement queue.
struct Retired {
  std::vector<graphics::Semaphore> render_done{};
  std::vector<graphics::Fence> present_fences{};
};

// The whole first mip level and array layer of a color image.
const vk::ImageSubresourceRange color_range{vk::ImageAspectFlagBits::eColor, 0, 1, 0, 1};

// The string the --font path draws.
constexpr std::string_view font_text = "Terreate";

bool parseOptions(int argc, char **argv, Options &options) {
  for (int i = 1; i < argc; ++i) {
    const std::string_view argument{argv[i]};
    const auto number = [&](std::optional<std::size_t> &out) {
      if (i + 1 >= argc)
        return false;
      const std::string_view text{argv[++i]};
      std::size_t value = 0;
      const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
      if (error != std::errc{} || end != text.data() + text.size())
        return false;
      out = value;
      return true;
    };
    if (argument == "--frames") {
      if (!number(options.frames))
        return false;
    } else if (argument == "--resize-at") {
      if (!number(options.resize_at))
        return false;
    } else if (argument == "--require-validation") {
      options.require_validation = true;
    } else if (argument == "--require-resize") {
      options.require_resize = true;
#if defined(TERREATE_EXAMPLE_TEXT_FREETYPE)
    } else if (argument == "--font") {
      if (i + 1 >= argc || options.fonts.size() >= 2)
        return false;
      options.fonts.emplace_back(argv[++i]);
    } else if (argument == "--text") {
      if (i + 1 >= argc)
        return false;
      options.text = argv[++i];
    } else if (argument == "--em") {
      if (i + 1 >= argc)
        return false;
      const std::string_view text{argv[++i]};
      float value = 0.0F;
      const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
      if (error != std::errc{} || end != text.data() + text.size() || !std::isfinite(value) ||
          !(value > 0.0F))
        return false;
      options.em = value;
      options.em_given = true;
    } else if (argument == "--script") {
      if (i + 1 >= argc)
        return false;
      options.script = argv[++i];
      options.script_given = true;
#endif
#if defined(TERREATE_EXAMPLE_TEXT_BIDI)
    } else if (argument == "--bidi") {
      options.bidi = true;
    } else if (argument == "--width") {
      if (i + 1 >= argc)
        return false;
      const std::string_view text{argv[++i]};
      float value = 0.0F;
      const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
      if (error != std::errc{} || end != text.data() + text.size() || !std::isfinite(value) ||
          !(value > 0.0F))
        return false;
      options.width = value;
      options.width_given = true;
    } else if (argument == "--rtl") {
      options.rtl = true;
#endif
#if defined(TERREATE_EXAMPLE_TEXT_UI)
    } else if (argument == "--ui") {
      options.ui = true;
#endif
    } else {
      return false;
    }
  }
  // --ui draws hand-built shapes: no font file and none of the other content modes.
  if (options.ui && (!options.fonts.empty() || options.text || options.bidi || options.em_given ||
                     options.script_given || options.width_given || options.rtl)) {
    std::cerr << "example.text: --ui is used alone (it draws hand-built shapes)\n";
    return false;
  }
  // --text is shaped from the fonts, so it needs at least one; so does --bidi.
  if ((options.text || options.bidi) && options.fonts.empty()) {
    std::cerr << "example.text: " << (options.bidi ? "--bidi" : "--text")
              << " needs --font <file> (the hand-built shapes have no character map)\n";
    return false;
  }
  if (!options.bidi && (options.width_given || options.rtl)) {
    std::cerr << "example.text: --width and --rtl need --bidi\n";
    return false;
  }
  if (options.bidi && options.script_given) {
    std::cerr << "example.text: --script is not used with --bidi (the script is detected from the "
                 "text)\n";
    return false;
  }
  if (!options.text && !options.bidi && (options.em_given || options.script_given)) {
    std::cerr << "example.text: --em and --script need --text\n";
    return false;
  }
  // Requiring a resize needs one to be asked for.
  if (options.require_resize && !options.resize_at)
    return false;
  // A resize that is asked for after the last frame would never happen.
  if (options.frames && options.resize_at && *options.resize_at >= *options.frames)
    return false;
  return true;
}

#if defined(TERREATE_EXAMPLE_TEXT_FREETYPE)
terreate::Result<std::vector<char>> readFile(const std::string &path) {
  std::ifstream file(path, std::ios::binary);
  if (!file)
    return std::unexpected(terreate::Error(
        std::make_error_code(std::errc::no_such_file_or_directory), "open the font file " + path));
  return std::vector<char>((std::istreambuf_iterator<char>(file)),
                           std::istreambuf_iterator<char>());
}

// `--text`: the string shaped over the font files (the first requested, the second a fallback).
terreate::Result<text_example::SceneContent> shapedFromFiles(const Options &options,
                                                             const std::string &text) {
  std::vector<std::vector<char>> raw;
  std::vector<text_example::FontFile> files;
  raw.reserve(options.fonts.size());
  files.reserve(options.fonts.size());
  for (const std::string &path : options.fonts) {
    auto bytes = readFile(path);
    if (!bytes)
      return std::unexpected(bytes.error());
    raw.push_back(std::move(*bytes));
  }
  for (std::size_t i = 0; i < raw.size(); ++i)
    files.push_back({std::as_bytes(std::span{raw[i]}), options.fonts[i]});
  const auto script = terreate::asset::makeScriptTag(options.script);
  if (!script)
    return std::unexpected(script.error());
  text_example::Shaping shaping;
  if (auto opened = text_example::openShaping(files, shaping); !opened)
    return std::unexpected(opened.error());
  return text_example::shapedContent(shaping, text, *script, options.em, options.fonts.front());
}
#endif

#if defined(TERREATE_EXAMPLE_TEXT_BIDI)
// `--bidi`: the paragraph (`--text` or the built-in one) shaped by HarfBuzz over the font files
// (the first requested, the second a fallback) and laid out at `--width`.
terreate::Result<text_example::SceneContent> bidiFromFiles(const Options &options) {
  std::vector<std::vector<char>> raw;
  std::vector<text_example::FontFile> files;
  raw.reserve(options.fonts.size());
  files.reserve(options.fonts.size());
  for (const std::string &path : options.fonts) {
    auto bytes = readFile(path);
    if (!bytes)
      return std::unexpected(bytes.error());
    raw.push_back(std::move(*bytes));
  }
  for (std::size_t i = 0; i < raw.size(); ++i)
    files.push_back({std::as_bytes(std::span{raw[i]}), options.fonts[i]});
  text_example::BidiShaping shaping;
  if (auto opened = text_example::openBidiShaping(files, shaping); !opened)
    return std::unexpected(opened.error());
  const std::string_view text =
      options.text ? std::string_view(*options.text) : text_example::default_bidi_text;
  return text_example::bidiContent(shaping, text, options.rtl, {options.em, options.width},
                                   options.fonts.front());
}
#endif

#if defined(TERREATE_EXAMPLE_TEXT_UI)
// `--ui`: the UI laid out by Ui with its text measured by the bridge; the rectangles are printed.
terreate::Result<text_example::SceneContent> uiScene() {
  auto built = text_example::uiContent();
  if (!built)
    return std::unexpected(built.error());
  for (const text_example::UiBox &box : built->boxes)
    std::cout << "example.text: ui box=" << box.name << " node=" << static_cast<unsigned>(box.node)
              << " rect=[" << static_cast<double>(box.rect.min.x) << ','
              << static_cast<double>(box.rect.min.y) << ',' << static_cast<double>(box.rect.max.x)
              << ',' << static_cast<double>(box.rect.max.y) << "] lines=" << box.lines
              << " glyphs=" << box.glyphs << '\n';
  return std::move(built->content);
}
#endif

// What the scene draws: the hand-built shapes, or the glyphs of a font file (with the FreeType
// Adapter only), or a shaped `--text`. Nothing here touches the GPU.
terreate::Result<text_example::SceneContent> loadContent(const Options &options) {
#if defined(TERREATE_EXAMPLE_TEXT_UI)
  if (options.ui)
    return uiScene();
#endif
  if (options.fonts.empty())
    return text_example::handBuiltContent();
#if defined(TERREATE_EXAMPLE_TEXT_BIDI)
  if (options.bidi)
    return bidiFromFiles(options);
#endif
#if defined(TERREATE_EXAMPLE_TEXT_FREETYPE)
  if (options.text)
    return shapedFromFiles(options, *options.text);
  if (options.fonts.size() > 1)
    return std::unexpected(
        terreate::Error(std::make_error_code(std::errc::invalid_argument),
                        "a second --font is the fallback of --text; without --text it is unused"));
  auto raw = readFile(options.fonts.front());
  if (!raw)
    return std::unexpected(raw.error());
  const auto bytes = std::as_bytes(std::span{*raw});
  return text_example::fontContent(bytes, options.fonts.front(), font_text);
#else
  return std::unexpected(
      terreate::Error(std::make_error_code(std::errc::function_not_supported), "--font"));
#endif
}

int runApplication(const Options &options, ValidationSink &validation, Outcome &outcome) {
  // ---- Content: CPU only, so a bad font file fails before any window opens ----
  auto content = loadContent(options);
  if (!content)
    return fail("build the glyph atlases", content);
  std::string source = content->source;

  // ---- Platform: a Runtime and a Window ----
  auto runtime = platform::createRuntime();
  if (!runtime)
    return fail("create the Platform Runtime (is a window system available?)", runtime);
  auto window = platform::createWindow(
      *runtime, {.width = 640,
                 .height = 480,
                 .title = "terreate text: distance field (warm) against coverage (blue)"});
  if (!window)
    return fail("create the Window", window);
#if defined(TERREATE_EXAMPLE_TEXT_UI_INPUT)
  // `--ui` without `--frames` (#618): the window's raw events go through the Platform-Ui
  // Integration to Ui's interaction, and every result is a line of standard output. The scripted
  // run (`--frames`) keeps the static scene and its output unchanged.
  std::optional<text_example::UiInput> live;
  if (options.ui && !options.frames) {
    const auto window_size = window->size();
    const auto framebuffer_size = window->framebufferSize();
    if (!window_size || !framebuffer_size || window_size->width == 0 || window_size->height == 0 ||
        framebuffer_size->width == 0 || framebuffer_size->height == 0)
      return fail("the window has no size to relate its coordinates to pixels");
    auto made = text_example::UiInput::create({window_size->width, window_size->height,
                                               framebuffer_size->width, framebuffer_size->height});
    if (!made)
      return fail("build the interactive UI", made);
    live.emplace(std::move(*made));
    const auto capabilities = runtime->textInputCapabilities();
    if (!capabilities)
      return fail("ask the Runtime for the text input capabilities", capabilities);
    std::cout << text_example::textInputLine(*capabilities) << '\n';
    auto live_content = live->content();
    if (!live_content)
      return fail("build the interactive scene", live_content);
    content = std::move(live_content);
    source = content->source;
    static_cast<void>(live->takeChanged());
  }
#endif
  const auto surface_extensions = runtime->requiredInstanceExtensions();
  if (!surface_extensions)
    return fail("ask GLFW for its Vulkan Instance extensions", surface_extensions);

  // ---- Instance, Surface ----
  const auto loader = graphics::queryInstanceCapabilities();
  if (!loader)
    return fail("query the Vulkan loader", loader);
  const bool has_validation = hasName(loader->available_layers, "VK_LAYER_KHRONOS_validation") &&
                              hasName(loader->available_extensions, vk::EXTDebugUtilsExtensionName);
  if (options.require_validation && !has_validation)
    return fail("--require-validation: the validation layer or VK_EXT_debug_utils is missing");
  // Present fences (VK_KHR_swapchain_maintenance1) are used when the loader has
  // the Instance extensions they depend on; otherwise the example falls back.
  const bool loader_has_maintenance =
      hasName(loader->available_extensions, vk::KHRSurfaceMaintenance1ExtensionName) &&
      hasName(loader->available_extensions, vk::KHRGetSurfaceCapabilities2ExtensionName);
  graphics::InstanceDescription instance_description;
  instance_description.api_version = vk::ApiVersion13;
  instance_description.application_name = "terreate-text";
  instance_description.required_extensions = *surface_extensions;
  if (loader_has_maintenance)
    instance_description.optional_extensions = {vk::KHRSurfaceMaintenance1ExtensionName,
                                                vk::KHRGetSurfaceCapabilities2ExtensionName};
  if (has_validation) {
    instance_description.required_layers = {"VK_LAYER_KHRONOS_validation"};
    instance_description.debug_utils = graphics::DebugUtilsMode::required;
  }
  const auto instance_plan = graphics::resolveInstance(instance_description, *loader);
  if (!instance_plan)
    return fail("resolve the Instance", instance_plan);
  auto instance =
      graphics::createInstance(*instance_plan, terreate::DiagnosticSinkView::bind(validation));
  if (!instance)
    return fail("create the Instance", instance);
  auto surface = integration::createWindowSurface(*instance, *runtime, *window);
  if (!surface)
    return fail("create the Surface from the Window", surface);

  // ---- Physical device and Device ----
  // The application's own policy: the first device that can present to this
  // Surface and satisfies the Device request below, preferring a discrete GPU.
  auto inventory = graphics::queryPhysicalDevices(*instance);
  if (!inventory)
    return fail("enumerate physical devices", inventory);
  graphics::PhysicalDeviceRequirements requirements;
  graphics::requirePresentationDevice(requirements);
  const auto evaluations = graphics::evaluateSurfaceCandidates(
      *instance, inventory->candidates(), *surface, requirements, graphics::PresentationRequest{});
  if (!evaluations)
    return fail("evaluate the devices for the Surface", evaluations);

  const graphics::PhysicalDeviceCandidate *chosen = nullptr;
  const graphics::SurfaceCandidateEvaluation *chosen_evaluation = nullptr;
  std::optional<graphics::DevicePlan> device_plan;
  bool use_present_fences = false;
  for (const bool want_fences : {true, false}) {
    for (const bool discrete_only : {true, false}) {
      for (const auto &evaluation : *evaluations) {
        if (!evaluation.selectable() || chosen != nullptr)
          continue;
        const graphics::PhysicalDeviceCandidate *candidate = nullptr;
        for (const auto &entry : *inventory)
          if (entry.enumerationIndex() == evaluation.enumeration_index)
            candidate = &entry;
        if (candidate == nullptr)
          continue;
        if (discrete_only &&
            candidate->capabilities().properties.deviceType != vk::PhysicalDeviceType::eDiscreteGpu)
          continue;
        const auto &caps = candidate->capabilities();
        if (want_fences && !(caps.swapchain_maintenance1_available &&
                             caps.swapchain_maintenance1.swapchainMaintenance1 == vk::True))
          continue;
        graphics::DeviceDescription description;
        description.required_features_13.dynamicRendering = vk::True;
        description.required_features_13.synchronization2 = vk::True;
        if (want_fences) {
          description.required_extensions = {vk::KHRSwapchainMaintenance1ExtensionName};
          description.required_swapchain_maintenance1.swapchainMaintenance1 = vk::True;
        }
        if (!evaluation.resolution ||
            !graphics::applyPresentation(description, *evaluation.resolution))
          continue;
        auto resolved = graphics::resolveDevice(*candidate, description);
        if (!resolved)
          continue;
        chosen = candidate;
        chosen_evaluation = &evaluation;
        device_plan = std::move(*resolved);
        use_present_fences = want_fences;
      }
    }
  }
  if (chosen == nullptr || !device_plan || chosen_evaluation == nullptr)
    return fail("no device can present to the window with dynamic rendering and synchronization2");
  auto device = graphics::createDevice(*instance, *device_plan);
  if (!device)
    return fail("create the Device", device);
  const graphics::Queue queue = device->queue("present");
  if (!queue.valid())
    return fail("the present Queue is missing");
  const auto native_queue = static_cast<VkQueue>(queue.nativeHandle());
  std::cout << "example.text: device="
            << std::string_view{chosen->capabilities().properties.deviceName}
            << " present-fences=" << (use_present_fences ? "yes" : "no (queue idle)") << '\n';

  // The Allocator is declared first, so everything created from it is destroyed before it.
  auto allocator = graphics::createAllocator(*instance, *chosen, *device);
  if (!allocator)
    return fail("create the Allocator", allocator);

  // ---- The Swapchain generations: the semaphores and fences of one Swapchain's images ----
  const auto make_generation = [&](graphics::Swapchain swapchain) -> std::optional<Generation> {
    Generation generation{.swapchain = std::move(swapchain)};
    const std::size_t images = generation.swapchain.images().size();
    generation.render_done.reserve(images);
    generation.present_fences.reserve(images);
    for (std::size_t i = 0; i < images; ++i) {
      auto semaphore = graphics::createSemaphore(*device, {});
      if (!semaphore)
        return std::nullopt;
      generation.render_done.push_back(std::move(*semaphore));
      if (use_present_fences) {
        auto fence = graphics::createFence(*device, {});
        if (!fence)
          return std::nullopt;
        generation.present_fences.push_back(std::move(*fence));
      }
    }
    generation.armed.assign(images, false);
    return std::optional<Generation>{std::move(generation)};
  };

  if (!chosen_evaluation->resolution)
    return fail("the chosen device has no presentation resolution");
  const graphics::PresentationResolution &presentation = *chosen_evaluation->resolution;
  const auto framebuffer = window->framebufferSize();
  if (!framebuffer || framebuffer->width == 0 || framebuffer->height == 0)
    return fail("the window has no framebuffer extent to start with");
  graphics::SwapchainRequest first_request;
  first_request.extent = vk::Extent2D{framebuffer->width, framebuffer->height};
  const auto swapchain_description =
      graphics::resolveSwapchain(chosen_evaluation->support, presentation, first_request);
  if (!swapchain_description)
    return fail("resolve the Swapchain", swapchain_description);
  auto first_swapchain =
      graphics::createSwapchain(*instance, *device, *surface, *swapchain_description);
  if (!first_swapchain)
    return fail("create the Swapchain", first_swapchain);
  vk::Format pipeline_format = first_swapchain->configuration()->format;
  std::optional<Generation> current = make_generation(std::move(*first_swapchain));
  if (!current)
    return fail("create the per-image synchronization objects");

  // The per-draw data (viewport size, atlas numbers) goes through a dynamic uniform buffer: the
  // standard placement of the glyph helper. `push` (28 bytes of push constants) is the alternative.
  text_example::SceneOptions scene_options;
  scene_options.placement = text_example::ag::GlyphDataPlacement::uniform;
  scene_options.uniform_offset_alignment = static_cast<std::uint32_t>(
      chosen->capabilities().properties.limits.minUniformBufferOffsetAlignment);
  auto scene = text_example::Scene::create(*device, *allocator, queue, std::move(*content),
                                           pipeline_format, scene_options);
  if (!scene)
    return fail("create the text scene", scene);
  std::cout << "example.text: color-format=" << vk::to_string(pipeline_format)
            << " content=" << source << '\n';
  std::cout << "example.text: glyphs=" << scene->glyphCount() << " atlases=" << scene->atlasCount()
            << " kinds=" << scene->kinds() << '\n';

  std::vector<Retired> retired;
  graphics::SwapchainRetirementQueue retirement;

  // ---- Frame objects: one frame in flight ----
  graphics::CommandPoolDescription pool_description;
  pool_description.queue_family_index = static_cast<std::uint32_t>(queue.familyIndex());
  pool_description.flags = vk::CommandPoolCreateFlagBits::eResetCommandBuffer;
  auto command_pool = graphics::createCommandPool(*device, pool_description);
  if (!command_pool)
    return fail("create the command pool", command_pool);
  auto command = command_pool->allocatePrimary();
  if (!command)
    return fail("allocate the command buffer", command);
  auto acquire_semaphore = graphics::createSemaphore(*device, {});
  if (!acquire_semaphore)
    return fail("create the acquire semaphore", acquire_semaphore);

  // The fence of the last frame's submission. Every frame gets a NEW fence that is never reset:
  // the TransientBufferPool polls the receipt of a frame (its fence) to know when the frame's
  // instance buffer may be leased again, and a fence that is reset and reused could not serve as
  // that evidence. A fence is kept until the pool has seen its frame complete.
  std::optional<graphics::Fence> in_flight;
  std::vector<graphics::Fence> spent_fences;

  std::size_t frame_serial = 0;
  int identity_domain = 0;
  Paths paths;

  // Whatever happens next, including an early return on an error, this runs
  // before anything it covers is destroyed (it is declared after them): no GPU
  // work may still use the objects, and the retirement queue must be empty
  // (destroying a non-empty queue is a contract violation).
  struct ScopeExit {
    std::function<void()> fn;
    ScopeExit() = default;
    ScopeExit(const ScopeExit &) = delete;
    ScopeExit &operator=(const ScopeExit &) = delete;
    ~ScopeExit() {
      if (fn)
        fn();
    }
  } finish;
  finish.fn = [&] {
    vkQueueWaitIdle(native_queue);
    // After the idle every submission is complete: the pool frees its buffers, then the retirement
    // queue drains (every present fence is signaled, so one collect does it; a lost device is the
    // only reason it may not).
    [[maybe_unused]] const auto dynamic = scene->collectDynamic(frame_serial);
    const bool collected = retirement.collect(*device).has_value();
    if (!collected) [[maybe_unused]]
      const auto reclaimed = retirement.reclaimAfterDeviceLoss(*device);
    std::cout << "example.text: shutdown retirement=queue-idle drained="
              << (collected ? "by-collect" : "by-device-loss-reclaim") << '\n';
    retired.clear();
  };

  // Retire the current generation: behind the retirement queue when its present
  // fences prove the presents are done, else behind a queue idle (one native call).
  const auto drop_current = [&]() {
    if (!current)
      return;
    std::string_view fallback_reason = "no present fences on this device";
    if (use_present_fences && !current->tainted) {
      fallback_reason = "the retirement queue refused the generation";
      std::vector<vk::Fence> fences;
      for (std::size_t i = 0; i < current->present_fences.size(); ++i)
        if (current->armed[i])
          fences.push_back(current->present_fences[i].nativeHandle());
      graphics::SwapchainRetirementUses uses;
      uses.present_fences = fences;
      uses.no_pending_present = fences.empty();
      if (retirement.retire(*device, current->swapchain, uses)) {
        ++paths.retired_via_queue;
        std::cout << "example.text: retired generation=queue\n";
        retired.push_back(
            Retired{std::move(current->render_done), std::move(current->present_fences)});
        current.reset();
        return;
      }
    }
    if (use_present_fences && current->tainted)
      fallback_reason = "a present was out_of_date, its fence may never signal";
    ++paths.retired_via_queue_idle;
    std::cout << "example.text: retired generation=queue-idle reason=" << fallback_reason << '\n';
    vkQueueWaitIdle(native_queue);
    current.reset();
  };

  enum class Recreated : std::uint8_t { failed, deferred, done };
  // Recreate the Swapchain for the window's current framebuffer. `deferred`:
  // the window has no extent now (the caller waits for events and retries).
  const auto recreate = [&]() -> Recreated {
    const auto size = window->framebufferSize();
    if (!size)
      return Recreated::failed;
    graphics::SwapchainRequest request;
    request.extent = vk::Extent2D{size->width, size->height};
    auto result =
        graphics::recreateSwapchain(*instance, *device, *chosen, *surface, current->swapchain,
                                    graphics::PresentationRequest{}, request);
    if (!result.has_value()) {
      std::cerr << "example.text: error: recreate the Swapchain: "
                << result.error().code().message() << '\n';
      return Recreated::failed;
    }
    if (result->status == graphics::RecreationStatus::deferred_zero_extent)
      return Recreated::deferred;
    // The extent changed and nothing of the text depends on it. The format may have changed too:
    // a pipeline is built for one format, so only then are the pipelines rebuilt.
    const vk::Format format = result->swapchain->configuration()->format;
    if (format != pipeline_format) {
      vkQueueWaitIdle(native_queue);
      if (!scene->rebuildPipelines(*device, format))
        return Recreated::failed;
      pipeline_format = format;
    }
    // The old generation goes away; the new one is ready to render.
    auto next = make_generation(std::move(*result->swapchain));
    if (!next)
      return Recreated::failed;
    drop_current();
    current = std::move(next);
    return Recreated::done;
  };

  // ---- The frame loop ----
  std::size_t presented = 0;
  std::size_t recreations = 0;
  bool resize_requested = false;
  std::size_t frames_since_resize_request = 0;
  std::size_t recreations_at_resize_request = 0;
  vk::Extent2D size_at_resize_request{};
  bool close_requested = false;
  bool needs_recreation = false;
  bool resize_event_after_request = false;

  // Events, from poll or wait alike: nothing the window reports is dropped.
  const auto handle_events = [&](const platform::EventBatch &batch) {
#if defined(TERREATE_EXAMPLE_TEXT_UI_INPUT)
    if (live)
      for (const std::string &line : live->handle(batch.events))
        std::cout << line << '\n';
#endif
    for (const auto &event : batch.events) {
      if (std::holds_alternative<platform::CloseRequested>(event.data))
        close_requested = true;
      else if (std::holds_alternative<platform::FramebufferResized>(event.data)) {
        needs_recreation = true;
        if (resize_requested)
          resize_event_after_request = true;
      }
    }
  };
  // A suboptimal status only asks for a recreation when the Swapchain really has
  // another extent than the window (some systems report it permanently).
  const auto extent_differs = [&]() {
    const auto size = window->framebufferSize();
    const auto extent = current->swapchain.configuration()->extent;
    return size && (size->width != extent.width || size->height != extent.height);
  };
  // The scripted resize is over once it was seen (a recreation followed) or the
  // window system had enough frames to answer.
  const auto resize_pending = [&]() {
    return resize_requested && recreations == recreations_at_resize_request &&
           frames_since_resize_request < 60;
  };

  while (!close_requested) {
    // 1. Events: the application decides when and how to wait for them.
    const auto batch = runtime->pollEvents();
    if (!batch)
      return fail("poll events", batch);
    handle_events(*batch);
    if (close_requested || window->shouldClose().value_or(false))
      break;
    if (options.frames && presented >= *options.frames && !resize_pending())
      break;

    // Scripted resize: ask the window system once, at the requested frame.
    if (options.resize_at && !resize_requested && presented >= *options.resize_at) {
      resize_requested = true;
      recreations_at_resize_request = recreations;
      const auto before = window->framebufferSize();
      size_at_resize_request =
          vk::Extent2D{before ? before->width : 0, before ? before->height : 0};
      glfwSetWindowSize(window->nativeHandle(), 400, 300);
    }
    if (resize_requested)
      ++frames_since_resize_request;

    // Free what the retirement queue has let go of.
    if (retirement.pendingCount() > 0 || !retired.empty()) {
      const auto collected = retirement.collect(*device);
      if (!collected)
        return fail("collect the retired Swapchains", collected);
      if (retirement.pendingCount() == 0)
        retired.clear();
    }

    // 2. A window with no extent (minimized): do not render, wait for events.
    const auto size = window->framebufferSize();
    if (!size)
      return fail("framebuffer size", size);
    if (size->width == 0 || size->height == 0) {
      needs_recreation = true; // the size will differ when the window comes back
      ++paths.zero_size_waits;
      const auto waited = runtime->waitEvents(std::chrono::milliseconds(100));
      if (!waited)
        return fail("wait for events", waited);
      handle_events(*waited);
      continue;
    }
    if (needs_recreation) {
      const Recreated done = recreate();
      if (done == Recreated::failed)
        return fail("recreate the Swapchain");
      if (done == Recreated::deferred) {
        ++paths.deferred_zero_extent;
        const auto waited = runtime->waitEvents(std::chrono::milliseconds(100));
        if (!waited)
          return fail("wait for events", waited);
        handle_events(*waited);
        continue;
      }
      needs_recreation = false;
      ++recreations;
      ++paths.recreations;
    }

    // 3. The previous frame must be done before its objects are reused: the command buffer, and
    // the instance buffer the pool serves again once it has seen that frame complete.
    if (in_flight) {
      if (!in_flight->wait(std::numeric_limits<std::uint64_t>::max()))
        return fail("wait for the previous frame");
      spent_fences.push_back(std::move(*in_flight));
      in_flight.reset();
      const auto collected = scene->collectDynamic(frame_serial);
      if (!collected)
        return fail("collect the dynamic instance buffers", collected);
      // Every receipt the pool held has completed: the fences may go.
      if (collected->still_parked == 0)
        spent_fences.clear();
    }

#if defined(TERREATE_EXAMPLE_TEXT_UI_INPUT)
    // The picture of the interactive UI changed (focus, hover, press, scroll): build the scene
    // again. The previous frame is done (step 3); the Queue is idled for the buffers it still
    // holds.
    if (live && live->takeChanged()) {
      auto next_content = live->content();
      if (!next_content)
        return fail("build the interactive scene", next_content);
      vkQueueWaitIdle(native_queue);
      auto next_scene = text_example::Scene::create(
          *device, *allocator, queue, std::move(*next_content), pipeline_format, scene_options);
      if (!next_scene)
        return fail("rebuild the text scene", next_scene);
      scene = std::move(next_scene);
      spent_fences.clear();
    }
#endif

    // 4. Acquire. out_of_date acquired nothing: recreate and try again. The
    // timeout is explicit: a compositor that stops presenting must not hang the
    // example for ever, so the wait is bounded and a timeout is just a retry.
    graphics::AcquireDescription acquire;
    acquire.timeout_ns = 1'000'000'000;
    acquire.semaphore = acquire_semaphore->nativeHandle();
    const auto acquired = graphics::acquireNextImage(*device, current->swapchain, acquire);
    if (!acquired)
      return fail("acquire an image", acquired);
    if (!acquired->image) {
      if (acquired->status == graphics::AcquireStatus::out_of_date) {
        ++paths.acquire_out_of_date;
        needs_recreation = true;
      } else {
        ++paths.acquire_no_image;
      }
      continue; // out_of_date, timeout or not_ready: nothing was acquired
    }
    if (acquired->status == graphics::AcquireStatus::acquired_suboptimal) {
      ++paths.acquire_suboptimal;
      if (extent_differs())
        needs_recreation = true;
    }
    const graphics::SwapchainImage image = *acquired->image;
    const std::size_t index = image.index();

    // 4b. The dynamic line of this frame, written to a leased buffer (the previous frame is
    // done, step 3).
    auto dynamic = scene->prepareDynamic(presented);
    if (!dynamic)
      return fail("prepare the dynamic text", dynamic);

    // 5. Record: barrier, rendering into the Swapchain image, the glyph draws, barrier.
    if (!command->reset() || !command->begin())
      return fail("begin the command buffer");
    if (!graphics::recordImageBarrier(
            *device, *command, image,
            {.src_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
             .dst_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
             .dst_access = vk::AccessFlagBits2::eColorAttachmentWrite,
             .old_layout = vk::ImageLayout::eUndefined,
             .new_layout = vk::ImageLayout::eColorAttachmentOptimal,
             .subresource_range = color_range}))
      return fail("record the barrier to the attachment layout");

    graphics::RenderingDescription rendering;
    rendering.render_area = vk::Rect2D{{0, 0}, image.extent()};
    graphics::RenderingAttachmentDescription attachment;
    attachment.layout = vk::ImageLayout::eColorAttachmentOptimal;
    attachment.load_op = vk::AttachmentLoadOp::eClear;
    attachment.store_op = vk::AttachmentStoreOp::eStore;
    // A mid-grey: text drawn with the wrong blend state, or with straight instead of
    // premultiplied colour, shows as dark or light fringes against it.
    attachment.clear_value =
        vk::ClearValue{vk::ClearColorValue{std::array<float, 4>{0.5F, 0.5F, 0.5F, 1.0F}}};
    attachment.swapchain = &current->swapchain;
    attachment.swapchain_image = &image;
    rendering.color_attachments = {attachment};
    auto scope = graphics::recordBeginRendering(*device, *command, rendering);
    if (!scope)
      return fail("begin rendering into the Swapchain image", scope);
    const vk::Rect2D area{{0, 0}, image.extent()};
    const std::array<float, 2> viewport_px{static_cast<float>(area.extent.width),
                                           static_cast<float>(area.extent.height)};
    // The viewport and the scissor are the application's: the glyph draws set neither.
    if (!graphics::recordSetViewport(
            *device, *command,
            vk::Viewport{0.0F, 0.0F, viewport_px[0], viewport_px[1], 0.0F, 1.0F}) ||
        !graphics::recordSetScissor(*device, *command, area))
      return fail("set the viewport and the scissor");
    // The per-draw numbers of this frame (the previous frame is done: step 3).
    if (const auto updated = scene->updateFrame(viewport_px); !updated)
      return fail("write the per-draw uniforms", updated);
    if (const auto drawn = scene->recordDraws(*device, *command, *scope, viewport_px, *dynamic);
        !drawn)
      return fail("record the glyph draws", drawn);
    if (!graphics::recordEndRendering(*device, *command, std::move(*scope)))
      return fail("end rendering");

    if (!graphics::recordImageBarrier(
            *device, *command, image,
            {.src_stage = vk::PipelineStageFlagBits2::eColorAttachmentOutput,
             .src_access = vk::AccessFlagBits2::eColorAttachmentWrite,
             .old_layout = vk::ImageLayout::eColorAttachmentOptimal,
             .new_layout = vk::ImageLayout::ePresentSrcKHR,
             .subresource_range = color_range}) ||
        !command->end())
      return fail("record the barrier to the present layout");

    // 6. Submit with a fence of its own: wait for the acquire semaphore, signal this image's
    // semaphore. The receipt goes to the pool with the frame's buffer.
    auto frame_fence = graphics::createFence(*device, {});
    if (!frame_fence)
      return fail("create the frame fence", frame_fence);
    ++frame_serial;
    const std::array<const graphics::CommandBuffer *, 1> buffers{&*command};
    const std::array<graphics::SubmissionSemaphore, 1> waits{graphics::submissionWait(
        *acquire_semaphore, vk::PipelineStageFlagBits2::eColorAttachmentOutput, 0)};
    const std::array<graphics::SubmissionSemaphore, 1> signals{graphics::submissionSignal(
        current->render_done[index], vk::PipelineStageFlagBits2::eAllCommands, 0)};
    const auto receipt =
        graphics::submitFenced(*device, queue, *frame_fence, {&identity_domain, frame_serial},
                               {.command_buffers = buffers, .waits = waits, .signals = signals});
    if (!receipt)
      return fail("submit the frame", receipt);
    in_flight.emplace(std::move(*frame_fence));
    if (const auto released = scene->releaseDynamic(*dynamic, *receipt); !released) {
      vkQueueWaitIdle(native_queue); // the GPU may still read the leased buffer
      return fail("release the dynamic instance buffer", released);
    }

    // 7. Present. A present fence is reused for the same image index only after
    // that index was acquired again, which proves the earlier present finished.
    graphics::PresentDescription present;
    present.image = image;
    const std::array<vk::Semaphore, 1> present_waits{current->render_done[index].nativeHandle()};
    present.wait_semaphores = present_waits;
    if (use_present_fences) {
      if (current->armed[index]) {
        if (!current->present_fences[index].wait(std::numeric_limits<std::uint64_t>::max()) ||
            !current->present_fences[index].reset())
          return fail("reuse the present fence");
        current->armed[index] = false;
      }
      present.fence = current->present_fences[index].nativeHandle();
    }
    const auto result = graphics::presentImage(*device, queue, current->swapchain, present);
    if (!result)
      return fail("present", result);
    if (result->status == graphics::PresentStatus::out_of_date) {
      ++paths.present_out_of_date;
      current->tainted = true;
      needs_recreation = true;
    } else {
      if (use_present_fences)
        current->armed[index] = true;
      if (result->status == graphics::PresentStatus::presented_suboptimal)
        ++paths.present_suboptimal;
      if (result->recreationNeeded() && extent_differs())
        needs_recreation = true;
    }
    ++presented;
  }

  // ---- Shutdown: the armed present fences first (the evidence the retirement
  // path relies on), then the scope guard idles the Queue and drains the queue.
  if (current && use_present_fences)
    for (std::size_t i = 0; i < current->present_fences.size(); ++i)
      if (current->armed[i] &&
          !current->present_fences[i].wait(std::numeric_limits<std::uint64_t>::max()))
        return fail("wait for a present fence at shutdown");

  outcome.presented = presented;
  int status = 0;
  if (options.frames && presented < *options.frames) {
    std::cerr << "example.text: error: presented " << presented << " of " << *options.frames
              << " frames\n";
    status = 1;
  }
  if (options.resize_at && resize_requested) {
    const auto after = window->framebufferSize();
    // The window system accepted the resize if the size differs from the one at the
    // request or it reported a framebuffer-resized event after the request.
    const bool changed =
        resize_event_after_request || (after && (after->width != size_at_resize_request.width ||
                                                 after->height != size_at_resize_request.height));
    const std::size_t recreated = recreations - recreations_at_resize_request;
    if (changed && recreated == 0) {
      std::cerr << "example.text: error: the window was resized but the Swapchain was not "
                   "recreated\n";
      status = 1;
    }
    if (changed) {
      std::cout << "example.text: resize=observed recreations-since-request=" << recreated << '\n';
    } else if (options.require_resize) {
      // The window system did not resize the window (a tiling compositor, for
      // one): this run did not test a resize. run() reports it as SKIP, but only
      // when nothing else failed.
      outcome.resize_skipped = true;
    } else {
      std::cout << "example.text: resize=refused-by-the-window-system\n";
    }
  }
  if (options.require_resize && !resize_requested) {
    std::cerr << "example.text: error: --require-resize but no resize was requested\n";
    status = 1;
  }
  // The pool's own account of the dynamic line: one buffer, leased again every frame.
  const auto pool = scene->poolStatistics();
  std::cout << "example.text: dynamic-line buffers created=" << pool.created_count
            << " reused=" << pool.reused_count << '\n';
  // Counted where each path is taken. Shutdown always idles the Queue first (the
  // scope guard, which reports its own path), so it never exercises the retirement
  // queue on its own. A queue idle before a pipeline rebuild is not counted here.
  std::cout << "example.text: paths acquire_out_of_date=" << paths.acquire_out_of_date
            << " acquire_suboptimal=" << paths.acquire_suboptimal
            << " acquire_no_image=" << paths.acquire_no_image
            << " present_out_of_date=" << paths.present_out_of_date
            << " present_suboptimal=" << paths.present_suboptimal
            << " zero_size_waits=" << paths.zero_size_waits
            << " deferred_zero_extent=" << paths.deferred_zero_extent
            << " recreations=" << paths.recreations
            << " retired_via_queue=" << paths.retired_via_queue
            << " retired_via_queue_idle=" << paths.retired_via_queue_idle << '\n';
  return status;
}

// Runs the application, lets every Terreate object go, and only then judges the
// validation messages, so those of the destruction count too (the sink is
// declared before anything that reports to it).
int run(const Options &options) {
  ValidationSink validation;
  Outcome outcome;
  int status = runApplication(options, validation, outcome);
  if (options.require_validation && validation.messages.load() != 0) {
    std::cerr << "example.text: error: the validation layer reported messages\n";
    status = 1;
  }
  if (status == 0 && outcome.resize_skipped)
    std::cout << "example.text: resize=SKIP reason=the window system did not resize the window\n";
  else if (status == 0)
    std::cout << "example.text: frames=PASS presented=" << outcome.presented << '\n';
  return status;
}
} // namespace

int main(int argc, char **argv) {
  Options options;
  if (!parseOptions(argc, argv, options)) {
    std::cerr << "usage: terreate_example_text [--frames N] [--resize-at K] "
                 "[--require-validation] [--require-resize]"
#if defined(TERREATE_EXAMPLE_TEXT_FREETYPE)
                 " [--font <file> [--font <fallback>]] [--text <utf8>] [--em <px>]"
                 " [--script <tag>]"
#endif
#if defined(TERREATE_EXAMPLE_TEXT_BIDI)
                 " [--bidi [--width <px>] [--rtl]]"
#endif
#if defined(TERREATE_EXAMPLE_TEXT_UI)
                 " [--ui]"
#endif
                 "   (K must be smaller than N)\n";
    return 1;
  }
  // A scripted run without a window system is reported as SKIP, never PASS.
  // (With a display configured, a failure to use it is a real failure, as in the
  // native tests.)
#if !defined(_WIN32) && !defined(__APPLE__)
  const char *display = std::getenv("DISPLAY");
  const char *wayland = std::getenv("WAYLAND_DISPLAY");
  if (options.frames &&
      !((display != nullptr && *display != '\0') || (wayland != nullptr && *wayland != '\0'))) {
    std::cout << "example.text: frames=SKIP reason=no DISPLAY or WAYLAND_DISPLAY\n";
    return 0;
  }
#endif
  return run(options);
}
