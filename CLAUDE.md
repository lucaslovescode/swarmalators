# Swarmalator Field (native C++ / raylib / OpenGL 4.3)

A native port of the interactive swarmalator simulation in
`reference/swarmalator_reference.html`, with the physics moved to GPU compute shaders
so N can scale from ~1,000 (the browser version) to tens of thousands.

**The reference HTML is the source of truth** for the equations, presets, defaults,
colors, layout and behavior. When anything here is ambiguous, match the reference.

## Build & run

```bash
# Linux / WSL (runs through WSLg)
cmake -B build && cmake --build build -j && ./build/swarmalator

# Native Windows .exe cross-compiled from WSL (uses the real GPU driver, so prefer this for perf testing)
cmake -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake && cmake --build build-win -j && ./build-win/swarmalator.exe

# Debug build
cmake -B build-dbg -DCMAKE_BUILD_TYPE=Debug && cmake --build build-dbg -j
```

- raylib 5.5 and raygui 4.0 come from CMake FetchContent. raylib is built with
  `OPENGL_VERSION=4.3`, which turns on `rlLoadComputeShaderProgram`, `rlLoadShaderBuffer`,
  `rlBindShaderBuffer`, `rlComputeShaderDispatch` and related functions in rlgl.
  `raylib/examples/others/rlgl_compute_shader.c` (in `build/_deps/raylib-src`) is the canonical usage example.
- GLSL files live in `shaders/`; UI fonts (DejaVu Sans / Sans Mono, Bitstream Vera license) in
  `assets/fonts/`; the icon in `assets/` (regenerate with `python3 tools/make_icon.py`). All of these are
  **compiled into the executable** (`cmake/embed.cmake` → `build*/embedded_files.cpp`, looked up with
  `FindEmbedded("shaders/step.comp")` from `src/embedded.h`). New runtime files must be added to
  `EMBED_FILES` in CMakeLists.txt. Nothing is loaded from disk, so the `.exe` runs from anywhere.
- Windows: the `.exe` is static, stripped (Release), has no console window, imports only system DLLs, and
  carries the icon as resource `GLFW_ICON` (GLFW uses it for the window). Linux sets the icon at runtime.
- `./build/swarmalator --sanity [steps]` runs every preset headless and checks the sanity criteria below.
- `--validate [steps]` (needs GL 4.3) runs CPU vs GPU from the same float-rounded state. Besides the
  200-step error it prints the 1-step error (the real model check, ~1e-7) and a float32 baseline
  (CPU rounded to float every step). Close encounters amplify rounding, so some seeds exceed 1e-3 at
  200 steps even for the baseline; those show as PASS* when within 10x of it. It also checks reduce.comp
  against a double computation over the same GPU state. `--cpu` forces the CPU sim (Phase 1 renderer).
  Dev-only flags: `--seed S`, `--size WxH`, `--shot file.png [--frames N] [--preset i] [--cursor] [--trails] [--n N] [--zoom Z] [--rewind-frames K] [--screenshot-at F]`
  (`--shot` logs a `PERF:` line with FPS and GPU step time; `--n` is clamped to the N slider range).

## Model (must match the reference exactly)

State per agent i: position (x, y), phase θ, natural frequency ω ~ σ·N(0,1).

For each pair, with dx = x_j − x_i, dy = y_j − y_i:
```
r2   = dx² + dy² + 1e-4
r    = sqrt(r2)
a    = (1 + J·cos(θ_j − θ_i)) / r − 1 / r2
v_i += (dx, dy) · a
d_i += sin(θ_j − θ_i) / r
```
Then (forward Euler, dt = 0.05):
```
ẋ_i = v_i / N + cursor_i
θ_i += (ω_i + K/N · d_i) · dt
```
Cursor repulsion, world units, only when the pointer is over the canvas and F > 0:
```
d = x_i − mouse; r = |d| + 1e-3
if r < 2.5·R:  cursor_i = (d/r) · F · exp(−r²/R²) / r
```
- Init: x, y ~ U(−1.5, 1.5), θ ~ U(0, 2π). Changing σ re-draws ω without resetting positions.
  Changing N or picking a preset re-initializes.
