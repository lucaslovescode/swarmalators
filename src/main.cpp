// Swarmalator Field: native port of reference/swarmalator_reference.html.
// Phase 1: double-precision CPU simulation (sim_cpu) + raylib/raygui rendering.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>

#include "model.h"
#include "raylib.h"
#include "rlgl.h"
#include "sim_cpu.h"
#include "ui.h"

namespace {

constexpr double kTau = 6.283185307179586476925286766559;

struct Args {
    bool sanity = false;
    int sanitySteps = 4000;
    uint64_t seed = 0;
    bool seeded = false;
    // dev: render N frames, save a screenshot, exit
    std::string shot;
    int shotFrames = 300;
    int shotPreset = -1;
    bool shotCursor = false;
    bool shotTrails = false;
    int winW = 1280, winH = 800;
};

Args ParseArgs(int argc, char** argv) {
    Args a;
    for (int i = 1; i < argc; i++) {
        const char* s = argv[i];
        auto next = [&]() -> const char* { return i + 1 < argc ? argv[++i] : ""; };
        if (!std::strcmp(s, "--sanity")) {
            a.sanity = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') a.sanitySteps = std::atoi(next());
        } else if (!std::strcmp(s, "--seed")) { a.seed = std::strtoull(next(), nullptr, 10); a.seeded = true; }
        else if (!std::strcmp(s, "--shot")) a.shot = next();
        else if (!std::strcmp(s, "--frames")) a.shotFrames = std::atoi(next());
        else if (!std::strcmp(s, "--preset")) a.shotPreset = std::atoi(next());
        else if (!std::strcmp(s, "--cursor")) a.shotCursor = true;
        else if (!std::strcmp(s, "--trails")) a.shotTrails = true;
        else if (!std::strcmp(s, "--size")) std::sscanf(next(), "%dx%d", &a.winW, &a.winH);
        else if (!std::strcmp(s, "--cpu")) { /* Phase 1 is CPU-only */ }
        else if (!std::strcmp(s, "--help") || !std::strcmp(s, "-h")) {
            std::printf("usage: swarmalator [--seed S] [--sanity [steps]]\n"
                        "  --sanity [steps]  headless: run every preset at N=400 and check order parameters\n"
                        "  --seed S          RNG seed (default: random)\n"
                        "  --size WxH        initial window size (default 1280x800)\n"
                        "dev: --shot file.png [--frames N] [--preset i] [--cursor] [--trails]\n");
            std::exit(0);
        }
    }
    if (!a.seeded) a.seed = std::random_device{}() ^ ((uint64_t)std::random_device{}() << 32);
    return a;
}

// ---------------------------------------------------------------------------------------------
// Headless preset sanity checks (CLAUDE.md "Sanity checks")
// ---------------------------------------------------------------------------------------------
int RunSanity(const Args& args) {
    const model::Params def;
    const int N = (int)def.N;
    const int steps = std::max(1, args.sanitySteps);
    const int avgOver = std::max(1, steps / 5);  // average the last 20% (waves can fluctuate)
    std::printf("Sanity checks: N=%d, sigma=0, dt=%.2f, %d steps (t=%.0f), seed=%llu\n", N, model::kDt,
                steps, steps * model::kDt, (unsigned long long)args.seed);
    std::printf("Order parameters averaged over the last %d steps.\n\n", avgOver);
    std::printf("%-16s %6s %6s   %6s %6s %6s   %s\n", "preset", "J", "K", "S+", "S-", "R", "check");
    bool allOk = true;
    for (int p = 0; p < model::kNumPresets; p++) {
        const auto& pr = model::kPresets[p];
        SimCPU sim(args.seed + p);
        sim.init(N, 0.0);
        OrderParams acc;
        int samples = 0;
        const CursorInput noCursor;
        for (int s = 0; s < steps; s++) {
            sim.step(model::kDt, pr.J, pr.K, def.F, def.R, noCursor);
            if (s >= steps - avgOver && (s % 10 == 0)) {
                const OrderParams o = sim.orderParams();
                acc.Splus += o.Splus; acc.Sminus += o.Sminus; acc.R += o.R;
                samples++;
            }
        }
        acc.Splus /= samples; acc.Sminus /= samples; acc.R /= samples;
        const double Smax = std::max(acc.Splus, acc.Sminus);
        std::string check = "-";
        bool ok = true;
        if (!std::strcmp(pr.name, "Static sync")) {
            ok = acc.R > 0.95;
            check = "R ~ 1";
        } else if (!std::strcmp(pr.name, "Static async")) {
            ok = acc.Splus < 0.15 && acc.Sminus < 0.15 && acc.R < 0.15;
            check = "S+, S-, R ~ 0";
        } else if (!std::strcmp(pr.name, "Phase wave")) {
            ok = Smax > 0.9;
            check = "S+ or S- ~ 1";
        } else {
            check = "(info only)";  // CLAUDE.md defines no target for the other presets
        }
        std::printf("%-16s %6.2f %6.2f   %6.3f %6.3f %6.3f   %-22s %s\n", pr.name, pr.J, pr.K, acc.Splus,
                    acc.Sminus, acc.R, check.c_str(), check[0] == '(' ? "" : ok ? "PASS" : "FAIL");
        allOk = allOk && ok;
    }
    std::printf("\n%s\n", allOk ? "All sanity checks passed." : "Some sanity checks FAILED.");
    return allOk ? 0 : 1;
}

// ---------------------------------------------------------------------------------------------
// Rendering helpers
// ---------------------------------------------------------------------------------------------

// hsl(h s% l%) -> RGB, CSS formula
Color Hsl(double hDeg, double s, double l) {
    const double c = (1 - std::fabs(2 * l - 1)) * s;
    const double hp = hDeg / 60.0;
    const double x = c * (1 - std::fabs(std::fmod(hp, 2.0) - 1));
    double r = 0, g = 0, b = 0;
    if (hp < 1) { r = c; g = x; }
    else if (hp < 2) { r = x; g = c; }
    else if (hp < 3) { g = c; b = x; }
    else if (hp < 4) { g = x; b = c; }
    else if (hp < 5) { r = x; b = c; }
    else { r = c; b = x; }
    const double m = l - c / 2;
    auto to8 = [](double v) { return (unsigned char)std::lround(std::clamp(v, 0.0, 1.0) * 255.0); };
    return {to8(r + m), to8(g + m), to8(b + m), 255};
}

// Precomputed colors for the 360 integer hues the reference can produce (`hsl(${h | 0} ...)`).
struct HueLut {
    Color c[360];
    HueLut() { for (int h = 0; h < 360; h++) c[h] = Hsl(h, model::kDotSat, model::kDotLight); }
};

Color PhaseColor(const HueLut& lut, double th) {
    double h = std::fmod(th, kTau) / kTau * 360.0;
    if (h < 0) h += 360;
    int hi = (int)h;  // h | 0
    if (hi >= 360) hi = 0;
    return lut.c[hi];
}

void DrawDashedCircle(Vector2 c, float r, Color col) {
    // setLineDash([4, 5]) along the circumference, lineWidth 1
    const float circ = (float)kTau * r;
    const float period = model::kDashOn + model::kDashOff;
    const int n = std::max(1, (int)(circ / period));
    for (int k = 0; k < n; k++) {
        const float a0 = (float)(k * period / r), a1 = (float)((k * period + model::kDashOn) / r);
        const int seg = 3;
        for (int s = 0; s < seg; s++) {
            const float t0 = a0 + (a1 - a0) * s / seg, t1 = a0 + (a1 - a0) * (s + 1) / seg;
            DrawLineEx({c.x + r * std::cos(t0), c.y + r * std::sin(t0)},
                       {c.x + r * std::cos(t1), c.y + r * std::sin(t1)}, 1.0f, col);
        }
    }
}

double NowMs() {
    using namespace std::chrono;
    return duration<double, std::milli>(steady_clock::now().time_since_epoch()).count();
}

}  // namespace

