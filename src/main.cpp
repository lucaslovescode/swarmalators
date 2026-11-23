// Phase 0 smoke test: opens a window and reports whether OpenGL 4.3 (compute shaders) is available.
// Claude Code replaces this file starting in Phase 1 — see CLAUDE.md.
#include "raylib.h"
#include "rlgl.h"

int main() {
    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT | FLAG_VSYNC_HINT);
    InitWindow(1280, 800, "Swarmalator Field — GL check");

    const bool gl43 = rlGetVersion() == RL_OPENGL_43;
    const Color bg = {11, 13, 18, 255};
    const Color fg = {230, 232, 239, 255};
    const Color ok = {143, 180, 255, 255};
    const Color bad = {255, 120, 120, 255};

    while (!WindowShouldClose()) {
        BeginDrawing();
        ClearBackground(bg);
        DrawText("Swarmalator Field: Phase 0", 40, 40, 32, fg);
        DrawText(gl43 ? "OpenGL 4.3 context: OK (compute shaders available)"
                      : "OpenGL 4.3 context NOT available: see QUICKSTART troubleshooting",
                 40, 100, 22, gl43 ? ok : bad);
        DrawText("Full GL version/renderer is printed in the terminal log (lines starting with GL:).",
                 40, 140, 18, fg);
        DrawFPS(40, GetScreenHeight() - 40);
        EndDrawing();
    }
    CloseWindow();
    return gl43 ? 0 : 1;
}