- Steps per frame = max(1, round(5·Speed)). The reference caps compute at 12 ms per frame. Keep
  an equivalent budget (or adaptive substeps) so the UI stays responsive at large N.
- Wrap θ into [0, 2π) every step on the GPU: float32 drifts if it grows unbounded.
- Defaults: J=1, K=0, σ=0, F=1, R=0.35, N=400, Speed=1.
- Presets (J, K): Static sync (0.1, 1) · Static async (0.1, −1) · Phase wave (1, 0) ·
  Splintered wave (1, −0.2) · Active wave (1, −0.75) · Clumping (−0.5, 0.2).
  **Deviation (user decision):** Splintered wave uses K = −0.2 (the reference has −0.5).
  **Deviation from the reference (user decision):** a preset also sets σ = 0 (the states need
  identical oscillators), and its button is highlighted when J, K and σ match it.
- J, K and σ also have − / + buttons that step by 0.01 (hold to repeat), for stepping through values.
- **Addition (user request):** "Custom J, K ranges" in the Menu dropdown edits the J and K slider bounds,
  up to ±10 (`kCouplingBoundMax`); unchecked = the reference's ±1 / ±1.5. Not saved. Loading a preset or
  saved set outside the bounds in use switches to custom bounds widened to include it. Large |J|, |K| make dt = 0.05 coarse (check before trusting).

Diagnostics (HUD, bottom-left, refreshed every 10 frames), φ_i = atan2 about the center of mass:
`S+ = |⟨e^{i(φ+θ)}⟩|`, `S− = |⟨e^{i(φ−θ)}⟩|`, `sync R = |⟨e^{iθ}⟩|`.

Sanity checks: Phase wave → S+ ≈ 1 (or S− ≈ 1); Static sync → R ≈ 1; Static async → S±, R ≈ 0.

## Scale (Phase 4, as built)

- `step.comp` tiles j through `shared` memory (256 per tile, x, y, cos θ, sin θ), uses `inversesqrt`,
  and computes rows `[uRowBegin, uRowEnd)` per dispatch.
- Frame budget: `SimGPU::Advance` spends ≈ 12 ms of measured GPU time (timer queries, per-row cost) per
  frame. When a full step costs more than that (≈ N > 20k on an Intel Arc iGPU), the step is split into
  row slices across frames and swapped in only when complete, so FPS holds and the simulation slows down.
  `--validate` checks that split steps are bit-identical to whole ones.
- N slider: log-mapped 50 → 50,000 (step 10 below 1000, 2 significant digits above); `--cpu` keeps the
  reference's 50 → 1000. HUD line above S±: fps, steps/frame, GPU ms per full step.
- Dot radius floor: 2.2 px up to N = 1000 (reference), then 2.2·sqrt(1000/N), never below 1.2 px.

## Rewind (addition, user request, not in the reference)

- A snapshot of the full state (vec4 per agent, ω included) after every frame that completed a step,
  in a ring (`src/history.h`). GPU: one 256 MB SSBO, GPU-side copies; CPU (`--cpu`): RAM, same cap.
  Capacity = min(3600, 256 MB / snapshot), e.g. 3600 at N ≤ ~4,600, ~335 at 50,000.
- Hold ← / → (Shift ×4) or drag the History slider; the sim holds while reviewing. Resuming continues from
  the shown snapshot and drops its old future. J, K, σ, F, R are **not** restored (current settings apply).
- Re-init (Reset, preset, N) and σ changes clear the history (snapshots carry ω, so crossing a σ change
  would silently restore the old ω).
- `--validate` checks restore and re-run are bit-identical, including the last slot at N = 50,000.

## Angular momentum (addition, user request, not in the reference)

- l_i = (x_i − COM) × (v_i − mean v), using the start positions and velocities of the last step
  (`RotationStats` in `src/sim_cpu.h`). Net L = (1/N) Σ l_i is identically 0 without the cursor (pair terms are
  symmetric and central); L_abs = (1/N) Σ |l_i| measures circulation. HUD line: `L_abs` and `L/L_abs`.
- GPU: `step.comp` writes (x0, y0, ẋ, ẏ) to a motion SSBO (binding 4, ping-ponged with the state);
  `reduce.comp` sums l in its existing passes. Shows "–" after Upload / rewind until the next step completes.
