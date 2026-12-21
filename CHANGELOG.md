# Changelog

All notable changes to Terreate are recorded here, following
[Keep a Changelog](https://keepachangelog.com/). Terreate is `0.x`: a minor version may change the
public API (the installed package is compatible only within the same `MAJOR.MINOR`).

## [Unreleased]

## [0.3.0] - Unreleased

The date is set by the commit that tags `v0.3.0` (this section is final at `v0.3.0-rc.1`; later candidates add their fixes to it).
Compared with `v0.2.0` this release adds the CPU-only Geometry, Rendering and Ui components, four Integrations
(Asset-Rendering, Asset-Ui, Platform-Ui, Rendering-Graphics) and four Adapters (shaderc, FreeType, HarfBuzz, ICU), a text
pipeline (fonts, glyph rasterization, distance fields, shaping, line breaking, bidirectional layout, caret mapping, glyph
drawing), image-based lighting, a PBR preset and an accessibility snapshot for Ui, and extends Platform, Graphics and
Asset. A minor version may change the public API, but **no source-level breaking change relative to `v0.2.0` was found**
(see "Breaking changes" below). The installed package is still compatible only within `0.3.x`.

### Highlights

- **Geometry, Rendering and Ui** (CPU-only, new): bounds, frustum culling, rays and screen picking (Geometry); transforms,
  views, projections, lights and a PBR `Material` (Rendering); a layout tree with anchors, stack, scrolling, hit testing,
  focus, input events and an application-provided semantic tree with accessibility snapshots (Ui).
- **Text**: font and glyph contracts and a CPU glyph atlas packer (Asset); glyph outlines and rasterization (FreeType
  Adapter); glyph distance fields `sdf`, `psdf`, `msdf`, `mtsdf`; text shaping (HarfBuzz Adapter); UAX #14 line breaking
  with kinsoku and UAX #9 bidirectional levels (ICU Adapter); line wrapping, bidi line layout and caret and selection
  mapping (Asset); glyph quads, atlas upload, shaders and a draw helper (Asset-Graphics Integration); `examples/text`.
- **Image-based lighting and PBR**: CPU spherical-harmonic irradiance, split-sum BRDF LUT and specular prefilter, `IblData`
  and its upload; the `pbr` preset and GPU material binding (Rendering-Graphics Integration); glTF material and light
  mapping (Asset-Rendering Integration); `examples/ibl`, `examples/pbr`, `examples/gltf`.
- **Integrations**: Asset-Rendering, Asset-Ui (text as the Ui measure callback), Platform-Ui (raw Platform events as Ui
  input events) and Rendering-Graphics (baseline mesh shaders, instanced draws).
- **Graphics and Platform**: a shader compiler contract with the shaderc Adapter, optional submit hook for the blocking
  upload helpers, thread-affinity statements for every component, `textInputCapabilities`, a serialized diagnostic sink.
- **More Asset**: CPU image resize, format conversion and cubemap conversion.

### New components (CMake `Terreate::` targets)

All of them are optional and static libraries. `find_package(Terreate COMPONENTS <component>)` names the component.

| Component / target | Option | `find_package` component | Default |
| --- | --- | --- | --- |
| `Terreate::Geometry` | `TERREATE_BUILD_GEOMETRY` | `Geometry` | ON |
| `Terreate::Rendering` | `TERREATE_BUILD_RENDERING` | `Rendering` | ON when Geometry is on |
| `Terreate::Ui` | `TERREATE_BUILD_UI` | `Ui` | ON when Core is on |
| `Terreate::IntegrationAssetRendering` | `TERREATE_BUILD_INTEGRATION_ASSET_RENDERING` | `IntegrationAssetRendering` | ON when Asset and Rendering are on |
| `Terreate::IntegrationAssetUi` | `TERREATE_BUILD_INTEGRATION_ASSET_UI` | `IntegrationAssetUi` | ON when Asset and Ui are on |
| `Terreate::IntegrationPlatformUi` | `TERREATE_BUILD_INTEGRATION_PLATFORM_UI` | `IntegrationPlatformUi` | ON when Platform and Ui are on |
| `Terreate::IntegrationRenderingGraphics` | `TERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS` | `IntegrationRenderingGraphics` | ON when Rendering and Graphics are on |
| `Terreate::AdapterGraphicsShaderc` | `TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC` | `AdapterGraphicsShaderc` | ON when Graphics is on and a sufficient shaderc is found |
| `Terreate::AdapterAssetFreetype` | `TERREATE_BUILD_ADAPTER_ASSET_FREETYPE` | `AdapterAssetFreetype` | ON when Asset is on and FreeType >= 2.13.3 is found |
| `Terreate::AdapterAssetHarfbuzz` | `TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ` | `AdapterAssetHarfbuzz` | ON when Asset is on and HarfBuzz >= 13.2.1 is found |
| `Terreate::AdapterAssetIcu` | `TERREATE_BUILD_ADAPTER_ASSET_ICU` | `AdapterAssetIcu` | ON when Asset is on and ICU >= 78.3 is found |

Asking for a component explicitly (`-DTERREATE_BUILD_...=ON`) while one of its dependencies is off or missing is a configure
error, never a silent correction. The Asset, Graphics and Platform additions (text, IBL, glyph drawing, image conversion,
queries of text input capabilities) are part of the existing `Terreate::Asset`, `Terreate::IntegrationAssetGraphics`,
`Terreate::Graphics` and `Terreate::Platform`. New examples (`text`, `ibl`, `pbr`, `gltf`) are built with the examples.

### New optional third-party dependencies

Every dependency is needed only by the component named; a missing or too old one leaves that component off by default, and
asking for it explicitly (`-DTERREATE_BUILD_...=ON`) is a configure error. CMake never downloads anything. All four are
compiled shared libraries that are found by files (no CMake package is required), linked privately by their Adapter, and
found again by the installed package.

| Dependency | Component | Minimum | Nix (devShell) | Without Nix |
| --- | --- | --- | --- | --- |
| shaderc (headers and shared library) | `AdapterGraphicsShaderc` | 2025.2 API (checked by names, shaderc has no version macro) | nixpkgs `shaderc` (`dev` and `lib` joined), `SHADERC_DIR` | `libshaderc-dev` on Debian 13, or `TERREATE_SHADERC_DIR` |
| FreeType (headers and shared library) | `AdapterAssetFreetype` | 2.13.3 | nixpkgs `freetype` (2.14.3), `FREETYPE_DIR` | `libfreetype-dev` on Debian 13 (2.13.3), or `TERREATE_FREETYPE_DIR` |
| HarfBuzz (headers and shared library) | `AdapterAssetHarfbuzz` | 13.2.1 (the only one tested) | nixpkgs `harfbuzz`, `HARFBUZZ_DIR` | `TERREATE_HARFBUZZ_DIR`; Debian 13 ships 10.2.0, too old, so the Adapter is off in the container image |
| ICU4C (headers and shared library `libicuuc`) | `AdapterAssetIcu` | 78.3 (the only one tested) | nixpkgs `icu`, `ICU_DIR` | `TERREATE_ICU_DIR`; Debian 13 ships 76.1, below the minimum and not run, so the Adapter is off in the container image |

The ICU conformance test also reads the official `LineBreakTest.txt` and the bidi test files of the Unicode Character
Database (nixpkgs `unicode-character-database`, named by `TERREATE_LINE_BREAK_TEST`); it is skipped when the variable is unset
(outside Nix), and the files are not vendored. `flake.lock` is unchanged: no new pinned flake input.

### Breaking changes

Audit of `v0.2.0..main` over every public header (`git diff v0.2.0 HEAD -- '*/include/*'`: `core`, `modules/*`,
`integrations/*`, `adapters/*` `include/` directories; also checked: the CMake option and component lists and the installed
CMake package, and the entries of this section).

**No source-level breaking change relative to `v0.2.0` was found.** 76 public headers are new (Geometry, Rendering, Ui, the four
new Integrations, the four new Adapters, and the text, IBL, glyph, image conversion and shader compiler headers of Asset,
Graphics and the Asset-Graphics Integration). 27 existing headers changed; no declaration, enumerator or value was removed,
renamed or reordered in them. Their changes:

- Documentation only (threading statements of #514 and #520): `core/diagnostics.hpp`, `graphics/allocator.hpp`,
  `compute_pipeline.hpp`, `device.hpp`, `graphics_pipeline.hpp`, `instance.hpp`, `physical_device.hpp`, `pipeline_commands.hpp`,
  `pipeline_layout.hpp`, `rendering_commands.hpp`, `retirement.hpp`, `shader_module.hpp`, `surface.hpp`, `swapchain.hpp`,
  `swapchain_retirement.hpp`, `synchronization.hpp`, `platform/events.hpp`, `platform_graphics/surface.hpp`, the glTF and
  stb_image decoder headers.
- `graphics/descriptor_set_layout.hpp`: `createDescriptorSetLayout` takes `const Device &` instead of `Device &` (it accepts
  everything it accepted before).
- `integration/asset_graphics`: `uploadMeshBlocking`, `uploadImageBlocking` and `uploadCompressedImageBlocking` take a new,
  defaulted last parameter `UploadSubmitHookView submit_hook = {}` (the default keeps the behavior). Every call compiles
  unchanged; a function pointer or wrapper that spells out the exact signature needs the extra parameter. `meshDrawInfo(const
  MeshUploadPlan &)` is added.
- `platform/runtime.hpp`, `platform/events.hpp`: `TextInputCapabilities`, `textInputCapabilities(PlatformBackend)` and
  `Runtime::textInputCapabilities()` are added.

Behavior changes to know about, none of them a break: the Platform diagnostic sink is serialized and `~Runtime` waits for an
error in flight (#519: a second GLFW error now waits for a running sink, and errors raised by `glfwTerminate` during
destruction reach the earlier callback only); `Swapchain::retired()` is backed by a `std::atomic<bool>` (#520; signatures and
move-only semantics unchanged); a build now has the new default-ON options (Geometry, Rendering, Ui and the Integrations whose
inputs are on), so a default configure builds more targets than `0.2.0` did.

The `Changed` entries marked "BREAKING" below (Ui interaction options and hand-built nodes, the REQUIRED PBR lighting mode, the
REQUIRED `GlyphDataPlacement` of the glyph draw helper) and the entry "Behaviour change of the #564 light builders" are
breaking only against earlier states of `main`: the headers they change did not exist in `v0.2.0`, so they are not a break
for a user of `0.2.0`. They are kept because `0.3.0` is the first release that contains them.

### Known limits

- **No OS accessibility adapter**: Ui provides an application-provided semantic tree, snapshots, snapshot diffs and action
  requests (#359), as data and pure functions only; nothing is connected to AT-SPI, UI Automation or NSAccessibility.
- **No in-app IME preedit** (#600): GLFW 3.4 has no preedit API, so `textInputCapabilities` reports `preedit` and
  `candidate_window_position` as `false` on every backend; only committed text is delivered.
- **Text is not complete** (#203, the font and glyph work is not included in full). Not covered: color, variable and bitmap-strike
  glyphs, vertical text and vertical metrics, justification, hyphenation,
  word-based phrase breaking, mirroring by a shaper other than HarfBuzz. HarfBuzz 13.2.1 and ICU 78.3 are the only releases
  tested.
- **Bidi conformance (#587)**: of the 91707 lines of the official `BidiCharacterTest.txt`, 21 are not reproduced by ICU 78.3
  and are pinned by line number in the Adapter's test; the Adapter corrects ICU for a nonspacing mark after a bracket at the
  end of a paragraph. `BidiTest.txt` (770241 cases) matches in full.
- **Rendering and PBR scope**: the PBR preset and the glTF viewer cover one punctual light, no shadows, no texcoord sets above 0, skins, animation or cameras from a
  glTF file, no tone-mapped swapchain; `KHR_materials_pbrSpecularGlossiness` stays unsupported by design (as in `0.2.0`).
- **Building without Nix** is promised only on Debian 13 with the pinned downloads; there the HarfBuzz and ICU Adapters are
  not built (the distribution's releases are too old), and FreeType and shaderc come from the distribution. The container
  check runs on a software Vulkan device (llvmpipe) only.
- **Real-hardware verification is pending for `rc.1`**: the checks of [release verification](docs/development/release-verification.md)
  have not been run on `v0.3.0-rc.1`; every failure will be fixed (a new candidate) or recorded here as a known limit.
  The limits of `0.2.0` for other drivers (AMD, Apple, mobile GPUs, other NVIDIA and Mesa versions than those named) remain.
- The limits of `0.1.0` and `0.2.0` otherwise remain (no hosted CI, window-system coverage that is checked by hand,
  `platform.native_events` skipped on Wayland, native Vulkan calls in the examples).

### Added

- **Example: live input in `terreate_example_text --ui` for the 0.3.0 real-hardware check (refs #618, #300, #601)**: without `--frames` the example passes the window's Platform events through the Platform-Ui Integration to Ui's interaction and prints one line per interaction event (`example.text: ui click node=1 ...`), per committed character (`example.text: ui text "あ"`) and, at start, the `Runtime::textInputCapabilities()` result; the scene has three focusable buttons, a scroll container and a position bar, with the focus drawn in colour. The scripted `--frames` run and its output are unchanged; without the Platform-Ui Integration `--ui` stays static. The conversion of events to lines has no window (`text_ui_input.hpp`, test `example.text_ui_input`). `docs/development/release-verification.md` section 4 has the checks. No library API changed.

- **Ui accessibility: adapter boundary, snapshot changes and action requests, part 2 of #359 (refs #359)**: `<terreate/ui/semantics.hpp>` gains `diffAccessibilitySnapshots(before, after)` returning `AccessibilityChange{kind, index}` (`structure_changed` alone when the count or a parent differs, else `focus_changed`, `name_changed`, `value_changed`, `state_changed`, `bounds_changed` (exact), `text_selection_changed` in a fixed order), `AccessibilityAction` and `applyAccessibilityAction(...)`, which runs `focus` (`setFocus`, `FocusReason::programmatic`) and `scroll_into_view` (`scrollIntoViewChain`) and returns `application_must_handle` for everything else. Data and pure functions only; no OS adapter, interface or callback, no new dependency. Additions only. Test `ui.semantics`; docs: "Accessibility (#359)" in [Ui](docs/architecture/ui.md).
- **Asset: caret and selection mapping over laid-out bidi text, part 2 of #298 (refs #298, #301)**: the new header `terreate/asset/text_caret.hpp` adds the pure functions `caretRect`, `hitTestText`, `selectionRects` and `nextCaretOffset` / `previousCaretOffset` over a `ShapeResult` and a `BidiTextLayout`, with `CaretAffinity` for direction changes and line wraps; carets lie only on cluster boundaries (a ligature has none inside), and `TextShapeError` gains `invalid_caret_offset` and `invalid_selection_range`.
- **Ui accessibility: application-provided semantic tree and accessibility snapshot, part 1 of #359 (refs #359)**: `Terreate::Ui` gains `<terreate/ui/semantics.hpp>` (Core only, no Platform or OS dependency). The application passes its own array of `SemanticNode` (parent, optional `ui_node`, required `SemanticRole`, `name`, `description`, `value`, `checked`, `expanded`, `selected`, `read_only`, optional `range`, `text_selection` and `bounds`), not tied to the shape of the Ui tree; `validate(semantics, ui_node_count)` checks it and `buildAccessibilitySnapshot(semantics, view, state)` returns an owned, comparable `AccessibilitySnapshot` with each element's visible `bounds` (clip and scroll applied, `std::nullopt` when not visible), `focused`, `focusable`, `enabled` and the `focus_order` as semantic indices. Ui infers no role or name. `UiError` gains `invalid_semantics` at the end. Connection to the operating systems' accessibility APIs is part 2. Test `ui.semantics`; docs: "Accessibility (#359)" in [Ui](docs/architecture/ui.md).
- **Platform: `textInputCapabilities(PlatformBackend)` and `Runtime::textInputCapabilities()` (refs #298, #601)**: `TextInputCapabilities{committed_text, preedit, candidate_window_position}` reports what a backend delivers, with no Runtime or window. `x11`, `wayland`, `win32` and `cocoa` give `{true, false, false}` (GLFW 3.4 has no preedit API), `null` gives all `false`, `automatic` is an `invalid_argument` error. Docs: "Text input" in [Platform Runtime](docs/architecture/platform_runtime.md); the `events.hpp` comment now points there and at #600. Test `platform.text_input`. Additions only.
- **Ui scrolling: scroll containers, wheel and drag input, `scrollIntoView`, and the `Scrolled` mapping of the Platform-Ui Integration, part 2 of #300 (refs #300, #248)**: a node is a scroll container through the new required `Node::scroll` (`ScrollAxes`: `none`, `horizontal`, `vertical`, `both`; the `make*` helpers set `none`; `makeScrollContainer(node, axes)` sets the axes and `clip_children`, which a container must have). The APPLICATION owns the scroll offsets, a `std::span<const ScrollOffset>` (logical units, from the start edge: left in `ltr`, right in `rtl`) parallel to the nodes, and passes it as a required input to the new `layout(nodes, options, scroll_offsets, measure)` (the three-argument form is the same with an empty array and refuses a tree with a scroll container). For each container the layout computes the content size (the union of its direct children from its start edge, plus a stack's end padding), clamps the offset to `[0, max_offset]`, translates its children and all their descendants before snapping (neighbours stay gap-free) and reports `NodeLayout::scroll` (`ScrollInfo`: `content_size`, `max_offset`, the effective offset in physical pixels and in logical units to store back); trees without scroll containers give identical results and golden hashes. Hit testing and clipping are unchanged and read the scrolled results. `InputEvent` gains `Scrolled{delta, unit}` (`pixels` or `lines`; the delta is the movement of the view in screen directions, right and down positive); `InteractionView` gains `scroll_offsets`, `InteractionOptions` the required `lines_to_pixels` and `drag_threshold`, `InteractionState` the drag members, `InteractionEvent` `scroll_offset` and `scroll_delta`, `InteractionEventKind` `scroll_changed`, `drag_started`, `drag_ended`, and `CancelReason` `became_drag`. The wheel goes to the innermost scroll container under the pointer that can move in the direction of each axis (the axes are routed independently) and chains outwards; a primary press that moves past the threshold becomes a drag of the innermost container that can follow (the pressed node gets `cancelled` with `became_drag`, no click), with an absolute follow of the pointer clamped at the ends. `processEvent` only APPENDS `scroll_changed` events: the library never writes the application's offsets. `scrollIntoView` and `scrollIntoViewChain` return the offset(s) that bring a node into the viewport (nearest edge, optional margin, outer to inner); they are not called on focus changes. `UiError` gains `scroll_offsets_mismatch`, `non_finite_scroll`, `scroll_without_clip`, `invalid_scroll_axes`, `invalid_scroll_option`, `not_scroll_container` and `invalid_scroll_target` (values 19 to 25). The Platform-Ui Integration maps GLFW's unit-less `Scrolled{x, y}` to `Scrolled{{x, -y}, lines}` (no coordinate conversion; `PlatformUiError::invalid_scroll`). Scrollbars, keyboard scrolling, inertia, overscroll and animation are not included. Tests `ui.scroll`, `ui.scroll_input`, `ui.scroll_property`, the scroll cases of `integration.platform_ui` and the installed headers in `cmake.package_smoke`; docs: "Scrolling" in [Ui](docs/architecture/ui.md) and [Platform-Ui Integration](docs/architecture/platform_ui.md).
- **Platform-Ui Integration: raw Platform events as Ui input events, part 1b of #300 (refs #300, #248)**: the new optional component `IntegrationPlatformUi` (`Terreate::IntegrationPlatformUi`, namespace `terreate::integration::platform_ui`, headers `<terreate/integration/platform_ui/convert.hpp>` and `platform_ui_error.hpp`, option `TERREATE_BUILD_INTEGRATION_PLATFORM_UI`, on by default only when Platform and Ui are both built; a configure error when asked for without one of them) links exactly Platform and Ui and needs no window or GLFW call. `toUiInput(metrics, event)` converts at most one Platform event to one Ui `InputEvent` (cursor, enter/leave, buttons 0..255, keys with Tab as the only interpreted key and the raw key, scancode and modifier integers forwarded unchanged, characters, window focus; everything else, `Scrolled` included, gives nothing). A cursor position is converted from window (screen) coordinates to physical pixels by the ratio of the framebuffer size to the window size per axis (`SurfaceMetrics`, `updateMetrics`, `toPhysical`), not by the content scale. `PlatformUiError` (`invalid_metrics`, `invalid_cursor`, `invalid_action`, `invalid_button`). Test `integration.platform_ui`; docs: [Platform-Ui Integration](docs/architecture/platform_ui.md).
- **Ui interaction: input events, hit testing, hover, press, click, capture, focus and Tab navigation, part 1 of #300 (refs #300, #248)**: `Terreate::Ui` gains `<terreate/ui/input.hpp>` and `<terreate/ui/interaction.hpp>`, still Core only and testable with no window. Ui defines its OWN input events (`PointerMoved`, `PointerEntered`, `PointerLeft`, `ButtonPressed`/`ButtonReleased` with a `Button` of primary, secondary, tertiary or other-with-index, `KeyEvent` whose only interpreted key is Tab and whose raw code, scancode and modifiers are opaque integers, `TextInput`, `WindowFocusChanged`). The application owns one plain `InteractionState` (hovered, pressed with its button, captured, focused node indices and the last pointer position; `no_node` is none) and a `NodeInteraction` per node (`hit_testable`, `blocks_input`, `focusable`, `enabled`) in an array parallel to the layout; `processEvent(state, view, options, event, out_events)` is a pure function that updates the state and appends `hover_enter`/`hover_leave`, `pointer_down`/`pointer_up`/`pointer_moved`, `click`, `capture_began`/`capture_ended`, `focus_gained`/`focus_lost`, `key_forwarded`/`text_forwarded` and `cancelled` events, with the strong guarantee and no callback, global state or thread. `InteractionOptions` has three required members (capture policy, focus on press, Tab wrap; 0 is invalid). `hitTest` orders by ARRAY ORDER (a later node is above an earlier one) over `rect` intersected with `clip` with half-open rectangles; `setFocus`, `focusNext`/`focusPrevious` over the depth-first pre-order of the tree (`focusOrder`), `nearestFocusable` and `revalidate` (after a relayout) complete the focus side. `UiError` gains six values at the end (`interaction_size_mismatch`, `node_out_of_range`, `invalid_event`, `invalid_state`, `non_finite_point`, `not_focusable`). Scrolling is part 2; the conversion from raw Platform events is the separate Platform-Ui Integration. Tests: `ui.hit`, `ui.pointer`, `ui.focus`, `ui.session`; docs: "Interaction" in [Ui](docs/architecture/ui.md).
- **Asset-Ui Integration: Asset text as the Ui measure callback (refs #590, #299, #301)**: the new CPU-only optional component `IntegrationAssetUi` (`Terreate::IntegrationAssetUi`, namespace `terreate::integration::asset_ui`, headers `<terreate/integration/asset_ui/text_measure.hpp>` and `asset_ui_error.hpp`, option `TERREATE_BUILD_INTEGRATION_ASSET_UI`, on by default only when Asset and Ui are built, a configure error without one of them). It links exactly Asset and Ui (no Graphics, Geometry, Adapter, Vulkan or GLFW); Asset and Ui stay independent of each other and the include-boundary rules and the self-test cover it. `TextMeasurer::create(table, options)` takes an application-owned table of BORROWED shaped texts keyed by node index (`TextBinding`; no cache, no ownership, lifetimes in the page) and is bound with `ui::MeasureView::bind`: the callback runs `asset::layoutLines` (`TextKind::lines`) or `asset::layoutBidiLines` (`TextKind::bidi`, the paragraph direction from `singleParagraph(text, ui::Direction)` or the ICU paragraphs) at the width Ui gives (physical pixels, `kNoWrap` when unconstrained) and returns the widest line and the sum of the line heights. `TextOptions` (em in physical pixels, line height, overflow, max lines, limits, alignment) has no defaults; alignment moves lines, never the size. `fitWidth` adds a 1/64 px slack to a finite width so that measuring at the natural width gives the natural height (without it 76 of 240 test cases wrap in Asset alone at their own width). `TextMeasurer::layoutMeasured(node, NodeLayout, MeasureRecord)` (with the `RecordingMeasurer` that records Ui's last request per node into an application-owned table) lays a node's text out at exactly the width the callback last measured it at, so the drawn layout is the measured layout EXACTLY, also with `SnapPolicy::edges`; `layoutInRect(node, NodeLayout, RectWidth)` is the record-free variant that lays it out in the rectangle Ui assigned (`RectWidth::wrap` to the rectangle's width, `natural` unwrapped) and returns the Asset layout with the rectangle's corner; the application draws it with `placeLayout` / `placeBidiLayout` (the Integration needs no Graphics). With `layoutMeasured` the drawn height and line breaks equal the measured ones exactly (tested over 3200 random cases at scales 1 to 3, ltr and rtl, with and without snapping); the box is as high as its lines up to the pixel rounding of the edges. Its own errors are `AssetUiError` (`missing_text`, `invalid_source`, `unsorted_table`, `invalid_width`, `invalid_option`, `missing_record`); Asset's errors pass through unchanged. `examples/text --ui` (no font, no Adapter) lays a small UI out and draws its text inside the rectangles. Tests: `integration.asset_ui` (the callback against direct Asset layouts, the natural-width contract, a column at three scales with and without snapping in the `lines` and `bidi` paths, an rtl root, errors, golden hashes), `example.text_ui` (CPU), `example.text_scene` (the `--ui` scene offscreen), `example.text_ui_window`, the include-boundary cases, the component matrix and the package smoke test. Docs: [Asset-Ui Integration](docs/architecture/asset_ui.md); `ui.md` and `asset.md` point to it instead of the planned bridge. No existing API changed.
- **Ui module, layout tree and positioning contract, part 1 of #299 (refs #299, #248)**: the new CPU-only component `Ui` (`Terreate::Ui`, namespace `terreate::ui`, option `TERREATE_BUILD_UI`, default ON when Core is ON, requires Core and enables nothing implicitly) depends on Core only: no Asset, Geometry, Graphics, Platform, Vulkan, GLFW or third-party include (`tests/cmake/include_boundary_rules.cmake` enforces it); the Asset text bridge is a later, separate Integration. The application owns a flat `Node` array (the id of a node is its index; node 0 is the root; every parent index is below its child's, so a cycle is impossible and `layout` is one forward pass with no recursion); `layout(nodes, options, measure)` is a pure function returning one `NodeLayout` per node: `rect` in root space and `local_rect` in the parent's space (translation only), the effective clip `clip` with `clip_state` (`unclipped`, `clipped`, `empty`), `visible`, and the measured `content_size`; `validate` (nodes, options, results), `dump` (deterministic text) and the errors `UiError` (category `terreate.ui`, values 1 to 12, appended only, `invalid_parent` covers cycles). Placement: relative (`anchored`: fractions of the parent plus logical offsets, Godot/Unity style), `absolute` (offset from the parent's origin, outside the flow) and `flow` in a minimal stack (`Container::stack`: six directions in physical and logical spelling, spacing, padding, per-child minimum and maximum, a weight share of the free space by water filling with the remainder redistributed when a child hits its maximum, leftover alignment, cross alignment); minimum and maximum apply after placement and keep the min-side edge. Direction: the root has a required `Direction`; every horizontal value is written per node as left/right (`physical`) or start/end (`logical`, mirrored in `rtl`); results are physical. Scale: inputs are logical, results physical pixels (`logical * content_scale`), with a required `SnapPolicy` (`none`, or `edges`: every edge in root space is `floor(x + 0.5)`, sizes are differences of edges, so neighbours never gap or overlap). Content-sized nodes ask a non-owning `MeasureView` (as `asset::ShaperView`) "node, available width (or unconstrained) -> size" in physical pixels, height for width, the width floor-rounded under snapping. Arithmetic is binary64 with one rounding, `-ffp-contract=off`; nothing is retained and no thread is started. Not covered: the Asset bridge (part 2), scrolling and hit testing (#300), accessibility (#359), animation, drawing. Docs: `docs/architecture/ui.md`. Tests: `ui.nodes`, `ui.anchors`, `ui.stack`, `ui.measure`, `ui.scale` (hand-computed rectangles, random trees against a quadratic reference, golden hashes, a tree 100000 deep), the installed headers in `cmake.package_smoke`, `cmake.component_matrix`, `cmake.include_boundary`.
- **Bidirectional lines: line breaking and visual reordering, part 2 of #560 (refs #560, #301)**: (1) Asset gains `<terreate/asset/text_bidi_layout.hpp>` (CPU only, no third-party include, additive): `layoutBidiLines` breaks shaped text that has bidi levels into lines in LOGICAL order, also INSIDE right-to-left runs (a mandatory, optional or emergency break between any two clusters of an rtl run is valid; a logical part of an rtl run is a contiguous glyph range, the first line of a broken run holding the glyph tail), applies rules L1 and L2 of UAX #9 to each line and returns `BidiTextLayout` / `BidiLine` / `LineSegment` (segments in VISUAL order, each one run and one level, with `x_px`, `width_px`, the hang width, `x_offset_px`, baseline, ascent, descent, text range and paragraph level). The decision is the same code and the same exact binary64 arithmetic as `layoutLines` (the shared breaker moved into an internal file; `layoutLines`, `TextLine`, `TextLayout` and `placeLayout` are unchanged and keep an rtl run as ONE unbreakable unit: use the new functions for mixed or rtl text). Required inputs, no defaults: the original `text` and its `Utf8Policy` (rule L1 needs the characters: `bidiResetClass`, the classes WS, S, B, BN, LRE/RLE/LRO/RLO/PDF and LRI/RLI/FSI/PDI of Unicode 17.0, verified against `DerivedBidiClass.txt`), `BidiParagraph {text_begin, text_end, base_level}` values (a paragraph end is always a line end), and `BidiLayoutOptions` with `BidiAlignment {left, center, right, start, end}` (`start`/`end` are logical: an rtl paragraph is aligned right only when the caller chooses `start` or `right`). Trailing spaces and the terminator hang at the line END side, LEFT of the ink in a level-1 paragraph (`hang_width_px`, `x_offset_px` may be negative there); a hanging character that rule L1 would not reset is `invalid_break_opportunity`. Mirroring (L4) is the shaper's (HarfBuzz does it, `SimpleShaper` refuses rtl text) and is not done; no `TextShapeError` value was added. (2) Asset-Graphics gains `placeBidiLayout` (`<terreate/integration/asset_graphics/shaped_placement.hpp>`): places the segments of each line left to right with the maths and `PlaceLayoutOptions` of `placeLayout` (equal to it for left-to-right text); `placeShaped` and `placeLayout` are unchanged. (3) Tests: `asset.text_bidi_layout` (hand-computed cases, a property test of 3000 random multi-paragraph multi-level texts against a slow character-by-character reference, a golden hash), `asset.text_bidi_conformance` (the official `BidiTest.txt`: the `@Reorder` visual order and the levels after L1 of all 770241 cases, once with a run per character and once with runs per level; `DerivedBidiClass.txt` against `bidiResetClass`; SKIP without `TERREATE_LINE_BREAK_TEST`), `integration.asset_graphics.placed_bidi_layout`, `integration.asset_icu_harfbuzz.bidi_layout` (ICU levels and breaks, HarfBuzz shaping with mirroring, a fixture font with Hebrew letters), the package smoke, and `examples/text --bidi` with the windowless `example.text_scene` case. Not covered: caret and selection mapping, justification, vertical text, mirroring by a shaper other than HarfBuzz.
- **Bidi levels: UAX #9 paragraphs and embedding levels, part 1 of #560 (refs #560, #301)**: (1) the ICU Adapter (`Terreate::AdapterAssetIcu`, same component, no new dependency, `flake.nix` unchanged) gains `<terreate/adapter/asset_icu/bidi.hpp>`: `resolveBidi(text, BidiOptions, ShapeLimits, BidiResult &)`, a stateless function over ICU's `ubidi` that returns, in LOGICAL order, the paragraphs (`BidiParagraph`: byte range, base level 0 or 1, its level runs) and the level runs (`asset::BidiLevelRun`: byte range of the ORIGINAL text, level 0 to 125, maximal inside a paragraph, partitioning the text). `BidiOptions` has no defaults: `ParagraphDirection` (`ltr`, `rtl`, `auto_first_strong` = rules P2/P3 for each paragraph, ltr when there is no strong character) and `asset::Utf8Policy` (Asset's `decodeUtf8` validates and maps the replacement; offsets index the original bytes; the Adapter builds the byte offset to UTF-16 mapping itself, surrogate pairs included). The explicit formatting characters stay in the text; LRE/RLE/LRO/RLO/PDF get the level of the character that follows them. The Adapter resolves one paragraph per `ubidi_setPara` (ICU computes `sos` across a paragraph boundary otherwise, so rule W7 fails for a digit after an rtl paragraph) and appends a hidden paragraph so ICU does not take its unidirectional shortcut, so the levels are the algorithm's (`LRE a` is level 2). A text that resolves to level 126 (more than 62 nested embeddings) fails with `TextShapeError::limit_exceeded`. No new `IcuError` value. (2) Asset gains `<terreate/asset/text_bidi.hpp>`, purely additive (no existing function, type or value changes; Asset still contains no bidi algorithm): `BidiLevelRun`, `kMaxBidiLevel`, `directionOfLevel`, `validate(levels, text_size)`, `BidiTextRun`, `itemizeBidiRuns` (the font runs of `itemizeFonts` cut at the level run boundaries, with level and direction) and `shapeBidiText` (shapes each piece in the direction of its level's parity and writes the real level into `ShapedRun::bidi_level`; the result keeps the runs in LOGICAL order; the capability `bidi` is asked only when some level is odd, so `SimpleShaper` shapes even levels; `request.direction` is not used). `shapeText` and `ShapedRun` are unchanged, the loop they share moved into an internal helper. The text of `bidi_level` in `text_shape.hpp` and the docs says it is now written by `shapeBidiText`. Tests: `asset.text_bidi` (validation, itemization with font fallback, shaping with an rtl-capable test shaper, `SimpleShaper` with even levels), `adapter.asset_icu.bidi` (ltr, rtl, mixed text, numbers in rtl, explicit embeddings and isolates, paragraphs, empty, ill-formed UTF-8 per policy, multibyte and astral offsets, limits, level 125 and 126, threads), `adapter.asset_icu.bidi_conformance` (the official `BidiTest.txt`: 490846 lines, 770241 cases, all match; `BidiCharacterTest.txt`: 91707 lines, 91686 match, the 21 that ICU 78.3 does not reproduce are pinned by line number; the Adapter corrects ICU for a nonspacing mark after a bracket at the end of a paragraph (`fixMarksAfterBrackets`, 9 lines); the files are found next to the file `TERREATE_LINE_BREAK_TEST` names, so no flake change; SKIP when unset; controls with the other paragraph direction must differ), `integration.asset_icu.bidi_shaping` (ICU levels shaped with the test shaper and `SimpleShaper`, 1200 random texts) and `integration.asset_icu_harfbuzz.bidi_shaping` (ICU levels shaped with HarfBuzz). Wired into the installed package (`text_bidi.hpp`, `bidi.hpp`), `cmake.package_smoke` and the component matrix. Not included (part 2 of #560): the per-line visual reordering of runs (rules L1 and L2 after `layoutLines`), mirrored characters (L4), and the treatment of a right-to-left run by `layoutLines` (still one unbreakable unit; `layoutLines` is unchanged), script itemization.
- **glTF viewer example, `examples/gltf` (refs #286, #287, #289, #290)**: a real consumer of the chain glTF -> `ModelData` -> `rendering::Material` and world matrices (`worldPlacements`) -> PBR draw, with the cgltf and stb_image Adapters, the Asset-Rendering, Asset-Graphics and Rendering-Graphics Integrations. The default model is generated in code (`gltf_builder.hpp`, no model file in the repository: a hierarchy with TRS and matrix nodes, an instanced mesh, textured materials with `KHR_texture_transform`, a double sided ground, an alpha mask, two blend panes drawn back to front, a directional light); `--model <path>` loads a `.gltf`/`.glb` with a file resolver next to it (no network). Decoder `unsupported` entries and diagnostics, `toMaterial`'s ignored extensions and what the example refuses or changes (no NORMAL or a non-triangle topology: not drawn; no TEXCOORD_0: drawn with zero UVs; KTX2-only textures) are printed and the viewer continues; `--strict` turns them into an error. One image used as occlusion and metallic-roughness is uploaded once (uploads are shared by image, sampler and format; one image in two formats is uploaded twice); a mirrored node (negative determinant) is drawn with a pipeline of the opposite front face. Window options as `examples/pbr`. CTests: `example.gltf_plan` (CPU, in the gate), `example.gltf_scene` (offscreen 640 x 480, validation layer silent, SKIP without a device), `example.gltf` and `example.gltf_strict` (window). Registered only when both Adapters and the Asset-Rendering Integration are built. Not covered: KTX2/basisu and compressed images, texcoord sets above 0, more than one light, skins, animation, cameras from the file, a tone-mapped swapchain.
- **World matrices of a `ModelData` scene, `worldPlacements` (refs #286, #289)**: the Asset-Rendering Integration gains `<terreate/integration/asset_rendering/world.hpp>`: `worldPlacements(const asset::ModelData &)` walks one scene depth-first (`default_scene`, else `scenes[0]`, else every parentless node) with an explicit stack and returns, for every node that carries a mesh, one `WorldPrimitive` per primitive (node, glTF mesh, primitive, `MeshData` and optional material index, and the world `geometry::Mat4`, accumulated as `multiply(parent_world, toMat4(node.transform))` so a shear in a matrix node is kept), and one `WorldLight` (node, light, world matrix) per light node, in pre-order. It relies on a valid model but returns `ModelDataError::index_out_of_range` for an index outside the model and `ModelDataError::multiple_parents` for a node reached twice. The application owns when it is called; nothing is cached. Docs: `asset_rendering.md` (replaces "Possible later helper"), tests in `integration.asset_rendering`, package smoke and matrix consumer.
- **GPU material binding and the PBR shader preset, part 2 of #289 (refs #289)**: the Rendering-Graphics Integration gains `<terreate/integration/rendering_graphics/pbr_shaders.hpp>` and `pbr_draw.hpp`: `MeshShading::pbr` is the preset `pbr` (the glTF metallic-roughness material lit by ONE directional light and image-based lighting: GGX, Smith height-correlated visibility, Schlick Fresnel, Lambert diffuse, the SH9 irradiance and the prefiltered specular with the BRDF table of #290; emissive, `emissive_strength`, occlusion, normal map with scale (vertex tangent or screen-space derivatives), `KHR_texture_transform`, `KHR_materials_unlit`, alpha `opaque`/`mask`/`blend`, double sided). The sets are: 0 the frame (`PbrFrameUniforms`, the mesh frame block plus the camera position) and the dynamic per-draw block, 1 a material (`PbrMaterialUniforms`, a 320-byte std140 uniform block, and five combined image samplers), 2 the environment (`PbrIblUniforms`, the specular cube, the BRDF table); no push constants. Descriptions are plain editable data (`pbr*DescriptorSetLayoutDescription`, `pbrPipelineLayoutDescription`, `pbrPipelineDescription`), `packPbrMaterial(rendering::Material)` makes the block (`rendering::validate` first, texcoord sets other than 0 refused), `pbrIblUniforms` and `pbrFrameUniforms` the others, `pbrMaterialDescriptorWrites`/`updatePbrMaterialDescriptor` and the environment equivalents write the sets, `resolvePbrTextures` maps a material's slot indices through the application's table, `createPbrDefaultTextures` (white, flat normal, black, 1x1) with the explicit `preparePbrDefaultTextureUpload` and `recordPbrDefaultTextureUpload` (nothing uploads implicitly), and ONE validated recorder, `recordPbrDraw`. The variants are specialization constants of ONE fragment blob (alpha mode, double sided, unlit, has tangent; `PbrVariant`, `pbrSpecialization`); the per-slot texture flags are in the material block; the colour and tangent vertex inputs stay four vertex blobs (a vertex input cannot be removed by a constant). Only `MeshDataPlacement::uniform` is supported (others: `PbrError::unsupported_placement`), instancing is not offered. The SPIR-V is offline, in the same script and drift check as the mesh shaders (`pbr.vert`, `pbr.frag`; the fragment blob is built with `--target-env vulkan1.2` so that `discard` needs no device feature). The Asset-Graphics Integration gains `<terreate/integration/asset_graphics/texture_upload.hpp>`: `TextureRole`, `textureFormat`, `withTextureRole` (the role wins over `ImageData::interpretation`; no pixel conversion, no implicit mips), `samplerDescription(asset::SamplerData)` and `TextureUploadError`. New errors: `PbrError` (category `terreate.integration.rendering_graphics.pbr`). Not shaded, reported as ignored by `toMaterial`: clearcoat, sheen, transmission, volume, ior, specular, iridescence, anisotropy, dispersion, diffuse_transmission. Not covered: walking a `ModelData` (the example does it), more than one light, shadows, texcoord sets above 0 (see "Future: multiple texcoord sets"), the push placements, instancing. New example `examples/pbr` (a metallic x roughness sphere grid lit by the procedural sky of `examples/ibl`, and a material built from `Material` values). Docs: `docs/architecture/rendering_graphics.md` ("The PBR preset"), `asset_graphics.md`, `rendering.md` (plan of #289). Tests: `integration.rendering_graphics.pbr_shaders`, `integration.rendering_graphics.pbr_draw` (offscreen, compared with a CPU reimplementation of the shader under an analytic uniform environment, and with a non-uniform sky for the IBL orientation: SH axes, cube faces, LOD mapping, rotation), `integration.asset_graphics.texture`, `example.pbr_scene`, the installed headers in `cmake.package_smoke`.
- **Graphics and Asset-Graphics concurrency API, #520**: (1) `Swapchain::retired()` is backed by a `std::atomic<bool>` (release store by `createSwapchain` / `recreateSwapchain`, acquire load), so reading it through a `const Swapchain &` while a recreation names that Swapchain as the old one is no longer a data race; the signatures keep `const Swapchain &`, `Swapchain` stays nothrow move-only, and Vulkan's external synchronization of the old swapchain handle is still the application's job (stated on the Swapchain pages). (2) The blocking upload helpers `uploadMeshBlocking`, `uploadImageBlocking` and `uploadCompressedImageBlocking` take a new last argument, an optional `UploadSubmitHookView` (`<terreate/integration/asset_graphics/upload_submit_hook.hpp>`, a non-owning view of an application callable bound with `bind`, like `ShaderCompilerView`; new `UploadSubmitRequest`, `submitUploadRequest` and `UploadSubmitHookError::hook_threw`, value 1). The helper calls the hook once for its `vkQueueSubmit2`, so the application can take its queue lock for the submit only and the helper waits on its fence with no lock held on its behalf. The default is an unbound view and keeps today's behavior (the helper submits itself and the application holds its lock for the whole call). A hook error is returned unchanged and the helper destroys everything it created (the hook must not have submitted); an exception becomes `hook_threw`. The helpers are documented as single-threaded-queue helpers that point to the non-blocking `submit...Upload` functions. Source compatible for callers; a function pointer or wrapper that spells out a blocking helper's exact signature needs the extra parameter. (3) `createDescriptorSetLayout` takes `const Device &` instead of `Device &` (source compatible). Tests: `graphics.swapchain` (move and a concurrent reader), `graphics.descriptor_set_layout` (a const Device compiles), `integration.asset_graphics.submit_hook` (hook once with the submit info under a held lock, error and exception paths, all three helpers). Not changed: `uploadGlyphAtlasBlocking` and `uploadIblBlocking` have the same shape and no hook yet.
- **CPU PBR material and glTF material mapping, part 1 of #289 (refs #289)**: Rendering gains `<terreate/rendering/material.hpp>`: `Material`, a THIN CPU value of the glTF metallic-roughness material (resolved factors plus texture slot descriptions, no images, no GPU object, no Asset include): base colour factor and slot, metallic and roughness factors and slot, normal slot and scale, occlusion slot and strength, emissive factor, strength and slot, `AlphaMode` (`opaque`, `mask`, `blend`; REQUIRED, 0 is invalid) with `alpha_cutoff`, `double_sided` and `unlit`. A `TextureSlot` is an index into the application's own texture table (never dereferenced), a texcoord set, an optional `TextureTransform` (`KHR_texture_transform`: offset, rotation, scale, optional texcoord override; `effectiveTexcoord`) and the REQUIRED `TextureRole` (`srgb_color`, `linear_data`, `normal_map`) so a GPU layer can pick formats; no slot means no texture. `defaultMaterial()` writes glTF's default material out value by value; `validate(Material)` reports `non_finite_input`, `invalid_option`, then the two new errors `RenderingError::invalid_material_value` (11) and `invalid_texture_slot` (12, a role that is not the glTF role of its place), appended. The Asset-Rendering Integration gains `<terreate/integration/asset_rendering/material.hpp>`: `toMaterial(asset::MaterialData)` returns a validated `Material` and `IgnoredExtensions`, a bitmask of the extensions present but not mapped (`ior`, `specular`, `transmission`, `volume`, `clearcoat`, `sheen`, `iridescence`, `dispersion`, `anisotropy`, `diffuse_transmission`; `name`, `list`, `ignoredExtensions`), so nothing is silently dropped. `KHR_texture_transform`, `emissive_strength` and `unlit` are mapped. The bridge sets the role of every slot from glTF and does not read `ImageData::interpretation`; Rendering's error codes are returned unchanged (a NaN is `non_finite_input` where `asset::validate` says `invalid_material_value`; the texture index is not checked against `ModelData::textures`). Additive: nothing existing changes. Not covered: GPU binding, descriptor sets, shaders and the PBR preset (the next part), punctual lights in a shader, other extensions. See `docs/architecture/rendering.md` ("Materials", "Plan of #289") and `docs/architecture/asset_rendering.md`. Tests: `rendering.material`, `integration.asset_rendering`, the installed headers in `cmake.package_smoke`.
- **Instanced mesh draws and draw-order helpers, #287 part 2 (refs #287)**: Rendering-Graphics Integration: `MeshInstanceSource` (required, 0 invalid; only `vertex_buffer` today, the value 2 is reserved for a future `storage_buffer` and refused) selects a SEPARATE instanced path next to `MeshDataPlacement`: `MeshInstance` (80 bytes: model matrix and base colour; the normal matrix is computed per vertex in the shader like `push_compact`), a second vertex binding with per-instance rate (attribute locations 5 to 9, binding 1 by default) described by `meshInstanceVertexLayout`, four new vertex SPIR-V blobs (`MeshShader::vertex_*_instanced`, appended; `meshInstancedVertexShaderFor`; the existing blobs are unchanged), `meshInstancedFrameDescriptorSetLayoutDescription`, `meshInstancedPipelineLayoutDescription` (no push-constant range of the helper's), `MeshInstancedPipelineRequest` and `meshInstancedPipelineDescription`, `meshInstanceBufferDescription`, `meshInstance`, `packMeshInstances`, `writeMeshInstances`, and `validateMeshInstancedDraw` / `recordMeshInstancedDraw` with `first_instance` and `instance_count` (buffer size, stride, vertex input, layout and binding are checked). Rendering: `<terreate/rendering/depth_sort.hpp>` adds `viewDepth` (view-space depth of a point, an `Aabb` centre or a `Sphere` centre, independent of the projection) and `sortByDepth` (stable sort of an application-owned index array, `DepthSortOrder::back_to_front` or `front_to_back`, required; NaN keys last and counted, infinities ordered), and `RenderingError::index_out_of_range` (10, appended). No batching API: grouping draws into instanced draws is the application's job and indirect batching is #357. `examples/mesh` gains `--instances` and `--glass`; `example.mesh_scene` compares one instanced draw of twelve boxes with twelve separate draws and checks the far-to-near blend of three see-through panes. Source-compatible: nothing existing changes (`MeshDrawParams` and the existing blobs are untouched). See `docs/architecture/rendering_graphics.md` ("Instanced draws", "Future: storage-buffer instances") and `docs/architecture/rendering.md` ("Draw order").
- **Behaviour change of the #564 light builders (refs #286)**: the `Transform` overloads of `makeDirectionalLight`, `makePointLight` and `makeSpotLight` now validate only the parts the kind uses, like the `Mat4` overloads (before, `validate(Transform)` checked the whole transform): a NaN translation is accepted for a directional light, a NaN rotation for a point light, and the x and y scale are never read; what a kind uses is validated with the same errors. For equivalent inputs both forms now give the same result or error (`rendering.light` pins it for every kind). The one remaining difference is the quaternion length, which only a `Transform` can show: a directional or spot light reports `invalid_rotation` for a quaternion outside `quaternion_length_tolerance` of unit length (the zero one included), where the `Mat4` of the same transform succeeds or gives `non_finite_input`.
- **Rendering-Graphics Integration, #287 part 1 (refs #287)**: the new optional component `IntegrationRenderingGraphics` (`Terreate::IntegrationRenderingGraphics`, namespace `terreate::integration::rendering_graphics`, headers `<terreate/integration/rendering_graphics/mesh_shaders.hpp>` and `mesh_draw.hpp`, option `TERREATE_BUILD_INTEGRATION_RENDERING_GRAPHICS`, on by default only when Rendering and Graphics are, a configure error when asked for without one of them) draws with Rendering's values through Graphics; it links exactly Rendering and Graphics and needs no Asset, and neither Rendering nor Graphics depends on it (the include-boundary rules allow it exactly `rendering`, `graphics`, `geometry` and `core`). It ships an unlit and a Lambert preset of mesh shaders with offline-compiled SPIR-V (the GLSL is not installed; `integration.rendering_graphics.mesh_shader_drift` checks the GLSL against the recorded hash without a shader compiler), the per-draw the per-draw data in a placement the application chooses (`MeshDataPlacement`, no default; `uniform`, a dynamic-offset uniform buffer, is the standard and leaves all push constants free, `push_full` 128 bytes of push constants, `push_compact` 80 bytes with the normal matrix computed per vertex on the GPU leaving 48 bytes free, or `uniform`: a dynamic-offset uniform buffer with an aligned slot per draw leaving the whole push-constant range free; `meshPipelineLayoutDescription` takes and validates the application's own push-constant ranges) and the per-frame std140 uniform (112 bytes) with their packing functions, pipeline, descriptor and buffer descriptions that fit the presets, and one validated draw recorder (`recordMeshDraw`). Additive: `graphics::MeshDrawInfo` (`<terreate/graphics/mesh_draw_info.hpp>`) and `asset_graphics::meshDrawInfo(plan)` describe an uploaded mesh for the recorder. See `docs/architecture/rendering_graphics.md`.
- **Asset-Rendering Integration, part 3 of #286 (refs #286)**: the new CPU-only optional component `IntegrationAssetRendering` (`Terreate::IntegrationAssetRendering`, namespace `terreate::integration::asset_rendering`, headers `<terreate/integration/asset_rendering/transform.hpp>` and `light.hpp`, option `TERREATE_BUILD_INTEGRATION_ASSET_RENDERING`, on by default only when Asset and Rendering are, a configure error when asked for without one of them) converts Asset values into Rendering values; Asset and Rendering stay independent of each other and of it (the include-boundary rules allow it exactly `asset`, `rendering`, `geometry` and `core`). `toTransform(TrsTransform)` is a member-by-member copy, `toMat4` gives the matrix of a `TrsTransform` (Rendering's `toMatrix`), a `MatrixTransform` (the same 16 floats) or a `NodeTransform`, and `exactTransform(NodeTransform)` gives a `Transform` only for a TRS node (a matrix is not decomposed). `toLight(LightData, world)` takes the world matrix or world `Transform` of the node that carries the light and returns a `rendering::Light` through Rendering's builders, so glTF's -Z rule applies; colour, intensity, range and cone angles are copied unchanged (lux and candela, linear RGB, cone limits as in Asset's validation). Errors are `RenderingError` unchanged: a NaN or infinite light value is `non_finite_input` here though `asset::validate(ModelData)` calls it `invalid_light_value`; an unnamed `LightType` is `invalid_option`; placement errors (`non_finite_input`, `invalid_matrix`, `invalid_rotation`, `invalid_light_direction`) come before the light's own values; a directional light's range is checked as Asset does and then dropped. Not included: walking a `ModelData` hierarchy to world matrices (the application owns the hierarchy), materials (#289), meshes (#287), any GPU object. Completes the plan of #286. Tests: `integration.asset_rendering`, the include-boundary self-test, the component matrix (`integration_asset_rendering`, its OFF case and the two configure errors) and the installed headers and a runtime consumer in `cmake.package_smoke`. Docs: `docs/architecture/asset_rendering.md`, `docs/api/asset_rendering.md`.
- **Rendering lights, part 2 of #286 (refs #286)**: `<terreate/rendering/light.hpp>` adds the glTF `KHR_lights_punctual` kinds as CPU-side values with the units, colour space and limits of glTF and Asset's `LightData` (directional intensity in lux, point and spot in candela, linear RGB colour in 0..1, optional `range` above 0 with none meaning no limit, spot cones `0 <= inner < outer <= pi / 2`): `DirectionalLight` (direction), `PointLight` (position, range), `SpotLight` (position, direction, cone angles) and `Light = std::variant` of the three, so a property a kind does not have cannot be stored. Position and direction are held explicitly in world space, not as a node reference. `validate` for each type and the variant (`non_finite_input`, then the new `RenderingError::invalid_light_value`, then the new `invalid_light_direction`; both appended as values 8 and 9). `lightPosition(Mat4)` and `lightDirection(Mat4)` apply glTF's rule that a light shines along the node's local -Z (position = translation, direction = the normalised negated third column; `invalid_light_direction` when that column is zero), and `makeDirectionalLight`, `makePointLight`, `makeSpotLight` build a validated world-space light from a `Mat4` or a `Transform`. Not covered: GPU or std140 layouts, attenuation or shading evaluation, shadows, precomputed spot cone cosines (no consumer yet), the Asset bridge (part 3). See [Rendering](docs/architecture/rendering.md).
- **Rendering module, common data and coordinate contracts, part 1 of #286 (refs #286)**: the new CPU-only component `Rendering` (`Terreate::Rendering`, namespace `terreate::rendering`, option `TERREATE_BUILD_RENDERING`, default follows `TERREATE_BUILD_GEOMETRY`, requires Core and Geometry and enables neither implicitly) depends on Core and Geometry only: no Vulkan, Asset, Platform, Graphics or third-party include (`tests/cmake/include_boundary_rules.cmake` enforces it); the Asset bridge is a later, separate Integration. `<terreate/rendering/transform.hpp>` adds `Transform` (translation, quaternion `x, y, z, w`, scale; `T * R * S` like glTF and Asset's `TrsTransform`), `validate` (finite; quaternion length within Asset's 1e-3), `toMatrix` (arithmetic only: divides by `|q|^2`, so an in-tolerance quaternion still gives an orthonormal matrix), `compose` (a `Mat4`, since a TRS product can shear), `normalMatrix` (inverse transpose of the upper 3x3, `singular_matrix` by Geometry's `invertAffine` rule) and `Mat3`/`transformVector`. `<terreate/rendering/view.hpp>` adds `lookAt`/`lookTo` (right-handed, looking down -z; `degenerate_view` for a zero direction or an up vector parallel to it), `perspectiveFov` (vertical field of view in radians; uses `std::tan`, so the last bit depends on the libm) and `perspectiveTan` (takes `tan(fov_y / 2)`; `+ - * /` only, bit-reproducible), `orthographic` (off-centre boxes), all producing Vulkan clip space (`y` down) with a REQUIRED `ProjectionOptions { depth, reversed_z, infinite_far }` (no defaults; a zero `depth` is `invalid_option`; an orthographic infinite far is `invalid_option`), and `View { view, projection, options }` with `makeView`, `viewProjection`, `inverseViewProjection`, `frustumOptions` and `unprojectOptions`, so the same options reach `geometry::extractFrustum` and `geometry::screenToRay`. `RenderingError` (category `terreate.rendering`). Results are binary64 internally and rounded once, and the library is compiled with `-ffp-contract=off`. Tests pin hand-computed matrices, golden hashes and, for every depth range x reversed Z x (finite, infinite far), frustum classification and picking rays through Geometry. Not covered: lights (part 2), the Asset bridge (part 3), GPU uploads, camera controllers, a scene graph. See [Rendering](docs/architecture/rendering.md).
- **ICU Adapter: UAX #14 line break opportunities with kinsoku (refs #561, #301)**: the optional component `AdapterAssetIcu` (`Terreate::AdapterAssetIcu`, `<terreate/adapter/asset_icu/line_break.hpp>`, option `TERREATE_BUILD_ADAPTER_ASSET_ICU`) makes the `asset::BreakOpportunity` list for `asset::layoutLines` with ICU's line break iterator: `lineBreakOpportunities(text, LineBreakOptions, ShapeLimits, out)` returns the shape of `simpleBreakOpportunities` (byte offsets of the original text, `mandatory` where ICU's rule status is `UBRK_LINE_HARD`, `hang_begin` found by scanning back over the terminator and the breaking spaces SPACE, TAB and ZERO WIDTH SPACE, an opportunity at `text.size()` for trailing hanging text). `LineBreakOptions` has no defaults: an `asset::LanguageTag` (validated by Asset's validator, then by ICU; `ja`, `zh`, `ko`, `und` or empty for the root rules), a `LineBreakStrictness` (`strict`, `normal`, `loose`: CSS `line-break`, set through ICU's `lb` keyword, which a test shows changes the result for small kana, the prolonged sound mark, iteration marks, the middle dot and the full-width exclamation marks) and an `asset::Utf8Policy` (Asset's `decodeUtf8` does the validation and the replacement mapping; ICU's UTF-8 `UText` indexes bytes, so no UTF-16 mapping). It is a stateless function (one ICU iterator per call), thread-safe. `IcuError` (`terreate.adapter.asset_icu`, from 1) and `backendVersion()` / `unicodeVersion()` are new. ICU is private (no public header includes it) and not bundled (Unicode License v3; `libicuuc` and `libicudata` are needed at run time): it is found by files like HarfBuzz (`TERREATE_ICU_DIR` or `ICU_DIR`; shared library only; minimum **78.3**, Unicode 17.0, the one release tested, so Debian 13's 76.1 is below the minimum and was not run: the Adapter is not built there unless a newer ICU is supplied; `flake.nix` gains only the `ICU_DIR` tree and `icu`/`icu.dev` in the devShell). Wired into the installed package (`find_package(Terreate COMPONENTS AdapterAssetIcu)`), the component matrix, the include-boundary check, `cmake.package_smoke` and the non-Nix image. Tests: `adapter.asset_icu` (ASCII, terminators, trailing text, CJK, kinsoku in the three strictness levels, language tailoring, Hangul, combining marks and emoji, numbers, byte offsets, ill-formed UTF-8, limits, long text, agreement with `simpleBreakOpportunities` on its subset and each documented difference, `layoutLines`), `integration.asset_icu.placed_layout` (Japanese text with kinsoku from the opportunities through `layoutLines` to `placeLayout`) and `adapter.asset_icu.conformance` (the official `LineBreakTest.txt`, not vendored: the Nix devShell provides it with `unicode-character-database` and sets `TERREATE_LINE_BREAK_TEST`, so it runs in the gate; skipped when the variable is unset; 19338 of 19338 lines match with ICU 78.3, and a `normal` control must differ; `flake.nix` gains that package and the variable). Not included: bidi (#560, part 1 is the entry above), `examples/text` with ICU, hyphenation, justification, word-based phrase breaking (`lw=phrase`).
- **HarfBuzz Adapter, part 5 of #301 (refs #301, #203)**: the optional component `AdapterAssetHarfbuzz` (`Terreate::AdapterAssetHarfbuzz`, `<terreate/adapter/asset_harfbuzz/shaper.hpp>`, option `TERREATE_BUILD_ADAPTER_ASSET_HARFBUZZ`) is a `ShaperView` callable over HarfBuzz for `asset::shapeText`. `HarfbuzzShaper` (move-only, one thread at a time) holds faces added from in-memory TrueType, OpenType/CFF and collection bytes (`addFace`, the bytes are copied; WOFF and WOFF2 are refused) and reports `ShaperCapabilities` with `kerning`, `ligatures`, `complex_scripts` and `bidi` true (`script_itemize` stays reserved). A run is shaped with the `ot` shaper only, with up to 5 code points of context on either side, the request's direction, script and language (never the locale's) and the features passed through (their byte ranges are mapped onto the run); the glyph ids are the font file's, so they equal the FreeType Adapter's without a dependency between the two Adapters; advances and offsets are font units, y is negated (the contract is y down), clusters are byte offsets of the original text with HarfBuzz's monotone cluster level (rtl runs come back in visual order with decreasing clusters), `unsafe_to_break` comes from `HB_GLYPH_FLAG_UNSAFE_TO_BREAK` and `notdef` from glyph 0. A glyph the contract cannot express (a negative `x_advance` or a nonzero `y_advance`) fails the run with `HarfbuzzError::unrepresentable_output` instead of being repaired; a run left without glyphs by HarfBuzz's removal of default ignorables is shaped again with those preserved. `HarfbuzzError` (`terreate.adapter.asset_harfbuzz`, from 1), `HarfbuzzLimits` (faces, glyphs of one run) and `FaceOptions` are explicit. HarfBuzz is private (no public header includes it) and not bundled: it is found by files like FreeType (`TERREATE_HARFBUZZ_DIR` or `HARFBUZZ_DIR`; shared library only; minimum 13.2.1, the one release tested, so Debian 13's 10.2.0 is too old and the Adapter is not built there unless a newer HarfBuzz is supplied; the Nix shell has 13.2.1 and `flake.nix` gains the `HARFBUZZ_DIR` tree). Wired into the installed package (`find_package(Terreate COMPONENTS AdapterAssetHarfbuzz)`), the component matrix, the include-boundary check, `cmake.package_smoke` and the non-Nix image. Tests: `adapter.asset_harfbuzz` (fixture fonts with small GPOS/GSUB/cmap tables built by `tests/font_layout_fixture.hpp`: kerning, a ligature, a raised glyph, Arabic joining forms, rtl, features, default ignorables, every error path, golden hashes) and `integration.asset_harfbuzz_freetype` (glyph ids, advances and units equal FreeType's; equality with `SimpleShaper` for plain Latin). Not included: bidi reordering (UAX #9), UAX #14, `examples/text` with HarfBuzz, a complex script of a real font, mark attachment tests, vertical text.
- **Line wrapping and alignment, part 4 of #301 (refs #301, #203)**: `<terreate/asset/text_layout.hpp>` (CPU only, no third-party include) is a MINIMAL explicit helper that #299 may supersede, not a layout engine. `simpleBreakOpportunities` makes a documented subset of break opportunities (mandatory after LF, VT, FF, CR, CR LF, NEL, LS and PS; optional after a run of space, tab and ZWSP, which hangs; after a hyphen between ASCII letters or digits; between two CJK characters in stated ranges; NOT UAX #14, no kinsoku, Hangul is not broken). `layoutLines(shaped, breaks, fonts, options, limits)` breaks a `ShapeResult` greedily at caller-supplied `BreakOpportunity` values (`text_offset`, `kind`, `hang_begin`, sorted) and aligns each line (`TextAlignment` left, center, right inside `max_width_px`, or `kNoWrap`): a cluster is never split, trailing spaces and the line terminator hang (in the glyph range, not in the width), a line that does not fit breaks between clusters, an unbreakable unit wider than the maximum follows `OverflowPolicy` (`allow`, `error`), an rtl run is one unbreakable unit and runs are never reordered, widths use the binary64 formula of `measureShaped` and the fit test `width <= max_width_px` is exact. `LineHeight::fromFonts()` or `fixedPx(v)`; baselines are `top + ascent` with the per-line tallest ascent. All options are required. New `TextShapeError` values `invalid_layout_options`, `invalid_break_opportunity`, `layout_overflow`, `invalid_text_layout` (15 to 18, appended). `placeLayout` (in `shaped_placement.hpp`) places a `TextLayout` as `GlyphPlacement` values with the maths of `placeShaped` (the pen restarts on each line; `placeShaped` output is unchanged). Not included: UAX #14, kinsoku, hyphenation, justification, bidi reordering, HarfBuzz. Tests: `asset.text_layout`, `integration.asset_graphics.placed_layout`, the installed headers in `cmake.package_smoke`.
- **`placeShaped`, the glue from shaped text to glyph placements, part 3 of #301 (refs #301, #203)**: `<terreate/integration/asset_graphics/shaped_placement.hpp>` (CPU only, no Vulkan include) turns an `asset::ShapeResult` (font units) into `GlyphPlacement` values (pixels), appending to the caller's vector with the strong guarantee. `PlaceOptions` (pen origin, `em_pixels`, colour and the rounding, all required) and `PenRounding` (`none`, `round_pen_to_pixel`: the final position, half up). The pen of a run is an exact `int64` count of font units; each quantity is converted once with the run's own `units_per_em` in binary64 and the pen at a run boundary is carried as a pixel value, so a long line has no accumulated float error and two fonts of different `units_per_em` mix correctly. `GlyphPlacement::glyph` is the shaped glyph's own key, so a fallback glyph keeps the fallback's `FontId`. Errors are the existing `TextShapeError` (`unknown_font`, `invalid_run`, `invalid_shape_result`) and `GlyphInstanceError` (`invalid_placement`, `invalid_options`, `size_overflow`). `examples/text` gains `--text "<utf8>"`, `--em <px>`, `--script <tag>` and a second `--font` (the fallback), with `FreetypeGlyphSource`, a FreeType-backed `GlyphSourceView`, in `examples/text/text_shaped.hpp`; it is the SimpleShaper (no kerning, ligatures, bidi or complex scripts; HarfBuzz is a later part). Tests: `integration.asset_graphics.shaped_placement` (hand-built results, exactness, golden hash), `integration.asset_graphics.shaped_freetype` (TrueType and CFF fixtures with different units per em, fallback, shaping to instances; the #203 identity and metrics contract), the shaped case of `example.text_scene`, the installed header in `cmake.package_smoke`. Not included: wrapping and alignment, HarfBuzz, bidi, line breaking.
- **Geometry rays, mesh ray queries and screen picking, part 4 of #326/#327/#328 (refs #326, #328)**: `<terreate/geometry/ray.hpp>` adds `Ray`
  (direction not normalised: hit parameters `t` are in units of the direction; `t_max` may be infinite), `makeRay`, `normalizedRay` (explicit,
  scales `t_min`/`t_max`), `transformRay` (affine; the direction is not renormalised, so `t` is preserved), `rayAabb` (slab, zero direction
  components branch per axis), `raySphere` (stable discriminant), `rayTriangle` (Moller-Trumbore in binary64; edges and vertices inclusive;
  all-required `TriangleOptions{cull, epsilon}`; front face = counter-clockwise from the ray origin side), and the brute-force `rayMesh` /
  `rayMeshAll` (nearest or all hits sorted by `(t, triangle index)`; `u16`/`u32`/non-indexed; all-required `MeshRayOptions{triangle,
  validate_input}`; ties go to the smaller index). `<terreate/geometry/pick.hpp>` adds `screenToRay` / `screenToRayFromViewProj` (Vulkan
  viewport, no y flip, both depth ranges, reversed Z, explicit `infinite_far`; `t = 0` near plane, `t = 1` far plane) and the coarse pick helpers
  `pickNearestAabb` / `pickSortedAabbs` over application-owned `PickTarget{id, world_aabb}`. `GeometryError` gains `degenerate_ray` and
  `invalid_viewport` (appended). Tests: `geometry.ray`, `geometry.pick`. Not included: a BVH, batch ray APIs, physics queries (#309), scene
  ownership, ID-buffer picking (GPU).
- **Font itemization, shaper view and simple shaper, part 2 of #301 (refs #301, #203)**: `<terreate/asset/text_itemize.hpp>` and `<terreate/asset/text_shaper.hpp>`, still CPU-only with no third-party include.
  `itemizeFonts` splits decoded text into `TextRun` values (face, original byte range, code point range) with a caller-supplied `FallbackSelector` (no default): the current face continues while it
  covers, the selector is asked only when it does not, and a small documented table of combining marks, ZWJ/ZWNJ, bidi and format controls and variation selectors
  (`isFontInheritingCodepoint`) inherits the previous face; `MissingCoverage::notdef` uses the requested face, `error` returns `FontError::no_font_covers_codepoint`. `ShaperView` (a borrowed callable, bound like `FallbackSelector`),
  `ShaperCapabilities` (`bidi` and `complex_scripts` gate `unsupported_direction` / `unsupported_script`), `GlyphSourceView` (character map and advances for a shaper without a font parser), the reference
  `SimpleShaper` (one glyph per code point, ltr, `Latn` / `Cyrl` / `Grek` / `Zyyy` / `Zinh`, no ligatures or kerning) and `shapeText`, which validates the shaper's output and reports a violation as
  `invalid_shape_result`. New error value `TextShapeError::glyph_source_not_bound` (14, appended). Not included: the glue to glyph placement, wrapping, HarfBuzz, bidi, a Unicode database. Tests: `asset.text_itemize`, `asset.text_shaper`.
- **Geometry frustum and batch culling, part 3 of #326/#327/#328 (refs #326, #327)**: `<terreate/geometry/frustum.hpp>` adds `DepthRange` and
  the all-required `FrustumOptions` (depth range, `reversed_z`, `normalize_planes`; a zero-initialised value is `invalid_option`),
  `extractFrustum` (Gribb-Hartmann planes in the fixed order `left, right, y_min, y_max, near_plane, far_plane` named after the clip-space
  bound because Vulkan clip y points down; `plane_count` 5 for an infinite far plane; the row table for the four depth/reversed
  combinations is in `docs/architecture/geometry.md`), `frustumCorners` (near ring then far ring, for DebugDraw) and the inline tri-state
  `classify` of `Aabb`, `Sphere` and `Obb` against a `Frustum` (touching is `intersecting`; conservative; no validation).
  `<terreate/geometry/cull.hpp>` adds `cullAabbs`/`cullSpheres` (indices of the elements not `outside`, ascending, with a `(first, count)`
  range overload, capacity of at least `count` required up front) and `classifyAabbs`/`classifySpheres` (tri-state per element); no
  thread inside. `GeometryError` gains `output_too_small` and `degenerate_frustum` (appended). Tests: `geometry.frustum`,
  `geometry.cull`. Not included: rays and picking, a BVH, structure-of-arrays batches.
- **Image-based lighting example, part 5 of #290 (refs #290)**: `examples/ibl` (target `terreate_example_ibl`, built with
  `TERREATE_BUILD_EXAMPLES` and the Asset-Graphics Integration; not installed) builds a procedural HDR sky on the CPU, runs
  `buildIblData` with every option stated, uploads the result with `uploadIblBlocking` and samples it in a window with its own
  shaders (offline SPIR-V, `examples/ibl/shaders/make_ibl_spirv.sh`, drift check `example.ibl_shader_drift`): five bands of the
  specular cube at roughness 0 to 1 (`textureLod` of the `eCube` view), metal and dielectric sphere impostors shaded with the
  documented contract (SH9 in a std140 uniform from `GpuSh9`, the split-sum LUT) and the BRDF LUT as a strip; options as the other
  examples plus `--rotate <degrees>`. It demonstrates the sampling contract and is **not a renderer** (#289), and no library API was
  added or changed. CTests: `example.ibl` (window, SKIP without one or when the device cannot filter 32-bit floats linearly),
  `example.ibl_scene` (offscreen into a float image on every device, compared with CPU expectations of the contract: flat
  environment, sun sharpness by roughness, LUT orientation, metal centres for two rotations with a transposed-rotation negative
  control, the diffuse term isolated by two albedos, output modes) and `example.ibl_shader_drift`. This is the first end-to-end
  check of the contract: nothing in the merged code or docs had to change. Docs: "Using the IBL data in a shader" and
  "Verification of part 5" in `docs/architecture/asset_graphics_ibl.md`, `docs/architecture/asset.md` (all five steps implemented),
  `docs/examples.md`, `docs/development/release-verification.md` (steps 3, 3c and 4). Not covered: real hardware other than the
  development machine's NVIDIA RTX 4080 and llvmpipe, a PBR renderer, GPU generation.
- **Text shaping contract, part 1 of #301 (refs #301, #203)**: `<terreate/asset/text_shape.hpp>`, CPU-only and without a shaper. New error category
  `TextShapeError` (`terreate.asset.text_shape`, values from 1, append-only; `FontError` is not extended). Types: `Direction` (`ltr`, `rtl`; 0 invalid, vertical
  rejected), `ScriptTag` (ISO 15924, `makeScriptTag`, `kScriptLatn` / `kScriptZyyy` / `kScriptZinh`), `LanguageTag` (`makeLanguageTag`), `ShapeFeature`,
  `Utf8Policy` and `MissingCoverage` (required, no default), `ShapeLimits` (explicit members; `defaultShapeLimits()` is 65536 / 65536 / 1024 / 262144 / 32 / 35),
  `ShapeRequest` (every member a constructor argument, text borrowed), and the owning result `ShapeResult` (`ShapedGlyph`, `ShapedRun`; positions in font units of the run's face,
  y down, glyphs of a run in visual order, `cluster` a byte offset into the original text, `bidi_level` reserved). Functions: `validate` for requests, results (with or without
  the text length) and language tags (never repairs, reports the first violation with its index), `decodeUtf8` (strict; `replace_fffd` replaces each maximal subpart by one U+FFFD) and
  `encodeUtf8`, `buildClusters` (`ShapedCluster`, correct for rtl), and `measureShaped` (`TextMetrics`: y-down pixels, one float rounding of binary64 sums).
  Not included: itemization and fallback, the shaper, the glue to glyph placement, wrapping, HarfBuzz, bidi (later parts of #301). Test: `asset.text_shape`.
- **Geometry bounds, part 2 of #326/#327/#328 (refs #326, #327)**: `<terreate/geometry/bounds.hpp>` adds `computeAabb` (strided positions,
  plus an indexed overload over `IndexSpan` of u16 or u32 with a `[first, first + count)` range; static bind-pose bounds only), exact
  `merge`/`expand`/`contains`/`overlaps` for `Aabb` (touching boxes overlap), `merge(Sphere, Sphere)` (smallest enclosing sphere, rounded
  up so both inputs stay inside), `aabbToSphere`, `sphereToAabb`, `obbToAabb`, and the affine transforms `transformAabb` (exact Arvo
  method, minimum rounded down and maximum up), `transformSphere` (radius times a Gershgorin upper bound of the largest stretch) and
  `transformObb` (uniform scale times rotation only). `<terreate/geometry/matrix_ops.hpp>` adds `invert` (Gauss-Jordan, partial pivoting,
  binary64; singular below a pivot of 1e-12 of the largest element), `invertAffine`, `transpose` and `isAffine`. `GeometryError` gains
  `singular_matrix`, `index_out_of_range`, `invalid_matrix` and `invalid_option` (appended). Rules and measured accuracy are in
  `docs/architecture/geometry.md`. Test: `geometry.bounds`. Not included: frustum, culling, rays (later parts).
- **New CPU-only Module `Terreate::Geometry`, part 1 of #326/#327/#328 (refs #326, #327)**: the skeleton of the bounds, culling and picking
  math. Option `TERREATE_BUILD_GEOMETRY` (default ON, requires Core), target `Terreate::Geometry` (`terreate::geometry`,
  `modules/geometry/`), `find_package` component `Geometry`; the only dependency is Core (never Asset or Graphics, no Vulkan, no GLFW).
  Headers: `geometry_error.hpp` (`GeometryError`, category `terreate.geometry`: `non_finite_input`, `invalid_extent`, `invalid_radius`,
  `invalid_axes`, `invalid_plane`, `zero_length_vector`; later parts append), `vector.hpp` (`Vec3 = std::array<float, 3>`, `isFinite`,
  `dot`, `cross`, `add`, `sub`, `scale`, `length`, `normalize`), `matrix.hpp` (`Mat4 = std::array<float, 16>`, column-major like glTF and
  Vulkan, column vectors, `clip = P * V * M * p`; `identity`, `multiply`, `transformPoint` (affine, bottom row ignored)), `shapes.hpp`
  (`Aabb`, `Sphere`, `Obb`, `Plane` with `validate` and `makeAabb` / `makeSphere` / `makeObb` / `makePlane`, `orthonormal_tolerance` and
  `unit_normal_tolerance` of 1e-4) and `intersection.hpp` (`Intersection { outside, intersecting, inside }`). Numerics: binary32 values,
  binary64 accumulation in a fixed order and one rounding, only `+ - * /` and `sqrt`, `-ffp-contract=off` as Asset. Hot-path functions of
  the later parts will not validate. The conventions (right-handed, +Y up, CCW front faces, Vulkan clip space with y down and z in
  `[0, w]`, conservative culling semantics, non-goals) are in `docs/architecture/geometry.md`. Not included: bounds computation, matrix
  inverse, frustum culling, ray picking (later parts). Test: `geometry.types`; the include-boundary rules, the component matrix and the
  package smoke cover the new component.
- **CPU diffuse irradiance as spherical harmonics, part 1 of #290 (refs #290)**: `<terreate/asset/ibl_sh.hpp>` adds
  `projectRadianceSh9(cube, IrradianceSh9Options)` (a six-layer linear `rgba32f` cube to nine radiance SH coefficients per channel;
  the clamp decision `std::optional<double> max_radiance` (per channel, `nullopt` = none) and the `DecodeLimits` are constructor
  arguments without defaults), `convolveCosineSh9` (band factors `pi`, `2 pi / 3`, `pi / 4`: the result evaluates to the
  irradiance `E(n)`, not `E / pi`), `evaluateSh9` (the direction is normalized inside), `sh9Basis` and `cubeTexelSolidAngle`
  (the exact texel solid angle, summing to `4 pi` to 3e-14). Real SH basis without Condon-Shortley phase in the order L00, L1-1,
  L10, L11, L2-2, L2-1, L20, L21, L22, in the Vulkan cube direction space of `cubeDirection`. `<terreate/asset/ibl_error.hpp>` adds the
  shared `IblError` (category `terreate.asset.ibl`: `invalid_cube`, `unsupported_format`, `invalid_interpretation`, `invalid_option`,
  `non_finite_input`, `size_overflow`, `invalid_direction`; later IBL steps append). No libm; the golden hashes of the test cover
  full binary64 coefficients and (as measured) change under `-ffp-contract=fast`. Not included: the BRDF lookup, the specular
  prefilter and `IblData` (later parts of #290), colour management and exposure (#291), GPU generation. Test: `asset.ibl_sh`;
  docs: `docs/architecture/asset.md` "Image-based lighting (#290)".


- **Split-sum BRDF integration LUT, part 2 of #290 (refs #290)**: `<terreate/asset/ibl_brdf.hpp>` adds `integrateBrdfLut(BrdfLutOptions) -> Result<ImageData>` (a `size x size` `rg32f` linear image; `size` and `sample_count` are
  required, 0 is `BrdfLutError::invalid_size` / `invalid_sample_count`, a size above `limits` is the `DecodeError` of `checkImageSize`) and `integrateBrdfTexel` (the same integral at one point). Conventions, fixed and documented:
  GGX with `alpha = roughness^2`, Smith-GGX height-correlated visibility, Karis split sum with `N = V = R`, the shader computes `F0 * A + B` with `A` in R and `B` in G, `uv = (NdotV, roughness)`, texel centres
  `(x + 0.5) / size`, row 0 is the lowest roughness. Hammersley sampling and GGX half-vector sampling (private `src/ibl_sampling.hpp`, shared with the later specular prefilter) in binary64 with no libm transcendental,
  deterministic across platforms (golden hashes). `BrdfLutError` (`terreate.asset.ibl_brdf`) is new. No GPU upload, no prefilter, no multiple-scattering compensation. Tests: `asset.ibl_brdf`, `asset.ibl_sampling`.
- **CPU specular prefilter, part 3 of #290 (refs #290)**: `<terreate/asset/ibl_specular.hpp>` adds `prefilterSpecular(cube, SpecularPrefilterOptions) -> Result<ImageData>`: a six-layer linear `rgba32f` cube becomes a `rgba32f` cube with `mip_count` levels (tightly packed, alpha 1) in which level `m` is the environment convolved with a GGX lobe of roughness `m / (mip_count - 1)` (`RoughnessMipMapping::linear_in_mip`, `alpha = roughness^2`, `N = V = R`). Level 0 is the input (a byte-exact copy of the RGB for an equal `base_face_size`, otherwise a bilinear resampling); the level `m >= 1` texels are the `N.L`-weighted average of `sample_counts[m]` Hammersley/GGX importance samples of level 0 of the input (bilinear, seam-aware via a neighbour table now shared in the private `src/cube_addressing.hpp`, moved unchanged from `image_cube.cpp`). The clamp decision (`max_radiance`, per channel, applied to every texel read) and the `DecodeLimits` are constructor arguments; `mip_count`, `base_face_size`, `sample_counts`, `roughness_mapping`, `max_output_bytes` and `max_total_samples` start at values that are refused. `IblError` gains `invalid_mip_count`, `invalid_sample_counts`, `output_too_large` and `sample_limit_exceeded` (appended). Deterministic binary64 without libm transcendentals (golden hashes of full outputs; they also held under the `-ffp-contract=fast` control because the output is `float`). Not included: source mip selection (Krivanek), GPU generation, `rgba16f` / RGB9E5 output, `IblData` and the cube upload (later parts of #290). Test: `asset.ibl_specular`; docs: `docs/architecture/asset.md` "Specular prefilter".
- **`IblData` and its GPU upload, part 4 of #290 (refs #290)**: `<terreate/asset/ibl_data.hpp>` adds `IblData` (GPU-free: `irradiance_sh`, the cosine-convolved IRRADIANCE `E(n)` and not `E / pi`; an optional `irradiance_cube`; the prefiltered `specular_cube` with `specular_mip_count` and `roughness_mapping`; the `rg32f` `brdf_lut`; an explicit `intensity` and a row-major `rotation` that maps the world direction to the environment's frame before the lookup, `d_env = R * d_world`; both are constructor arguments, no defaults), `validate(const IblData&)` (named errors for the cube shapes, formats, mip count, LUT, intensity, a rotation that is not a proper rotation within `kRotationTolerance = 1e-6`, non-finite texels; at least one diffuse term), `rotateDirection`, `kIdentityRotation` and the convenience `buildIblData(environment, IblBuildOptions)`, which only forwards explicit option structures to `projectRadianceSh9`, `convolveCosineSh9`, `prefilterSpecular` and `integrateBrdfLut`. `IblError` gains `missing_irradiance`, `mip_count_mismatch`, `invalid_brdf_lut`, `invalid_intensity` and `invalid_rotation` (appended). `<terreate/integration/asset_graphics/ibl_upload.hpp>` and `ibl_upload_convenience.hpp` add the explicit steps `planIblUpload`, `createIblImages`, `iblUploadItems`, `recordIblUploadTransition`, the view and sampler descriptions (an `eCube` view over every mip level, a trilinear clamp sampler with `maxLod = mip_count - 1`, an `e2D` LUT view), `checkIblSupport` (sampled, transfer destination and, named separately, linear filtering of `R32G32B32A32_SFLOAT` and `R32G32_SFLOAT`), `checkIblLimits`, `GpuSh9` and `packSh9ForGpu` (nine `vec4`, 144 bytes, static asserts and a pinned hash) and the move-only `IblGpu` with `submitIblUpload` and `uploadIblBlocking`. The existing uncompressed image upload already handles a six-layer float image with mips; the cube flag is the plain-data `ImageUploadPlan::image.flags`, which `planIblUpload` sets to `eCubeCompatible` as the compressed path does: no merged public API changed (only a documentation sentence on `ImageUploadPlan::image`). No shader, pipeline or PBR (#289), no GPU generation, no half-float path, no example (part 5). Tests: `asset.ibl_data`, `integration.asset_graphics.ibl_plan`, `integration.asset_graphics.ibl_upload` (every texel of every (layer, mip) read back bit for bit; the `eCube` view is created but not sampled, as the repository has no cube-sampling shader); docs: `docs/architecture/asset_graphics_ibl.md` and `asset.md`. Real-hardware verification of float cube filtering on other vendors is the owner's.
- **The text example and the glyph rendering walk-through, part 4 of #344 (refs #344, #203; with parts 1 to 3 this completes the scope of #344)**: `examples/text` (target
  `terreate_example_text`, CTest `example.text`) is a window that draws hand-placed glyphs with the baseline glyph renderer: one signed distance field baked at 32 px per em drawn at 32, 64 and 96 px,
  next to a coverage raster of the same shapes (exact at 32 px, stretched to 64 and 96: blurry by design), and a line rebuilt every frame in a buffer leased from a `TransientBufferPool` (the frame number
  in binary), on a mid-grey clear colour, with the usual `--frames`, `--resize-at`, `--require-validation` and `--require-resize` and the `example.text: frames=PASS presented=N`, `device=`,
  `glyphs=<n> atlases=<n> kinds=<list>` output. The default atlases are five hand-built analytic shapes packed with `asset::packAtlas` (no font file, no FreeType); with the FreeType Adapter built, `--font <file>`
  draws the string `Terreate` from a font file through `generateGlyphField` (msdf) and the font's advances (this is NOT shaping). The scene (`text_content.hpp`, `text_scene.hpp`, `text_font.hpp`) has no window
  dependency and is drawn offscreen by the new CTest `example.text_scene` (every usable device, validation layer silent: content, exact glyph colours, ring holes, the sharpness contrast of the
  distance field against the stretched raster, the dynamic line for three frame numbers, the pool serving one buffer, and the font path from the test font), which is what the gate runs; the window path
  itself needs a window system (`example.text` is SKIP without one) and is part of `docs/development/release-verification.md` (step 3, step 3b and an interactive item; measurements on other devices are recorded on #539).
  `docs/architecture/asset_graphics_glyph.md` gains the walk-through "Drawing text with a baked atlas", and `docs/examples.md`, the getting-started page, the API and architecture indexes and the
  `asset.md` rows no longer describe #344 as future work. Examples are not installed, so the installed components and `cmake.package_smoke` are unchanged. **Not covered: shaping (#301), rotation or 3D
  transforms, outline and shadow effects, atlas growth, verification on real devices and on Wayland (manual, #539).**
- **Glyph shaders, descriptions and the draw helper, part 3 of #344 (refs #344, #203)**: `Terreate::IntegrationAssetGraphics` gains `<terreate/integration/asset_graphics/glyph_shaders.hpp>` and
  `glyph_render.hpp` (see `docs/architecture/asset_graphics_glyph.md`). The baseline GLSL (`integrations/asset-graphics/shaders/glyph.vert` and `glyph.frag`) is compiled OFFLINE
  (`shaders/make_glyph_spirv.sh`: glslangValidator, spirv-val) into one vertex and five fragment SPIR-V blobs (coverage, sdf and psdf, msdf, mtsdf, color_bgra) embedded in the private
  `src/glyph_spirv.cpp` and selected by `glyphShaderSpirv(GlyphShader)` / `glyphFragmentShaderFor(kind)`; the GLSL is not installed. The shaders output premultiplied colour (the pipeline
  blends ONE, ONE_MINUS_SRC_ALPHA) and read a 28-byte push-constant block (`GlyphPushConstants`: viewport, px_range, edge_value, page size, premultiplied); the screen pixel range is
  `max(0.5 * dot(px_range / page, 1 / fwidth(uv)), 1)` (the factor 2 of `px_range = 2 * range_px` is the one of `screenPxRange`), with CPU reference functions. Description helpers (plain
  data): `glyphDescriptorSetLayoutDescription`, `glyphPushConstantRanges`, `glyphPipelineLayoutDescription`, `glyphVertexLayout` (binding 0, per instance, the `GlyphInstance` offsets),
  `glyphBlendAttachmentState`, `glyphPipelineDescription` (triangle strip, no culling, no depth, premultiplied blend), `glyphInstanceBufferDescription`, `glyphAtlasDescriptorWrite` and
  `updateGlyphAtlasDescriptor`. `recordGlyphDraw` records bind pipeline, descriptor set, push constants, vertex buffer and one draw through the stateful Graphics recorders after
  `validateGlyphDraw` (null resources, viewport, atlas numbers, vertex buffer usage, instance range, the pipeline's vertex input); it owns nothing and begins, ends, submits and waits for
  nothing. Errors are `GlyphRenderError`. Tests: `integration.asset_graphics.glyph_shaders` (CPU), `integration.asset_graphics.glyph_shader_drift` (GLSL against the SHA-256 recorded in the
  SPIR-V source), `integration.asset_graphics.glyph_render` and `glyph_render_freetype` (GPU readback compared with a CPU reference under a provisional tolerance measured on lavapipe and
  NVIDIA). **Not covered: the example (part 4), outline and shadow from the true distance of an mtsdf, 3D transforms, real-hardware verification (#539).**
- **Glyph atlas on the GPU, part 2 of #344: the atlas becomes one array image (refs #344, #203)**: `Terreate::IntegrationAssetGraphics` gains `<terreate/integration/asset_graphics/glyph_atlas_upload.hpp>` and
  `glyph_atlas_upload_convenience.hpp` (see `docs/architecture/asset_graphics_glyph.md`). `planGlyphAtlasUpload` (CPU only) concatenates the pages layer-major into ONE 2D array image (always an
  array, also for one page, no mips) on top of `planImageUpload`, maps every legal kind x format to a Vulkan format (`R8_UNORM`, `R32_SFLOAT`, `R8G8B8A8_UNORM`, `R32G32B32A32_SFLOAT`; `color_bgra` as
  `R8G8B8A8_UNORM` or `_SRGB` with an R/B swapped view), expands `rgb8` msdf pages to rgba8 with alpha 255 (`Rgb8Policy`, explicit: `expand_to_rgba8` or `reject`), and states `GlyphAtlasParams`
  (`px_range`, `edge_value`, `bake_em`, page size and count, `signed_field`, `premultiplied`); unsigned distance fields and atlases without pixels are named errors. `createGlyphAtlasImage`,
  `glyphAtlasUploadItems`, `recordGlyphAtlasUploadTransition`, `glyphAtlasViewDescription` (e2DArray), `glyphAtlasSamplerDescription` (linear, clamp, no mips), `checkGlyphAtlasSupport` and
  `checkGlyphAtlasLimits` follow the explicit steps; `submitGlyphAtlasUpload`, `uploadGlyphAtlasBlocking` and the move-only `GlyphAtlasGpu` (Image, ImageView, Sampler, params) are the
  convenience. Errors are `GlyphAtlasUploadError` (category `terreate.integration.asset_graphics.glyph_atlas_upload`). Tests: `integration.asset_graphics.glyph_atlas_plan` (CPU) and
  `integration.asset_graphics.glyph_atlas_upload` (GPU readback of every supported format). **Not covered: the shader, pipeline and draw helper (part 3), the example (part 4), dynamic atlas
  growth, real-hardware verification (#539).**
- **Glyph quads, part 1 of #344: CPU glyph index and instance data (refs #344, #203)**: `Terreate::IntegrationAssetGraphics` gains two headers that include no Vulkan,
  `<terreate/integration/asset_graphics/glyph_placement.hpp>` and `glyph_index.hpp` (see `docs/architecture/asset_graphics_glyph.md`). `GlyphPlacement` is an already
  shaped glyph (`asset::GlyphKey`, pen origin on the baseline in pixels, y down, draw size `em_pixels`, an unconverted RGBA colour); `GlyphIndex::build(atlas,
  uv_inset_texels)` validates an `asset::GlyphAtlas` and owns a `RasterKey` lookup with the UV derived once (`uvFromRect`); `buildGlyphInstances` APPENDS 40-byte
  `GlyphInstance` records (position, size, uv, colour, page; layout fixed by static assertions) and leaves `out` unchanged on failure. Distance-field atlases are
  drawn at any size from the bake entry (`k = em / df.em_pixels`); coverage atlases need the exact size (`CoverageScalePolicy::exact`) or opt in to scaling
  (`scale`). The quad is the entry's content rectangle placed at `pen + bearings` (binary64, one rounding to float, `pixel_snap` optional). `GlyphQuadOptions` has
  no default (missing-glyph policy `error`/`skip`/`use_notdef`, scale policy, snap, blank glyphs); `screenPxRange(df, draw_em)` is `2 * range_px * draw_em /
  df.em_pixels`. Errors are `GlyphInstanceError` (category `terreate.integration.asset_graphics.glyph_instance`). Tests: `integration.asset_graphics.glyph_instances`
  (CPU only: hand-computed quads for k = 1, 0.5, 1.5 and 2, the policies, the error values, append and rollback, pages, a golden hash) and
  `integration.asset_graphics.glyph_freetype` (with the FreeType Adapter: the quad is exactly the bitmap's pixel box). **Not covered: the GPU atlas upload, the
  pipeline, the shader and the draw helper, the example (later parts of #344), shaping (#301).**
- **Glyph distance fields, part 3b: error correction of `msdf` and `mtsdf` (#343; refs #203; completes the scope of #343)**: `ErrorCorrection` gains
  `sign_fallback` and `interpolation_clash` (append-only; valid for `msdf` and `mtsdf` only, `sdf` and `psdf` still require 0, any other value is
  `invalid_option`). Both run on the float working surface and replace the three colour channels of a texel by the TRUE signed distance of that texel,
  never by a median; `none` is byte-identical to before. `sign_fallback` replaces a texel whose median sign disagrees with the true inside (winding or
  parity). `interpolation_clash` adds an exact test of every horizontal and vertical texel pair (the median of the bilinear interpolation is piecewise
  linear; it is evaluated at the ends and at the kinks `t_ij = (a_i - a_j) / ((a_i - a_j) - (b_i - b_j))`; more sign changes than 0, or 1 when the
  ends differ, is a clash) and replaces both texels of a clash in one pass, except the 4 x 4 texels around every run seam, which are protected so
  that the sharp corner survives (the sign step is not blocked by protection). `FieldEffective::texels_sign_corrected`, `texels_clash_corrected` and
  `texels_protected` now count; `work` gains `pixels x 4` with a correction (checked against `max_work` before allocation), and the working memory is
  21 bytes per pixel instead of 16. `backend_version` stays 1. Tests: `asset.glyph_field` (an exact reference of the clash test with a brute-force
  cross-check, the invariants of every correction, protection both ways, overlap, a 4x reconstruction no worse than `none` on square, triangle and
  L shape and far better on overlapping rectangles, three golden hashes) and `adapter.asset_freetype_field` (A and D with every mode). **Not covered:
  diagonal pairs and 2 x 2 checks, distinguishing a thin feature from a speckle (a sliver loses up to 0.35 px), distant same-colour clashes of
  `simple`, correct magnitudes under overlapping contours, ink-trap colouring.**
- **Glyph distance fields, part 3a: `psdf`, `msdf`, `mtsdf` (#343; refs #203)**: `generateGlyphField` now generates the pseudo-distance field `psdf`
  (`r8`, `r32f`), the multi-channel field `msdf` (`rgb8`, `rgba8`, `rgba32f`) and `mtsdf` (`rgba8`, `rgba32f`; alpha is the true `sdf` value) instead of
  rejecting them. Corners are found from the exact integer control points (a turn above `FieldRequest::corner_turn_rad`, or 90 degrees or more), runs
  between corners get one of cyan/magenta/yellow by `EdgeColoring::simple` (deterministic SplitMix64 from `edge_color_seed`; adjacent runs always differ;
  a contour with one corner is split in three runs `[X, white, Y]`; a contour without a corner is one white run, so `msdf` equals `sdf` there), and a
  per-contour fill-rule probe decides which side of every contour is material, so the declared `ContourDirection` changes no byte unless an accepted
  overlap makes the probe ambiguous. API (append-only, existing designated initializers keep working): `FieldRequest::corner_turn_rad` (a turn angle in
  `(0, pi/2]`; 0 for `sdf`), `edge_coloring`, `edge_color_seed`, `error_correction` (`ErrorCorrection::none` only; part 3b adds the corrections), and
  `FieldEffective::corner_sin2`, `corners`, `runs`, `teardrops`, `contour_sign_fallbacks` and the three `texels_*` counters (0 until 3b). The produced
  `GlyphBitmap::kind` is now the requested kind. Work is `pixels x segments x w` with `w = 2` for the new kinds. `sdf` output is byte-identical to before
  (its golden hashes are unchanged); `FieldError::unsupported_kind` stays but is no longer returned. Tests: `asset.glyph_field` (validation matrix,
  analytic corner reconstruction, per-edge and dense references, colour rules read back from the pixels, direction and overlap, a 4x reconstruction test,
  six golden hashes) and `adapter.asset_freetype_field` (the median of the `mtsdf` of A and D against the FreeType coverage). **Not covered: error
  correction (part 3b; interpolation speckles can occur until then), ink-trap or distance-based colouring, distant same-colour clashes of `simple`,
  correct RGB under overlapping contours, zero-area contours.**
- **Glyph distance fields, part 1: contract and the true SDF (#343; refs #203)**: `<terreate/asset/glyph_field.hpp>` with the stateless,
  thread-safe `generateGlyphField(FieldRequest) -> Result<FieldResult>` (CPU-only, dependency free; #343 is re-scoped from "optional
  adapter" to a generator inside Asset, and a later msdfgen adapter may reuse the same request and result types). Every policy member of the
  request is explicit (`outline`, `FontUnits`, `GlyphKey`, `kind`, `em_pixels`, `range_px`, `pad_px`, `edge_value`, `is_signed`, `format`,
  `flatten_tolerance_px`, `ContourDirection`, `OverlapPolicy`, `FieldLimits` with a separate `defaultFieldLimits()`, `FieldBackendOption`s:
  an unknown name is `unknown_option`, never ignored); the result is `std::optional<GlyphBitmap>` (`nullopt` for a glyph without ink) and a
  `FieldEffective` (backend `terreate.asset.reference` version 1, `em_q6`, the flatten error bound, the direction used, whether contours
  overlap, segments and work). Only `sdf` (`r8`, `r32f`) is generated: the value is `clamp(edge_value + s / (2 * range_px), 0, 1)` of the
  signed distance `s` to the flattened outline (positive inside; sign by the winding number or even-odd parity, so it does not depend on
  contour direction), all in binary64 `+ - * / sqrt floor ceil` in a fixed order. Curves are flattened with a conservative chord count
  from the control polygon's second differences (`flatten_tolerance_px` in output pixels); limits (dimension, pixels, work = pixels x
  segments, segments per curve, outline size) are checked with checked arithmetic before anything is allocated. `FieldError` (category
  `terreate.asset.glyph_field`: `invalid_option`, `unsupported_kind`, `invalid_outline`, `overlap_detected`, `work_limit_exceeded`,
  `unknown_option`, `limit_exceeded`, `format_not_allowed`, `size_overflow`, `out_of_memory`; `FontError` is unchanged). Inside an overlap
  the sign is right and the magnitude an underestimate (`OverlapPolicy::accept_artifacts`). Tests: `asset.glyph_field` (analytic and
  independent-reference cases, golden hashes) and, with the FreeType Adapter, `adapter.asset_freetype_field` (the field against the
  FreeType coverage bitmap of the fixture glyphs A and D). **Not covered: `psdf`/`msdf`/`mtsdf` (`unsupported_kind` for now), distance
  fields from a bitmap, the atlas packer, and a correct interior magnitude under overlap.**
- **CPU glyph atlas packer (#343, part 2; refs #203)**: `<terreate/asset/glyph_pack.hpp>` adds `planAtlas` (a pack plan: `GlyphAtlas`
  without pixels), `blitAtlas` (pages, content and padding gutter) and `packAtlas` (both) over the #342 atlas contract, with the explicit
  `PackOptions` (policy, limits, `PackAlgorithm::shelf`, `PadFill::zero` / `replicate_edge`, kind, `df`; no defaults), `PackItem`,
  `makePackItems`, the built-in `packShelf` and `checkPackResult`. The shelf packer sorts by (height desc, width desc, `RasterKey`), so the
  atlas does not depend on the input order; it is first fit by page, topmost shelf, leftmost position; pages are never trimmed. `AtlasPackerView`
  injects an application packer; whatever packer produced the atlas, the result is checked (`validate` with the overlap check plus the padding
  conformance of `rect` against `content`) and a non-conforming one is `invalid_pack_result`. New error category `terreate.asset.glyph_pack`
  (`PackError`, append-only; `FontError` is unchanged). `AtlasPackPolicy::padding_px` is padding OUTSIDE between glyphs, `DistanceFieldInfo::pad_px`
  is padding INSIDE the bitmap. CPU-only: no Vulkan, Graphics or third-party include. Not covered: skyline/max-rects, rotation, eviction or
  growth, GPU upload. Tests: `asset.glyph_pack`.
- **FreeType Adapter, part 4: glyph outlines (#527; refs #203)**: `FontRasterizer::outline(GlyphId, OutlineOptions)` returns the Asset
  `GlyphOutline` (font units, y DOWN, `non_zero`, every contour closed with the closing line implicit, a space has zero contours).
  `OutlineOptions` requires the Asset `OutlineLimits` (no default). The glyph is loaded unscaled, unhinted and without bitmaps (no font
  program runs) and read with FreeType's contour rules (`FT_Outline_Decompose`, private): on-curve points are lines, quadratic
  off-curve points quadratics with the implied midpoint between consecutive off-curve points (an odd sum is truncated toward zero, as
  FreeType does), a contour starting off-curve starts at its last point or at the midpoint of its ends, cubic pairs are cubics. A
  glyph that is not an outline is `FreetypeError::unsupported_glyph`; `FreetypeLimits` points and contours (`limit_exceeded`) are
  checked first and win over `OutlineLimits` (`outline_limit_exceeded`); the result passes `asset::validate`. Measured on the TrueType
  fixture: outer contours `S > 0`, holes `S < 0`. A test fills the outline of A and of the .notdef with a trivial exact scanline filler
  and gets FreeType's bitmap pixel for pixel (y flip and scale agree between `metrics`, `rasterize` and `outline`). The test fixture
  builder gains the option `extra_outline_glyphs`. **Not covered: the cubic / CFF path (no OTF fixture), `unsupported_glyph`, and
  coordinate overflow.** This completes the scope of #527; SDF/MSDF generation (#343) consumes the outline.
- **FreeType Adapter, part 2: glyph lookup, metrics and coverage rasterization (#527; refs #203)**: `FontRasterizer` gains
  `glyphIndex(char32_t)` (Unicode cmap; unmapped is `GlyphId{0}`), `metrics(GlyphId)` (font units, y DOWN, loaded unscaled and
  unhinted; validated against the face; `glyph_out_of_range` and `size_overflow` are the Asset `FontError`s) and
  `rasterize(GlyphId, RasterizeOptions)`: an 8-bit `coverage` `GlyphBitmap` (`r8`, linear, bearings in pixels with y DOWN) at the integer
  origin, or `std::nullopt` for a glyph without ink. `RasterizeOptions` requires the `FontScale`, the `HintingMode` (`none`, or
  `font_native`, which runs the font's bytecode: larger attack surface, not the default; the automatic hinter is not available) and
  the `RasterLimits` (`max_em_pixels` 1024, `max_bitmap_dimension` 2048, `max_bitmap_pixels` 4194304; `defaultRasterLimits()`);
  `FontScale::hinting_hint` is ignored. The size is the 26.6 em of `asset::quantizeEmPixels`, so one `RasterKey` is one bitmap. The
  bitmap size is computed from the outline's control box and checked (`asset::DecodeError` values, the FreeType memory budget)
  BEFORE it is rendered. `FreetypeLimits` gains `max_outline_points` (65535) and `max_contours` (4096), checked after the glyph is
  loaded; `FreetypeError::unsupported_glyph` is used for a non-outline glyph. The effective hinting is recorded as
  `freetype.hinting`. FreeType's smooth rasterizer is integer arithmetic: the same release gives the same bytes, releases may differ by
  a level or two (the tests use exact bytes only for pixel-aligned rectangles and bounds elsewhere). Tests: `adapter.asset_freetype`.
  Not covered: color, variable, bitmap-strike and CFF glyphs, vertical metrics (no fixture), outlines (part 4, below).
- **FreeType Adapter, part 1: build foundation and open (#527)**: `Terreate::AdapterAssetFreetype` (header
  `<terreate/adapter/asset_freetype/rasterizer.hpp>`, option `TERREATE_BUILD_ADAPTER_ASSET_FREETYPE`) opens one face of an in-memory
  TrueType/OpenType font with FreeType into a validated `asset::FontFace`: `inspectFontContainer` (signature only),
  `FontRasterizer::open` (move-only owner of one `FT_Library` and one face; the input is copied; WOFF/WOFF2 always refused; face
  index and collection rules; scalable faces only; metrics, names, Unicode coverage, color/variable flags with `unsupported`
  entries), `FreetypeLimits` (live-byte memory budget, name length), and `FreetypeError`. The library is created with
  `FT_New_Library` and a counting allocator, never `FT_Init_FreeType` (it reads `FREETYPE_PROPERTIES`). FreeType (FTL; credit
  required for binary distributors) is private, not bundled, found by files (`TERREATE_FREETYPE_DIR` / `FREETYPE_DIR`, the
  devShell sets it; Debian `libfreetype-dev`), shared library only, minimum 2.13.3 read from the header macros. **FreeType is not
  sandboxed and has no time bound; this is a baseline decoder.** Glyph metrics and rasterization follow in later parts. See
  `docs/architecture/asset_freetype.md`. Tests: `adapter.asset_freetype`, the component matrix, the include-boundary check and the
  installed-package smoke test.
- **CPU glyph outline contract (#527, Asset part; refs #203)**: `<terreate/asset/glyph_outline.hpp>` adds `GlyphOutline` (a `GlyphId`,
  `contours`, an `OutlineFillRule` of `non_zero` / `even_odd`, `custom`), `OutlineContour` (start point, `OutlineSegment` list,
  `closed` with an implicit closing line), `OutlineSegment` (`line`, `quadratic`, `cubic`; fixed `c1`, `c2`, `end`, unused points
  must be `{0, 0}`), integer font-unit `OutlinePoint` with y DOWN like `GlyphMetrics`, the explicit `OutlineLimits`
  (`max_contours`, `max_points`; no member defaults, `defaultOutlineLimits()`), `validate(GlyphOutline, OutlineLimits, FontFace)`
  (glyph range, enumerators, empty contours, unused points, coordinates within +-2^29, limits, custom keys; first violation with the
  contour and segment index, never repairs) and `outlineControlBox` (conservative integer box of the control points). The
  documented direction convention (TrueType and CFF, before and after the y flip) lets #343 normalize without FreeType. `FontError`
  gains `invalid_outline` and `outline_limit_exceeded` (values 24 and 25, appended). No Vulkan, Graphics or third-party include; the
  decoder adapter that fills it (FreeType) and the MSDF generator (#343) are not part of this. Tests: `asset.glyph_outline`.
- **CPU glyph bitmap and atlas contracts (#342, part 2 of 2)**: `<terreate/asset/glyph_atlas.hpp>` adds `GlyphRasterKind`
  (`coverage`, `sdf`, `psdf`, `msdf`, `mtsdf`, `color_bgra`; separate from `PixelFormat`, with `rasterKindAllows` listing the
  legal kind x format x interpretation x alpha combinations), the explicit `DistanceFieldInfo` (no defaults; unset is invalid),
  `GlyphBitmap` (reuses `ImageData`), integer `AtlasRect` / `AtlasExtent` as the source of truth with the pure
  `uvFromRect(rect, page, inset_texels)` (pixel edges, binary64, one rounding to float), `RasterKey` with a 26.6 `em_q6`
  (`quantizeEmPixels`, `dequantizeEmPixels`, `makeRasterKey`, integer `==`, `<=>` and `std::hash`), `GlyphAtlasEntry`
  (`rect` with padding, `content` inside it), `GlyphAtlas` (owning, possibly empty `pages`, `find`), the type-only
  `AtlasPackPolicy` (`allow_rotate` must be false) and `AtlasLimits` / `AtlasValidateOptions` (explicit; `check_overlap` is
  required and uses an O(n log n) sweep). `FontError` gains `invalid_raster_kind`, `missing_distance_field_info`,
  `invalid_distance_field_info`, `invalid_bitmap`, `atlas_rect_out_of_bounds`, `atlas_rect_overlap`, `invalid_atlas_page`,
  `duplicate_atlas_entry` and `rotation_not_supported` (values 15 to 23, appended). No Vulkan, Graphics or third-party include;
  packing, SDF generation (#343), rasterization (#527), GPU upload (#344) and shaping (#301) are not included. This completes the
  scope of #342. Tests: `asset.glyph_atlas`.
- **CPU font and glyph data contracts (#342, part 1 of 2)**: `<terreate/asset/font.hpp>` adds `FontId`, `GlyphId` and
  `GlyphKey` (strong ids, ordering, `std::hash`), `FontUnits`, `FontMetrics`, `FontScale`, `FontContainer`, the borrowed
  `FontSource`, `FontFlags`, `FontCoverage` (sorted non-overlapping `CodepointRange` list, `covers`), the owning `FontFace`,
  `GlyphMetrics` (font units, top-left origin, y down) and `FontSet` (faces plus a flat fallback chain). `validate` for
  `FontFace`, `FontSet`, `GlyphMetrics`, `FontScale` and `FontCoverage` reports the first violation and never repairs;
  limits are explicit (`FontLimits`, `defaultFontLimits()`). `fontUnitsToPixels` / `fontUnitsToPixelsRounded` convert with
  IEEE binary64 and round half up. Fallback is the application's: a non-owning `FallbackSelector::bind(callable)` view, plus
  the reference `selectFallbackByCoverage` (requested face, then the chain in order). `FontError` (category
  `terreate.asset.font`): `invalid_font_id`, `zero_units_per_em`, `invalid_font_metrics`, `invalid_coverage`,
  `invalid_fallback_chain`, `glyph_out_of_range`, `invalid_glyph_metrics`, `invalid_scale`, `invalid_custom_entry`,
  `size_overflow`, `invalid_glyph_count`, `limit_exceeded`, `selector_not_bound`, `no_font_covers_codepoint`. No Vulkan,
  Graphics or third-party include; font parsing (#527), shaping (#301), SDF (#343), GPU (#344) and the atlas types (part 2)
  are not included. Tests: `asset.font`.
- **CPU cubemap conversion (#324, step 3 of 3)**: `<terreate/asset/image_cube.hpp>` adds `CubeFace` (the Vulkan order
  `+X -X +Y -Y +Z -Z`, layer `6c + f`), `cubeFaceCoordinate` / `cubeDirection` (the Vulkan cube face selection, ties prefer
  x, y, z), `CubeLayout` (`cross_horizontal`, `cross_vertical` with `-Z` rotated by 180 degrees, `strip_horizontal`,
  `strip_vertical`) with byte-exact `facesToCube` / `cubeToFaces` (also a list of face images; cube arrays; unused cross
  cells are zero), and the resampling `equirectangularToCube` / `cubeToEquirectangular` (centre of the panorama is `+Z`, `+X`
  to its right, `+Y` up): one sample per output pixel centre, the explicit `ResizeFilter` point-evaluated without area
  scaling (required, no default), longitude wraps and latitude clamps in the panorama, taps beyond a face edge read the
  neighbouring face (a documented 24-entry table; a corner tap is the mean of two texels), float data never clamped. Errors:
  `invalid_cube_layers`, `cube_not_square`, `invalid_layout`, `face_mismatch` added to `ImageProcessError`. No libm: `sin`,
  `cos` and `atan2` are series in the private math header. Environment filtering (IBL, #290) is not part of it. Tests:
  `asset.image_cube` (golden hashes, seam continuity, round trips).
- **CPU image format conversion (#324, step 2 of 3)**: `<terreate/asset/image_convert.hpp>` adds
  `asset::convertImage(image, ConvertOptions) -> Result<ImageData>`. The target `format` is required (`format_not_selected`);
  `interpretation` and `alpha` default to keeping the source value (metadata preserved, never guessed). Rules: unorm width
  changes `round_half_up(x * max_to / max_from)` (8 -> 16 -> 8 and 8/16 -> float -> back are exact), float -> unorm clamps
  with NaN -> 0, floats are never clamped; trailing components are dropped, and adding components needs the explicit
  `AddedColor` (`zero` or `copy_red`; an added alpha is the maximum), else `fill_not_selected`; sRGB <-> linear (8-bit
  formats only) with the exact transfer functions and a deterministic 256-entry table, only when the interpretation changes;
  straight <-> premultiplied alpha in linear light (alpha 0 gives color 0), any other alpha change relabels; `normal_map`
  <-> another interpretation is `unsupported_conversion`; a target `validate` would refuse is `unsupported_format`; no
  channel reordering. Layers and every mip level are converted, the result is tight, pitches of the input are read through
  the table, identity is a byte-exact copy. `max_output_bytes` (default 1 GiB) is checked before allocating. New
  `ImageProcessError` values: `format_not_selected`, `invalid_target`, `fill_not_selected`, `invalid_fill`,
  `unsupported_conversion`, `output_too_large`. The deterministic math is shared with `resizeImage` in a private header.
  Tests: `asset.image_convert` (golden hashes).
- **CPU image resize with explicit filters (#324, step 1 of 3)**: `<terreate/asset/image_resize.hpp>` adds
  `asset::resizeImage(image, ResizeOptions) -> Result<ImageData>` and `ResizeFilter` (`nearest`, `box`, `triangle`,
  `catmull_rom`, `mitchell`, `lanczos3`). There is no default filter: `ResizeOptions::filter` is a required
  `std::optional` and an empty one is `ImageProcessError::filter_not_selected`. Separable, in linear light for sRGB
  (`filter_in_stored_space` opts out), straight alpha filtered as premultiplied, normal-map renormalization, clamp-to-edge,
  area-aware when shrinking, integer results rounded half up and clamped, floats not clamped; layers resized
  independently, mip levels dropped (regenerate with `generateMipChain`), 3D refused, target size checked with the
  `DecodeLimits` and the temporary memory with `max_intermediate_bytes` before any allocation. The result is
  bit-reproducible: fixed order, double accumulation, no libm transcendental functions, and the Asset library is now
  compiled with `-ffp-contract=off` on GCC/Clang so FMA targets give the same bytes. New `<terreate/asset/image_process.hpp>`
  with the shared `ImageProcessError` category. Design notes for the planned format conversion and cubemap conversion are
  in `docs/architecture/asset.md` (not implemented). Tests: `asset.image_resize`.
- **Shader compiler adapter contract (#261)**: `<terreate/graphics/shader_compiler.hpp>` defines, CPU-only and without a
  compiler dependency, `ShaderCompileRequest` (source, identity, language, stage, entry point, target environment, optimization
  hint, macros, include hook, `backend_options` escape hatch, limits), `ShaderCompileResult` (SPIR-V words, structured
  `ShaderCompileDiagnostic`s with locations, backend name and version, applied/ignored options, include provenance, an explicit
  `succeeded`), `ShaderCompilerView` (an application-bound backend), `ShaderIncludeResolverView` and `ShaderIncludeSession`
  (the library never opens a file; depth, count and byte limits are enforced centrally), `compileShader` and
  `emitShaderCompileDiagnostics` (forwarding to a `DiagnosticSinkView`), and the `ShaderCompileError` category. A source error
  is a normal result with error diagnostics; a request, limit, adapter or backend failure is a `Result` error. No backend ships:
  precompiled SPIR-V remains the first-class path, Graphics works with no compiler bound, and no implicit compile exists. See
  `docs/architecture/shader_compiler.md` (including the offline versus runtime table). Tests: `graphics.shader_compiler`,
  `graphics.shader_compiler.gpu`, with a fake reference backend in the test tree only.
- **shaderc shader compiler Adapter (#521)**: `Terreate::AdapterGraphicsShaderc` (header
  `<terreate/adapter/graphics_shaderc/compiler.hpp>`, option `TERREATE_BUILD_ADAPTER_GRAPHICS_SHADERC`) is the first real backend of
  the #261 contract: `ShadercCompiler`, bound with `ShaderCompilerView::bind`, compiles GLSL and HLSL to SPIR-V with shaderc on the
  calling thread. It maps the request to shaderc (all stages shaderc supports including mesh, task and ray tracing; Vulkan 1.0 to 1.4
  with SPIR-V 1.0 to 1.6, declining a SPIR-V version above what the core of that Vulkan version accepts as `unsupported_target`;
  the three optimization levels; macros), routes every `#include` through the contract's `ShaderIncludeSession` (limits and
  records apply, a failure is a located `include_failed` diagnostic, a limit is a `limit_exceeded` error, an include cycle ends at
  the depth limit, no file is ever opened), forwards a documented subset of shaderc options as `backend_options` (14 boolean
  options; every other name or bad value is reported `ignored` by name with a note) and parses shaderc's message text into
  structured diagnostics (`parseShadercMessages`, public in `<terreate/adapter/graphics_shaderc/messages.hpp>`: line forms with and
  without a column, severities, continuation lines, summary lines, names with colons; bounded by `limits.max_diagnostics` and a text
  cap; shaderc prints no column, so `column` is 0). A missing HLSL entry point, which shaderc only warns about, and a GLSL entry point
  other than `main`, which shaderc ignores, are source errors. One `ShadercCompiler` may compile from several threads (shaderc documents
  it). shaderc is a private backend (no public header includes it; the Adapter links Graphics only), found **by files** because it
  publishes no CMake package: `TERREATE_SHADERC_DIR` / `SHADERC_DIR` (the devShell sets it, shaderc 2026.1), else the standard search
  (Debian 13 `libshaderc-dev` 2025.2-1, now in the non-Nix image). The minimum is shaderc 2025.2, the oldest release tested, enforced as
  an API proxy because shaderc has no usable version; the Adapter is off by default without a sufficient shaderc. See
  `docs/architecture/graphics_shaderc.md`. Tests: `adapter.graphics_shaderc` (real sources, reflection cross-check when the
  reflection Adapter is built, includes and limits, options, hostile input, determinism, four threads, the message parser),
  `adapter.graphics_shaderc.gpu` (a `ShaderModule` from the results on every usable device), the component matrix, the installed-package
  smoke test and the include-boundary rules.
- **FreeType Adapter verified on OpenType/CFF fonts (#534; refs #203)**: the cubic path of `FontRasterizer::outline` and the `OTTO`
  container are now tested with a programmatic CFF fixture (`buildCff` in `tests/font_fixture_builder.hpp`: an `OTTO` sfnt with a `CFF `
  table, Type 2 charstrings, nine glyphs: a rectangle, a triangle, two cubic segments, a box with a hole, an L shape with stems, a bar with
  16-bit numbers and an oval of four cubics; no external font file). **Measured: a CFF outer contour has `S < 0` and a hole `S > 0` in the
  contract's y-down coordinates (the opposite of TrueType), as the Asset contract already said; no contract change, only the notes
  "expected / not measured" became measured.** `outline` returns `cubic` segments with the exact control points, no stored closing line, and
  no extra line for a contour that ends with a curve to its start. The builder records what FreeType's CFF driver requires (`hhea`, `hmtx`,
  `CFF `; `head` is not, an OTF without a `cmap` still gets a Unicode map from the glyph names). Tests: `adapter.asset_freetype` (open values
  and container rules for `OTTO`, metrics, golden bitmaps, outlines, limits, hostile input, and the end-to-end fill of the CFF outline
  against FreeType's bitmap) and `adapter.asset_freetype_field` (`sdf`/`msdf` of cubic and hole glyphs against FreeType's coverage; the
  declared contour direction does not change the bytes when the fill-rule probe answers). No adapter code changed. **Not covered:
  hinting operators, subroutines, `flex`, `hhcurveto`/`vvcurveto`, CID-keyed CFF, CFF2, variable fonts, real fonts.**
- **The glTF viewer culls and picks with Geometry, the first real consumer of #326, #327 and #328 (refs #326, #327, #328)**: `examples/gltf` (example code only, no library API changed) now calls Geometry's frustum culling and ray picking. Every frame `Scene::updateFrame` builds the frustum of the camera's `rendering::View` (`geometry::extractFrustum` with `rendering::frustumOptions`, so the depth range and reversed Z are the View's) and runs `geometry::cullAabbs` over the world boxes of the draws (`transformAabb` of each primitive's mesh bounds, kept by the application in `gltf_plan.hpp` `Culler`); a draw that is outside gets no per-draw block, no place in `drawOrder()` and is not recorded. A pick (`Picker` in `gltf_plan.hpp`) takes a pixel through `geometry::screenToRay` (`rendering::unprojectOptions`), the coarse phase `pickSortedAabbs` over the same boxes, then, per candidate in order of entry, `transformRay` with the inverse of the draw's world matrix and `rayMesh` over the primitive's triangles (both faces, so the double sided ground and mirrored nodes work; a strip is converted to a list first; alpha is not looked at); the answer is the nearest surface hit with its node, mesh, material, distance and triangle. Command line: `--no-cull`, `--zoom F`, `--camera-yaw DEG`, `--camera-pitch DEG` (look at part of the scene so something is culled), `--pick X,Y` (pick once at the first frame and print), and a left click picks at the cursor and tints the picked draw through the existing per-draw base colour tint; the visible and culled counts are printed when they change and at the end. Tests: `example.gltf_plan` (the hand-computed visible set of a camera, straddling and behind-the-eye draws, a clip-space oracle over many cameras, reversed Z, finite and infinite far, both depth ranges; pixels through known world points pick the expected nodes, a ray that passes a box and misses its triangles is not a hit, mirrored and instanced nodes, transparent draws, a strip), `example.gltf_scene` (the culled picture is bit for bit the full one, culled draws are absent from the recorded list, the highlight changes pixels inside the picked box only; runs on every device, SKIP never PASS without one) and the window tests `example.gltf_cull`, `example.gltf_nocull`, `example.gltf_pick` and `example.gltf_click` (a scripted `--click X,Y@K` goes through the handler of the window events; SKIP without a window system or with a window that is not 640 x 480). The graduation criteria of the three issues are NOT closed by this change; the pull request lists which it demonstrates.

### Fixed

- **PBR preset: a normal map on a mirrored node (a model matrix with a NEGATIVE determinant) is shaded right** (found
  while merging the glTF viewer): `pbr.vert` (the `PBR_TANGENT` blobs) transformed the vertex tangent with the model
  matrix and passed its sign `w` on unchanged, so under a mirror (a negative scale) the bitangent `cross(N, T) * w` of
  the fragment shader pointed the other way and the green channel of the normal map was inverted. The vertex shader now
  multiplies `w` by the sign of the determinant of the model's 3x3 (the scalar triple product of its columns), per
  vertex. The path without a tangent attribute (screen-space derivatives) was already right under a mirror. No API,
  descriptor layout or uniform layout changed; the two `PBR_TANGENT` vertex SPIR-V blobs (and their golden hashes)
  changed, the other blobs and the fragment shader did not. The glTF viewer example no longer reports a mirrored
  normal mapped draw (the report branch was written for this limit; `--strict` does not count it). Tests: a quad with
  a normal map drawn plain and reflected (model, camera, light, front face) must give the flipped picture, with and
  without a tangent, single and double sided; mirrored normal mapped quads in the viewer's offscreen scene.
- **Platform: the diagnostic sink is serialized and `~Runtime` waits for an error in flight (#519)**: the GLFW error
  callback now takes one process-wide lock around the sink and the earlier GLFW callback. A thread that posts an empty
  event (or calls GLFW directly) and the Runtime thread can no longer be inside the sink at once, so the sink target
  need not be thread-safe for Platform's sake (a target shared with a Graphics Instance still must be). `~Runtime`
  stops the forwarding under the same lock, so it blocks until a delivery running on another thread has finished, and
  only then calls `glfwTerminate`; no later callback can use a freed Runtime, and the description passed on is a copy. A sink may still call GLFW/Runtime functions and destroy
  its own Runtime on the Runtime thread (nested errors do not retake the lock, the destructor does not wait for
  itself); it must not block on a thread that can raise a GLFW error or destroy the Runtime, and no thread may hold a mutex the sink takes while calling into Platform/GLFW. Behaviour change: a
  second error now waits for a running sink instead of running it concurrently, and errors raised by `glfwTerminate`
  during destruction now reach the earlier callback only, not the sink. Decision recorded in
  [Platform runtime](docs/architecture/platform_runtime.md#threading-of-the-diagnostic-sink).

### Changed

- **BREAKING (source and behavior), Ui interaction options and hand-built nodes (refs #300)**: `InteractionOptions` has two new REQUIRED members after `tab_wrap`, `lines_to_pixels` and `drag_threshold` (finite and above 0; `invalid_scroll_option`), so a part 1 initializer with three members is refused by `processEvent` until it names them; and `Node` has a new required last member `scroll` (`ScrollAxes`, 0 is `invalid_scroll_axes`), which the `make*` helpers set to `none` and a node written member by member must set. `InteractionView` and `NodeLayout` gain trailing members that need no change in callers, and the three-argument `layout` is unchanged for trees without scroll containers.

- **BREAKING (source), PBR preset: a REQUIRED lighting mode, and a path without image-based lighting (refs #289, #290)**: the `pbr` preset of Rendering-Graphics gains `PbrLighting` (`directional_ibl` = the behaviour so far, `directional_ambient` = the one directional light plus the constant `ambient` colour of the frame block, no environment, no set 2, no IBL resource; 0 is invalid, there is no default, per the project rule). The mode is `PbrVariant::lighting` (so `PbrPipelineRequest::variant` has it) and `PbrDrawParams::lighting`. Source-breaking for current callers: `pbrVariantOf(material, tangent, vertex_color, lighting)` takes a fourth argument, `pbrFragmentShader(lighting)` takes the mode (it had none), `PbrVariant` has a sixth member, `PbrDrawParams::lighting` must be set, and `pbrSpecialization` writes five entries instead of four (id 4, `pbr_spec_lighting`, which no shader declares: it records the mode for `validatePbrDraw`); `validatePbrDraw` in the `directional_ibl` mode returns `lighting_mismatch` (it was `null_resource`) for a null `ibl_set`, and `invalid_request` for a zero mode before any set check; every in-repo caller (`examples/pbr`, `examples/gltf`, the tests) now passes `directional_ibl`, whose pictures are unchanged. New: `PbrShader::fragment_pbr_ambient` (a second blob of `pbr.frag` built with `-DPBR_NO_IBL`, because a specialization constant cannot remove the set 2 declarations the layout would then have to contain; the `directional_ibl` blob is byte-identical), `pbrDescriptorSetLayoutDescriptions(lighting)` and `pbrDescriptorSetCount` (two sets without IBL), `validPbrLighting`, `PbrError::lighting_mismatch` (an `ibl_set` given in the `directional_ambient` mode or missing in `directional_ibl`, or a pipeline made for the other mode; a layout of the wrong set count is `layout_mismatch`). The shading is `directional + ambient * diffuse_color * occlusion + emissive`: the specular term is the light's lobe only, there is no environment reflection, so a metal is black where that lobe is absent (documented in docs/architecture/rendering_graphics.md, "Lighting modes"). Tests: `integration.rendering_graphics.pbr_draw` (a GPU twin of the no-IBL maths: dielectric and metal, the light behind the surface, a closed form at roughness 0, 0.5 and 1 with the half vector equal to the normal, normal map, emissive, occlusion, the equality with the IBL mode at intensity 0, mode/set/layout/pipeline mismatches) and `integration.rendering_graphics.pbr_shaders`.

- **Shader compiler contract (#261, #521)**: the caller can choose how a **source error** is returned. New
  `ShaderCompileRequest::source_error_policy` (`ShaderSourceErrorPolicy::in_result`, the default and every earlier behavior, or
  `as_error`), new `ShaderCompileError::compile_failed` (value 11, appended) whose detail is the first error diagnostic with its
  location and the counts, and a fourth, defaulted parameter of `compileShader`, `ShaderCompileResult *source_error_result`, that
  receives the complete result when the policy turns a source error into an error (diagnostics are still forwarded to the sink in
  both modes). `compileShader` applies it for every backend; a backend never returns `compile_failed`. The contract page also now says
  that a value a backend cannot parse for an option it knows is reported `ignored` with a note, as its checklist requires, instead of
  `invalid_request` (the two statements contradicted each other). Source compatible: the default behavior and the old call
  forms are unchanged; the function's type gained a parameter and `ShaderCompileError` a value.
- **BREAKING (source), glyph draw helper: a uniform-buffer placement and a REQUIRED `GlyphDataPlacement` (refs #344)**: the project rule
  "helpers pass shader data through uniform buffers by default, and a helper that uses push constants must offer a uniform-buffer
  alternative" now applies to `<terreate/integration/asset_graphics/glyph_render.hpp>`. The per-draw data of the baseline glyph shaders (the
  viewport size and the atlas numbers `px_range`, `edge_value`, `page_w`, `page_h`, `premultiplied`: 28 bytes, `GlyphPushConstants`, read by
  both stages) can now live in a dynamic uniform buffer. The choice is the application's and has no default: the new
  `GlyphDataPlacement` (`push` = 1, `uniform` = 2; 0 is invalid) is a REQUIRED field of `GlyphPipelineRequest` and `GlyphDrawParams` and a
  required argument of the layout and shader helpers. `uniform` (the standard; `examples/text` uses it) binds a 32-byte std140 block
  (`GlyphDrawUniforms`: the same members, plus a `reserved` word) at set 0, binding 1 as a DYNAMIC uniform buffer with one aligned slot per
  draw (`glyphDrawUniformSlotBytes`, `glyphDrawUniformBufferDescription`, `glyphDrawDescriptorWrite`, `updateGlyphDrawDescriptor`,
  `writeGlyphDrawUniforms`, `packGlyphDrawUniformSlot`) and uses NO push constants; `push` is the earlier behaviour (28 bytes, vertex and
  fragment, offset 0). Each placement has its own offline SPIR-V (`GlyphShader::vertex_uniform`, `fragment_*_uniform`; the `push` blobs are
  byte for byte the ones of before), chosen by `glyphVertexShaderFor(placement)` and `glyphFragmentShaderFor(kind, placement)`.
  `glyphFreePushConstantSpace` and `glyphPipelineLayoutDescription(placement, application_ranges, max_push_constants_size)` let the
  application add its own push-constant ranges next to `uniform` (all of the budget), checked for one range per stage; `push` takes none (its
  range has both graphics stages). `recordGlyphDraw` checks the placement against the layout (`GlyphRenderError::layout_mismatch`) and the
  per-draw slot; `GlyphRenderError` gains `layout_mismatch`, `invalid_push_range`, `draw_uniform_buffer_usage` and
  `draw_uniform_out_of_bounds` (appended). **What breaks in a caller**: `glyphDescriptorSetLayoutDescription`, `glyphPushConstantRanges` and
  `glyphPipelineLayoutDescription` take the placement and now return `terreate::Result<...>`; `glyphFragmentShaderFor(kind)` becomes
  `glyphFragmentShaderFor(kind, placement)`, and the vertex shader is chosen with `glyphVertexShaderFor(placement)` (`GlyphShader::vertex` remains the `push` one); a
  `GlyphPipelineRequest` without a placement is refused with `invalid_request`, and so is a `GlyphDrawParams` (after its null-resource checks). `GlyphPushConstants`,
  `glyphPushConstants` and the shader maths are unchanged. To keep the old behaviour set `placement = GlyphDataPlacement::push` everywhere.
  `examples/text` (`SceneOptions`, `Scene::updateFrame`), the glyph tests (the draw tests run both placements and compare the readbacks, which
  are identical) and the package consumer are updated. Not covered: no shader reads an application push-constant range (the tests check the
  layout, the pipeline and the draw with one, not a read).

### Documentation

- **Thread-affinity and synchronization statements per component** (#514; documentation and header comments only, no behavior
  change): every component page under `docs/architecture/` now has a "Threading" statement in the vocabulary of `execution.md`
  (thread-affine, externally synchronized, reads only, or "not established; treat as externally synchronized"), each checked against
  the source and, for the Vulkan rules, against `externsync` in `vk.xml`. The main types carry the same statement in their header
  comment: `Instance` and the Debug Utils messenger callback (any thread that calls Vulkan; `DiagnosticSinkView` is not serialized),
  `PhysicalDevice`, `Device`, `Queue`, `Surface`, `Swapchain`, `ShaderModule`, `PipelineLayout`, the pipelines, `RenderingScope` and the
  recorders, `RetirementQueue`, `SwapchainRetirementQueue`, `Fence` and `Semaphore` host waits, `Allocator`, the glTF decoder views
  (called on the calling thread of `decodeGltf`), the blocking upload helpers (hold your queue lock for the whole call) and the Platform
  sink (it can run on the posting thread of `postEmptyEvent`). `execution.md` lists the per-component statements and shrinks
  "Not stated / gaps" to what is still not established. Four behaviors an application may not expect are stated, not changed
  (the sink threads, `retired()` written through a `const Swapchain &`, the queue lock for blocking uploads, the stale
  `error_target` read after a concurrent Runtime destruction). No code changed.
- **Real-hardware verification recorded (refs #539, #505, #344; documentation only, no code or test threshold changed)**: on 2026-12-08, commit
  `d003f1c`, Hyprland 0.57.0 on Wayland. Glyph rendering (#539): the measured differences on the RTX 4070 Laptop, the Intel RPL-S and
  llvmpipe are within the thresholds, which are unchanged (`asset_graphics_glyph.md`, "Real-hardware verification (#539)"); float filtering
  passes on all three, the scripted and interactive checks of the examples passed on the RTX 4070. Compressed textures (#505): ETC2 RGB/RGBA
  and ASTC 4x4 verified at pixel level on the Intel RPL-S with measured errors recorded (UASTC to ETC2 max 116 of 140, the closest to its bound;
  bounds unchanged; `asset_basisu.md`). The documentation now states that corners of single-channel `sdf` shapes round off with magnification
  (expected), documents the window rule `^(terreate)( .*)?$` (the title of `examples/text` has a description after `terreate`), and the
  Hyprland 0.57 close request `hl.dsp.window.close`. **Not verified: AMD, Apple and mobile GPUs, other Mesa versions, ETC2 and ASTC on
  any device other than the one Intel RPL-S, the `--font` window path, and the `SKIP reason=no optimal-tiling transfer support` lines of
  `graphics.image_upload_formats` that are not attributed to a device.**

## [0.2.0] - 2026-12-03

This section was final at `v0.2.0-rc.1`; the release commit only sets the date and records the real-hardware verification (the report is on #515) in the known limits.
Compared with `v0.1.0` this release adds the CPU-only Asset component, the Asset-Graphics Integration, five Adapters
(stb_image, cgltf, Draco, meshoptimizer, Basis Universal) and a SPIR-V reflection Adapter, and extends Graphics. A minor version may change the public API, but **no source-level breaking change relative to `v0.1.0` was found** (see
"Breaking changes" below). The installed package is still compatible only within `0.2.x`.

### Highlights

- **Asset** (CPU-only): `ImageData`, `ModelData`, `MeshData`, primitive generators, mip chain generation (CPU), KTX2 parser,
  decode contracts and a resource resolver.
- **Decoding Adapters**: PNG/JPEG/BMP/TGA/HDR (stb_image), glTF 2.0 and GLB with many `KHR_*` extensions (cgltf), Draco and
  meshoptimizer compressed geometry, Basis Universal (KTX2 UASTC/ETC1S) transcoding to BC1/BC3/BC4/BC5/BC7/ETC2/ASTC 4x4.
- **Asset-Graphics Integration**: mesh and image upload (explicit steps and beginner-level convenience calls), compressed
  image upload.
- **Graphics**: SPIR-V reflection (with the SPIRV-Reflect Adapter), pipeline cache persistence utilities, transient Buffer/Image
  pools, GPU timestamp/query and memory-statistics primitives, `recordBlitImage` and GPU mip generation, cube-compatible
  Images and cube ImageViews, and more Image upload formats (uncompressed single-plane and block-compressed).
- **Building without Nix** on Debian 13 (`docs/development/non-nix-build.md`, `tools/fetch-deps.sh`,
  `tools/verify-non-nix.sh`).

### New components (CMake `Terreate::` targets)

All of them are optional and static libraries. `find_package(Terreate COMPONENTS <component>)` names the component.

| Component / target | Option | `find_package` component | Default |
| --- | --- | --- | --- |
| `Terreate::Asset` | `TERREATE_BUILD_ASSET` | `Asset` | ON |
| `Terreate::IntegrationAssetGraphics` | `TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS` | `IntegrationAssetGraphics` | ON when Asset and Graphics are on |
| `Terreate::AdapterAssetImageStb` | `TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB` | `AdapterAssetImageStb` | ON when Asset is on and `stb_image.h` is found |
| `Terreate::AdapterAssetGltfCgltf` | `TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF` | `AdapterAssetGltfCgltf` | ON when Asset is on and `cgltf.h` is found |
| `Terreate::AdapterAssetDraco` | `TERREATE_BUILD_ADAPTER_ASSET_DRACO` | `AdapterAssetDraco` | ON when Asset is on and Draco >= 1.5.8 is found |
| `Terreate::AdapterAssetMeshopt` | `TERREATE_BUILD_ADAPTER_ASSET_MESHOPT` | `AdapterAssetMeshopt` | ON when Asset is on and meshoptimizer >= 1.2 is found |
| `Terreate::AdapterAssetBasisu` | `TERREATE_BUILD_ADAPTER_ASSET_BASISU` | `AdapterAssetBasisu` | ON when Asset is on and a Basis Universal >= 2.50 source tree is given |
| `Terreate::AdapterGraphicsSpirvReflect` | `TERREATE_BUILD_ADAPTER_GRAPHICS_SPIRV_REFLECT` | `AdapterGraphicsSpirvReflect` | ON when Graphics is on and the SPIRV-Reflect tree and SPIRV-Tools are found |

The Graphics additions (reflection types, pipeline cache, transient pools, query pool, memory statistics, blit) are part of
`Terreate::Graphics`; the Asset-Graphics Integration and the SPIR-V reflection Adapter need Graphics and, in the installed
package, are found again with the same required-or-optional strength.

### New optional third-party dependencies

Every dependency is needed only by the component named; a missing or too old one leaves that component off by default, and
asking for it explicitly (`-DTERREATE_BUILD_...=ON`) is a configure error. CMake never downloads anything.

| Dependency | Component | Minimum | Nix (devShell) | Without Nix |
| --- | --- | --- | --- | --- |
| stb_image (single header) | `AdapterAssetImageStb` | any `stb_image.h` | `STB_INCLUDE` | `TERREATE_STB_INCLUDE_DIR`, or a distribution package (`libstb-dev` on Debian) |
| cgltf (single header) | `AdapterAssetGltfCgltf` | the pinned revision | pinned flake input, `CGLTF_INCLUDE` | `tools/fetch-deps.sh <dir> cgltf`, `TERREATE_CGLTF_INCLUDE_DIR` |
| Draco (compiled, found again by the installed package) | `AdapterAssetDraco` | 1.5.8 (older versions allow a hostile file to allocate up to 256 MiB) | Draco 1.5.9 override, `DRACO_DIR` | `tools/fetch-deps.sh <dir> draco` (1.5.9; Debian 13 ships 1.5.6, too old), `TERREATE_DRACO_DIR` |
| meshoptimizer (compiled, found again by the installed package) | `AdapterAssetMeshopt` | 1.2 | nixpkgs `meshoptimizer.dev`, `MESHOPT_DIR` | `tools/fetch-deps.sh <dir> meshoptimizer` (1.2; Debian 13 ships 0.22, too old), `TERREATE_MESHOPT_DIR` |
| Basis Universal (source tree, compiled into the Adapter) | `AdapterAssetBasisu` | 2.50 | pinned flake input `v2_50`, `BASISU_DIR` | `tools/fetch-deps.sh <dir> basisu` (about 190 MB), `TERREATE_BASISU_DIR` |
| SPIRV-Reflect (source tree, compiled into the Adapter) | `AdapterGraphicsSpirvReflect` | the API of Vulkan SDK `vulkan-sdk-1.4.363.0` (checked by name, not by version) | pinned flake input, `SPIRV_REFLECT_DIR` | `tools/fetch-deps.sh <dir> spirv-reflect`, `TERREATE_SPIRV_REFLECT_DIR` |
| SPIRV-Tools (validator, compiled, found again by the installed package) | `AdapterGraphicsSpirvReflect` | a `libspirv.h` with SPIR-V 1.6 validation (checked by name) | nixpkgs `spirv-tools.dev`, `SPIRV_TOOLS_DIR` | the distribution package (`spirv-tools` on Debian), `TERREATE_SPIRV_TOOLS_DIR` |

Not new, but raised: building Graphics without Nix needs Vulkan-Hpp 1.4.321 or newer (`tools/fetch-deps.sh <dir> vulkan-headers`
when the distribution ships less; Debian 13 has 1.4.309). See `docs/development/non-nix-build.md` for the full table.

### Breaking changes

Audit of `v0.1.0..main` over every public header (`core`, `modules/*`, `integrations/*`, `adapters/*`
`include/` directories; also checked: the installed CMake package and the behavior of the touched sources).

**No source-level breaking change relative to `v0.1.0` was found.** 29 public headers are new (every header of Asset, the
Asset-Graphics Integration and the Adapters, and `shader_reflection`, `reflection_conversion`, `pipeline_cache`,
`transient_allocator`, `query_pool`, `memory_statistics` and `measurement` of Graphics). Core, Platform and the
Platform-Graphics Integration headers are unchanged. Only five existing headers changed, all of them compatibly:

- `graphics/image.hpp`: `ImageDescription::flags` and `ImageConfiguration::flags` (`vk::ImageCreateFlags`, empty by default)
  are appended as the last member, so existing aggregate and designated initializers keep their meaning. This changes the
  size and layout of the two structs: the library is static, so rebuild against the new headers (there is no ABI promise
  before 1.0). `createImage` still refuses every flag but `eCubeCompatible`, with `unsupported_configuration`.
- `graphics/image_view.hpp`: documentation only; `createImageView` now accepts `eCube` and `eCubeArray` for a cube-compatible
  Image (these were refused before).
- `graphics/transfer_commands.hpp`: `recordBlitImage` is added and `TransferCommandError::invalid_filter` is appended after
  `out_of_bounds` (existing values unchanged). Code with an exhaustive `switch` over `TransferCommandError` and no `default`
  gets a new "enumerator not handled" warning.
- `graphics/format_properties.hpp`: `FormatProperties::supportsBlit` is added.
- `graphics/upload_batch.hpp`: `prepareUploadBatch` and `recordUploadBatch` accept more Image formats (uncompressed
  single-plane and 14 block-compressed formats) than the former `R8G8B8A8_UNORM` only. Every input that was valid stays
  valid with the same footprint and staging offsets; the text of `UploadError::unsupported_image` changed (its enumerator did not).

Behavior changes to know about, none of them a break: more inputs are accepted (the formats above, cube Images and views);
the `UploadError::unsupported_image` message is different; a build now has the new default-ON options (`Asset`,
`IntegrationAssetGraphics`, and the Adapters whose inputs are found), so a default configure builds more targets than
`0.1.0` did.

The `Changed` entry "Breaking, Asset (`TextureData`)" below (`TextureData::image` became `std::optional`, `compressed_image` was
added) is breaking only against earlier states of `main`: Asset did not exist in `v0.1.0`, so it is not a break for a user of
`0.1.0`. It is kept because `0.2.0` is the first release that contains Asset.

### Known limits

- **ETC2 and ASTC 4x4 compressed texture paths: run on one device, with an unmeasured bound** (tracked in #505): the NVIDIA
  GPUs tested (GeForce RTX 4080, RTX 4070 Laptop) and Mesa llvmpipe do not support them (the pixel-level test reports `SKIP`,
  never a pass). During the release verification an Intel RPL-S (Mesa 26.2/26.3) exercised all 14 compressed
  formats and the gate, including `integration.asset_graphics.compressed` and `compressed_pixels`, passed on it. Their
  comparison bound is still the provisional one (140 / 24 for UASTC sources, 90 / 10 for ETC1S), not a measured one. BC1 RGB, BC3,
  BC4, BC5 and BC7 are verified at pixel level on the RTX 4080, the RTX 4070 Laptop GPU, the Intel RPL-S and llvmpipe.
- Other drivers (AMD, Apple, mobile GPUs, other NVIDIA and Mesa versions than those named) and other fixtures than the twelve
  small gradient images of the Basis Universal tests are not verified. HDR and XUASTC KTX2 files are not supported (refused by name).
- `KHR_materials_pbrSpecularGlossiness` is not supported by design: the glTF Adapter reports it, refuses it when required,
  and keeps the metallic-roughness defaults, because converting it would fix a quality policy.
- Compressed texture convenience (`submitCompressedImageUpload`, `uploadCompressedImageBlocking`): the format is the one the
  application transcoded to (no conversion or fallback), the support decision comes from the caller (`FormatProperties` is a
  required parameter), and no `ImageView` or `Sampler` is created. An upload batch refuses compressed formats other than BC1
  RGB, BC3, BC4 and BC5 (unorm), BC7, ETC2 RGB8/RGBA8 and ASTC 4x4, and all multi-plane, 3D, depth/stencil, packed and integer
  formats. `eCubeArray` views need the `imageCubeArray` device feature.
- `PipelineCache`: the provenance of a cache passed to a pipeline creation is not verified (Vulkan has no query for it); a
  cache from another Device is a caller error.
- Building without Nix is promised only on Debian 13 with the pinned downloads, and the container check runs on a software
  Vulkan device (llvmpipe) only. Other distributions, `spirv-tools` from Debian for `AdapterGraphicsSpirvReflect` and GCC older
  than 14 are not verified.
- The limits of `0.1.0` remain (no hosted CI, window-system coverage that is checked by hand, `platform.native_events` skipped
  on Wayland, native Vulkan calls in the examples).

### Added

- **Behaviour change of the #564 light builders (refs #286)**: the `Transform` overloads of `makeDirectionalLight`, `makePointLight` and `makeSpotLight` now validate only the parts the kind uses, like the `Mat4` overloads (before, `validate(Transform)` checked the whole transform): a NaN translation is accepted for a directional light, a NaN rotation for a point light, and the x and y scale are never read; what a kind uses is validated with the same errors. For equivalent inputs both forms now give the same result or error (`rendering.light` pins it for every kind). The one remaining difference is the quaternion length, which only a `Transform` can show: a directional or spot light reports `invalid_rotation` for a quaternion outside `quaternion_length_tolerance` of unit length (the zero one included), where the `Mat4` of the same transform succeeds or gives `non_finite_input`.
- **Asset-Rendering Integration, part 3 of #286 (refs #286)**: the new CPU-only optional component `IntegrationAssetRendering` (`Terreate::IntegrationAssetRendering`, namespace `terreate::integration::asset_rendering`, headers `<terreate/integration/asset_rendering/transform.hpp>` and `light.hpp`, option `TERREATE_BUILD_INTEGRATION_ASSET_RENDERING`, on by default only when Asset and Rendering are, a configure error when asked for without one of them) converts Asset values into Rendering values; Asset and Rendering stay independent of each other and of it (the include-boundary rules allow it exactly `asset`, `rendering`, `geometry` and `core`). `toTransform(TrsTransform)` is a member-by-member copy, `toMat4` gives the matrix of a `TrsTransform` (Rendering's `toMatrix`), a `MatrixTransform` (the same 16 floats) or a `NodeTransform`, and `exactTransform(NodeTransform)` gives a `Transform` only for a TRS node (a matrix is not decomposed). `toLight(LightData, world)` takes the world matrix or world `Transform` of the node that carries the light and returns a `rendering::Light` through Rendering's builders, so glTF's -Z rule applies; colour, intensity, range and cone angles are copied unchanged (lux and candela, linear RGB, cone limits as in Asset's validation). Errors are `RenderingError` unchanged: a NaN or infinite light value is `non_finite_input` here though `asset::validate(ModelData)` calls it `invalid_light_value`; an unnamed `LightType` is `invalid_option`; placement errors (`non_finite_input`, `invalid_matrix`, `invalid_rotation`, `invalid_light_direction`) come before the light's own values; a directional light's range is checked as Asset does and then dropped. Not included: walking a `ModelData` hierarchy to world matrices (the application owns the hierarchy), materials (#289), meshes (#287), any GPU object. Completes the plan of #286. Tests: `integration.asset_rendering`, the include-boundary self-test, the component matrix (`integration_asset_rendering`, its OFF case and the two configure errors) and the installed headers and a runtime consumer in `cmake.package_smoke`. Docs: `docs/architecture/asset_rendering.md`, `docs/api/asset_rendering.md`.
- **Rendering module, common data and coordinate contracts, part 1 of #286 (refs #286)**: the new CPU-only component `Rendering` (`Terreate::Rendering`, namespace `terreate::rendering`, option `TERREATE_BUILD_RENDERING`, default follows `TERREATE_BUILD_GEOMETRY`, requires Core and Geometry and enables neither implicitly) depends on Core and Geometry only: no Vulkan, Asset, Platform, Graphics or third-party include (`tests/cmake/include_boundary_rules.cmake` enforces it); the Asset bridge is a later, separate Integration. `<terreate/rendering/transform.hpp>` adds `Transform` (translation, quaternion `x, y, z, w`, scale; `T * R * S` like glTF and Asset's `TrsTransform`), `validate` (finite; quaternion length within Asset's 1e-3), `toMatrix` (arithmetic only: divides by `|q|^2`, so an in-tolerance quaternion still gives an orthonormal matrix), `compose` (a `Mat4`, since a TRS product can shear), `normalMatrix` (inverse transpose of the upper 3x3, `singular_matrix` by Geometry's `invertAffine` rule) and `Mat3`/`transformVector`. `<terreate/rendering/view.hpp>` adds `lookAt`/`lookTo` (right-handed, looking down -z; `degenerate_view` for a zero direction or an up vector parallel to it), `perspectiveFov` (vertical field of view in radians; uses `std::tan`, so the last bit depends on the libm) and `perspectiveTan` (takes `tan(fov_y / 2)`; `+ - * /` only, bit-reproducible), `orthographic` (off-centre boxes), all producing Vulkan clip space (`y` down) with a REQUIRED `ProjectionOptions { depth, reversed_z, infinite_far }` (no defaults; a zero `depth` is `invalid_option`; an orthographic infinite far is `invalid_option`), and `View { view, projection, options }` with `makeView`, `viewProjection`, `inverseViewProjection`, `frustumOptions` and `unprojectOptions`, so the same options reach `geometry::extractFrustum` and `geometry::screenToRay`. `RenderingError` (category `terreate.rendering`). Results are binary64 internally and rounded once, and the library is compiled with `-ffp-contract=off`. Tests pin hand-computed matrices, golden hashes and, for every depth range x reversed Z x (finite, infinite far), frustum classification and picking rays through Geometry. Not covered: lights (part 2), the Asset bridge (part 3), GPU uploads, camera controllers, a scene graph. See [Rendering](docs/architecture/rendering.md).
- **New CPU-only Module `Terreate::Geometry`, part 1 of #326/#327/#328 (refs #326, #327)**: the skeleton of the bounds, culling and picking
  math. Option `TERREATE_BUILD_GEOMETRY` (default ON, requires Core), target `Terreate::Geometry` (`terreate::geometry`,
  `modules/geometry/`), `find_package` component `Geometry`; the only dependency is Core (never Asset or Graphics, no Vulkan, no GLFW).
  Headers: `geometry_error.hpp` (`GeometryError`, category `terreate.geometry`: `non_finite_input`, `invalid_extent`, `invalid_radius`,
  `invalid_axes`, `invalid_plane`, `zero_length_vector`; later parts append), `vector.hpp` (`Vec3 = std::array<float, 3>`, `isFinite`,
  `dot`, `cross`, `add`, `sub`, `scale`, `length`, `normalize`), `matrix.hpp` (`Mat4 = std::array<float, 16>`, column-major like glTF and
  Vulkan, column vectors, `clip = P * V * M * p`; `identity`, `multiply`, `transformPoint` (affine, bottom row ignored)), `shapes.hpp`
  (`Aabb`, `Sphere`, `Obb`, `Plane` with `validate` and `makeAabb` / `makeSphere` / `makeObb` / `makePlane`, `orthonormal_tolerance` and
  `unit_normal_tolerance` of 1e-4) and `intersection.hpp` (`Intersection { outside, intersecting, inside }`). Numerics: binary32 values,
  binary64 accumulation in a fixed order and one rounding, only `+ - * /` and `sqrt`, `-ffp-contract=off` as Asset. Hot-path functions of
  the later parts will not validate. The conventions (right-handed, +Y up, CCW front faces, Vulkan clip space with y down and z in
  `[0, w]`, conservative culling semantics, non-goals) are in `docs/architecture/geometry.md`. Not included: bounds computation, matrix
  inverse, frustum culling, ray picking (later parts). Test: `geometry.types`; the include-boundary rules, the component matrix and the
  package smoke cover the new component.

- **CPU glyph bitmap and atlas contracts (#342, part 2 of 2)**: `<terreate/asset/glyph_atlas.hpp>` adds `GlyphRasterKind`
  (`coverage`, `sdf`, `psdf`, `msdf`, `mtsdf`, `color_bgra`; separate from `PixelFormat`, with `rasterKindAllows` listing the
  legal kind x format x interpretation x alpha combinations), the explicit `DistanceFieldInfo` (no defaults; unset is invalid),
  `GlyphBitmap` (reuses `ImageData`), integer `AtlasRect` / `AtlasExtent` as the source of truth with the pure
  `uvFromRect(rect, page, inset_texels)` (pixel edges, binary64, one rounding to float), `RasterKey` with a 26.6 `em_q6`
  (`quantizeEmPixels`, `dequantizeEmPixels`, `makeRasterKey`, integer `==`, `<=>` and `std::hash`), `GlyphAtlasEntry`
  (`rect` with padding, `content` inside it), `GlyphAtlas` (owning, possibly empty `pages`, `find`), the type-only
  `AtlasPackPolicy` (`allow_rotate` must be false) and `AtlasLimits` / `AtlasValidateOptions` (explicit; `check_overlap` is
  required and uses an O(n log n) sweep). `FontError` gains `invalid_raster_kind`, `missing_distance_field_info`,
  `invalid_distance_field_info`, `invalid_bitmap`, `atlas_rect_out_of_bounds`, `atlas_rect_overlap`, `invalid_atlas_page`,
  `duplicate_atlas_entry` and `rotation_not_supported` (values 15 to 23, appended). No Vulkan, Graphics or third-party include;
  packing, SDF generation (#343), rasterization (#527), GPU upload (#344) and shaping (#301) are not included. This completes the
  scope of #342. Tests: `asset.glyph_atlas`.

- **Include boundary test** (#227, related #454): the dependency direction and the public/internal boundary of
  `docs/architecture/index.md` are now checked by CTest, not only by review. `cmake.include_boundary` (a CMake script, no
  compiler, run by `just project::check`) reads the `#include` lines of every source and header and fails, naming file, line and
  components, on an include of a component the including component may not depend on (Asset sees only Core, Graphics neither Asset nor
  Platform, an Adapter only its Module and Core and never another Adapter, an Integration only the components it connects), on a
  `src/` path, an include that leaves its component directory or another component's private header (three Graphics tests that
  test internal query helpers are the listed exceptions), and on a third-party backend header (GLFW, Draco, meshoptimizer, Basis
  Universal, SPIRV-Reflect, SPIRV-Tools, cgltf, stb_image, Vulkan-Hpp, VMA) included by a component that does not own it or exposed
  by a public header that keeps it private. The rules are data in `tests/cmake/include_boundary_rules.cmake`;
  `cmake.include_boundary_selftest` runs the scanner over synthetic violating and clean trees so it is shown to be able to fail.
  The scan is textual (no macros, generated headers or transitive link dependencies; those stay with `cmake.component_matrix` and
  `cmake.package_smoke`). The architecture page and the component checklist state what is and is not checked. No code changed.
- **Documentation: effective query capability and coexistence with GPU debuggers** (#235; documentation only): `queries.md` now says how an
  application observes the effective capability state (`queryTimestampCapabilities`, the Device plan's enabled features,
  `MemoryBudgets::source`, `InstancePlan::debugUtilsEnabled()`) and has a section on coexistence with external GPU debuggers and
  `debug_utils.md` points to it.

- **Architecture page: execution, threads and asynchronous work** (#237; documentation only): `docs/architecture/execution.md` states the
  module-wide execution policy, defines the synchronous, polling and background modes with the real APIs, records the grep check that no
  Terreate code creates a thread, lists the callable-taking views and what each page says about the calling thread, states the
  requirements a future background feature must meet and the decision to build no job system until a demonstrated need, and ends with the
  places where no thread rule is stated. Audio and Network appear only as future rules. No code changed.
- **Architecture page: ownership, borrowing and API layers** (#217; documentation only): `docs/architecture/ownership.md` states in one
  place what owning, borrowed and external mean, that a native handle from an accessor is a borrow, the VMA-backed `Buffer`/`Image`
  rule, the real `vk::raii` boundary (only private roots inside Graphics, never in a public signature), the convenience, configurable,
  low-level and native layers with their existing APIs, the C++ versus GPU lifetime rule and the `RetirementQueue::retire` path. Its
  last section lists where the repository is not uniform (non-owning copyable values, `asset::ResolvedResource` shared bytes, the
  deliberate leak after a timed-out blocking upload). No code changed.
- **glTF material extensions, second set, step 2: anisotropy and diffuse transmission** (#506, step 2 of 2; related #289, #476): the glTF
  adapter now applies `KHR_materials_anisotropy` and `KHR_materials_diffuse_transmission` as data only (no shading model, no GPU
  binding). `asset::MaterialData` gets `anisotropy` (`std::optional<AnisotropyData>`: `strength` in 0..1, `rotation` in radians,
  finite and counter-clockwise relative to the tangent, `texture`) and `diffuse_transmission`
  (`std::optional<DiffuseTransmissionData>`: `factor` in 0..1, `texture`, `color_factor` each in 0..1 default white, `color_texture`);
  `asset::validate` checks them (`invalid_material_value`, never clamped; texture index range and the `missing_texcoord_set`
  check). The extension without values stores its defaults (strength 0, rotation 0, factor 0, color white). The anisotropy texture
  (direction in red and green, strength in blue) is decoded as `linear` data, not as a normal map; the diffuse transmission factor
  texture (alpha) is `linear` and its color texture `srgb`; all keep `KHR_texture_transform`. Both extensions are no longer reported as
  `material-extension` and may be listed in `extensionsRequired`. With this step the extension reference table in
  `docs/architecture/asset.md` lists all thirteen represented extensions, and the only recognized material extension that stays
  reported (and refused when required) is the deprecated `KHR_materials_pbrSpecularGlossiness`, deliberately, because converting it
  would fix a quality policy. The `extension` unsupported row and the `extensionsRequired` rule of the glTF adapter document now
  list every applied material extension (iridescence and dispersion were missing from the first).
- **glTF material extensions, second set, step 1: iridescence and dispersion** (#506, step 1 of 2; related #289, #476): the glTF
  adapter now applies `KHR_materials_iridescence` and `KHR_materials_dispersion` as data only (no shading model, no GPU
  binding). `asset::MaterialData` gets `iridescence` (`std::optional<IridescenceData>`: `factor`, `texture`, `ior`,
  `thickness_min`, `thickness_max`, `thickness_texture`) and `dispersion` (`std::optional<float>`); `asset::validate` checks
  them (iridescence factor in 0..1, iridescence ior at least 1, both thicknesses in nanometers finite and at least 0, dispersion
  finite and at least 0, texture index range and the `missing_texcoord_set` check; a thickness maximum below the minimum is
  not refused because the extension states no order). The extension without values stores its defaults (factor 0, ior 1.3,
  thickness 100 and 400, dispersion 0). Both iridescence textures are decoded as `linear` and keep `KHR_texture_transform`.
  Both extensions are no longer reported as `material-extension` and may be listed in `extensionsRequired`; `anisotropy`,
  `diffuse_transmission` (step 2, below) and `pbrSpecularGlossiness` were still reported and refused when required at this step.
- **Pixel-level verification of the compressed texture path** (#325, tests and docs only; no library change):
  `integration.asset_graphics.compressed_pixels` transcodes every fixture of `tests/basisu_fixtures.hpp` to each block format
  the device can sample and to `rgba8` (the reference), uploads both through the explicit compressed upload steps, and runs a
  compute shader (`tests/texel_fetch_shader.hpp`, SPIR-V made once by `tests/tools/make_texel_fetch_shader.sh`, validated with
  `spirv-val`) that `texelFetch`es every texel of every level and layer through an `e2DArray` view and a nearest `Sampler`; the
  texels are compared per channel with bounds chosen after measuring (BC5 compares red and alpha of the source). Negative
  controls (a wrong channel mapping, a shifted level, swapped layers or cube faces; they do not cover an ordering bug common to the block image and the reference) must break a bound or the test fails. Verified on an NVIDIA GeForce
  RTX 4080 and on Mesa llvmpipe: BC1 RGB, BC3, BC4, BC5, BC7 (UASTC to BC7 within 6 of 255; BC1/BC3 from UASTC up to 129,
  inherent to four colors per block; BC7 from ETC1S up to 70, the upstream ETC1S to BC7 conversion is an approximation). **ETC2
  and ASTC remain unverified at pixel level** (neither device supports them: SKIP, with a provisional unmeasured bound where a
  device does). `integration.asset_graphics.compressed`, `...compressed_pixels` and `graphics.image_upload_formats` now run on
  **every** usable device instead of the first (summary lines name the device; PASS only when every used device passes). The
  numbers and how to run on one device (`VK_LOADER_DRIVERS_SELECT`) are in [Basis Universal Adapter](docs/architecture/asset_basisu.md).
- **Application-owned transient Buffer/Image pools** (#329; `<terreate/graphics/transient_allocator.hpp>`; see
  [Transient resource pools](docs/architecture/transient_allocator.md)): `TransientBufferPool` and `TransientImagePool`
  (`createTransientBufferPool`/`createTransientImagePool` from a borrowed `Allocator`; explicit, movable, no global, no
  thread, no frame numbers, externally synchronized). `acquire` returns a move-only lease (`TransientBuffer`/`TransientImage`)
  that reuses a free resource with identical usage/allocation (Buffers: exact size or `power_of_two` buckets; Images: every
  creation field) or creates one through `createBuffer`/`createImage`. `release(lease, receipts)` parks it with the
  `SubmissionReceipt`s of the uses that may be in flight (the `RetirementQueue::retire` rule, plus the receipts' Device must
  be the resource's); `releaseUnused` is the explicit "no GPU use" promise. `collect(generation)` polls the receipts without
  waiting and frees exactly the resources whose receipts are all complete (native poll errors, device loss included, change
  nothing). Reused Buffer contents are undefined; a reused Image's layout is unknown (`knownLayout()` is empty). `trim` (all,
  free bytes over a limit, freed before a generation), `reset` (only with nothing leased or parked), an optional
  `byte_budget` (`budget_exceeded`, never trimmed implicitly), `statistics()` (leased/parked/free counts and bytes, totals,
  high-water) and `pendingCount()`. Errors are a named `TransientAllocatorError`. Tests: `graphics.transient_allocator.cpu`
  and `graphics.transient_allocator` (a real submission and fence, a parked resource kept while the fence status is injected
  as not ready, the same native handle and no new VMA allocation after reuse, the compatibility rules, trim, budget, reset,
  misuse errors, and a count of native `vmaCreateBuffer` calls over 32 frames with and without the pool); the installed-package
  smoke consumer links the API.
- **Explicit pipeline cache persistence utilities** (#330; `<terreate/graphics/pipeline_cache.hpp>`; see
  [Pipeline cache](docs/architecture/pipeline_cache.md)): `PipelineCache` (move-only RAII, Device parent,
  `createPipelineCache`) whose `nativeHandle()` plugs into the explicit cache overloads of the compute and graphics
  pipeline factories (#399 D1). No hidden global cache and no I/O in Graphics: the application passes bytes in and gets
  bytes out (`getData()` with the two-call protocol and `VK_INCOMPLETE` retry, bounded by `max_bytes`; `info()`).
  `checkPipelineCacheData(bytes, identity | VkPhysicalDeviceProperties)` is a pure CPU check of the Vulkan cache header
  (truncation, header version, vendor, device, pipelineCacheUUID) returning a structured `PipelineCacheCompatibility`
  with observed and expected values. `createPipelineCache` runs it before the native call and **fails by default**
  on incompatible data with a named `PipelineCacheError` (`header_truncated`, `unsupported_header_version`,
  `vendor_mismatch`, `device_mismatch`, `uuid_mismatch`); imported data is bounded by `max_initial_data_bytes` (default 256 MiB,
  `initial_data_too_large`). `externally_synchronized` is accepted only when Vulkan 1.3 `pipelineCreationCacheControl` is
  enabled (`externally_synchronized_not_enabled` otherwise). `mergePipelineCaches` validates parents and refuses a
  self-merge. `pipelineCacheMetadata` copies identity and driver facts for the application to store beside a blob. The page
  states the library's and the application's responsibilities (persistence, invalidation after a driver update,
  concurrent file access, stored blobs as hostile input to the driver). Tests: `graphics.pipeline_cache.cpu` (hand-built
  blobs) and `graphics.pipeline_cache` (empty cache, pipeline through the hook, export, re-import, tampered headers,
  merge, the flag with and without the feature); the installed-package smoke consumer links the API.
- **SPIR-V reflection** (#262; `<terreate/graphics/shader_reflection.hpp>`, `<terreate/graphics/reflection_conversion.hpp>`, the
  optional component `Terreate::AdapterGraphicsSpirvReflect` with `<terreate/adapter/graphics_spirv_reflect/reflect.hpp>`; see
  [Shader reflection values](docs/architecture/shader_reflection.md) and
  [SPIR-V reflection Adapter](docs/architecture/spirv_reflection.md)): CPU-side, no Device. Graphics gets plain, copyable,
  comparable `ShaderReflection` values (entry points with stage and local size; per-entry-point descriptor bindings with set,
  binding, `vk::DescriptorType`, count and an explicit `ReflectedCountKind` marker for runtime arrays and
  specialization-dependent lengths, access, name; push constant ranges; specialization constants with defaults; vertex inputs
  with `vk::Format`) and structured `ReflectionFinding`s (`ambiguous`, `unsupported`, `informational`, each with a code, message and
  location) so nothing is dropped silently. `reflectSpirv(SpirvBinary | words, ReflectionRequest)` fills them. Reflection never
  creates pipeline semantics: Graphics neither calls nor needs it. Opt-in pure converters in Graphics
  (`descriptorSetLayoutDescription`, `usedDescriptorSets`, `pushConstantRanges`, `specializationConstantIds`,
  `specializationMapEntries`, `compareVertexAttributes`) produce exactly the description types the explicit builders take, merge
  stages only when several entry points are passed together, and fail with a named `ReflectionConversionError` where the
  metadata does not decide (conflicting types or counts, unsized arrays without an explicit count, one stage in two push
  constant ranges). The Adapter treats SPIR-V as hostile: `ReflectionLimits`, then SPIRV-Tools validation (SPIRV-Reflect
  assumes valid input and crashed on mutated modules), then SPIRV-Reflect (one C file compiled into the Adapter from a
  source tree, pinned to the Vulkan SDK 1.4.363.0 release; minimum enforced as the API used). Build wiring follows the Draco,
  meshoptimizer and Basis Universal precedent (CMake option, `TerreateConfig.cmake.in`, `flake.nix`/`flake.lock`,
  `tools/fetch-deps.sh`, the Debian image, component matrix and package smoke tests). Tests: `graphics.reflection_conversion`
  (hand-built reflections) and `adapter.graphics_spirv_reflect` (tiny glslang and spirv-as fixtures embedded in
  `tests/spirv_reflect_fixtures.hpp`, regenerated by `tests/tools/make_spirv_reflect_fixtures.py`; every field, findings, limits,
  threads, prefix and one-word/one-byte mutation sweeps).
- **GPU timestamp, query and memory-statistics primitives** (#341; `<terreate/graphics/query_pool.hpp>`,
  `<terreate/graphics/memory_statistics.hpp>`, `<terreate/graphics/measurement.hpp>`; see
  [Queries](docs/architecture/queries.md)): application-controlled measurement, no profiler, no UI, nothing runs unless called.
  `QueryPool` (move-only RAII; `createQueryPool`, types `timestamp` and `pipeline_statistics`, 1..65536 queries, optional
  `MeasurementIdentity`), `recordResetQueryPool` and `resetQueryPoolHost` (needs `hostQueryReset`), `recordWriteTimestamp`
  (`vkCmdWriteTimestamp2`, needs `synchronization2`), `recordBeginQuery`/`recordEndQuery`, and `getQueryResults` with an explicit
  per-query `available`/`not_ready` status and 64-bit values (a wait is the application's flag). `timestampToNanoseconds`
  and `timestampDeltaNanoseconds` handle fewer than 64 valid bits and wraps; `queryTimestampCapabilities` reports
  valid bits, period and `timestampComputeAndGraphics`; `toPipelineStatistics` names the 11 core counters in Vulkan's order.
  Unsupported capability is a named `QueryPoolError` (`pipeline_statistics_not_enabled`, `timestamp_not_supported`,
  `synchronization2_not_enabled`, `host_query_reset_not_enabled`, ...), never a silent skip. `queryMemoryBudgets` and
  `queryMemoryStatistics` copy VMA's heap budgets and statistics into plain values, and say whether the budget came from
  `VK_EXT_memory_budget` or is VMA's estimate. Tests: `graphics.query_pool.cpu` and `graphics.query_pool` (two timestamps around a
  fill, `not_ready` for unwritten queries, host reset, compute shader invocations, the named errors of a Device that enabled
  nothing, memory statistics and budgets); the installed-package smoke consumer links the API.
- **More Basis Universal fixtures and checks** (follow-up of #325; tests only): three new real `basisu` files in
  `tests/basisu_fixtures.hpp`, made by `tests/tools/make_basisu_fixtures.sh` with the `basisu` tool built from the pinned Basis
  Universal 2.50 source (the script reproduces the existing fixtures byte for byte): an ETC1S cube map, a UASTC cube map
  **array** (two cubes, layers and faces together; twelve pairwise distinct pictures, a source-variant formula extended by a
  channel-rotation bit) and a UASTC file without Zstandard with four levels (10x6). `adapter.asset_basisu` now runs them through
  every target, the validate/level/layer/face/size checks, the rgba8 comparison with the source within the stated tolerance (a
  separate, documented bound for the ETC1S cube map), a check that each (layer, face) is closest to its own picture, and a check
  that the file with and without Zstandard transcodes to identical blocks. `adapter.asset_gltf_cgltf` also refuses a required
  `MSFT_texture_dds` and a texture whose only source it is. BC7/ETC2/ASTC output was still not compared at pixel level at that point (no decoder
  in the tests).
- **Compressed image upload convenience** (follow-up of #325; `<terreate/integration/asset_graphics/compressed_image_upload_convenience.hpp>`):
  `submitCompressedImageUpload` (non-blocking: plan, support check, `createImage`, staging, the Undefined-to-copy barrier, the
  upload batch, the optional transition, end, `submitFenced`; returns plan, image, staging owner and receipt) and
  `uploadCompressedImageBlocking` (own pool and fence, waits; the timeout and leak rule of `uploadImageBlocking`, the error is
  the appended `CompressedImageUploadError::wait_timeout`), plus `planCompressedImageUploadWithDefaults` and
  `toCompressedImageUploadDescription`. `layout_transition` defaults to `shader_read_only` here (the explicit steps keep `none`).
  The format choice stays the application's: the data is already in its chosen format, and because the convenience has no
  physical device the **required** parameter `graphics::FormatProperties` (from `queryFormatProperties` for the plan's format)
  carries the support decision; unsupported properties are `format_unsupported` before anything is created. No `ImageView` or
  `Sampler` is created. Tests: CPU plan checks in `integration.asset_graphics.compressed_plan`; both entry points on a real
  device with byte-exact readback in `integration.asset_graphics.compressed` (ETC2/ASTC SKIP with a reason where unsupported);
  the installed-package smoke consumer links and plans through them.
- **Cube-compatible images** (follow-up of #325; `graphics::ImageDescription::flags`, `ImageConfiguration::flags`): an
  explicit, backward-compatible `vk::ImageCreateFlags flags{}` (last member, default empty). The allow-list has one entry,
  `eCubeCompatible`; any other bit is `ImageError::unsupported_configuration`. With the flag, 2D, a nonzero multiple of six
  array layers, a square extent and one sample are checked before the native call (`ImageError::invalid_description`), and
  the flags reach the format capability query and `VkImageCreateInfo`. `createImageView` now accepts `eCube` (exactly six
  layers) and `eCubeArray` (a multiple of six layers, the `imageCubeArray` feature enabled) for such images; a cube view of
  an image without the flag, a wrong layer count or a missing feature is a named `ImageViewError` before
  `vkCreateImageView`. `planCompressedImageUpload` sets `eCubeCompatible` automatically when the data has six faces (stated
  in `CompressedImageUploadPlan::image.flags`; a plan edited away from this is `plan_mismatch`). Tests: CPU validation cases and
  real cube images and views in `graphics.image`; the compressed GPU test creates `eCube` (and `eCubeArray` where the feature
  exists) views of uploaded cube data with the validation layer silent.
- **glTF `KHR_texture_basisu`** (#325 step 4, part of #476; `ModelData::compressed_images`, `TextureData::compressed_image`): the cgltf
  Adapter reads a texture whose source is a KTX2 file. It only **parses** the container (`asset::parseKtx2`) and keeps the result;
  it never transcodes, depends neither on the Basis Universal Adapter nor on Basis Universal, and so accepts the extension in
  `extensionsRequired` without any decoder. The application chooses a GPU format, transcodes (`transcodeKtx2`) and uploads
  (`planCompressedImageUpload`); the path is written out in the architecture page. The file's bytes are loaded like any image
  resource (uri through the resolver, data URI or bufferView), charged against `max_decoded_bytes`, and an error of `parseKtx2`
  is returned unchanged. A KTX2 image shared by several textures is one entry. When a texture also has a PNG/JPEG source both are
  kept; with no image decoder bound, an image that is only such a fallback is skipped and reported (`image-fallback`), so the
  file still decodes. A `mimeType` other than `image/ktx2` and a KTX2 transfer function (sRGB/linear) that disagrees with the
  material slot are warnings, never conversions. `EXT_texture_webp` and other texture-source extensions stay reported and
  refused when required. Tests: `adapter.asset_gltf_cgltf` (hand-made KTX2: required without decoder, fallback, basisu-only
  textures, hostile and limit cases, warnings, de-duplication) and `adapter.asset_gltf_cgltf_basisu` (real `basisu` fixtures
  decoded, then transcoded to BC7 and rgba8).
- **Compressed image upload** (#325, step 3; `<terreate/integration/asset_graphics/compressed_image_upload.hpp>` in
  `Terreate::IntegrationAssetGraphics`; `KHR_texture_basisu` of #476 builds on it): a block-compressed
  `asset::CompressedImageData` goes to the GPU through the explicit steps of the `ImageData` upload, and nothing records,
  submits or waits: `planCompressedImageUpload` (CPU only: the Vulkan format from `asset::CompressedFormat` and the color
  interpretation, with the sRGB variant for `srgb` and the UNORM one for `linear` and `normal_map`; an interpretation a format
  cannot express is refused by name and never changed; one region per (mip, layer, face) with the byte offset and count, the
  level extent in texels and a block-multiple `bufferRowLength`; the opt-in `LayoutTransition::shader_read_only`),
  `createImage` (an overload for the plan), `compressedImageUploadItems`, `recordCompressedImageUploadTransition` and the CPU
  check `checkCompressedFormatSupport` (the equivalent of `checkMipBlitSupport`: `format_unsupported` unless `eSampledImage` and
  `eTransferDst` are supported with optimal tiling). Errors: `CompressedImageUploadError` (`no_vulkan_format`,
  `size_overflow`, `unsupported_option`, `plan_mismatch`, `no_transition`, `format_unsupported`); an invalid image is the
  `asset::CompressedImageError` unchanged. No mip generation (every level in the data is uploaded as it is) and no option for
  it. Faces are plain array layers: array layer `layer * faces + face`; `graphics::ImageDescription` has no creation flags, so
  the image of six-face data is cube-compatible (see the entry above). The
  convenience layer (`submitImageUpload`, `uploadImageBlocking`) is not extended. Tests `integration.asset_graphics.compressed_plan`
  (CPU) and `integration.asset_graphics.compressed` (GPU, byte-for-byte readback, hand-made blocks and, where the Basis
  Universal Adapter is built, transcoded fixtures; a format the device cannot use is SKIP with the reason).
- **Graphics upload batch: block-compressed formats** (#325, step 3; `prepareUploadBatch` / `recordUploadBatch`): the image
  upload accepts, from an explicit allow-list, BC1 RGB, BC3, BC7, ETC2 RGB8 and RGBA8 (UNORM and SRGB), ASTC 4x4 (UNORM and
  SRGB), BC4 UNORM and BC5 UNORM. The footprint is counted in blocks (`ceil(extent / block extent)` per axis times the block
  size), `bufferRowLength` and `bufferImageHeight` must be multiples of the block extent, a region's offset and extent are
  whole blocks unless it reaches the end of the mip level, and the staging offset is a multiple of the block size and of 4;
  all arithmetic is overflow-checked, and the existing `UploadError` values report invalid regions and footprints (nothing was
  added to the enum). Other compressed formats stay `unsupported_image`. Uncompressed behavior is unchanged. Tested in
  `graphics.image_upload_formats` (per format the device supports; the others print SKIP with the reason).

- **Basis Universal Adapter and compressed image types** (#325, step 2; `Terreate::AdapterAssetBasisu`,
  `terreate::adapter::asset_basisu`, header `<terreate/adapter/asset_basisu/transcoder.hpp>`, option
  `TERREATE_BUILD_ADAPTER_ASSET_BASISU`, `find_package` component `AdapterAssetBasisu`): a separate Adapter that transcodes
  the Basis Universal data of a parsed KTX2 file (`transcodeKtx2(source, request)`: ETC1S with BasisLZ and UASTC LDR 4x4 with
  or without Zstandard; 2D textures, arrays, cube maps and their mip levels) into the GPU block format the **application**
  chooses. Asset gets the types, with no dependency and no Vulkan, separate from `ImageData`
  (`<terreate/asset/compressed_image.hpp>`): `asset::CompressedFormat` (`rgba8`, `bc1_rgb`, `bc3_rgba`, `bc4_r`, `bc5_rg`,
  `bc7_rgba`, `etc2_rgb`, `etc2_rgba`, `astc_4x4_rgba`; `constexpr` block size, bytes per block, component count; `rgba8` is
  an explicit target, never an automatic fallback), `asset::CompressedImageData` (format, interpretation, alpha mode, extent,
  layers, faces, one offset and length per level into one byte vector, `imageBytes`), `asset::validate` for it
  (`CompressedImageError`: every level's length must equal what the format and extent imply, without overflow) and
  `asset::TranscodeRequest` / `asset::TranscodeLimits`. The Adapter never substitutes a format: a target that does not fit
  the source (a source with alpha into `bc1_rgb` or `etc2_rgb` unless `discard_alpha`, `bc5_rg` without a second channel,
  sRGB data into `bc4_r` or `bc5_rg`) is `BasisuTranscodeError::unsupported_target`. The input is treated as hostile: the
  file size, extent, dimension, pixel and image counts, every level's declared size against its extent, and the result size
  (overflow-safe, per level) are checked against the limits before anything is allocated, and the backend's reading of the
  header must agree with the source; the architecture page lists what is bounded before and what only after decoding.
  Errors: `malformed_basisu`, `unsupported_basisu`, `unsupported_target`, `limit_exceeded`, `out_of_memory`. The backend is the
  Basis Universal transcoder (Apache-2.0), a private detail: it installs no CMake package, so `basisu_transcoder.cpp` and
  `zstd/zstddeclib.c` are compiled into the Adapter from a source tree (`TERREATE_BASISU_DIR` or the environment variable
  `BASISU_DIR`; the devShell pins the upstream repository as a flake input), the installed package needs nothing from it,
  and the build needs a C compiler. **Basis Universal 2.50 or newer is required** (the version tested and pinned; older ones are
  not supported): CMake refuses an older tree at configure time. `tools/fetch-deps.sh basisu` unpacks the pinned tree. Tests:
  `asset.compressed_image` and `adapter.asset_basisu` (real fixtures made once with the upstream `basisu` tool, see
  `tests/tools/make_basisu_fixtures.sh`).
- **KTX2 container parser** (#325, step 1; `asset::parseKtx2`, `asset::CompressedImageSource`, header
  `<terreate/asset/ktx2.hpp>`): reads a KTX2 file's header, level index and data format descriptor into a CPU-side
  description (vkFormat, extent, layers, faces, levels, supercompression, color model, transfer function, block size,
  ranges) without decoding any level, with hostile-input checks (limits, overflow-safe ranges, level count against the
  extent) and no dependency. Decompression and Basis Universal transcoding are separate, later steps.
- **`KHR_lights_punctual` in the glTF adapter** (#476): `asset::ModelData` gets `lights` (`asset::LightData`: `LightType`
  directional/point/spot, linear color, intensity, optional range, spot cone angles) and `asset::ModelNode::light`;
  `asset::validate` checks them (`ModelDataError::invalid_light_value`, and an out-of-range light index). The adapter reads the
  lights and their nodes instead of reporting `light` findings, and the extension may be listed in `extensionsRequired`.
- **`KHR_mesh_quantization` in the glTF adapter** (#476): when the file lists the extension in `extensionsUsed`, `POSITION`
  and `TEXCOORD_n` accessors that are 8 or 16-bit integers without normalization are read as their raw values
  (info `gltf.attribute.quantized_converted`; the dequantization stays in the file's node transform). Without the
  declaration they are still `invalid_accessor`, `NORMAL`/`TANGENT` stay normalized, and the extension may be listed in
  `extensionsRequired` and is no longer reported as unsupported.
- **glTF material extensions, fourth set: clearcoat and sheen** (#476, step 3 of 3; related #289): the glTF adapter now applies
  `KHR_materials_clearcoat` and `KHR_materials_sheen` as data only (no shading model, no GPU binding). `asset::MaterialData` gets
  `clearcoat` (`std::optional<ClearcoatData>`: `factor`, `texture`, `roughness_factor`, `roughness_texture`, `normal_texture`,
  `normal_scale`) and `sheen` (`std::optional<SheenData>`: `color_factor`, `color_texture`, `roughness_factor`, `roughness_texture`);
  `asset::validate` checks them (clearcoat factor and roughness, sheen color and roughness in 0..1, clearcoat normal scale finite,
  texture index range and the `missing_texcoord_set` check). The textures are decoded as `linear` (clearcoat intensity and
  roughness, sheen roughness), `normal_map` (clearcoat normal) and `srgb` (sheen color); the coat normal scale is read only when the
  coat normal texture is in the file (default 1), like the base `normal_scale`. Both extensions are no longer reported as
  `material-extension` and may be listed in `extensionsRequired`; `iridescence`, `anisotropy`, `diffuse_transmission`,
  `dispersion` and `pbrSpecularGlossiness` are still reported and refused when required. `docs/architecture/asset.md` now lists
  every represented material extension in one table.
- **glTF material extensions, third set: transmission and volume** (#476, step 2 of 3; related #289): the glTF adapter now applies
  `KHR_materials_transmission` and `KHR_materials_volume` as data only (no shading model, no GPU binding). `asset::MaterialData` gets
  `transmission` (`std::optional<TransmissionData>`: `factor`, `texture`) and `volume` (`std::optional<VolumeData>`: `thickness_factor`,
  `thickness_texture`, `attenuation_distance`, `attenuation_color`); `asset::validate` checks them (transmission factor and attenuation
  color in 0..1, thickness finite and non-negative, attenuation distance finite and above 0, texture index range and the
  `missing_texcoord_set` check). **An empty `attenuation_distance` means infinite** (the extension default; cgltf's absent value
  `FLT_MAX` is mapped to empty). Both textures are decoded as `linear`. `volume` is only meaningful with `transmission` but the pair
  is not cross-validated. Both extensions are no longer reported as `material-extension` and may be listed in
  `extensionsRequired`; clearcoat, sheen and the others are unchanged.
- **glTF material extensions, second set: IOR and specular** (#476, step 1 of 3; related #289): the glTF adapter now applies
  `KHR_materials_ior` and `KHR_materials_specular` as data only (no shading model, no GPU binding). `asset::MaterialData` gets
  `ior` (`std::optional<float>`, empty = extension absent = glTF default 1.5) and `specular` (`std::optional<SpecularData>`:
  `factor`, `texture`, `color_factor`, `color_texture`); `asset::validate` checks them (`ior` finite and at least 1, specular
  factor in 0..1, specular color finite and non-negative, texture index range and the `missing_texcoord_set` check for the new
  textures) and now enumerates a material's texture references in one place, so later extensions only add entries. The
  specular strength texture is decoded as `linear` and the color texture as `srgb`. Both extensions are no longer reported as
  `material-extension` and may be listed in `extensionsRequired`; the other material extensions are unchanged.
- **glTF material extensions, first set** (#476): the glTF adapter now applies `KHR_texture_transform`,
  `KHR_materials_emissive_strength` and `KHR_materials_unlit`. `asset::TextureRef` gets an optional
  `TextureTransform` (`transform`; an own `texCoord` of the extension replaces `texcoord`), `asset::MaterialData` gets
  `emissive_strength` (default 1) and `unlit` (default false), and `asset::validate` checks them (finite values, a
  non-negative strength). The three are no longer reported as unsupported (`texture-transform`, `material-extension`,
  `extension` findings) and may be listed in `extensionsRequired`; every other extension is still reported when used
  and refused when required.
- **GPU image blit and GPU mip generation** (#481): `graphics::recordBlitImage` records one `vkCmdBlitImage2` from
  caller-specified `VkImageBlit2` regions (validated structure, bounds, usage, one sample, nearest or linear filter;
  no barriers, layout tracking, submission or waits), and `FormatProperties::supportsBlit(tiling, filter)` is the
  format check the caller makes first. The image upload gets the explicit, opt-in `MipGeneration::gpu_blit`: the
  plan uploads the base level only and lists the blit steps (`ImageUploadPlan::blit_steps`, `blit_settle`),
  `recordImageMipBlit` records the chain after the upload batch, and `checkMipBlitSupport` names
  `ImageUploadError::blit_unsupported` when the device cannot blit the format linearly. The result is a chain of
  linear blits, not the CPU box filter (sRGB is filtered in linear space; odd sizes weigh differently). It needs a
  queue with graphics capability, and the convenience layer refuses it. New errors: `TransferCommandError::invalid_filter`,
  `ImageUploadError::no_mip_blit`, `ImageUploadError::blit_unsupported`. Tests `graphics.blit_image` and
  `integration.asset_graphics.mip_blit`.
- **meshoptimizer Adapter and `EXT_meshopt_compression`** (#476; `Terreate::AdapterAssetMeshopt`,
  `terreate::adapter::asset_meshopt`, header `<terreate/adapter/asset_meshopt/decoder.hpp>`, option
  `TERREATE_BUILD_ADAPTER_ASSET_MESHOPT`, `find_package` component `AdapterAssetMeshopt`): a separate Adapter that decodes
  one meshopt-compressed buffer (`decodeMeshoptBuffer(request)`: modes ATTRIBUTES, TRIANGLES and INDICES, filters
  NONE, OCTAHEDRAL, QUATERNION, EXPONENTIAL and COLOR) and an application-provided meshopt decode callable in the glTF
  adapter (`MeshoptDecoderView`, bound as the last argument of `decodeGltf`, after the Draco decoder; the Draco decoder
  stays where it was, so existing calls compile). The request and result are Asset types
  (`asset::MeshoptBufferRequest`, `asset::MeshoptBufferResult`, `asset::MeshoptMode`, `asset::MeshoptFilter`, in
  `<terreate/asset/compressed_mesh.hpp>`), so the two Adapters do not depend on each other; the wrapping is a one-line
  callable (documented and run by a test that links both). With a bound decoder every buffer view that carries the
  extension (either spelling) is decoded once, the accessors read the decoded bytes instead of the fallback copy (which is
  not read, so a fallback buffer without data is fine), the compressed range, `count * byteStride` and the strides are
  checked against the view before the decoder is called, and the decoded size is charged to
  `GltfDecodeOptions::max_decoded_bytes` first (`GltfDecodeError::meshopt_mismatch` and `meshopt_decoder_failed`,
  new). The extension counts as implemented, in `extensionsUsed` and `extensionsRequired`, only while a decoder is bound;
  without one nothing changes: the fallback data is read, the views are reported as `compression` and the extension as
  unsupported, and a file that requires it is refused naming it. The input is treated as hostile: the size, the mode,
  filter, stride and count combination and `count * stride` (overflow-safe) against `max_output_bytes` are checked before
  anything is allocated (`MeshoptDecodeError`: `malformed_meshopt`, `unsupported_meshopt`, `limit_exceeded`,
  `out_of_memory`). The backend is meshoptimizer (MIT), a compiled library found with `find_package(meshoptimizer CONFIG)`
  (`TERREATE_MESHOPT_DIR`, the environment variable `MESHOPT_DIR` set by the devShell, or the standard search), linked
  privately and found again by the installed package for this component only; no other component receives it and no
  meshoptimizer header is public or installed. The option is on by default only when Asset is built and a sufficient
  meshoptimizer is found. **meshoptimizer 1.2 or newer is required** (the version tested and pinned; older ones are not
  supported): CMake refuses an older one at configure time, in the source tree and in the installed package. The devShell
  adds nixpkgs' meshoptimizer (1.2) and `tools/fetch-deps.sh meshoptimizer` builds the pinned 1.2 on Debian 13, whose
  0.22 is below the minimum. The tests make
  their fixtures with meshoptimizer's own encoder at test time: `adapter.asset_meshopt`, `adapter.asset_gltf_cgltf_meshopt`.
- **Draco Adapter and `KHR_draco_mesh_compression`** (#475, part 2; `Terreate::AdapterAssetDraco`,
  `terreate::adapter::asset_draco`, header `<terreate/adapter/asset_draco/decoder.hpp>`, option
  `TERREATE_BUILD_ADAPTER_ASSET_DRACO`, `find_package` component `AdapterAssetDraco`): a separate Adapter that
  decodes a Draco triangle mesh (sequential and edgebreaker, bitstream 2.0 to 2.2) into an Asset `MeshData`
  (`decodeDracoMesh(request)`; quantized attributes are returned dequantized as float32 with a diagnostic;
  `inspectDracoHeader` reads the declared counts), and an application-provided Draco decode callable in the glTF
  Adapter (`DracoDecoderView`, bound as the last argument of `decodeGltf`;
  `GltfDecodeOptions::compressed_mesh_limits`). The request, the result and the geometry limits are new Asset
  types (`<terreate/asset/compressed_mesh.hpp>`: `CompressedMeshRequest`, `CompressedMeshResult`,
  `CompressedMeshAttribute`, `CompressedMeshLimits`), so the two Adapters stay independent and the wrapping is a
  one-line callable (documented and run by a test that links both). A Draco primitive in mode TRIANGLES is
  decoded only when a decoder is bound and then replaces the accessor reading for the attributes the extension
  lists (others are read as usual); its accessor counts must agree with the decoded mesh
  (`GltfDecodeError::draco_mismatch`, new, with `draco_decoder_failed`); the extension is no longer reported
  unsupported and `extensionsRequired` accepts it. Without a bound decoder nothing changes: the primitive is
  skipped and reported, the extension is reported unsupported and a file that requires it is refused. Other
  modes (the extension does not say how decoded faces form a strip, and forbids a fan) are skipped and
  reported. Draco has a history of hostile-input vulnerabilities, so vertices, indices, attributes and
  estimated bytes are limited before decoding, from counts the Adapter reads from the header itself, and again
  between Draco's connectivity and attribute data (`DracoDecodeError`: `malformed_draco`, `unsupported_draco`,
  `limit_exceeded`, `missing_attribute`, `invalid_attribute`, `out_of_memory`). Draco 1.5.7 and older can
  be made to spend several seconds and allocate up to 256 MiB by a stream of about 190 bytes (an unchecked
  orientation count in the texture-coordinate predictor), which no limit of the Adapter can bound, so **Draco 1.5.8
  or newer is required** (fixed upstream in 1.5.8) and the build refuses an older one with a configure error, in the
  source tree (the option stays off by default; an explicit `ON` is the error) and in the installed package. With
  1.5.9 a mutation fuzz of the real fixtures under sanitizers found no slow or memory-hungry input; decode
  untrusted Draco in a process with a memory and a time limit as defense in depth (see the Draco Adapter page). The
  backend is libdraco (Apache-2.0; the devShell overrides nixpkgs' 1.5.7 with the pinned 1.5.9, and on Debian 13,
  whose `libdraco-dev` is 1.5.6, `tools/fetch-deps.sh draco` builds it): a compiled library found with
  `find_package(draco CONFIG)` (`TERREATE_DRACO_DIR`, the environment variable `DRACO_DIR` set by the devShell,
  or a standard search), linked privately, and found again by the installed package for this component only
  (`find_dependency(draco)`); no other component receives it and no Draco header is public or installed. The
  option is on by default only when Asset is built and a sufficient Draco is found. Fixtures are real `draco_encoder` output
  (`tests/tools/make_draco_fixtures.py`).
- **glTF line strip, line loop and triangle fan modes** (#475, part 1): Asset `PrimitiveTopology` gains
  `line_strip` and `triangle_fan` (appended, earlier values unchanged; `validate` accepts a fan with 0 or at least
  3 elements and a line strip with 0 or at least 2). The glTF Adapter decodes modes 3 and 6 1:1 and no longer
  skips them; a line loop (mode 2) becomes a `line_strip` closed by repeating the first index (non-indexed
  primitives get indices `0..n-1, 0`), with the info diagnostic `gltf.line_loop.closed`. The Integration maps the
  new topologies to `eLineStrip` and `eTriangleFan` (triangle fans are not available on every implementation,
  for example portability subsets). New explicit `asset::convertTopology(mesh, target)` (triangle strip and fan to
  triangle list, line strip to line list; degenerate primitives dropped, strip winding kept;
  `MeshDataError::unsupported_conversion` otherwise); nothing converts implicitly.
- **Explicit mip chain generation, CPU path** (#467): `asset::generateMipChain(image, options)`
  (`<terreate/asset/mip_chain.hpp>`) turns an `ImageData` that has only the base level into a validated,
  tightly packed `ImageData` with the full chain (or `MipChainOptions::levels` levels). The filter is a box
  filter whose weights are the overlap of each source texel with the destination footprint (a plain 2x2 mean for
  even extents; also 2x2x2 for 3D); 8-bit sRGB is averaged in linear space with the exact transfer function,
  other data as stored, straight alpha weights the colors, normal maps are renormalized
  (`renormalize_normals`, default true); integers round to nearest, ties up. An input with more than one level is
  `MipChainError::already_has_mips`. The image upload gets the explicit value `MipGeneration::cpu_box` (the
  default stays `none`, nothing is generated unless named) with `ImageUploadDescription::mip_options`: the plan
  describes the generated levels (`mip_levels`, `subresources`) and owns the generated image in
  `ImageUploadPlan::generated`, so with `cpu_box` the plan, not the source `ImageData`, must outlive
  `prepareUploadBatch`. `ImageUploadConvenienceDescription` has the same two fields. A GPU blit value is future
  work. Documented with the lower-level equivalent (call `generateMipChain` and plan the result) in
  `docs/architecture/asset.md` and `asset_graphics.md`; tests `asset.mip_chain`,
  `integration.asset_graphics.mip_plan` and `integration.asset_graphics.mip` (a generated chain uploaded and
  read back byte for byte on the GPU).
- **Building without Nix** (#473): `docs/development/non-nix-build.md` lists every dependency (minimum
  version, how CMake finds it, Debian 13 package, notes), what is promised outside Nix (configure, build and
  CTest; the full gate stays the Nix shell's), the commands, how the GPU tests behave without a driver, and
  the result of a real run on Debian 13 in a container with no Nix. `tools/fetch-deps.sh` downloads the two
  inputs Debian does not provide (cgltf, and Vulkan-Headers 1.4.350 because Debian ships 1.4.309, older than the
  1.4.321 that Terreate's public headers need) from pinned commits and checks their SHA-256 before use.
  `tools/verify-non-nix.sh` with `tools/non-nix/Dockerfile` builds, tests and summarizes in a Debian 13
  container. The new cache variable `TERREATE_VULKAN_HEADERS_INCLUDE_DIR` names the Vulkan-Hpp directory like
  the environment variable `VULKAN_HEADERS_INCLUDE` (it wins when both are set; still explicit, never searched).
- **stb_image Adapter** (`Terreate::AdapterAssetImageStb`, `terreate::adapter::asset_image_stb`, header
  `<terreate/adapter/asset_image_stb/decoder.hpp>`, option `TERREATE_BUILD_ADAPTER_ASSET_IMAGE_STB`,
  `find_package` component `AdapterAssetImageStb`; #277): the first decoder, from the bytes of one image in
  memory to an Asset `ImageData` (`decodeImage(input, options)`: PNG, JPEG, BMP, TGA and Radiance HDR; the
  8-bit formats `r8` to `rgba8`, 16-bit PNG as `r16`/`rg16`/`rgba16`, HDR as `r32f`/`rg32f`/`rgba32f`). It
  takes no path and creates no GPU resource, checks the input size, the header's size and the
  `DecodeLimits` before any pixel buffer exists, names every failure (`asset::DecodeError` for limits,
  `ImageDecodeError` for the rest), and reports every feature it does not apply (ICC profile, gamma,
  chromaticities, EXIF) both in `ImageData::unsupported` and as a diagnostic. Options: limits, color
  interpretation (default `srgb` for 8-bit, `linear` for 16-bit and float), alpha handling, channel count and
  flip (off). The backend is stb_image v2.28 (the nixpkgs snapshot), a private build input: no stb header
  is public or installed, and the package needs no stb. The option is on by default only when Asset is built
  and `stb_image.h` is found (`TERREATE_STB_INCLUDE_DIR`, the environment variable `STB_INCLUDE` that the devShell
  sets, or a standard search); asking for it without Asset or without the header is a configure error. A
  path-based convenience is composed from the application's own file reading, and the function can be
  wrapped as the decode callable of the glTF adapter (#278).
- **cgltf Adapter** (`Terreate::AdapterAssetGltfCgltf`, `terreate::adapter::asset_gltf_cgltf`, header
  `<terreate/adapter/asset_gltf_cgltf/decoder.hpp>`, option `TERREATE_BUILD_ADAPTER_ASSET_GLTF_CGLTF`,
  `find_package` component `AdapterAssetGltfCgltf`; #278): the second decoder, from the bytes of one glTF 2.0
  (`.gltf` or `.glb`) to an Asset `ModelData` (`decodeGltf(input, resolver, image_decoder, options)`). It
  maps scenes, nodes (TRS or matrix) and the hierarchy, meshes and primitives (POSITION, NORMAL, TANGENT,
  TEXCOORD_n, COLOR_n, indices; points, lines, triangles and strips), core metallic-roughness materials,
  textures, samplers and images 1:1, without inventing nodes and without generating normals. External
  buffers and images are requested through the Asset `ResourceResolverView` (the decoder never reads a file
  or a URL; `data:` base64 URIs are decoded by the Adapter under the resource limits), images become
  `ImageData` through an application-provided `ImageDecoderView` (the stb_image Adapter's `decodeImage` can
  be wrapped as it; the Adapter does not depend on it) with the color interpretation taken from how the
  materials use each image, and the source and every external request are in the result's provenance.
  Animations, skins, morph targets, cameras, lights, extensions, extras and other attributes are listed in `ModelData::unsupported` and as diagnostics, never dropped
  silently; a file whose `extensionsRequired` is not empty is refused. The decode checks every bound itself
  (accessors, buffer views, sparse accessors, indices, JSON nesting, node cycles and depth, a parser memory
  budget, decoded size) and names every failure (`GltfDecodeError`; the shared `asset::DecodeError`,
  `ResolveError` and `ImageDataError` are returned unchanged). The backend is cgltf, a private build input
  that nixpkgs does not provide: it is a pinned flake input (`flake.lock`), exposed to CMake like stb as the
  environment variable `CGLTF_INCLUDE` (or `TERREATE_CGLTF_INCLUDE_DIR`, or a standard search), never
  vendored or downloaded by CMake, and no cgltf header is public or installed. The option is on by default
  only when Asset is built and `cgltf.h` is found; asking for it without Asset or without the header is a
  configure error.
- **Asset** (`Terreate::Asset`, `terreate::asset`, option `TERREATE_BUILD_ASSET`, `find_package` component `Asset`):
  a new CPU-only component that depends on Core alone, so a consumer of it needs neither Vulkan nor GLFW.
  Its first type is `MeshData` (#345), a backend-independent geometry value: topology, deinterleaved
  float32 attribute streams (position, normal, tangent, texcoord, color, custom), `uint16`/`uint32` indices
  and optional bounds, with `validate`, `computeBounds`, `layoutOf` and `interleave` and the named error
  category `MeshDataError`. Conventions: right-handed, +Y up, counter-clockwise front faces, texture
  origin at the top-left.
- **Primitive generators** (`<terreate/asset/primitives.hpp>`, #346): `triangle`, `quad`, `box`, `plane`,
  `uvSphere` and `cylinder` (a cone is a cylinder with top radius 0) return `Result<MeshData>` from a plain
  description struct (sizes, segment counts, `normals`/`uvs`/`tangents` flags). Output is validated, has
  bounds, is deterministic, uses `uint16` indices up to 65536 vertices and `uint32` beyond, and failures are
  the named `PrimitiveError` category. Winding, normals, UV orientation and tangents follow the documented
  conventions and are tested against the triangle data.
- **ImageData** (`<terreate/asset/image_data.hpp>`, #276 part 1): a backend-independent, CPU-only decoded image,
  in the style of `MeshData`. Its own `PixelFormat` (r8, rg8, rgb8, rgba8, r16, rg16, rgba16, r32f, rg32f,
  rgba32f), a separate `ColorInterpretation` (srgb, linear, normal_map) and `AlphaMode`, an extent with array
  layers and mip levels, one byte vector with a `{mip, layer, offset, row_pitch, slice_pitch}` table, the
  `packedLayout` helper, `bytes(mip, layer)` spans, `custom` key/value entries and an `unsupported` list
  (`{kind, name, detail}`; nothing is dropped silently). `validate` returns the named error category
  `ImageDataError` and uses overflow-safe arithmetic; nothing is repaired. Rows run top-first, matching the
  top-left texture origin. Cube maps are not a separate kind in this part.
- **ModelData** (`<terreate/asset/model_data.hpp>`, #276 part 2): a backend-independent, CPU-only decoded
  model, in the style of `MeshData` and `ImageData`. It owns `meshes` (`MeshData`), `primitives` (mesh plus
  optional material), `model_meshes` (glTF meshes: groups of primitives; a node's optional `mesh` indexes them,
  so the shape is `scene -> node -> ModelMesh -> ModelPrimitive -> MeshData + material` as in glTF, and nodes may
  instance one mesh), `images` (`ImageData`), `samplers` (Asset's own filter, mipmap and wrap enums),
  `textures`, minimal glTF metallic-roughness `materials` (texture references carry a texcoord set), a node
  hierarchy (TRS with an xyzw quaternion, or a column-major 4x4 matrix, as a variant), `scenes` and a default
  scene, all linked by indices, plus `custom` and `unsupported` lists (animation, skins, cameras and lights
  are not represented; a decoder lists them in `unsupported`). `validate` returns the named error category
  `ModelDataError` (index range, empty meshes, node cycles and double parents, transforms, material values, texcoord sets,
  wrapped mesh and image errors); it is iterative, so a long node chain is safe, and nothing is repaired.
  Converting a whole model to GPU resources is not defined by this change.
- **Decode contracts and resource resolver** (`<terreate/asset/decode.hpp>`, `<terreate/asset/resource_resolver.hpp>`, #280):
  the CPU-only contracts the image and glTF decoders share, with no I/O and no new dependency. `ByteView`
  byte-source convention, `SourceIdentity` and `DecodeInput`, `DecodeLimits` with conservative documented
  defaults (`defaultDecodeLimits`) and the size checks `checkInputSize`/`checkImageSize`, `DecodeDiagnostic`
  and `DecodeProvenance`, the type-erased borrowed synchronous `ResourceResolverView` (bound like
  `DiagnosticSinkView`), the `MemoryResolver` reference resolver, `normalizeReference` (path traversal,
  absolute, backslash, drive-letter, control-character and URI-scheme rejection with stated percent-decoding
  rules) and `ResolveSession`, which enforces the count, size and depth limits centrally and records every
  request. Named categories `ResolveError`, `ReferenceError` and `DecodeError`.
- **Asset-Graphics Integration** (`Terreate::IntegrationAssetGraphics`, `terreate::integration::asset_graphics`,
  header `<terreate/integration/asset_graphics/mesh_upload.hpp>`, option
  `TERREATE_BUILD_INTEGRATION_ASSET_GRAPHICS`, `find_package` component `IntegrationAssetGraphics`; #279
  part 1, meshes): an optional component that connects Asset and Graphics through their public APIs only,
  so neither depends on the other or on it. A `MeshData` reaches the GPU in three explicit steps that
  record, submit and wait for nothing: `planMeshUpload` (CPU only; the observable `MeshUploadPlan` holds the
  interleaved bytes, the native vertex binding, attribute, topology and index type, the buffer descriptions
  and the attributes left `unmapped`, and `plan.applyTo(pipeline_description)` fills a
  `GraphicsPipelineDescription`), `createMeshBuffers` and `meshUploadItems` (items for
  `prepareUploadBatch`; the plan must outlive it). The application gives each attribute's shader location,
  nothing is guessed, and the named error category `MeshUploadError` passes `MeshDataError` through for an
  invalid mesh. The option is on by default only when Asset and Graphics are; asking for it without one is a
  configure error. Uploading an `ImageData` is part 2 (next entry); the one-call mesh convenience is the entry after it.
- **Asset-Graphics Integration, part 2: images** (`<terreate/integration/asset_graphics/image_upload.hpp>`, #279):
  an `ImageData` reaches the GPU in three explicit steps that record, submit and wait for nothing:
  `planImageUpload` (CPU only; the observable `ImageUploadPlan` holds the Vulkan format, the `ImageDescription`
  with usage `TransferDst | Sampled` plus the application's extra usage, the copy layout
  `TransferDstOptimal` and one `VkBufferImageCopy2` region with an explicit texel row length per (mip, layer)),
  `createImage` (no `ImageView`, no `Sampler`) and `imageUploadItems` (items borrow the pixels from the
  `ImageData`, which must outlive `prepareUploadBatch`). `srgb` maps to the sRGB format where one exists, `linear`
  and `normal_map` to the unorm or float one; `rgb8` has no portable Vulkan format and is `unsupported_format`.
  Every subresource present is uploaded as it is: there is no mip generation and, by default, no layout transition (the
  application uses `imageBarrier`); `ImageUploadDescription::mip_generation` and `layout_transition` are reserved
  choices whose only value is `none`, for the explicit opt-in follow-ups #467 and #468. The named error category is
  `ImageUploadError` (an invalid image returns its `ImageDataError` unchanged).
- **Asset-Graphics Integration: explicit layout transition for the image upload** (`image_upload.hpp`, #468;
  additive, off by default): `ImageUploadDescription::layout_transition` gains `LayoutTransition::shader_read_only`
  (the default stays `none`, so existing code and plans are unchanged) and `consumer_stages` (the pipeline stages
  that sample the image, default `eFragmentShader`). `ImageUploadPlan` then states `final_layout`
  (`ShaderReadOnlyOptimal`) and `transition_barriers`: one `graphics::ImageBarrierDescription` over every
  uploaded mip and layer (`TransferDstOptimal` to `ShaderReadOnlyOptimal`, transfer write to sampled read in the
  consumer stages, no queue family transfer). `recordImageUploadTransition(device, command, plan, image)` records
  that barrier with `graphics::recordBarriers` after the application's upload batch and never submits, waits or
  keeps state; `ImageUploadError::no_transition` is appended for a plan without a transition.
- **Asset-Graphics Integration: beginner mesh upload** (`<terreate/integration/asset_graphics/mesh_upload_convenience.hpp>`, #463;
  meshes only, additive): `defaultMeshAttributeBindings(mesh)` returns the default shader locations (position 0,
  normal 1, texcoord set 0 at 2, color set 0 at 3, tangent 4; only what the mesh has, never custom) as an editable
  value; `planMeshUploadWithDefaults` treats an empty `attributes` list as that mapping and
  `MeshUploadPlan::used_default_attributes` reports it (`planMeshUpload` still rejects an empty list);
  `submitMeshUpload` is non-blocking: given a recording command buffer, a queue and an unsignaled fence it plans,
  creates the buffers, records, ends the command buffer and calls `submitFenced`, and returns the plan, the buffers,
  the staging owner and the `SubmissionReceipt` for a `RetirementQueue` (it never waits); `uploadMeshBlocking`
  creates its own command pool, command buffer and fence, waits on the fence for the given timeout and returns the
  buffers and the plan. `MeshUploadError::wait_timeout` is appended (on a timeout the GPU may still use the
  resources, which are then deliberately not destroyed).
  The image upload is the next entry. The lower-level equivalent is documented step by step.
- **Asset-Graphics Integration: beginner image upload** (`<terreate/integration/asset_graphics/image_upload_convenience.hpp>`,
  #463; additive): `submitImageUpload` is non-blocking: given a recording command buffer, a queue and an unsignaled
  fence it plans, creates the image, records a barrier from `eUndefined` to the copy layout, the upload batch and
  (by default) the opt-in transition to `eShaderReadOnlyOptimal`, ends the command buffer and calls `submitFenced`,
  and returns the plan, the image, the staging owner and the `SubmissionReceipt` for a `RetirementQueue` (it never
  waits); `uploadImageBlocking` creates its own command pool, command buffer and fence, waits for the given timeout
  and returns the plan and the image, ready to be sampled. `ImageUploadConvenienceDescription` has the fields of
  `ImageUploadDescription` except that `layout_transition` defaults to `shader_read_only` (the explicit steps keep
  `none`); `none` leaves the image in `eTransferDstOptimal`. `planImageUploadWithDefaults` and
  `toImageUploadDescription` are the CPU parts. `ImageUploadError::wait_timeout` is appended (on a timeout the GPU may
  still use the resources, which are then deliberately not destroyed). No `ImageView` or `Sampler` is created and no
  mips are generated. The lower-level equivalent is documented step by step.
- **Graphics upload batch: more Image formats** (#279): the Image upload of `prepareUploadBatch` and
  `recordUploadBatch`, until now `R8G8B8A8_UNORM` only, accepts the uncompressed single-plane color formats R8, R8G8
  and R8G8B8A8 (UNORM and SRGB), R16, R16G16 and R16G16B16A16 (UNORM) and R32, R32G32 and R32G32B32A32 (SFLOAT). The
  texel size comes from the Vulkan-Hpp format traits and the footprint, the row-length limit and the staging offset
  (a multiple of the texel size and of 4) follow it; 2D, one sample, one layer per operation and every existing error
  are unchanged, and compressed, multi-plane, 3D, depth/stencil, packed and integer formats stay `unsupported_image`.

### Changed

- **Breaking, Asset (`TextureData`)**: `TextureData::image` is now `std::optional<std::size_t>` (it was a mandatory
  `std::size_t`) and `TextureData::compressed_image` (`std::optional<std::size_t>`, an index into the new
  `ModelData::compressed_images`) is the third member after `sampler`, so `{image, sampler}` aggregate initialization still
  compiles. A valid texture has an image, a compressed image, or both; `asset::validate` reports the new
  `ModelDataError::texture_without_source` (appended) when it has neither. Code that read `texture.image` as an index must
  check it first.

### Fixed

- **Asset-Graphics mesh upload of a mesh with an odd number of `uint16` indices** (for example `asset::triangle`, 3 indices = 6 bytes) failed with "Buffer copy offsets and sizes must be 4-byte aligned" from Graphics' upload batch, which accepts only multiples of 4 bytes (a documented Graphics rule). `planMeshUpload` now zero-pads `index_bytes` up to a multiple of 4 and `index_buffer->size` includes the pad, so the index buffer may be up to 2 bytes larger than `index_count * sizeof(index)`; `index_count` stays the true count and the pad is never drawn. `uint32` and even-count `uint16` plans are unchanged, and vertex bytes need no padding (float32 formats only, so the stride is a multiple of 4). Graphics is unchanged. Tests: `integration.asset_graphics.plan`, and the GPU round trip of `integration.asset_graphics` reads the padded buffer back.
- A Vulkan-Hpp directory that is also one of the compiler's own system include directories (`/usr/include` or
  `/usr/local/include`) made the Graphics header probe, in the source build and in the installed package
  config, fail: the probe put it before the C++ standard library directories, which breaks their
  `#include_next`. It now stays at the compiler's position.
- `tests/test_integration_asset_graphics_image_convenience.cpp` compared the padding bytes of its readback
  buffer, which no copy writes and a new buffer does not zero; it failed on Mesa 25.0 (lavapipe). It now
  compares the image bytes only.
- `cmake.component_matrix` treated any `/src/` in an include path as a leaked private directory, which broke
  when the source tree itself lives below a directory named `src`. It now ignores the source tree's own path.

## [0.1.0] - 2026-11-26

First release of the rewritten, modular library. The previous tags (`v0.0.1-alpha` to `v0.0.4`) belong to an
earlier code base and are not described here. This section was final at `v0.1.0-rc.1`; `v0.1.0-rc.2` added only documentation.

License: BSD 3-Clause (`LICENSE`, installed with the package).

Supported: Linux, GCC/g++ (the build refuses other compilers; some tests need GNU ld), Vulkan 1.3, built in the
pinned Nix development shell. Static libraries only. Dependencies: GLFW 3.4 or newer, the Vulkan headers and
loader (1.3), and VulkanMemoryAllocator. Other platforms and compilers are not verified, and the real-hardware
verification (see `docs/development/release-verification.md`) was done during the candidate period (Linux; NVIDIA, Intel and llvmpipe).

### Components (CMake `Terreate::` targets)

- **Core**: `Result`/`Error` and the explicit fail-fast `unwrap`; structured diagnostics with
  caller-owned sinks.
- **Platform**: a GLFW `Runtime` and `Window` with explicit event polling and waiting, and the native handle
  as an escape hatch.
- **Graphics**: Instance, physical device selection and Device with requested/supported/effective
  state; the VMA Allocator, Buffer, Image, ImageView and Sampler; shader modules and SPIR-V binaries;
  descriptors, compute and graphics pipelines (dynamic rendering); command recording (transfer,
  pipeline and rendering commands); explicit submission, completion tokens and completion-based
  retirement; Fence and Semaphore objects; upload and readback batches; Surface, presentation support,
  Swapchain, acquire/present, recreation and old-generation retirement. The Vulkan debug-utils bridge (validation messages reach the diagnostic sink).
- **Platform-Graphics Integration**: a Vulkan Surface from a Window.

### Graphics helpers added late in the cycle

- Image barrier builders and one-barrier recording (`imageBarrier`, `recordImageBarrier`).
- Format properties queries (`queryFormatProperties`, `firstSupportedFormat`).
- Vertex layouts built from the application's own struct (`vertexLayout`, `vertexAttribute`, a typed `uploadItem`).
- Fenced submission helpers (`submitFenced`, `fenceCompletion`) and a safe one-shot upload pattern.
- Descriptor write builders and a pool description helper; buffer memory intents (`bufferAllocationFor`).

### Examples and documentation

- `examples/getting_started` (headless), `examples/triangle` (windowed, application-owned frame loop with
  Swapchain recreation) and `examples/textured_quad` (vertex, index and uniform buffers, a texture, depth).
- A "Getting started" guide (install, first program, where to read next), architecture contracts, a development
  guide, a test matrix, and a generated API reference
  (Doxygen) with Sphinx pages (Furo theme, light and dark), built locally by `just project::docs` and published to
  GitHub Pages from `main`.

### Quality gate

`just project::check` (format, lint, build, tests including the CMake component matrix and the installed
package smoke test and the documentation tests). A `just project::check-fast` loop is partial and is not
the gate.

### Known limits

- No hosted CI: the gate runs locally.
- Window-system coverage: a guaranteed `out_of_date`, the behaviour of a hidden window and the reaction to a
  window-manager close request are checked by hand, not by a test (see the release verification procedure).
  Recovery from a minimized window (a zero-size framebuffer) is not verified on a compositor that ignores
  minimize requests, such as Hyprland.
- `platform.native_events` is skipped on Wayland (an unmapped Wayland window gets no resize event).
- Native Vulkan calls the examples still make: `vkQueueWaitIdle` where no present fence proves the presents
  are done, and a raw `VkMemoryBarrier2` for vertex and index data.
- The documentation is built from the repository (`just project::docs`) and published to GitHub Pages by `.github/workflows/pages.yml`; the gate does not run in CI.
