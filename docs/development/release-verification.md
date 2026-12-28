# Release verification on real hardware

The gate runs in the pinned Nix shell, by default without a display (the window tests are skipped) or on
a virtual X display that the developer provides, and on a software Vulkan device. It cannot show how Terreate
behaves on a real GPU and a real compositor. This procedure is run by hand during the release-candidate period
and its results are recorded on the release Issue. It also covers what no test checks: an `out_of_date`
swapchain, how a hidden window behaves, and a window-manager close request. It does **not** verify
minimized-window recovery on a compositor that ignores minimize requests (see step 3).

Do not stop or restart the compositor session to run this; every step works inside the running session.

## 0. Prepare and record the environment

Open a terminal inside the Wayland session (Hyprland), in a clean checkout of the release-candidate tag
(or, before the tag exists, of the commit that the release Issue names: the tag will be put on a commit with the
same tree, so the results hold for it). Run the
commands below either inside `nix develop` (an interactive shell) or as `nix develop --command <command>`.
`unset DISPLAY` in that shell only, so that GLFW uses Wayland and not XWayland.

```sh
git checkout vX.Y.Z-rc.1          # or the commit named on the release Issue, before the tag exists
nix develop                       # the pinned shell; then, inside it:
unset DISPLAY
vulkaninfo --summary              # GPU, driver and Vulkan version: record them
echo "$XDG_SESSION_TYPE $WAYLAND_DISPLAY"
hyprctl version                   # the compositor version (the command may differ by version)
```

Record: GPU model and driver, Vulkan version, compositor and its version, the commit hash.

