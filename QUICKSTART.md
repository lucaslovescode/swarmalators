# Quickstart: Swarmalator Field in native C++ with Claude Code

The idea: you develop in **WSL** with Claude Code, and build two binaries from the same code:

- a **Linux build** that runs through WSLg (quick to iterate on), and
- a **native Windows `.exe`**, cross-compiled from WSL, that talks to your real GPU driver.
  Use this one to judge performance.

`CLAUDE.md` holds the full spec and phase plan. Claude Code reads it automatically, so most
of your prompts can stay short.

---

## 1. Put the project in WSL

Keep it on the Linux filesystem (not `/mnt/c/...`). Builds are much faster there.

```bash
cd ~
unzip /mnt/c/Users/<you>/Downloads/swarmalator-native.zip
cd swarmalator-native
git init && git add -A && git commit -m "Starter kit"
```

## 2. Install the toolchain (Ubuntu on WSL)

```bash
sudo apt update
sudo apt install -y build-essential cmake git \
  libx11-dev libxrandr-dev libxinerama-dev libxcursor-dev libxi-dev libgl-dev \
  mesa-utils g++-mingw-w64-x86-64
```

The last package is the cross-compiler for the Windows `.exe`.

## 3. Check your OpenGL version

```bash
glxinfo -B | grep -E "OpenGL (core profile )?version|renderer"
```

- **Version ≥ 4.3 and a renderer naming your GPU (often "D3D12 (…)")**: the WSLg build will be fine for development.
- **Renderer says `llvmpipe`**: that's software rendering. It will work but slowly, so use the Windows `.exe` for anything visual.
- **Version < 4.3**: compute shaders won't run under WSLg. Use the Windows `.exe` only.

## 4. Build and run the Phase 0 smoke test

```bash
# Linux / WSLg
cmake -B build && cmake --build build -j
./build/swarmalator

# Native Windows .exe (launch it straight from the WSL shell)
cmake -B build-win -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake && cmake --build build-win -j
./build-win/swarmalator.exe
```

The first configure downloads raylib 5.5 and raygui 4.0, which takes a minute. Each window should say
**"OpenGL 4.3 context: OK"**, and the terminal log shows lines like `GL: Compute shaders supported`.
If both builds show that, you're ready.

## 5. Start Claude Code

```bash
cd ~/swarmalator-native
claude
```

You don't need `/init`, because `CLAUDE.md` already exists. Kick off with:

> Read CLAUDE.md and reference/swarmalator_reference.html. Then do **Phase 1** (CPU port
> with full feature parity). Build both the Linux and Windows targets, run the preset sanity
> checks, and commit when done.

Then go one phase at a time:

| Phase | Prompt | Check yourself |
|---|---|---|
| 2 | "Do Phase 2. Run `--validate` and show me the error numbers." | Max error < 1e-3; presets still look right |
| 3 | "Do Phase 3." | Same visuals, no stutter, HUD still updates |
| 4 | "Do Phase 4. Tell me the FPS at N = 10k, 25k, 50k on the Windows build." | Smooth at 10k+ on your GPU |
| 5 | "Do Phase 5." | `.exe` runs from anywhere and needs no DLLs |

**Tips**
- For Phases 2–3, press **Shift+Tab** to enter plan mode first. Read its plan for the SSBO
  layout and ping-pong scheme before it writes code. Those phases are where subtle bugs hide.
- Claude Code can build and run things, but it can't see your screen. Tell it what you
  observe ("phase wave looks like a ring but colors are banded wrong"). A screenshot dragged
  into the terminal works too.
- If the dynamics look off, ask it to compare against the reference equations in `CLAUDE.md`
  line by line before tweaking constants.
- Run `git log` between phases. Every phase should be its own commit, so a bad phase is a
  single `git reset` away.

## Troubleshooting

| Symptom | Fix |
|---|---|
| `fatal: unable to access github.com` during configure | Network/proxy problem. Retry, or `git clone` raylib manually and set `FETCHCONTENT_SOURCE_DIR_RAYLIB` |
| `X11/Xlib.h: No such file` | Re-run the `apt install` in step 2 |
| Window opens but says OpenGL 4.3 NOT available | Under WSLg: `wsl --update` from PowerShell, then `wsl --shutdown`. Otherwise use the `.exe` |
| `.exe` opens but shaders fail to load | Shaders must sit in `shaders/` next to the exe and load via `GetApplicationDirectory()` (spec in `CLAUDE.md`) |
| `.exe` won't launch from WSL | Run it from Windows Explorer instead: `explorer.exe build-win` |
| Black screen after Phase 3 | Usually a missing memory barrier between the compute dispatch and drawing. Ask Claude Code to check `glMemoryBarrier` usage |

## What's in the kit

```
CLAUDE.md                          spec + phase plan (Claude Code reads this)
QUICKSTART.md                      this file
CMakeLists.txt                     raylib (GL 4.3) + raygui via FetchContent
cmake/mingw-w64.cmake              toolchain for the Windows cross-build
src/main.cpp                       Phase 0 smoke test (gets replaced)
shaders/                           GLSL goes here
reference/swarmalator_reference.html   the original browser version (source of truth)
```