- `--sanity` prints L_abs and L/L_abs; `--validate` checks them against the CPU after 1 step and that
  |L|/L_abs ≈ 0 on the GPU.
- `--sweep-K [FROM:TO[:STEP]]` (default 0:−1:0.05): headless CPU sweep, threads across K values, prints
  S±, R, L_abs, L_net. Options `--J`, `--n`, `--steps` (per K, default 4000), `--adiabatic` (carry the state
  across K for hysteresis), `--csv file`.

## Phase noise η (addition, user request, not in the reference: opt-in model change)

- `dθ_i = (ω_i + K/N Σ …) dt + η dW_i`, Euler–Maruyama (θ += drift·dt + η·sqrt(dt)·ξ). Default 0 = the
  reference model. "Phase noise η" in the Menu dropdown (checked = on, with its slider 0–0.5, step 0.005); the HUD shows η when > 0.
  Presets leave η alone; saved sets store it as an optional 8th field.
- Why: σ = 0 states that are invariant but unstable (sync at K < 0) otherwise survive on float rounding alone
  and fake a stability threshold. With η > 0, sync collapses at every K < 0 in t ≈ ln(1/ε)/(λ|K|).
- GPU noise: PCG hash of (particle, steps since Upload) + Box–Muller in `step.comp`, so split steps get the
  same noise. `--validate` checks the split path with noise on and the diffusion variance η²t at K = 0.
- `--eta E` sets the GUI start value and the sweeps' noise.

## Torque drive τ (addition, user request, not in the reference: opt-in model change)

- `ẋ_i += τ · ẑ×d_i / (|d_i|² + c²)`, d_i = x_i − COM (of the step's start positions), c = 0.2: a softened
  point vortex giving every particle the same torque, so L_net = τ·mean(r²/(r²+c²)) ≈ τ (pair terms add 0).
  Not a rigid rotation, which would only be a frame change (pair forces are rotation invariant). The vortex
  part is an exact rotation of d by τ·dt/(r²+c²) (forward Euler would spiral particles outward).
- "Torque τ" in the Menu dropdown (checked = on, with its slider −1..1, step 0.01; unchecked applies 0, hides the
  slider and keeps the value, same for η; saved sets store the applied value); HUD then shows L and τ instead of L/L_abs. Presets
  leave τ alone; saved sets store it as an optional 9th field. `--torque T` sets the GUI start value and sweeps'.
- GPU: `step.comp` sums Σx_j in its tile loop (only when τ ≠ 0), same order in every invocation, so split steps
  stay bit-identical. `--validate` checks 1 step vs the CPU, L_net against the formula, and the split path.

## Two species (addition, user request: opt-in model change)

- Species B = the first round(fB·N) particles (random positions, so a random subset), A the rest; labels in
  `SimCPU::species()` and aux.x on the GPU (constant per init, not in snapshots; changing fB relabels live).
  Each pair uses (J, K)[receiver a][source b] (`model::SpeciesCouplings`, row = receiver: {AA, AB, BA, BB}):
  `ẋ_i += 1/N Σ x̂(1 + J_ab cos Δθ)/r − x/r²`, `θ̇_i = ω_i + 1/N Σ K_ab sin Δθ / r` (K inside the sum). While on, the
  J and K sliders are not used. J_AB ≠ J_BA or K_AB ≠ K_BA is non-reciprocal: momentum and L are not conserved.
- `SimCPU::step` splits the j > i pair loop into i-side and j-side couplings when on; `step.comp` stages species in
  `tileS` and picks J, K per pair (a uniform branch; the species-off path is the old code). Species B are drawn as
  rings (`points.frag`). `reduce.comp` C lanes add the B fraction, B COM and B order parameter (`GpuStats::species`,
  `SimCPU::speciesStats`): R per species and segregation = |COM_A − COM_B| / rms radius. HUD: `A/B R`, `seg`,
  `non-recip.`.
- Menu → Model → "Two species": fraction of B, 2×2 J and K matrices (number boxes, start from the J, K sliders),
  "Set all to J, K sliders". Saved sets: optional fields 13–22. `--species F --Jm AA,AB,BA,BB --Km ...` (GUI and
  sweeps).
- `--validate`: equal matrices give exactly the one-species CPU result and the GPU matches it to float rounding;
  non-reciprocal 1 step vs CPU; species stats vs CPU; split steps bit-identical.

## Chiral particles (addition, user request: opt-in model change, v0 = ω0 = 0 = the reference)

- `ẋ_i += v0 · (cos θ_i, sin θ_i)` (start-of-step θ) and `ω_i = ω0 + σ·N(0,1)`. A lone particle swims a circle of
  radius v0/|ω_i|, handedness sign(ω_i): chirality comes from the frequencies, no new state. With v0 = 0, ω0 is
  physically irrelevant (pair terms see only phase differences). Momentum is not conserved (Σ ẋ = v0·N·⟨e^{iθ}⟩: a
  synced swarm swims) and v0 Σ (x − COM) × e^{iθ} is a self-generated torque.
- Menu → Model: "Self-propulsion v0" (−1..1) and "Mean frequency ω0" (−2..2), checked = on. Changing ω0 shifts every
  ω (`SimCPU::shiftFreqs`, keeps the draws) and restarts the history, like σ. Saved sets: optional fields 11–12.
  `--v0`, `--omega0` (GUI start values and sweeps; sweeps also take `--sigma`).
- `--validate`: 1 step with v0, ω0, σ vs the CPU; split steps with v0 bit-identical; a free particle's circle
  diameter 2·v0/|ω| within 1%.

## Time step dt (addition, user request: opt-in, 0.05 = the reference)

- Menu → Model → "Time step dt" (0.005–0.1, step 0.005); unchecked = 0.05. Model time per frame stays 5·Speed·0.05,
  so a smaller dt takes more steps per frame (same 12 ms budget, the sim slows if it runs out). History stores model
  time per slot (`histTime` in main.cpp), so rewind times stay right across dt changes. HUD shows dt when ≠ 0.05.
  Saved sets: optional 10th field. `--dt D` sets the GUI start value and the sweeps' (sweep `--steps` count at
  dt 0.05 and scale to keep the same model time). `--validate` checks 1 step at dt 0.02 vs the CPU.
