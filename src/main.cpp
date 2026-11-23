// Swarmalator Field: native port of reference/swarmalator_reference.html.
// Physics runs on the GPU (sim_gpu, compute shaders); sim_cpu is the double-precision reference,
// used by --validate, --sanity and the --cpu fallback.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <random>
#include <string>
#include <vector>

#include "model.h"
#include "raylib.h"
#include "rlgl.h"
#include "sim_cpu.h"
#include "sim_gpu.h"
#include "history.h"
#include "embedded.h"
#include "ui.h"

namespace {

constexpr double kTau = 6.283185307179586476925286766559;

struct Args {
    bool sanity = false;
    int sanitySteps = 4000;
    bool validate = false;
    int validateSteps = 200;
    bool cpu = false;  // force the CPU simulation
    uint64_t seed = 0;
    bool seeded = false;
    // dev: render N frames, save a screenshot, exit
    std::string shot;
    int shotFrames = 300;
    int shotPreset = -1;
    bool shotCursor = false;
    bool shotTrails = false;
    int winW = 1280, winH = 800;
    bool sizeGiven = false;
    int n = 0;  // dev: initial N override (0 = default)
    double zoom = 1.0;  // dev: initial zoom
    float uiScale = 0;  // UI text/panel scale; 0 = follow the monitor's DPI scale
    int rewindFrames = 0;  // dev: act as if ← is held for the last K frames of --shot
    int screenshotAt = -1; // dev: act as if P is pressed at this frame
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
        else if (!std::strcmp(s, "--size")) { std::sscanf(next(), "%dx%d", &a.winW, &a.winH); a.sizeGiven = true; }
        else if (!std::strcmp(s, "--n")) a.n = std::atoi(next());
        else if (!std::strcmp(s, "--zoom")) a.zoom = std::atof(next());
        else if (!std::strcmp(s, "--ui-scale")) a.uiScale = (float)std::atof(next());
        else if (!std::strcmp(s, "--rewind-frames")) a.rewindFrames = std::atoi(next());
        else if (!std::strcmp(s, "--screenshot-at")) a.screenshotAt = std::atoi(next());
        else if (!std::strcmp(s, "--validate")) {
            a.validate = true;
            if (i + 1 < argc && argv[i + 1][0] != '-') a.validateSteps = std::atoi(next());
        }
        else if (!std::strcmp(s, "--cpu")) a.cpu = true;
        else if (!std::strcmp(s, "--help") || !std::strcmp(s, "-h")) {
            std::printf("usage: swarmalator [--cpu] [--seed S] [--sanity [steps]] [--validate [steps]]\n"
                        "  --cpu             use the CPU reference simulation instead of compute shaders\n"
                        "  --validate [steps] run CPU and GPU from the same state (default 200 steps), print max error\n"
                        "  --sanity [steps]  headless: run every preset at N=400 and check order parameters\n"
                        "  --seed S          RNG seed (default: random)\n"
                        "  --size WxH        initial window size (default 1280x800)\n"
                        "  --ui-scale S      text/panel scale (default: the monitor's DPI scale, e.g. 1.25)\n"
                        "dev: --shot file.png [--frames N] [--preset i] [--cursor] [--trails] [--n N] [--zoom Z] [--rewind-frames K] [--screenshot-at F]\n");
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
// --validate: CPU (double) vs GPU (float) from the same initial state (CLAUDE.md Phase 2)
// ---------------------------------------------------------------------------------------------
constexpr double kValidateTol = 1e-3;      // CLAUDE.md: expect < 1e-3 after 200 steps
constexpr double kOneStepTol = 1e-5;       // after 1 step only float rounding (~1e-7) separates them
constexpr double kFloatLimitedFactor = 10; // GPU error within 10x of the float-rounding baseline
constexpr double kReduceTol = 1e-4;        // reduce.comp float sums vs double (values are O(1))

struct MaxErr { double x = 0, th = 0; };

// Reference diagnostics (double) over a GPU state array, to check reduce.comp.
GpuStats StatsFromState(const std::vector<float>& s, int N) {
    GpuStats st;
    for (int i = 0; i < N; i++) { st.comX += s[4 * i]; st.comY += s[4 * i + 1]; }
    st.comX /= N; st.comY /= N;
    double pr = 0, pi = 0, mr = 0, mi = 0, sr = 0, si = 0;
    for (int i = 0; i < N; i++) {
        const double th = s[4 * i + 2];
        const double phi = std::atan2(s[4 * i + 1] - st.comY, s[4 * i] - st.comX);
        pr += std::cos(phi + th); pi += std::sin(phi + th);
        mr += std::cos(phi - th); mi += std::sin(phi - th);
        sr += std::cos(th); si += std::sin(th);
    }
    st.op.Splus = std::hypot(pr, pi) / N; st.op.Sminus = std::hypot(mr, mi) / N; st.op.R = std::hypot(sr, si) / N;
    return st;
}

// Max |Δx| (over x and y) and |Δθ| (mod 2π: the GPU wraps θ, the CPU reference doesn't)
MaxErr Compare(const std::vector<float>& g, const SimCPU& ref) {
    MaxErr e;
    for (int i = 0; i < ref.N(); i++) {
        e.x = std::max({e.x, std::fabs(g[4 * i] - ref.x()[i]), std::fabs(g[4 * i + 1] - ref.y()[i])});
        e.th = std::max(e.th, std::fabs(std::remainder(g[4 * i + 2] - ref.theta()[i], kTau)));
    }
    return e;
}

int RunValidate(const Args& args) {
    SetConfigFlags(FLAG_WINDOW_HIDDEN);
    InitWindow(64, 64, "swarmalator validate");
    SimGPU gpu;
    if (!gpu.Load()) {
        std::printf("validate: GPU simulation unavailable (needs OpenGL 4.3 and compiling shaders)\n");
        CloseWindow();
        return 2;
    }
    struct Case { const char* name; int N; double J, K, S; bool cursor; };
    std::vector<Case> cases;
    for (const auto& p : model::kPresets) cases.push_back({p.name, 400, p.J, p.K, 0.0, false});
    cases.push_back({"Phase wave, sigma=0.5", 400, 1.0, 0.0, 0.5, false});
    cases.push_back({"Phase wave + cursor", 400, 1.0, 0.0, 0.0, true});
    cases.push_back({"Active wave, N=1000", 1000, 1.0, -0.75, 0.0, false});
    cases.push_back({"Phase wave, N=3000", 3000, 1.0, 0.0, 0.0, false});  // 12 tiles, last one partial

    const model::Params def;
    const int steps = std::max(1, args.validateSteps);
    std::printf("validate: %d steps, dt=%.2f, seed=%llu, tolerance %.0e\n", steps, model::kDt,
                (unsigned long long)args.seed, kValidateTol);
    std::printf("GL: %s\n\n", GpuDescription());
    std::printf("columns: 1-step max error | max |dx|, |dth| after %d steps | same for the float32 baseline\n\n",
                steps);
    std::printf("%-24s %5s   %9s   %10s %10s   %10s %10s   %s\n", "case", "N", "1-step", "max|dx|",
                "max|dth|", "base|dx|", "base|dth|", "result");
    bool allOk = true, anyLimited = false;
    double reduceErr = 0;  // reduce.comp vs double reference over the same GPU state
    std::vector<float> g;
    for (size_t c = 0; c < cases.size(); c++) {
        const Case& k = cases[c];
        SimCPU cpu(args.seed + c);
        cpu.init(k.N, k.S);
        cpu.quantizeToFloat();  // identical starting state on both sides
        gpu.Upload(cpu);
        // Baseline: the same double sim, but rounded to float32 after every step. It shows how far
        // float rounding alone carries the trajectory away from the exact one.
        SimCPU base = cpu;
        CursorInput cur;
        if (k.cursor) { cur.active = true; cur.x = 0.3; cur.y = 0.2; }
        auto advance = [&](int n) {
            for (int s = 0; s < n; s++) {
                cpu.step(model::kDt, k.J, k.K, def.F, def.R, cur);
                base.step(model::kDt, k.J, k.K, def.F, def.R, cur);
                base.quantizeToFloat();
            }
            gpu.Step(n, model::kDt, k.J, k.K, def.F, def.R, cur);
            gpu.Readback(g);
        };
        advance(1);
        const MaxErr e1 = Compare(g, cpu);
        if (steps > 1) advance(steps - 1);
        const MaxErr e = Compare(g, cpu);
        MaxErr b;
        for (int i = 0; i < k.N; i++) {
            b.x = std::max({b.x, std::fabs(base.x()[i] - cpu.x()[i]), std::fabs(base.y()[i] - cpu.y()[i])});
            b.th = std::max(b.th, std::fabs(std::remainder(base.theta()[i] - cpu.theta()[i], kTau)));
        }
        {
            gpu.Reduce();
            gpu.Finish();
            GpuStats got;
            if (!gpu.Stats(got)) {
                reduceErr = 1e9;
            } else {
                const GpuStats want = StatsFromState(g, k.N);
                reduceErr = std::max({reduceErr, std::fabs(got.comX - want.comX), std::fabs(got.comY - want.comY),
                                      std::fabs(got.op.Splus - want.op.Splus),
                                      std::fabs(got.op.Sminus - want.op.Sminus), std::fabs(got.op.R - want.op.R)});
            }
        }
        const bool stepOk = e1.x < kOneStepTol && e1.th < kOneStepTol;
        const bool strict = e.x < kValidateTol && e.th < kValidateTol;
        const bool limited = !strict &&
                             e.x < std::max(kValidateTol, kFloatLimitedFactor * b.x) &&
                             e.th < std::max(kValidateTol, kFloatLimitedFactor * b.th);
        const bool ok = stepOk && (strict || limited);
        anyLimited = anyLimited || (ok && limited);
        std::printf("%-24s %5d   %9.1e   %10.3e %10.3e   %10.3e %10.3e   %s\n", k.name, k.N,
                    std::max(e1.x, e1.th), e.x, e.th, b.x, b.th,
                    !ok ? "FAIL" : strict ? "PASS" : "PASS*");
        allOk = allOk && ok;
    }
    // Split steps (large-N frame budget) must be bit-identical to whole-step dispatches.
    bool sliceOk = true;
    {
        SimCPU init(args.seed + 99);
        init.init(1000, 0.3);
        CursorInput cur;
        cur.active = true; cur.x = 0.1; cur.y = -0.2;
        std::vector<float> whole, sliced;
        gpu.Upload(init);
        gpu.Step(50, model::kDt, 1.0, -0.75, def.F, def.R, cur);
        gpu.Readback(whole);
        gpu.Upload(init);
        gpu.Step(50, model::kDt, 1.0, -0.75, def.F, def.R, cur, 300);  // 300: not a multiple of 256
        gpu.Readback(sliced);
        double maxDiff = 0;
        for (size_t i = 0; i < whole.size(); i++) maxDiff = std::max(maxDiff, (double)std::fabs(whole[i] - sliced[i]));
        sliceOk = maxDiff == 0.0;
        std::printf("\nsplit steps (300-row slices) vs whole steps, N=1000, 50 steps: max diff %.1e  %s\n", maxDiff,
                    sliceOk ? "PASS (bit-identical)" : "FAIL");
    }
    allOk = allOk && sliceOk;

    // Rewind snapshots: restore must be exact, and re-running from a restored state must
    // reproduce the original trajectory bit for bit (same state + params -> same result).
    bool rewindOk = true;
    {
        auto maxDiff = [](const std::vector<float>& a, const std::vector<float>& b) {
            double m = 0;
            for (size_t i = 0; i < a.size(); i++) m = std::max(m, (double)std::fabs(a[i] - b[i]));
            return m;
        };
        CursorInput cur;
        SimCPU init(args.seed + 7);
        init.init(1000, 0.2);
        gpu.Upload(init);
        std::vector<float> at10, at20, restored, rerun;
        for (int s = 0; s < 20; s++) {
            gpu.Step(1, model::kDt, 1.0, -0.5, def.F, def.R, cur);
            gpu.SaveSnapshot(s);
            if (s == 9) gpu.Readback(at10);
        }
        gpu.Readback(at20);
        gpu.LoadSnapshot(9);
        gpu.Readback(restored);
        gpu.Step(10, model::kDt, 1.0, -0.5, def.F, def.R, cur);
        gpu.Readback(rerun);
        const double dRestore = maxDiff(at10, restored), dRerun = maxDiff(at20, rerun);

        SimCPU big(args.seed + 8);  // N = 50,000: highest slot = largest copy offsets
        big.init(model::kNMaxGpu, 0.0);
        gpu.Upload(big);
        std::vector<float> b0, b1;
        gpu.Readback(b0);
        const int last = gpu.HistoryCapacity() - 1;
        gpu.SaveSnapshot(last);
        gpu.Step(1, model::kDt, 1.0, 0.0, def.F, def.R, cur);
        gpu.LoadSnapshot(last);
        gpu.Readback(b1);
        const double dBig = maxDiff(b0, b1);
        rewindOk = dRestore == 0 && dRerun == 0 && dBig == 0 && last > 0;
        std::printf("rewind: restore %.1e, re-run 10 steps %.1e, N=50,000 slot %d of %d %.1e  %s\n", dRestore, dRerun,
                    last, last + 1, dBig, rewindOk ? "PASS (bit-identical)" : "FAIL");
    }
    allOk = allOk && rewindOk;
    const bool reduceOk = reduceErr < kReduceTol;
    std::printf("reduce.comp vs double reference (COM, S+, S-, R), all cases: max error %.2e  %s\n", reduceErr,
                reduceOk ? "PASS" : "FAIL");
    allOk = allOk && reduceOk;
    if (anyLimited)
        std::printf("\nPASS* = above %.0e, but within %.0fx of the float32 baseline: the dynamics amplify\n"
                    "rounding (close encounters), not a model mismatch. The 1-step error is the model check.\n",
                    kValidateTol, kFloatLimitedFactor);
    std::printf("\n%s\n", allOk ? "GPU matches the CPU reference." : "GPU/CPU mismatch above tolerance.");
    gpu.Unload();  // GL objects must go before the context does
    CloseWindow();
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

constexpr double kToastSeconds = 2.5;

// Save the canvas (simulation view, no panel/HUD) as a PNG in screenshots/ next to the
// executable. Returns the path, or "" on failure.
std::string SaveCanvasScreenshot(const RenderTexture2D& canvas) {
    const std::string dir = std::string(GetApplicationDirectory()) + "screenshots";
    if (!DirectoryExists(dir.c_str())) MakeDirectory(dir.c_str());
    char stamp[32];
    const std::time_t now = std::time(nullptr);
    std::strftime(stamp, sizeof stamp, "%Y%m%d_%H%M%S", std::localtime(&now));
    std::string path = dir + "/swarmalator_" + stamp + ".png";
    for (int k = 2; FileExists(path.c_str()); k++) path = dir + "/swarmalator_" + stamp + "_" + std::to_string(k) + ".png";
    Image img = LoadImageFromTexture(canvas.texture);
    ImageFlipVertical(&img);                             // render textures are stored bottom-up
    ImageFormat(&img, PIXELFORMAT_UNCOMPRESSED_R8G8B8);  // RT alpha isn't meaningful: save opaque
    const bool ok = ExportImage(img, path.c_str());
    UnloadImage(img);
    return ok ? path : std::string();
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
    if (args.validate) return RunValidate(args);

    SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_MSAA_4X_HINT | FLAG_VSYNC_HINT);
    InitWindow(args.winW, args.winH, "Swarmalator Field");
    SetWindowMinSize(640, 400);
    SetExitKey(KEY_NULL);  // Esc only leaves fullscreen, like the browser
    {
        const int hz = GetMonitorRefreshRate(GetCurrentMonitor());
        SetTargetFPS(hz > 0 ? hz : 60);  // the reference advances once per requestAnimationFrame
    }

#if !defined(_WIN32)
    // Window icon (on Windows the .exe's GLFW_ICON resource already provides it)
    if (const EmbeddedFile* ic = FindEmbedded("assets/icon.png")) {
        Image icon = LoadImageFromMemory(".png", ic->data, (int)ic->size);
        SetWindowIcon(icon);
        UnloadImage(icon);
    }
#endif
    // Text and panel follow the monitor's DPI scale (125% -> 1.25), as a browser would for the
    // reference page; --ui-scale overrides it.
    auto wantUiScale = [&]() {
        const float s = args.uiScale > 0 ? args.uiScale : GetWindowScaleDPI().x;
        return std::clamp(s > 0 ? s : 1.0f, model::kUiScaleMin, model::kUiScaleMax);
    };
    UiInit(wantUiScale());
    if (!args.sizeGiven && UiScale() > 1.0f) {
        // Grow the default window with the UI so the panel fits as before; stay within 90% of the monitor.
        const int mon = GetCurrentMonitor();
        const int w = std::min((int)std::lround(args.winW * UiScale()), (int)(GetMonitorWidth(mon) * 0.9));
        const int h = std::min((int)std::lround(args.winH * UiScale()), (int)(GetMonitorHeight(mon) * 0.9));
        SetWindowSize(w, h);
        SetWindowPosition((GetMonitorWidth(mon) - w) / 2, (GetMonitorHeight(mon) - h) / 2);
    }
    TraceLog(LOG_INFO, "UI: scale %.2f", UiScale());
    const HueLut lut;
    const Texture2D dotTex = UiDiscTexture();

    // GPU simulation unless --cpu or compute shaders are unavailable (then the CPU reference runs).
    SimGPU gpu;
    const bool useGpu = !args.cpu && gpu.Load();
    TraceLog(LOG_INFO, "SIM: %s simulation", useGpu ? "GPU (compute shader)" : "CPU (reference)");

    UiState ui;
    ui.nMax = useGpu ? model::kNMaxGpu : model::kNMaxCpu;
    // Named parameter sets (addition, user request), kept next to the executable like screenshots/
    const std::string savedPath = std::string(GetApplicationDirectory()) + "saved_params.txt";
    ui.saved = LoadSavedParams(savedPath);
    TraceLog(LOG_INFO, "SAVED: %d parameter sets from %s", (int)ui.saved.size(), savedPath.c_str());
    SimCPU sim(args.seed);  // CPU reference: the simulation in --cpu mode, the RNG/initializer otherwise
    if (args.shotPreset >= 0 && args.shotPreset < model::kNumPresets) {
        ui.P.J = model::kPresets[args.shotPreset].J;
        ui.P.K = model::kPresets[args.shotPreset].K;
        ui.P.S = model::kPresetSigma;
    }
    ui.trails = args.shotTrails;
    if (args.n > 0) ui.P.N = std::clamp(args.n, model::kNMin, ui.nMax);
    double camX = 0, camY = 0;

    // --- rewind history (addition to the reference): one snapshot per frame that advanced ---
    HistoryRing hist;
    std::vector<double> cpuHist;  // CPU-mode snapshot storage (GPU mode keeps them on the GPU)
    long long simSteps = 0;       // steps since the last (re)initialization
    int histPos = 0;              // 0 = live, k = showing the k-th newest snapshot
    bool scrubbing = false;       // History slider held (from the panel, last frame)
    auto saveSnapshot = [&]() {
        const int slot = hist.Push(simSteps);
        if (slot < 0) return;
        if (useGpu) gpu.SaveSnapshot(slot);
        else sim.getState(&cpuHist[(size_t)slot * 4 * sim.N()]);
    };
    auto loadSnapshot = [&](int k) {
        const int slot = hist.SlotBack(k);
        if (useGpu) gpu.LoadSnapshot(slot);
        else sim.setState(&cpuHist[(size_t)slot * 4 * sim.N()]);
    };
    // Start a fresh history holding just the current state.
    auto resetHistory = [&]() {
        int cap;
        if (useGpu) {
            cap = gpu.HistoryCapacity();
        } else {
            cap = (int)std::min<long long>(model::kHistoryMaxSnapshots, model::kHistoryBytes / (32ll * sim.N()));
            const size_t need = (size_t)cap * 4 * sim.N();
            if (cpuHist.size() != need) cpuHist.assign(need, 0.0);
        }
        hist.Reset(cap);
        simSteps = 0;
        histPos = 0;
        saveSnapshot();
    };

    auto init = [&]() {
        sim.init((int)ui.P.N, ui.P.S);
        if (useGpu) gpu.Upload(sim);
        camX = 0; camY = 0;
        resetHistory();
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
    bool screenshotPending = false;
    std::string toast;      // short status message over the canvas (e.g. screenshot saved)
    double toastUntil = 0;
    double zoom = std::clamp(args.zoom, model::kZoomMin, model::kZoomMax);  // view zoom, about the canvas center
    long frame = 0;
    GpuStats gpuStats;  // COM + order parameters from reduce.comp, 1–2 frames old
    int lastSteps = 0;
    double cpuStepMs = 0;
    long perfSteps = 0, perfFrames = 0;  // HUD performance window (since the last HUD refresh)
    double perfT0 = GetTime();
    double shotT0 = 0;

    while (!WindowShouldClose()) {
        // --- layout ---
        UiSetScale(wantUiScale());  // e.g. the window moved to a monitor with another DPI setting
        const int panelW = UiPanelWidth();
        const int W = std::max(1, GetScreenWidth() - panelW);
        const int H = std::max(1, GetScreenHeight());
        if (W != canvasW || H != canvasH) {  // resize(): reallocate and clear
            if (canvas.id) UnloadRenderTexture(canvas);
            canvas = LoadRenderTexture(W, H);
            canvasW = W; canvasH = H;
            clearCanvas();
        }
        // Shortcuts are off while a text box (saved-parameter name) has keyboard focus.
        const bool keys = !UiTextEditing();
        // --- zoom: mouse wheel over the canvas, +/- keys, 0 resets ---
        {
            const Vector2 m = GetMousePosition();
            double notches = 0;
            if (IsCursorOnScreen() && m.x >= 0 && m.x < W && m.y >= 0 && m.y < H) notches += GetMouseWheelMove();
            if (keys && (IsKeyPressed(KEY_EQUAL) || IsKeyPressed(KEY_KP_ADD))) notches += 1;
            if (keys && (IsKeyPressed(KEY_MINUS) || IsKeyPressed(KEY_KP_SUBTRACT))) notches -= 1;
            if (notches != 0) zoom = std::clamp(zoom * std::pow(model::kZoomStep, notches), model::kZoomMin, model::kZoomMax);
            if (keys && (IsKeyPressed(KEY_ZERO) || IsKeyPressed(KEY_KP_0))) zoom = 1.0;
        }
        const double scale = std::min(W, H) / model::kScaleDivisor * zoom;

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
        if (keys && IsKeyPressed(KEY_SPACE)) ui.paused = !ui.paused;
        // Reset / trails moved off R / T (the reference's keys) to make room for the K and σ keys
        if (keys && IsKeyPressed(KEY_BACKSPACE)) init();
        if (keys && IsKeyPressed(KEY_G)) ui.trails = !ui.trails;
        if ((keys && IsKeyPressed(KEY_P)) || frame == args.screenshotAt) screenshotPending = true;  // captured below, without the cursor
        // Parameter stepping, one slider step per press, repeating while held:
        // Q/W J+/−, E/R K+/−, T/Y σ+/−
        bool keySigma = false;
        {
            auto pressed = [keys](int key) { return keys && (IsKeyPressed(key) || IsKeyPressedRepeat(key)); };
            UiStepParam(ui.P, 'J', (pressed(KEY_Q) ? 1 : 0) - (pressed(KEY_W) ? 1 : 0));
            UiStepParam(ui.P, 'K', (pressed(KEY_E) ? 1 : 0) - (pressed(KEY_R) ? 1 : 0));
            keySigma = UiStepParam(ui.P, 'S', (pressed(KEY_T) ? 1 : 0) - (pressed(KEY_Y) ? 1 : 0));
        }
        if (IsKeyPressed(KEY_F11)) ToggleBorderlessWindowed();
        if (keys && IsKeyPressed(KEY_ESCAPE) && IsWindowState(FLAG_BORDERLESS_WINDOWED_MODE)) ToggleBorderlessWindowed();

        // --- rewind: hold ← / → to move through the history (Shift ×4), or drag the History slider ---
        const bool rewindKey = (keys && IsKeyDown(KEY_LEFT)) ||
                               (!args.shot.empty() && args.rewindFrames > 0 &&
                                frame >= args.shotFrames - args.rewindFrames - 1);
        const bool forwardKey = keys && IsKeyDown(KEY_RIGHT);
        const bool reviewing = rewindKey || forwardKey || scrubbing;  // the sim holds still meanwhile
        {
            const int rate = (IsKeyDown(KEY_LEFT_SHIFT) || IsKeyDown(KEY_RIGHT_SHIFT)) ? model::kRewindFastFactor : 1;
            int pos = histPos;
            if (rewindKey) pos = std::min(pos + rate, hist.Count() - 1);
            if (forwardKey) pos = std::max(pos - rate, 0);
            if (pos != histPos) { histPos = pos; loadSnapshot(histPos); }
        }

        // --- camera follows the center of mass ---
        {
            double mx = camX, my = camY;
            if (!useGpu) sim.centerOfMass(mx, my);
            else if (gpu.Stats(gpuStats)) { mx = gpuStats.comX; my = gpuStats.comY; }
            camX += (mx - camX) * model::kCamFollow;
            camY += (my - camY) * model::kCamFollow;
        }
        cursor.x = (lastPX - W / 2.0) / scale + camX;  // toWorld()
        cursor.y = (lastPY - H / 2.0) / scale + camY;

        // --- simulate ---
        if (!ui.paused && !reviewing) {
            if (histPos > 0) {  // resuming from an earlier point: its old future is discarded
                hist.DropNewest(histPos);
                simSteps = hist.StepBack(0);
                histPos = 0;
            }
            const int want = std::max(1, (int)std::lround(model::kStepsPerSpeed * ui.P.V));
            if (useGpu) {
                // The reference's 12 ms compute budget, measured with GPU timer queries. At large N
                // that buys less than one step per frame; the step is then split across frames
                // (adaptive substeps) so the frame rate holds while the simulation slows down.
                lastSteps = gpu.Advance(want, model::kStepBudgetMs, model::kDt, ui.P.J, ui.P.K, ui.P.F,
                                        ui.P.R, cursor);
            } else {
                const double t0 = NowMs();
                lastSteps = 0;
                for (int k = 0; k < want; k++) {
                    sim.step(model::kDt, ui.P.J, ui.P.K, ui.P.F, ui.P.R, cursor);
                    lastSteps++;
                    if (NowMs() - t0 > model::kStepBudgetMs) break;
                }
                cpuStepMs = (NowMs() - t0) / lastSteps;
            }
            perfSteps += lastSteps;
            if (lastSteps > 0) {
                simSteps += lastSteps;
                saveSnapshot();
            }
        }
        if (useGpu) gpu.Reduce();  // COM + order parameters of this frame's state, read back later

        // --- draw the canvas (trails fade instead of clearing) ---
        BeginTextureMode(canvas);
        if (ui.trails) {
            DrawRectangle(0, 0, W, H, Fade(pal::bg, model::kTrailFade));
        } else {
            ClearBackground(pal::bg);
        }
        {
            const int N = useGpu ? gpu.N() : sim.N();
            const double rad = std::clamp(scale * model::kDotScale * std::sqrt(model::kDotRefN / N),
                                          model::DotMinPx(N), model::kDotMaxPx);
            if (useGpu) {
                gpu.Draw(camX, camY, scale, W, H, rad);  // straight from the state SSBO
            } else {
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
        }
        if (cursor.active && !screenshotPending) {
            const Vector2 c = {lastPX, lastPY};
            const float rr = (float)(ui.P.R * scale);
            DrawCircleGradient((int)c.x, (int)c.y, rr * model::kCursorGlowRadius, {143, 180, 255, 36},
                               {143, 180, 255, 0});
            DrawDashedCircle(c, rr, {143, 180, 255, 140});
            DrawCircleV(c, model::kCursorDotPx, pal::fg);
        }
        EndTextureMode();
        if (screenshotPending) {
            screenshotPending = false;
            const std::string path = SaveCanvasScreenshot(canvas);
            // relative to the executable's folder; the full path is in the log
            toast = path.empty() ? "Screenshot failed" : std::string("Saved screenshots/") + GetFileName(path.c_str());
            if (!path.empty()) TraceLog(LOG_INFO, "SCREENSHOT: %s", path.c_str());
            toastUntil = GetTime() + kToastSeconds;
        }

        // --- compose the frame ---
        BeginDrawing();
        ClearBackground(pal::bg);
        // Opaque copy (the RT's alpha channel isn't meaningful after alpha-blended drawing)
        rlSetBlendFactors(RL_ONE, RL_ZERO, RL_FUNC_ADD);
        BeginBlendMode(BLEND_CUSTOM);
        DrawTextureRec(canvas.texture, {0, 0, (float)W, (float)-H}, {0, 0}, WHITE);
        EndBlendMode();

        if (frame == 0) shotT0 = GetTime();
        perfFrames++;
        if (++frame % model::kHudEveryFrames == 0) {
            if (!useGpu) {
                const OrderParams o = sim.orderParams();
                hud.valid = true; hud.Splus = o.Splus; hud.Sminus = o.Sminus; hud.R = o.R;
            } else if (gpu.Stats(gpuStats)) {
                hud.valid = true;
                hud.Splus = gpuStats.op.Splus; hud.Sminus = gpuStats.op.Sminus; hud.R = gpuStats.op.R;
            }
            const double now = GetTime();
            hud.fps = perfFrames / std::max(1e-6, now - perfT0);
            hud.stepsPerFrame = (double)perfSteps / std::max(1L, perfFrames);
            hud.stepMs = useGpu ? gpu.StepMs() : cpuStepMs;
            hud.gpu = useGpu;
            perfSteps = 0; perfFrames = 0; perfT0 = now;
        }
        hud.zoom = zoom;
        if (GetTime() < toastUntil) UiToast({0, 0, (float)W, (float)H}, toast.c_str());
        UiHud({0, 0, (float)W, (float)H}, hud);

        ui.histCount = hist.Count();
        ui.histPos = histPos;
        ui.histBack = hist.Count() > 0 ? (hist.StepBack(0) - hist.StepBack(histPos)) * model::kDt : 0.0;
        const UiActions act = UiPanel({(float)W, 0, (float)panelW, (float)H}, ui);
        EndDrawing();

        if (!args.shot.empty() && frame == args.shotFrames) {
            const double secs = GetTime() - shotT0;
            TraceLog(LOG_INFO, "PERF: N=%d, %ld frames in %.2fs = %.1f FPS, GPU step %.3f ms, last frame %d steps",
                     useGpu ? gpu.N() : sim.N(), frame - 1, secs, (frame - 1) / secs, useGpu ? gpu.StepMs() : 0.0,
                     lastSteps);
            // Not LoadImageFromScreen(): it scales by the DPI factor and over-reads on scaled displays.
            const int rw = GetRenderWidth(), rh = GetRenderHeight();
            Image img = {rlReadScreenPixels(rw, rh), rw, rh, 1, PIXELFORMAT_UNCOMPRESSED_R8G8B8A8};
            ExportImage(img, args.shot.c_str());
            UnloadImage(img);
            break;
        }

        // --- apply panel actions (the reference handles these as DOM events between frames) ---
        if (act.savedChanged && !WriteSavedParams(savedPath, ui.saved)) {
            TraceLog(LOG_WARNING, "SAVED: could not write %s", savedPath.c_str());
            toast = "Could not write saved_params.txt";
            toastUntil = GetTime() + kToastSeconds;
        } else if (!act.savedMsg.empty()) {
            toast = act.savedMsg;
            toastUntil = GetTime() + kToastSeconds;
        }
        if (act.togglePause) ui.paused = !ui.paused;
        if (act.toggleTrails) ui.trails = !ui.trails;
        if (act.reinit || act.reset) {
            init();
        } else if (act.refreq || keySigma) {
            sim.setFreqs(ui.P.S);  // draws new ω (and, in CPU mode, applies it)
            if (useGpu) gpu.SetOmega(sim.omega());
            // Snapshots carry ω, so restoring across a σ change would bring the old ω back: restart.
            resetHistory();
        }
        scrubbing = act.scrubbing;
        if (act.scrubTo >= 0 && !(act.reinit || act.reset || act.refreq || keySigma)) {
            const int pos = std::clamp(act.scrubTo, 0, std::max(0, hist.Count() - 1));
            if (pos != histPos) { histPos = pos; loadSnapshot(histPos); }
        }
    }

    if (canvas.id) UnloadRenderTexture(canvas);
    gpu.Unload();  // GL objects must go before the context does (the destructor runs too late)
    UiUnload();
    CloseWindow();
    return 0;
}