// ---------------------------------------------------------------------------------------------

int main(int argc, char** argv) {
    const Args args = ParseArgs(argc, argv);
    if (args.sanity) return RunSanity(args);

    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT | FLAG_VSYNC_HINT);
    InitWindow(args.winW, args.winH, "Swarmalator Field");
    SetWindowMinSize(640, 400);
    SetExitKey(KEY_NULL);  // Esc only leaves fullscreen, like the browser
    {
        const int hz = GetMonitorRefreshRate(GetCurrentMonitor());
        SetTargetFPS(hz > 0 ? hz : 60);  // the reference advances once per requestAnimationFrame
    }

    UiInit();
    const HueLut lut;
    const Texture2D dotTex = UiDiscTexture();

    UiState ui;
    SimCPU sim(args.seed);
    if (args.shotPreset >= 0 && args.shotPreset < model::kNumPresets) {
        ui.P.J = model::kPresets[args.shotPreset].J;
        ui.P.K = model::kPresets[args.shotPreset].K;
    }
    ui.trails = args.shotTrails;
    double camX = 0, camY = 0;
    auto init = [&]() {
        sim.init((int)ui.P.N, ui.P.S);
        camX = 0; camY = 0;
    };
    init();

    RenderTexture2D canvas = {};
    int canvasW = 0, canvasH = 0;
    auto clearCanvas = [&]() { BeginTextureMode(canvas); ClearBackground(pal::bg); EndTextureMode(); };

    CursorInput cursor;
    float lastPX = 0, lastPY = 0;
    bool captured = false;   // pointer capture: a press on the canvas keeps the cursor active while dragging
    bool cursorHidden = false;
    HudValues hud;
    long frame = 0;

    while (!WindowShouldClose()) {
        // --- layout ---
        const int W = std::max(1, GetScreenWidth() - model::kPanelWidth);
        const int H = std::max(1, GetScreenHeight());
        if (W != canvasW || H != canvasH) {  // resize(): reallocate and clear
            if (canvas.id) UnloadRenderTexture(canvas);
            canvas = LoadRenderTexture(W, H);
            canvasW = W; canvasH = H;
            clearCanvas();
        }
        const double scale = std::min(W, H) / model::kScaleDivisor;

        // --- pointer ---
        const Vector2 mp = GetMousePosition();
        const bool overCanvas = IsCursorOnScreen() && mp.x >= 0 && mp.x < W && mp.y >= 0 && mp.y < H;
        if (overCanvas && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) captured = true;
        if (!IsMouseButtonDown(MOUSE_BUTTON_LEFT)) captured = false;
        cursor.active = overCanvas || captured;
        if (cursor.active) { lastPX = mp.x; lastPY = mp.y; }
        if (args.shotCursor) { cursor.active = true; lastPX = W * 0.5f + (float)(0.3 * scale); lastPY = H * 0.5f; }
        if (overCanvas != cursorHidden) {  // canvas { cursor: none }
            if (overCanvas) HideCursor(); else ShowCursor();
            cursorHidden = overCanvas;
        }

        // --- keyboard ---
        if (IsKeyPressed(KEY_SPACE)) ui.paused = !ui.paused;
        if (IsKeyPressed(KEY_R)) init();
        if (IsKeyPressed(KEY_T)) ui.trails = !ui.trails;
        if (IsKeyPressed(KEY_F11)) ToggleBorderlessWindowed();
        if (IsKeyPressed(KEY_ESCAPE) && IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE)) ToggleBorderlessWindowed();

        // --- camera follows the center of mass ---
        {
            double mx, my;
            sim.centerOfMass(mx, my);
            camX += (mx - camX) * model::kCamFollow;
            camY += (my - camY) * model::kCamFollow;
        }
        cursor.x = (lastPX - W / 2.0) / scale + camX;  // toWorld()
        cursor.y = (lastPY - H / 2.0) / scale + camY;

        // --- simulate ---
        if (!ui.paused) {
            const int want = std::max(1, (int)std::lround(model::kStepsPerSpeed * ui.P.V));
            const double t0 = NowMs();
            for (int k = 0; k < want; k++) {
                sim.step(model::kDt, ui.P.J, ui.P.K, ui.P.F, ui.P.R, cursor);
                if (NowMs() - t0 > model::kStepBudgetMs) break;
            }
        }

        // --- draw the canvas (trails fade instead of clearing) ---
        BeginTextureMode(canvas);
        if (ui.trails) {
            DrawRectangle(0, 0, W, H, Fade(pal::bg, model::kTrailFade));
        } else {
            ClearBackground(pal::bg);
        }
        {
            const int N = sim.N();
            const double rad = std::clamp(scale * model::kDotScale * std::sqrt(model::kDotRefN / N),
                                          model::kDotMinPx, model::kDotMaxPx);
            const auto& X = sim.x();
            const auto& Y = sim.y();
            const auto& TH = sim.theta();
            const Rectangle src = {0, 0, (float)dotTex.width, (float)dotTex.height};
            const float d = (float)(2 * rad);
            for (int i = 0; i < N; i++) {
                const double sx = W / 2.0 + (X[i] - camX) * scale, sy = H / 2.0 + (Y[i] - camY) * scale;
                if (sx < -10 || sy < -10 || sx > W + 10 || sy > H + 10) continue;
                DrawTexturePro(dotTex, src, {(float)(sx - rad), (float)(sy - rad), d, d}, {0, 0}, 0,
                               PhaseColor(lut, TH[i]));
            }
        }
        if (cursor.active) {
            const Vector2 c = {lastPX, lastPY};
            const float rr = (float)(ui.P.R * scale);
            DrawCircleGradient((int)c.x, (int)c.y, rr * model::kCursorGlowRadius, {143, 180, 255, 36},
                               {143, 180, 255, 0});
            DrawDashedCircle(c, rr, {143, 180, 255, 140});
            DrawCircleV(c, model::kCursorDotPx, pal::fg);
        }
        EndTextureMode();

        // --- compose the frame ---
        BeginDrawing();
        ClearBackground(pal::bg);
        // Opaque copy (the RT's alpha channel isn't meaningful after alpha-blended drawing)
        rlSetBlendFactors(RL_ONE, RL_ZERO, RL_FUNC_ADD);
        BeginBlendMode(BLEND_CUSTOM);
        DrawTextureRec(canvas.texture, {0, 0, (float)W, (float)-H}, {0, 0}, WHITE);
        EndBlendMode();

        if (++frame % model::kHudEveryFrames == 0) {
            const OrderParams o = sim.orderParams();
            hud = {true, o.Splus, o.Sminus, o.R};
        }
        UiHud({0, 0, (float)W, (float)H}, hud);

        const UiActions act = UiPanel({(float)W, 0, (float)model::kPanelWidth, (float)H}, ui);
        EndDrawing();

        if (!args.shot.empty() && frame == args.shotFrames) {
            // Not LoadImageFromScreen(): it scales by the DPI factor and over-reads on scaled displays.
            const int rw = GetRenderWidth(), rh = GetRenderHeight();
            Image img = {rlReadScreenPixels(rw, rh), rw, rh, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
            ExportImage(img, args.shot.c_str());
            UnloadImage(img);
            break;
        }

        // --- apply panel actions (the reference handles these as DOM events between frames) ---
        if (act.togglePause) ui.paused = !ui.paused;
        if (act.toggleTrails) ui.trails = !ui.trails;
        if (act.reinit || act.reset) init();
        else if (act.refreq) sim.setFreqs(ui.P.S);
    }

    if (canvas.id) UnloadRenderTexture(canvas);
    UiUnload();
    CloseWindow();
    return 0;
}