- Result: J = 5, K = −1.5 (S− ≈ 0.88, L_abs ≈ 33) is unchanged at dt 0.025 and 0.0125, so it is physical.

## Strip chart (addition, user request)

- Menu → View → "Order-parameter chart", or C: an inset at the bottom-right of the canvas with S+, S−, R (fixed 0–1
  axis; dataviz palette slots 1–3, dark steps) and Ω = L / I (own symmetric axis) over the last 100 units of model
  time (`model::kStripWindow`). One sample per frame that stepped (`strip` in main.cpp, GPU stats 1–2 frames old).
  Rewinding shows the chart up to the shown snapshot; resuming drops the discarded future. Dev flag `--strip`.

## Parameter ramp (addition, user request)

- Menu → Experiment → "Parameter ramp": K, J or τ from → to → from at `rate` per unit model time (typed, 1e-4 to
  5e-2), advanced in main.cpp by rate·(model time stepped). It records (t, value, leg, S+, S−, R, L_abs, Ω) every
  stepping frame (`rampLog`); a plot inset (bottom-right; the strip chart stacks above it) draws S+, S−, R against
  the parameter, out leg solid, back leg dashed. "Save CSV" writes `ramps/ramp_<P>_<stamp>.csv` next to the exe.
  Ramping J or K widens custom ranges if needed; ramping τ turns the torque on. Rewinding does not undo the ramp.
  Dev flag `--ramp P:FROM:TO:RATE` (P = K, J or tau) starts one at launch.
- Loop width depends on the rate: at J = 1, η = 0.02, rate 0.003 the phase wave survives up to K ≈ +0.25 on the way
  back; the adiabatic CLI sweep (`--sweep-K --adiabatic`, ≈ 0.00025 per unit t) gives ≈ +0.05–0.1. Use ≲ 3e-4
  for near-adiabatic loops.

## Frequency spread views (addition, user request)

