# Swarmalator Field

An interactive, GPU-accelerated simulation of **swarmalators**: particles that both move in space and
oscillate in phase, with each one coupling to the other. It's written in C++ with raylib and OpenGL 4.3
compute shaders, so it runs live with tens of thousands of particles.

**[⬇ Download for Windows](https://github.com/lucaslovescode/swarmulators/releases/latest/download/swarmalator.exe)**
(a single 64-bit `.exe` with no installer; needs OpenGL 4.3) ·
[all releases](https://github.com/lucaslovescode/swarmulators/releases)

![Active phase wave, N = 3,000](assets/screenshot.png)

*The active phase wave (J = 1, K = −0.75) with 3,000 particles. Color is each particle's phase.*

## The model

This is the swarmalator model of O'Keeffe, Ermentrout & Strogatz (2017). Particle *i* has a position
**x**ᵢ, a phase θᵢ and a natural frequency ωᵢ:

```
ẋᵢ = 1/N Σⱼ [ x̂ᵢⱼ (1 + J cos(θⱼ − θᵢ)) − x̂ᵢⱼ / |xᵢⱼ| ]  + cursor repulsion
θ̇ᵢ = ωᵢ + K/N Σⱼ sin(θⱼ − θᵢ) / |xᵢⱼ|
```

- **J** couples phase to space. With J > 0, particles in similar phases attract each other more strongly.
- **K** couples space to phase. With K > 0, neighbors pull toward the same phase, and with K < 0 they
  push apart in phase.
- **σ** sets the spread of natural frequencies, ωᵢ ~ σ·N(0, 1).

The force sum runs over all pairs, which is O(N²) per step. It's integrated with forward Euler at dt = 0.05.

The six presets reproduce the paper's states: static sync, static async, static phase wave, splintered
phase wave, active phase wave and clumping.

The app started as a port of a browser version (`reference/swarmalator_reference.html`, ~1,000 particles),
which remains the source of truth for the equations and defaults.

## Features

- **GPU physics.** The pair sum runs in a compute shader and is tiled through shared memory. Particles are
  drawn straight from the GPU buffer, with no per-frame readback. N goes from 50 to 50,000.
  - **Frame budget:** each frame spends about 12 ms of GPU time on the simulation. If one step costs more
    than that, it is split across frames, so the UI stays responsive and the simulation just runs slower.
- **Cursor repulsion.** Move the pointer through the swarm to push particles away. Strength and radius are
  adjustable.
- **Order parameters (HUD).** The HUD shows S₊, S₋ and the sync order parameter R, plus the angular-momentum
  diagnostics L_abs (mean |rotation| about the center of mass) and L/L_abs (net rotation).
- **(φ, θ) phase plot** (V). This plots each particle's phase against its angle about the center of mass.
  Phase waves show up as diagonal lines, sync as a horizontal line, and async as a uniform cloud.
- **Phase noise η** (optional, default 0). This adds a stochastic term to the phase equation. Without it,
  states that are invariant but unstable can survive on float rounding alone.
- **Rewind.** The app keeps a snapshot of the full state every frame, up to 3,600 frames or 256 MB. Hold
  ← / → or drag the History slider to scrub back, and resume from any point.
- **Saved parameter sets.** Name and save J, K, σ, F, R, N, speed and η, then reload a set with one click.
  Sets are stored in `saved_params.txt` next to the executable.
- **Zoom, screenshots, trails, fullscreen.** The UI scales with the monitor's DPI.
- **Headless tools:** preset sanity checks, CPU-vs-GPU validation, and multithreaded (J, K) parameter sweeps
  with CSV output.

## Running on Windows

Download `swarmalator.exe` from the [latest release](https://github.com/lucaslovescode/swarmulators/releases/latest)
and run it. It's unsigned, so Windows SmartScreen may warn on the first launch: click **More info → Run
anyway**. Saved parameter sets and screenshots are written next to the exe, so keep it in a folder you can
write to.

## Building

You need CMake ≥ 3.20, a C++17 compiler and a GPU driver with **OpenGL 4.3** (for compute shaders). The
first configure downloads raylib 5.5 and raygui 4.0 with FetchContent. Shaders, fonts and the icon are
compiled into the executable, so it runs from any directory.

**Linux / WSL**

```bash
sudo apt install -y build-essential cmake git \
  libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libgl-dev
cmake -B build && cmake --build build -j
./build/swarmalator
```

**Windows `.exe`, cross-compiled from Linux/WSL**

```bash
sudo apt install -y g++-mingw-w64-x86-64
cmake -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake && cmake --build build-win -j
./build-win/swarmalator.exe
```

The `.exe` is static, imports only system DLLs and has no console window. Under WSL, it uses the real GPU
driver rather than WSLg's translation layer, so use it to judge performance.

If OpenGL 4.3 isn't available, `--cpu` runs a double-precision CPU simulation instead, limited to
N ≤ 1,000.

## Controls

| Key | Action |
|---|---|
| Space | Pause / resume |
| Backspace | Reset (new random initial state) |
| Q / W | J up / down |
| E / R | K up / down |
| T / Y | σ up / down |
| ← / → | Rewind / forward through history (hold; Shift for 4× speed) |
| Mouse wheel, + / − | Zoom about the canvas center (0 resets) |
| V | Toggle the (φ, θ) phase plot |
| G | Toggle trails |
| P | Save a screenshot of the canvas to `screenshots/` |
| F11 | Fullscreen |

The J, K and σ sliders also have − / + buttons that step by 0.01 and repeat while held.

## Command line

```
swarmalator [options]
  --cpu                      use the CPU reference simulation instead of compute shaders
  --seed S                   RNG seed (default: random)
  --size WxH                 initial window size
  --ui-scale S               text/panel scale (default: the monitor's DPI scale)
  --eta E                    initial phase noise η

  --sanity [steps]           headless: run every preset and check the order parameters
  --validate [steps]         run CPU and GPU from the same state and report the max error
  --sweep-K [FROM:TO[:STEP]] headless K sweep (default 0:-1:0.05) printing S+, S-, R, L_abs, L/L_abs
  --sweep-J FROM:TO[:STEP]   sweep the (J, K) grid instead
      --J J  --n N  --steps S  --adiabatic  --csv file
```

Run `swarmalator --help` for the full list, including developer flags for headless screenshots.

## Layout

```
src/main.cpp          window, main loop, input, camera, CLI modes
src/sim_gpu.*         SSBOs, compute dispatch, frame budget, GPU history
src/sim_cpu.*         double-precision CPU reference (validation and --cpu)
src/ui.*              raygui control panel and HUD
src/history.h         rewind ring buffer
src/saved.*           saved parameter sets
shaders/step.comp     integration step (shared-memory tiling, ping-pong buffers)
shaders/reduce.comp   center of mass, order parameters, angular momentum
shaders/points.*      point rendering straight from the SSBO
reference/            the original browser version
```

## Credits

- Model: K. P. O'Keeffe, B. Ermentrout & S. H. Strogatz, "Oscillators that sync and swarm",
  *Nature Communications* **8**, 1504 (2017).
- [raylib](https://www.raylib.com/) and [raygui](https://github.com/raysan5/raygui) by Ramon Santamaria (zlib license).
- DejaVu fonts, under the Bitstream Vera license (`assets/fonts/LICENSE-DejaVu.txt`).

## License

MIT. See [LICENSE](LICENSE). The bundled DejaVu fonts keep their own license.