**Check that a real GPU is used.** The Nix shell ships a software Vulkan device (Mesa's lavapipe). On a machine
that is not NixOS, the host's GPU driver may be invisible from the Nix shell, and then `vulkaninfo --summary`
lists only `llvmpipe`/lavapipe. If the examples print `device=llvmpipe` (or any CPU device), the run does not
verify a real GPU: record that, and do not count the run as a hardware verification.

**Check that Wayland is used.** While an example runs, `hyprctl clients` lists its window (title `terreate`, for `examples/text` `terreate` followed by a description);
its entry must say `xwayland: 0`.

## 1. Float the example windows

The examples create a window titled `terreate` (`examples/text` and `examples/ibl` append a description: `terreate text: distance field (warm) against coverage (blue)`, `terreate ibl: roughness bands, metal and dielectric spheres, BRDF LUT`). A tiling compositor sizes it itself and may refuse the scripted
resize. Add a window rule that makes windows whose title starts with `terreate` floating before steps 2 and 3. The rule syntax
(`windowrule`/`windowrulev2`) depends on the Hyprland version: use the one of your version (see the Hyprland
wiki, "Window Rules"), and note which you used. Hyprland 0.57 and later is configured
with Lua: there is no `hyprctl keyword`, `windowrule` or `windowrulev2`, and the legacy `hyprctl dispatch` syntax is
gone. A rule can then be added to the running session through `hyprctl repl` with
`hl.window_rule({ name = "terreate-release-verification", match = { title = "^(terreate)( .*)?$" }, float = true })`
(it lasts until the configuration is reloaded: reload it afterwards to remove the rule). The pattern `^(terreate)( .*)?$` and not `^(terreate)$` because the title of `examples/text` is `terreate` followed by a description: the exact pattern left that window tiled in the #539 run (resizing and maximizing still worked). A rule is needed because the scripted runs end in about two
seconds: there is no time to float the window by hand.

## 2. The gate on the real GPU and Wayland

```sh
just project::check               # inside the shell of step 0 (DISPLAY unset)
```

Expected: every test passes or is skipped for a reason named here. `platform.native_events` is **skipped by
design on Wayland**; `graphics.retirement.multiqueue` is skipped on a device that has no two distinct native queues
("no valid distinct native queues": the Intel and the software devices); the timeline tests are skipped on a device
without the feature (an unmapped Wayland window gets no resize event; the test says so). `example.triangle`,
`example.textured_quad`, `example.text` and `example.ibl` are reported as *Skipped* when the compositor refuses the resize (`resize=SKIP`) (`example.ibl` is also skipped, with the reason on its `frames=SKIP` line, on a device that cannot filter 32-bit float images linearly: record that device, it is a finding about the device, not about the example): with
the rule of step 1 they should run. Any other skipped test, any failure, and any message from the validation
layer must be recorded. Copy the summary lines (the `tests passed` line and the list of skipped tests) and the
log path `.build/default/Testing/Temporary/LastTest.log`.

## 3. The scripted examples

```sh
.build/default/examples/triangle/terreate_example_triangle --frames 90 --resize-at 30 --require-validation --require-resize
.build/default/examples/textured_quad/terreate_example_textured_quad --frames 90 --resize-at 30 --require-validation --require-resize
.build/default/examples/text/terreate_example_text --frames 90 --resize-at 30 --require-validation --require-resize
.build/default/examples/ibl/terreate_example_ibl --frames 90 --resize-at 30 --require-validation --require-resize
```

Expected: the last line is `example.<name>: frames=PASS presented=90`, exit status 0, no `validation` lines.
`example.text` also prints `glyphs=38 atlases=2 kinds=sdf,coverage` (what it drew) and
`dynamic-line buffers created=1 reused=<frames-1>` (usually 89: one buffer of the transient pool served every frame).
`example.ibl` also prints `color-format=<format> output=<reinhard | reinhard+gamma>` and
`ibl: cube=64x6 mips=6 sh9=yes lut=32 build_ms=<n>` (what it uploaded and how long `buildIblData` took on the CPU; about one
second in a Debug build, record it).
`resize=SKIP` with no PASS line means the compositor refused the resize (step 1 not in effect), a skip and not a
failure. Record the printed `device=`, `present-fences=`, `paths` and `retired generation=` lines: they say
which retirement path ran.

### 3b. Glyph rendering measurements (#539)

The glyph renderer's tolerances against the CPU reference were measured on lavapipe, NVIDIA (RTX 4080 and RTX 4070 Laptop)
and Intel (RPL-S) (`docs/architecture/asset_graphics_glyph.md`, "Verification of part 3" and "Real-hardware verification
(#539)", which records the 2026-12-08 run on commit d003f1c: all measured values were within the thresholds, which are unchanged).
#539 is where the owner records measurements on other real devices (AMD, Apple and mobile GPUs are not measured). Run, on each real device (see step 5 for choosing one):

```sh
ctest --test-dir .build/default -R "^(integration\.asset_graphics\.glyph_(render|atlas_upload)|example\.text_scene)$" -V
```

and copy the `measure device=... max=... mean=...` lines of `glyph_render` and the `edge-spread sdf96=... coverage96=...`
line of `example.text_scene` to #539. A device that is not llvmpipe and whose `max` exceeds the thresholds, or whose distance-field edge spread is not clearly below the coverage one (0.18 to 0.48 against 1.91 to 2.05 on the three devices measured on 2026-12-08), is a finding.

### 3c. Image-based lighting measurements (#290)

`example.ibl_scene` draws the scene of `examples/ibl` offscreen into a float image and compares it with CPU expectations of the
sampling contract of `docs/architecture/asset_graphics_ibl.md`. Its tolerances are PROVISIONAL (stated in
`tests/test_example_ibl_scene.cpp` and printed with every measurement) and were measured only on lavapipe and one NVIDIA
device (an RTX 4080): see "Verification of part 5" in that page. #290 is closed by the owner, so there is no Issue to post to: record
the lines below in the report of step 6. Run, on each real device (see step 5 for choosing one; the test uses every device the
loader offers, so restrict the loader to the device you want to measure):

```sh
ctest --test-dir .build/default -R "^(example\.ibl_scene|example\.ibl_shader_drift)$" -V
```

and copy the `measure device=... ` lines (`uniform-bands`, `band-peaks`, `lut-strip`, `90 degrees about Y`, `mirror direction on the sun`,
`diffuse`, `output-modes`). Expected on the measured devices: every deviation is far below its stated tolerance (the largest
was a relative 1.7e-3 on NVIDIA against 1e-2; llvmpipe was below 1e-5), the band peaks fall from about 27 (roughness 0) to about
0.8 (roughness 1) and the same on every device. A device that does not filter 32-bit floats linearly reports `SKIP reason=...`
(never PASS): record it. A device whose deviation exceeds a tolerance, or whose `band-peaks` differ clearly from the numbers
above, is a finding (AMD, Intel, Apple and mobile GPUs are not measured).

### 3d. Shaped text with a real font (#301, optional)

An optional manual step, not part of any CTest (the gate uses the fixture fonts, there is no font file to depend on). It needs a build with the FreeType
Adapter. Pick any TrueType or OpenType font that covers the characters, and, as a fallback, a second font that covers what the first does not, for example:

```sh
.build/default/examples/text/terreate_example_text --frames 90 --font /path/to/Serif.ttf --font /path/to/Symbols.ttf --text "Hello ✓ → Привет" --em 40
```

Expected: `example.text: content=shaped text from 2 font file(s) ...`, `frames=PASS presented=90`, no `validation` line. Without `--frames` look at the window: the string is
drawn four times (distance field at 40 px and at 32 px, the coverage raster at 32 px and stretched to 40 px), each character from the first font that
covers it, evenly advanced; a character no font covers is the first font's `.notdef` box. Note for the owner: this is the **SimpleShaper** (one
glyph per code point: no kerning, no ligatures, no right-to-left or complex scripts; HarfBuzz is a later part of #301), so Arabic, Hebrew or Indic
text is shown wrongly by design (`--script Arab` is refused by name). Record the fonts used and anything that looks wrong beyond that.

## 4. Interactive checks (not covered by any test)

Run `terreate_example_triangle`, `terreate_example_textured_quad`, `terreate_example_text` and then `terreate_example_ibl` **without arguments** (they run until
the window is closed). The window is floating by the rule of step 1.

| Check | How | Expected |
| --- | --- | --- |
| Picture | Look at the window | The triangle / the two textured quads, correct colors, the nearer quad in front |
| Text (`terreate_example_text`) | Look at the window, then resize it large and small for about 20 s (and maximize it, if your compositor lets you) | Mid-grey background; three warm lines (distance field at 32, 64, 96 px per em) and three blue lines (coverage raster: 32 px, then stretched to 64 and 96) of five shapes (bar, ring, disc, square, triangle); a pink line of eight bars and rings that changes every frame (the frame number in binary). The warm lines stay sharp at every size and while the window is resized; the blue 64 and 96 px lines are visibly blurrier than the warm ones at the same size; no dark or light fringes around any shape; no flicker, tearing artifact or missing line; no `validation` line in the terminal |
| UI input (`terreate_example_text --ui`, no `--frames`; #618) | Run it from a terminal and keep the window focused. First read the startup line `example.text: ui text_input committed=... preedit=... candidate_window_position=...` and record it. Then: (1) click the first button; (2) press Tab three times, then Shift+Tab once; (3) put the pointer over the green list and turn the wheel **towards you** to the end, then away from you to the start; (4) type `abc`, then try to switch the IME on and commit a Japanese word (for example `あ`) | Every line starts with `example.text: `. Lines not listed here also appear and are not an error: `ui capture_began` / `ui capture_ended` around a click, `ui key_forwarded` for the press and release of keys other than Tab (Shift too) while a button has the focus, `ui hover_enter` / `ui hover_leave`, `ui pointer_moved` and `ui drag_started` when the pointer moves while pressed, and the `ui box=...` lines at start (the static scene, not drawn here). Window: three buttons labelled with shapes at the top, a green list that shows five of its ten rows (row N has N shapes) with a pink bar at its right. (1) In this order: `ui hover_enter node=1`, `ui pointer_down node=1 button=primary at=[x,y]`, `ui focus_gained node=1 reason=pointer`, `ui pointer_up node=1 ...`, `ui click node=1 ...`: `at=[x,y]` is the framebuffer pixel under the pointer (on a HiDPI display it is the window position times the scale, and the UI looks small in the top left corner). The button is red while pressed and yellow after it; a hovered button without the focus is blue. (2) Tab: `ui focus_lost node=1 reason=next` then `ui focus_gained node=2 reason=next`, then 3, then back to 1 (it wraps); the yellow follows. Shift+Tab goes back (1 to 3) with `reason=previous`. (3) Towards you: `ui scroll_changed node=4 offset=[0,40] delta=[0,40]` for a notch of 1 (a trackpad or a high-resolution wheel gives other amounts), the rows move up and the pink bar moves down; the offset stops at 196. Away from you: `delta` is negative, the rows move down, the offset stops at 0. At either end a further turn gives no `scroll_changed` line. The direction on screen must match the wheel. (4) One `ui text "a"` line per typed character, followed by `ui text_forwarded` while a button has the focus. On Wayland (`xwayland: 0`) IME text arrives only when the compositor offers `zwp_text_input_v3` and the build includes it (`.build/default/generated/wayland_text_input` exists; see "Text input" in [Platform Runtime](../architecture/platform_runtime.md)); record whether the IME switches on and what arrives, and that each directly typed letter arrives once. Where IME text arrives, the committed word gives one line per character, `ui text "あ"`, and no `ui text` line appears while the IME is still composing (preedit is not delivered, #600). Record the `text_input` line and the result of each of the four steps |
| Image-based lighting (`terreate_example_ibl`) | Look at the window for about 30 s (the environment turns about +Y at a quarter of a degree a frame; `--rotate 0` keeps it still), then resize it large and small | Top row: five bands of one sky (blue gradient, a warm band on the horizon that is cool towards one side, a dark ground, a bright sun disc) that blur from left to right: sharp at roughness 0, nearly featureless at roughness 1; the sun disc is a bright spot in the first band, a glow in the second and gone in the last, and it moves across the bands as the environment turns. Middle rows: two rows of five spheres. The upper row (gold-coloured metals) mirrors the sky, sharp at the left and blurred to the right, with the sun as a bright spot on the first spheres. The lower row (red dielectrics) is tinted red all over by the diffuse term, with a weak mirror image of the sky that also blurs to the right. Nothing in the spheres is black, speckled or banded, and there are no hard seams. Bottom strip: the BRDF LUT as colour: red over most of it (the scale A, dark red at the bottom right where roughness is high), a green corner at the TOP LEFT (the bias B, large at grazing angles and low roughness): x is NdotV (left is grazing), the top row is roughness 0. The spheres are round; no magenta (an undrawn pixel) anywhere; no validation line in the terminal |
| Resize | Drag the window edges for about 20 s, large and small | No persisting artifacts, no crash, no `validation` line in the terminal |
| `out_of_date` | The resizing above | At exit the `paths` line is printed: note `present_out_of_date` and `acquire_out_of_date` |
| Hidden window | Move it to the special workspace without focusing it (`hyprctl dispatch movetoworkspacesilent special`; on Hyprland 0.57 and later `hl.dsp.window.move({ workspace = "special", window = "address:0x...", follow = false })`), wait 10 s, bring it back (`hyprctl dispatch togglespecialworkspace`, then move it to your workspace; on 0.57 `hl.dsp.workspace.toggle_special("special")` and `hl.dsp.window.move({ workspace = 1, ... })`) | Rendering resumes; no crash; no validation message. Hyprland does **not** minimize the window, so the framebuffer keeps its size: `zero_size_waits` and `deferred_zero_extent` in the `paths` line stay 0, and the zero-size recovery path is **not** exercised by this check. Record the two counters |
| Close request | Close with the window's own close button, or `hyprctl clients` for its `address` then, before Hyprland 0.57, `hyprctl dispatch closewindow address:<address>`; on 0.57 and later that form is rejected and `hyprctl dispatch 'hl.dsp.window.close({ window = "address:<address>" })'` works (verified on 0.57.0, #539; it ends the process with status 0). Do not use `killactive`: it closes the focused window, which may be your terminal | The process exits with status 0 and prints `shutdown retirement=...` |
| Idle | Leave it running 2 minutes | No messages, no visible CPU growth |

If a compositor command differs on your version, do the equivalent action and note it.

## 5. Other devices (if available)

If the machine has more than one Vulkan device (a second GPU, the integrated GPU, or the software device),
repeat steps 2 and 3 for each. List the devices with `vulkaninfo --summary`. The examples pick their own device
(discrete first), so changing the device order is not enough to make them use another one. The most reliable way is to
restrict the loader to one driver: `VK_DRIVER_FILES=<one ICD manifest>` (the manifests are under
`/run/opengl-driver/share/vulkan/icd.d` on NixOS and in the Nix shell's Mesa). `MESA_VK_DEVICE_SELECT` selects by
vendor and device id and cannot tell two Mesa drivers of the same device apart. Note that one physical device can be
listed twice when the host driver and the Nix shell's Mesa both expose it (the same UUID): that is handled by the
tests (the library refuses an explicit UUID that names two candidates as ambiguous) but it makes device lists longer.
A host driver built against a newer glibc than the Nix shell's can fail to load inside the shell: record it and use
the Nix shell's own driver for that device. For the software device (llvmpipe), `VK_DRIVER_FILES` pointing at the host's
`lvp_icd` failed this way during the verification of v0.2.0-rc.1 (the host Mesa 26.3 needs glibc 2.44, the shell has 2.42) and made
56 GPU tests fail; `VK_LOADER_DRIVERS_SELECT='lvp*'` (it matches the driver manifest file name) selects the shell's llvmpipe and works. Record the device
each run used (the example prints `device=`).

## 6. Report

Post one comment on the release Issue:

```text
Release verification of vX.Y.Z-rc.N (commit <hash>)
Environment: <GPU, driver, Vulkan>, <compositor and version>, session type, xwayland: <0|1>, window rule: <syntax used>
Real GPU confirmed (device= is not llvmpipe): <yes/no>
2. Gate on Wayland: <pass / fail>; skipped: <list>; log: <where>
3. Scripted triangle: <frames=PASS | resize=SKIP | failure>; textured_quad: <...>; text: <...> (glyphs=, kinds=, dynamic-line buffers created/reused); ibl: <...> (color-format=, ibl: cube= mips= build_ms=); 3c: the measure lines of example.ibl_scene
4. Interactive: picture <ok>, text <sharp distance-field lines at every size / blurry coverage lines / fringes / validation lines>, ibl <bands blur with roughness / sun visible and moving / LUT strip orientation / spheres plausible / validation lines>, resize <ok>, out_of_date <counts>, hidden window <ok; zero_size_waits=<n> deferred_zero_extent=<n>>, close <exit 0>, idle <ok>
5. Other devices: <device -> result>
Problems: <none | description and the output lines>
```

For each problem open an Issue with the command, the output, the environment above and the log, and link it from
the release Issue. A problem that changes the code means a new release candidate.