- Smoothed effective frequency θ̇_i: the drift ω_i + K/N Σ … (no noise) averaged with an EMA of time constant 2
  (`model::kFreqSmoothT`), in a per-particle aux SSBO (binding 5: species, θ̇, 0, 0; only step invocation i writes
  aux[i]) and `SimCPU::rate()`. Reset to ω on init and σ change; not in snapshots (re-converges after a rewind).
- `reduce.comp` gets a third accumulator: mean θ̇ and the locked fraction |θ̇ − ⟨θ̇⟩| < 0.1σ (`GpuStats::freq`,
  `SimCPU::freqStats`). HUD shows `locked` when σ > 0.
- Menu → View: color particles by phase (reference), natural frequency ω or dθ/dt, on a diverging blue–gray–red
  scale over mean ω ± max(3σ, 0.1) (HUD shows the scale). Inset plot type: θ vs φ, dθ/dt vs ω (locking diagram,
  diagonal = free running) or |x − COM| vs ω. `points.vert` uniforms uColorMode / uPlot (`SimGPU::SetLook`).
- `--validate` checks θ̇ vs the CPU after 5 steps and the mean / locked fraction. Dev flags `--color C`, `--plot T`,
  `--sigma S`.

## Co-rotating frame (addition, user request: view only, the dynamics are unchanged)

- "Co-rotating frame" in the Menu dropdown: the view turns about the COM at the swarm's mean angular velocity
  Ω = L / I (the rigid rotation with the same angular momentum; I = mean |x − COM|², from `reduce.comp`
  pass 0/1, `RotationStats::Omega()`). The angle α integrates Ω in model time (frozen while paused) and is stored
  per history slot, so rewinding shows each snapshot as it was. The canvas, the cursor's world mapping and the
  (φ, θ) plot (φ − α) all use it. Without torque or cursor L = 0, so Ω = 0. HUD shows `frame Ω`.
  GPU: `points.vert` uniform uFrame. Dev flag `--corotate`.

## (φ, θ) phase plot (addition, user request)

- V or the "Phase plot" button: an inset (top-right of the canvas, 240 CSS px) plotting each particle's phase θ
  against its angle φ about the COM, both 0 → 2π. Phase waves are diagonal lines (slope ±1 ↔ S∓/S+), sync a
  horizontal line, async a uniform cloud. GPU: `points.vert` uMode 1, from the SSBO. On screen only, not in
  screenshots. Dev flag `--phase-plot`.
- `--sweep-J FROM:TO[:STEP]` (with `--sweep-K`) sweeps the (J, K) grid; `--adiabatic` then walks K per J.

## Saved parameters (addition, user request, not in the reference)

- SAVED group under States: a name box + Save (or Enter); each saved set is a button that loads it
  (sets J, K, σ, F, R, N, Speed, η, τ and re-initializes, like a preset) and is highlighted when J, K, σ and N
  match. × deletes after a second click. Saving under an existing name overwrites it; an empty name
  becomes "J … K … σ …". Shortcuts are off while the name box has focus (Esc / Enter leave it).
- Stored in `saved_params.txt` next to the executable (`src/saved.*`): one set per line,
  `name<TAB>J K σ F R N speed [η [τ]]`; written to a temp file first, then renamed.

## View & look

- Camera follows the center of mass: `cam += (com − cam) · 0.08` per frame.
- Scale: `min(W, H) / 3.2` px per world unit (W, H = canvas area, excluding the panel).
- Dot color: HSL(hue = θ mod 2π as degrees, 85%, 62%). Dot radius
  `clamp(scale·0.028·sqrt(500/N), 2.2, 5)` px. Use a smaller floor at very large N if needed.
- Cursor: hidden OS cursor, dashed circle of radius R, soft radial glow, small center dot.
- Trails: instead of clearing, fade the canvas each frame with rgba(11,13,18,0.14). Use a RenderTexture.
- Palette: bg #0b0d12, panel #12151d, line #232838, fg #e6e8ef, muted #8a90a6, accent #8fb4ff.
- Layout: canvas on the left, 300 px control panel on the right (raygui), styled with the palette.
  **UI scale:** all panel/HUD sizes and font sizes are the reference's CSS px × the monitor's DPI scale
  (`GetWindowScaleDPI`, e.g. 1.25 at 125%), as a browser would render the reference; `--ui-scale S`
  overrides it. Fonts are re-rasterized at the scaled size (crisp). The default window size grows by the
  same factor (max 90% of the monitor). Dots and the canvas are not scaled.
  **Menu (addition, user request):** a "Menu ▾" button at the top-left of the canvas opens a dropdown with tabs
  (`UiMenu`): *Model* (Phase noise η, Torque τ, Time step dt, Self-propulsion v0, Mean frequency ω0, Two species: checked = on), *View* (color mode, inset plot type, Order-parameter chart, Co-rotating
  frame) and *Experiment* (Parameter ramp, Custom J, K ranges). It stays open while
  the canvas is used (closes with the button or Esc); the canvas pointer ignores it (`UiMenuRect`).
  Panel groups: States (preset grid) · Coupling (J, K, σ) · Cursor (strength, radius) ·
  Simulation (N, Speed, History, Pause/Reset/Trails/Phase plot) · equation/citation footer.
- Keys: Space pause · **Backspace reset · G trails** (moved off the reference's R / T, user decision) ·
  V phase plot (addition) · C strip chart (addition) · F11 fullscreen · Q/W J+/− · E/R K+/− · T/Y σ+/− (one slider step, repeats while held) ·
  P screenshot: the canvas only (no cursor/HUD/panel) as PNG in `screenshots/` next to the executable.
- **Addition (user request, not in the reference):** zoom about the canvas center via mouse wheel over the
  canvas or +/− keys, 0 resets; 0.1×–10×. It multiplies `scale`, so dot size, cursor radius and the cursor's
  world mapping all follow it. The HUD shows the zoom when it isn't 1×.

## Architecture (target)

- `src/sim_cpu.*`: double-precision CPU reference, a straight port of the JS. Used for
  validation and for the `--cpu` fallback.
- `src/sim_gpu.*`: SSBOs + compute shaders. One `vec4` per agent (x, y, θ, ω) in **ping-pong
  buffers** (read A → write B → swap) so no thread reads a half-updated state.
  Each invocation handles one agent i and loops over all j. Tile j through `shared` memory
  (local_size_x = 256) once the naive version is verified.
- `shaders/step.comp`: the integration step. `shaders/reduce.comp`: COM + order-parameter sums
  (partial sums per workgroup → tiny SSBO, read back with ≥1 frame lag to avoid stalls).
- `shaders/points.vert/.frag`: draw directly from the SSBO with `gl_VertexID` (no CPU readback,
  no vertex buffer). Round sprites via `gl_PointCoord` discard, or instanced quads if point size
  is capped.
- `src/ui.*`: raygui panel + HUD. `src/main.cpp`: window, loop, input, camera.

## Phases (finish, verify and commit each before starting the next)

1. **CPU port**: full feature parity with the reference using `sim_cpu` + `DrawCircle`.
   Done when: presets reproduce the sanity checks above and everything in the panel works.
2. **GPU step**: `step.comp` with ping-pong SSBOs. Add `--validate`, which runs CPU and GPU
   from the same initial state for 200 steps and prints the max |Δx|, |Δθ| (expect < 1e-3; float
   vs double). Still read back positions to draw with the Phase 1 renderer for now.
3. **GPU render + reductions**: points drawn straight from the SSBO. COM and order parameters
   come from `reduce.comp`. No per-frame full readback.
4. **Scale**: shared-memory tiling, N slider up to ≥ 50,000 (log-ish mapping), HUD shows FPS,
   steps/frame and GPU step time. Adaptive substeps keep ≥ 60 FPS.
5. **Polish**: trails via RenderTexture, keyboard shortcuts, F11, screenshot key (P),
   app icon, static Release `.exe` for Windows. (Trails were already done in Phase 1; the user dislikes
   them, so they stay as the existing off-by-default toggle with no further work.)

## Conventions

- C++17, no exceptions across the raylib boundary, `float` on the GPU and `double` in the CPU reference.
- Keep magic numbers from the reference as named constants with a comment pointing to it.
- After any change to physics or shaders, run `--validate` and check the presets visually.
- Don't silently change the model. If an optimization alters dynamics (e.g. a cutoff radius),
  make it an opt-in toggle and say so.
- Commit at the end of each phase with a message naming the phase.
