// Swarmalator Field: native port of reference/swarmalator_reference.html.
// Physics runs on the GPU (sim_gpu, compute shaders); sim_cpu is the double-precision reference,
// used by --validate, --sanity and the --cpu fallback.
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <random>
#include <string>
#include <thread>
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
    // --sweep-K: headless K sweep (angular momentum and order parameters vs K)
    bool sweep = false;
    double sweepFrom = 0.0, sweepTo = -1.0, sweepStep = 0.05;
    double sweepJ = 1.0;
    int sweepSteps = 4000;
    bool sweepAdiabatic = false;  // carry the state from one K to the next instead of re-initializing
    bool sweepGrid = false;       // --sweep-J given: sweep a (J, K) grid
    double sweepJFrom = -1.0, sweepJTo = 1.0, sweepJStep = 0.1;
    double eta = 0.0;             // phase noise: initial GUI value and the sweep's
    double torque = 0.0;          // torque drive τ: initial GUI value and the sweep's
    double dt = model::kDt;       // time step: initial GUI value and the sweep's
    double v0 = 0.0;              // self-propulsion speed: initial GUI value and the sweep's
    model::SpeciesCouplings sp;   // two species (--species f --Jm a,b,c,d --Km a,b,c,d): GUI start and sweeps
    double fracB = model::kSpeciesFracDefault;
    double omega0 = 0.0;          // mean natural frequency: initial GUI value and the sweep's
    bool phasePlot = false;       // dev: start with the (φ, θ) inset on
    bool strip = false;           // dev: start with the strip chart on
    int colorMode = 0, plotType = 0;  // dev: --color 0|1|2, --plot 0|1|2
    double sigma = -1;            // dev: --sigma S (after the preset)
    std::string ramp;             // dev: --ramp P:FROM:TO:RATE starts a parameter ramp (P = K, J or tau)
    bool frameOn = false;         // --corotate: start in the co-rotating frame
    std::string csv;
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
        else if (!std::strcmp(s, "--sweep-K")) {
            a.sweep = true;
            if (i + 1 < argc && (argv[i + 1][0] != '-' || std::isdigit((unsigned char)argv[i + 1][1]) ||
                                 argv[i + 1][1] == '.')) {
                const char* r = next();
                double f, t, d;
                const int got = std::sscanf(r, "%lf:%lf:%lf", &f, &t, &d);
                if (got >= 2) { a.sweepFrom = f; a.sweepTo = t; }
                if (got == 3) a.sweepStep = std::fabs(d);
                if (got < 2) { std::fprintf(stderr, "--sweep-K: expected FROM:TO[:STEP], got '%s'\n", r); std::exit(2); }
            }
        }
        else if (!std::strcmp(s, "--J")) a.sweepJ = std::atof(next());
        else if (!std::strcmp(s, "--sweep-J")) {
            a.sweep = true;
            a.sweepGrid = true;
            const char* r = next();
            double f, t, d;
            const int got = std::sscanf(r, "%lf:%lf:%lf", &f, &t, &d);
            if (got < 2) { std::fprintf(stderr, "--sweep-J: expected FROM:TO[:STEP], got '%s'\n", r); std::exit(2); }
            a.sweepJFrom = f; a.sweepJTo = t;
            if (got == 3) a.sweepJStep = std::fabs(d);
        }
        else if (!std::strcmp(s, "--eta")) a.eta = std::clamp(std::atof(next()), 0.0, model::kEtaMax);
        else if (!std::strcmp(s, "--v0")) a.v0 = std::clamp(std::atof(next()), -model::kV0Max, model::kV0Max);
        else if (!std::strcmp(s, "--omega0"))
            a.omega0 = std::clamp(std::atof(next()), -model::kOmega0Max, model::kOmega0Max);
        else if (!std::strcmp(s, "--species")) { a.sp.on = true; a.fracB = std::clamp(std::atof(next()), 0.0, 1.0); }
        else if (!std::strcmp(s, "--Jm") || !std::strcmp(s, "--Km")) {
            double* m = s[2] == 'J' ? a.sp.J : a.sp.K;
            const char* v = next();
            if (std::sscanf(v, "%lf,%lf,%lf,%lf", &m[0], &m[1], &m[2], &m[3]) != 4) {
                std::fprintf(stderr, "%s: expected AA,AB,BA,BB (row = receiver), got '%s'\n", s, v);
                std::exit(2);
            }
        }
        else if (!std::strcmp(s, "--dt")) a.dt = std::clamp(std::atof(next()), model::kDtMin, model::kDtMax);
        else if (!std::strcmp(s, "--torque"))
            a.torque = std::clamp(std::atof(next()), -model::kTorqueMax, model::kTorqueMax);
        else if (!std::strcmp(s, "--phase-plot")) a.phasePlot = true;
        else if (!std::strcmp(s, "--strip")) a.strip = true;
        else if (!std::strcmp(s, "--color")) a.colorMode = std::clamp(std::atoi(next()), 0, 2);
        else if (!std::strcmp(s, "--plot")) { a.plotType = std::clamp(std::atoi(next()), 0, 2); a.phasePlot = true; }
        else if (!std::strcmp(s, "--sigma")) a.sigma = std::clamp(std::atof(next()), 0.0, 2.0);
        else if (!std::strcmp(s, "--ramp")) a.ramp = next();
        else if (!std::strcmp(s, "--corotate")) a.frameOn = true;
        else if (!std::strcmp(s, "--steps")) a.sweepSteps = std::atoi(next());
        else if (!std::strcmp(s, "--adiabatic")) a.sweepAdiabatic = true;
        else if (!std::strcmp(s, "--csv")) a.csv = next();
        else if (!std::strcmp(s, "--help") || !std::strcmp(s, "-h")) {
            std::printf("usage: swarmalator [--cpu] [--seed S] [--sanity [steps]] [--validate [steps]]\n"
                        "  --cpu             use the CPU reference simulation instead of compute shaders\n"
                        "  --validate [steps] run CPU and GPU from the same state (default 200 steps), print max error\n"
                        "  --sanity [steps]  headless: run every preset at N=400 and check order parameters\n"
                        "  --sweep-K [FROM:TO[:STEP]]  headless K sweep (default 0:-1:0.05) printing S+, S-, R,\n"
                        "                    L_abs and L/L_abs, averaged over the last 20%%. Options: --J J (default 1),\n"
                        "                    --n N (default 400), --steps S per K (default 4000), --adiabatic (carry\n"
                        "                    the state over from the previous K), --csv file\n"
                        "  --sweep-J FROM:TO[:STEP]  with or without --sweep-K: sweep the (J, K) grid instead\n"
                        "  --eta E           phase noise (0 = the reference model): GUI start value, and the sweeps'\n"
                        "  --dt D            time step (default 0.05, the reference's): GUI start value, and the sweeps'\n"
                        "                    (sweep --steps count at dt 0.05; they scale to keep the same model time)\n"
                        "  --v0 V            self-propulsion along each particle's phase (chiral particles)\n"
                        "  --omega0 W        mean natural frequency (matters only with --v0); --sigma S sets the spread\n"
                        "                    (both: GUI start values, and the sweeps')\n"
                        "  --species F       two species, fraction F of B; --Jm AA,AB,BA,BB and --Km ... set the pair\n"
                        "                    couplings (row = receiver: AB = A feels B). GUI start values, and the sweeps'\n"
                        "  --torque T        torque drive about the COM (0 = the reference model): GUI start value, and the sweeps'\n"
                        "  --seed S          RNG seed (default: random)\n"
                        "  --size WxH        initial window size (default 1280x800)\n"
                        "  --ui-scale S      text/panel scale (default: the monitor's DPI scale, e.g. 1.25)\n"
                        "dev: --shot file.png [--frames N] [--preset i] [--cursor] [--trails] [--n N] [--zoom Z] [--rewind-frames K] [--screenshot-at F] [--phase-plot] [--plot T] [--color C] [--sigma S] [--strip] [--corotate] [--ramp P:FROM:TO:RATE]\n");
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
    std::printf("%-16s %6s %6s   %6s %6s %6s   %9s %9s   %s\n", "preset", "J", "K", "S+", "S-", "R", "L_abs",
                "L/L_abs", "check");
    bool allOk = true;
    for (int p = 0; p < model::kNumPresets; p++) {
        const auto& pr = model::kPresets[p];
        SimCPU sim(args.seed + p);
        sim.init(N, 0.0);
        OrderParams acc;
        double accLabs = 0, accLnet = 0;
        int samples = 0;
        const CursorInput noCursor;
        for (int s = 0; s < steps; s++) {
            sim.step(model::kDt, pr.J, pr.K, def.F, def.R, noCursor);
            if (s >= steps - avgOver && (s % 10 == 0)) {
                const OrderParams o = sim.orderParams();
                acc.Splus += o.Splus; acc.Sminus += o.Sminus; acc.R += o.R;
                const RotationStats r = sim.rotation();
                accLabs += r.Labs; accLnet += r.Lnet;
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
        std::printf("%-16s %6.2f %6.2f   %6.3f %6.3f %6.3f   %9.2e %9.0e   %-22s %s\n", pr.name, pr.J, pr.K,
                    acc.Splus, acc.Sminus, acc.R, accLabs / samples, accLabs > 0 ? accLnet / accLabs : 0.0,
                    check.c_str(), check[0] == '(' ? "" : ok ? "PASS" : "FAIL");
        allOk = allOk && ok;
    }
    std::printf("\n%s\n", allOk ? "All sanity checks passed." : "Some sanity checks FAILED.");
    return allOk ? 0 : 1;
}

// ---------------------------------------------------------------------------------------------
// --sweep-K: order parameters and angular momentum against K (addition, user request)
// ---------------------------------------------------------------------------------------------
struct SweepRow {
    double J = 0, K = 0;
    OrderParams op;            // averaged
    double Labs = 0, Lnet = 0; // averaged (see RotationStats)
    double maxNetRatio = 0;    // max |Lnet| / Labs over the samples: the L = 0 identity, numerically
};

// Run one (J, K) for `steps` steps from the sim's current state, averaging over the last 20%
// (sampled every 10 steps, like --sanity).
SweepRow SweepOne(SimCPU& sim, double J, double K, double eta, double torque, double dt, double v0, int steps) {
    const model::Params def;
    const CursorInput noCursor;
    const int avgOver = std::max(1, steps / 5);
    SweepRow row;
    row.J = J;
    row.K = K;
    int samples = 0;
    for (int s = 0; s < steps; s++) {
        sim.step(dt, J, K, def.F, def.R, noCursor, eta, torque, v0);
        if (s >= steps - avgOver && (s % 10 == 0 || s == steps - 1)) {
            const OrderParams o = sim.orderParams();
            const RotationStats r = sim.rotation();
            row.op.Splus += o.Splus; row.op.Sminus += o.Sminus; row.op.R += o.R;
            row.Labs += r.Labs; row.Lnet += r.Lnet;
            if (r.Labs > 0) row.maxNetRatio = std::max(row.maxNetRatio, std::fabs(r.Lnet) / r.Labs);
            samples++;
        }
    }
    row.op.Splus /= samples; row.op.Sminus /= samples; row.op.R /= samples;
    row.Labs /= samples; row.Lnet /= samples;
    return row;
}

// FROM, FROM ± STEP, ... up to TO (inclusive, within rounding)
std::vector<double> SweepValues(double from, double to, double step) {
    step = std::max(1e-6, std::fabs(step));
    const double dir = to >= from ? 1.0 : -1.0;
    std::vector<double> v;
    for (int k = 0;; k++) {
        const double x = from + dir * step * k;
        if (dir * (x - to) > 1e-9) break;
        v.push_back(std::fabs(x) < 1e-12 ? 0.0 : x);
    }
    return v;
}

int RunSweep(const Args& args) {
    const model::Params def;
    const int N = args.n > 0 ? std::clamp(args.n, model::kNMin, model::kNMaxGpu) : (int)def.N;
    // --steps counts steps at the reference dt; a different dt keeps the same model time
    const int steps = std::max(10, (int)std::lround(args.sweepSteps * model::kDt / args.dt));
    const std::vector<double> Ks = SweepValues(args.sweepFrom, args.sweepTo, args.sweepStep);
    const std::vector<double> Js = args.sweepGrid ? SweepValues(args.sweepJFrom, args.sweepJTo, args.sweepJStep)
                                                  : std::vector<double>{args.sweepJ};
    // Row-major: J outer, K inner. An adiabatic sweep walks K at each J from a fresh start.
    std::vector<SweepRow> rows(Js.size() * Ks.size());

    if (args.sweepGrid)
        std::printf("(J, K) sweep: J %g..%g (%zu values), K %g..%g (%zu values)", Js.front(), Js.back(), Js.size(),
                    Ks.front(), Ks.back(), Ks.size());
    else
        std::printf("K sweep: J=%.3f", args.sweepJ);
    std::printf(", N=%d, sigma=%g, omega0=%g, v0=%g, eta=%g, torque=%g, dt=%g, %d steps per point (t=%.0f), seed=%llu, %s\n", N, args.sigma > 0 ? args.sigma : 0.0,
                args.omega0, args.v0, args.eta, args.torque, args.dt, steps, steps * args.dt, (unsigned long long)args.seed,
                args.sweepAdiabatic ? "adiabatic (state carried from the previous K)"
                                    : "fresh start per point (same initial state)");
    std::printf("Averages over the last %d steps. L_abs = mean |l_i|, l_i = (x_i - COM) x (v_i - mean v);\n"
                "max|L|/L_abs is the largest net angular momentum seen, relative to L_abs (expect ~0).\n\n",
                std::max(1, steps / 5));

    // Work items: one point each, or one whole K walk per J when adiabatic.
    const size_t items = args.sweepAdiabatic ? Js.size() : rows.size();
    const size_t total = rows.size();
    const auto t0 = std::chrono::steady_clock::now();
    std::atomic<size_t> next{0}, done{0};
    auto worker = [&]() {
        for (size_t it; (it = next++) < items;) {
            if (args.sweepAdiabatic) {
                SimCPU sim(args.seed);
                sim.init(N, args.sigma > 0 ? args.sigma : 0.0, args.omega0);
                sim.setSpecies(args.fracB);
                sim.setCouplings(args.sp);
                for (size_t k = 0; k < Ks.size(); k++) {
                    rows[it * Ks.size() + k] = SweepOne(sim, Js[it], Ks[k], args.eta, args.torque, args.dt, args.v0, steps);
                    std::fprintf(stderr, "\r%zu / %zu", ++done, total);
                }
            } else {
                SimCPU sim(args.seed);  // the same initial state for every point
                sim.init(N, args.sigma > 0 ? args.sigma : 0.0, args.omega0);
                sim.setSpecies(args.fracB);
                sim.setCouplings(args.sp);
                rows[it] = SweepOne(sim, Js[it / Ks.size()], Ks[it % Ks.size()], args.eta, args.torque, args.dt, args.v0, steps);
                std::fprintf(stderr, "\r%zu / %zu", ++done, total);
            }
        }
    };
    const unsigned nThreads = std::max(1u, std::min<unsigned>(std::thread::hardware_concurrency(), (unsigned)items));
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < nThreads; t++) pool.emplace_back(worker);
    for (auto& t : pool) t.join();
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    std::fprintf(stderr, "\r%*s\r", 24, "");

    std::printf("%7s %7s   %6s %6s %6s   %10s %10s %12s\n", "J", "K", "S+", "S-", "R", "L_abs", "L_net",
                "max|L|/L_abs");
    for (const SweepRow& r : rows)
        std::printf("%7.3f %7.3f   %6.3f %6.3f %6.3f   %10.3e %10.2e %12.1e\n", r.J, r.K, r.op.Splus, r.op.Sminus,
                    r.op.R, r.Labs, r.Lnet, r.maxNetRatio);
    std::printf("\n%zu points in %.1f s\n", rows.size(), secs);

    if (!args.csv.empty()) {
        FILE* f = std::fopen(args.csv.c_str(), "w");
        if (!f) {
            std::fprintf(stderr, "could not write %s\n", args.csv.c_str());
            return 1;
        }
        std::fprintf(f, "J,K,N,eta,steps,Splus,Sminus,R,L_abs,L_net,max_net_ratio\n");
        for (const SweepRow& r : rows)
            std::fprintf(f, "%.6f,%.6f,%d,%.6g,%d,%.6f,%.6f,%.6f,%.6e,%.6e,%.6e\n", r.J, r.K, N, args.eta, steps,
                         r.op.Splus, r.op.Sminus, r.op.R, r.Labs, r.Lnet, r.maxNetRatio);
        std::fclose(f);
        std::printf("wrote %s\n", args.csv.c_str());
    }
    return 0;
}

// ---------------------------------------------------------------------------------------------
// --validate: CPU (double) vs GPU (float) from the same initial state (CLAUDE.md Phase 2)
// ---------------------------------------------------------------------------------------------
constexpr double kValidateTol = 1e-3;      // CLAUDE.md: expect < 1e-3 after 200 steps
constexpr double kOneStepTol = 1e-5;       // after 1 step only float rounding (~1e-7) separates them
constexpr double kFloatLimitedFactor = 10; // GPU error within 10x of the float-rounding baseline
constexpr double kReduceTol = 1e-4;        // reduce.comp float sums vs double (values are O(1))
constexpr double kRotTol = 1e-3;           // angular momentum, relative to L_abs (float sums of O(1) terms)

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
    double rotErr = 0;     // reduce.comp angular momentum vs the CPU's, after 1 step from the same state
    double rotNet = 0;     // max |L_net| / L_abs on the GPU without the cursor (the L = 0 identity)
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
        {
            gpu.Reduce();
            gpu.Finish();
            GpuStats got;
            const RotationStats want = cpu.rotation();
            if (!gpu.Stats(got) || !got.rot.valid || want.Labs <= 0) {
                rotErr = 1e9;
            } else {
                rotErr = std::max({rotErr, std::fabs(got.rot.Labs - want.Labs) / want.Labs,
                                   std::fabs(got.rot.Lnet - want.Lnet) / want.Labs,
                                   std::fabs(got.rot.I - want.I) / want.I});
                if (!k.cursor) rotNet = std::max(rotNet, std::fabs(got.rot.Lnet) / got.rot.Labs);
            }
        }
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
        gpu.SetPhaseNoise(0.05);  // the noise must not depend on how a step is sliced
        gpu.SetTorque(0.3);       // nor the vortex center (the COM summed inside each slice's invocations)
        gpu.SetPropulsion(0.2);   // nor self-propulsion
        gpu.Upload(init);
        gpu.Step(50, model::kDt, 1.0, -0.75, def.F, def.R, cur);
        gpu.Readback(whole);
        gpu.Upload(init);
        gpu.Step(50, model::kDt, 1.0, -0.75, def.F, def.R, cur, 300);  // 300: not a multiple of 256
        gpu.Readback(sliced);
        gpu.SetPhaseNoise(0.0);
        gpu.SetTorque(0.0);
        gpu.SetPropulsion(0.0);
        double maxDiff = 0;
        for (size_t i = 0; i < whole.size(); i++) maxDiff = std::max(maxDiff, (double)std::fabs(whole[i] - sliced[i]));
        sliceOk = maxDiff == 0.0;
        std::printf("\nsplit steps (300-row slices) vs whole steps, N=1000, 50 steps, eta=0.05, torque=0.3, v0=0.2: max diff %.1e  %s\n", maxDiff,
                    sliceOk ? "PASS (bit-identical)" : "FAIL");
    }
    allOk = allOk && sliceOk;

    // Phase noise: with K = 0 and ω = 0 each phase is pure Brownian motion, so after time t the
    // displacements have mean 0 and variance η²·t (positions don't feed back into θ when K = 0).
    bool noiseOk = true;
    {
        const double eta = 0.1;
        const int nSteps = 200, Nn = 20000;
        const double t = nSteps * model::kDt;
        SimCPU init(args.seed + 11);
        init.init(Nn, 0.0);
        init.quantizeToFloat();
        gpu.Upload(init);
        std::vector<float> a, b;
        gpu.Readback(a);
        gpu.SetPhaseNoise(eta);
        gpu.Step(nSteps, model::kDt, 1.0, 0.0, def.F, def.R, CursorInput{});
        gpu.SetPhaseNoise(0.0);
        gpu.Readback(b);
        double m = 0, v = 0;
        for (int i = 0; i < Nn; i++) {
            const double d = std::remainder((double)b[4 * i + 2] - a[4 * i + 2], kTau);
            m += d; v += d * d;
        }
        m /= Nn;
        v = v / Nn - m * m;
        const double want = eta * eta * t;
        // sampling error of the variance ≈ want·sqrt(2/N) ≈ 1%; of the mean ≈ sqrt(want/N)
        noiseOk = std::fabs(v / want - 1) < 0.05 && std::fabs(m) < 5 * std::sqrt(want / Nn);
        std::printf("phase noise eta=%.2f, K=0, N=%d, t=%.0f: var %.4f (expect %.4f), mean %+.1e  %s\n", eta, Nn, t, v,
                    want, m, noiseOk ? "PASS" : "FAIL");
    }
    allOk = allOk && noiseOk;

    // Torque drive: one step CPU vs GPU from the same float state, and the net angular momentum,
    // which the pair terms leave at exactly 0, so L = τ·mean(r²/(r² + c²)) about the start COM.
    bool torqueOk = true;
    {
        const double tq = 0.5;
        SimCPU cpu(args.seed + 21);
        cpu.init(2000, 0.0);
        cpu.quantizeToFloat();
        gpu.Upload(cpu);
        double cx, cy;
        cpu.centerOfMass(cx, cy);
        double want = 0;
        const double c2 = model::kTorqueCore * model::kTorqueCore;
        for (int i = 0; i < cpu.N(); i++) {
            const double dx = cpu.x()[i] - cx, dy = cpu.y()[i] - cy, r2 = dx * dx + dy * dy;
            want += tq * r2 / (r2 + c2);
        }
        want /= cpu.N();
        cpu.step(model::kDt, 1.0, -0.75, def.F, def.R, CursorInput{}, 0.0, tq);
        gpu.SetTorque(tq);
        gpu.Step(1, model::kDt, 1.0, -0.75, def.F, def.R, CursorInput{});
        gpu.SetTorque(0.0);
        std::vector<float> g;
        gpu.Readback(g);
        const MaxErr e = Compare(g, cpu);
        gpu.Reduce();
        gpu.Finish();
        GpuStats got;
        const RotationStats rc = cpu.rotation();
        const bool haveStats = gpu.Stats(got) && got.rot.valid;
        const double errCpu = std::fabs(rc.Lnet - want) / want;
        const double errGpu = haveStats ? std::fabs(got.rot.Lnet - want) / want : 1e9;
        torqueOk = e.x < kOneStepTol && e.th < kOneStepTol && errCpu < 1e-9 && errGpu < 1e-3;
        std::printf("torque=%.1f, N=2000, 1 step: max err %.1e; L_net CPU %.6f GPU %.6f (expect %.6f)  %s\n", tq,
                    std::max(e.x, e.th), rc.Lnet, haveStats ? got.rot.Lnet : 0.0, want, torqueOk ? "PASS" : "FAIL");
    }
    allOk = allOk && torqueOk;

    // Time step: one step at a non-reference dt, CPU vs GPU from the same float state.
    bool dtOk = true;
    {
        const double dt = 0.02;
        SimCPU cpu(args.seed + 31);
        cpu.init(1000, 0.3);
        cpu.quantizeToFloat();
        gpu.Upload(cpu);
        cpu.step(dt, 1.0, -0.5, def.F, def.R, CursorInput{});
        gpu.Step(1, dt, 1.0, -0.5, def.F, def.R, CursorInput{});
        std::vector<float> g;
        gpu.Readback(g);
        const MaxErr e = Compare(g, cpu);
        dtOk = e.x < kOneStepTol && e.th < kOneStepTol;
        std::printf("dt=%.2f, N=1000, 1 step: max err %.1e  %s\n", dt, std::max(e.x, e.th), dtOk ? "PASS" : "FAIL");
    }
    allOk = allOk && dtOk;

    // Smoothed effective frequency θ̇ (aux.y) and its reduction: GPU vs CPU after a few steps, σ > 0.
    bool freqOk = true;
    {
        const int nSteps = 5;
        const double sigma = 0.5, tol = model::kLockTolFrac * sigma;
        SimCPU cpu(args.seed + 41);
        cpu.init(2000, sigma);
        cpu.quantizeToFloat();
        gpu.Upload(cpu);
        for (int k = 0; k < nSteps; k++) cpu.step(model::kDt, 0.1, 1.0, def.F, def.R, CursorInput{});
        gpu.Step(nSteps, model::kDt, 0.1, 1.0, def.F, def.R, CursorInput{});
        std::vector<float> aux;
        gpu.ReadbackAux(aux);
        double maxErr = 0;
        for (int i = 0; i < cpu.N(); i++) maxErr = std::max(maxErr, std::fabs(aux[4 * i + 1] - cpu.rate()[i]));
        gpu.Reduce(tol);
        gpu.Finish();
        GpuStats got;
        const FreqStats want = cpu.freqStats(tol);
        const bool have = gpu.Stats(got);
        const double meanErr = have ? std::fabs(got.freq.mean - want.mean) : 1e9;
        const double lockErr = have ? std::fabs(got.freq.locked - want.locked) : 1e9;
        freqOk = maxErr < kOneStepTol && meanErr < kOneStepTol && lockErr <= 3.0 / cpu.N();  // boundary cases may flip
        std::printf("effective frequency, sigma=0.5, K=1, %d steps: max |dθ̇| %.1e, mean %.1e, locked %.4f vs %.4f  %s\n",
                    nSteps, maxErr, meanErr, have ? got.freq.locked : 0.0, want.locked, freqOk ? "PASS" : "FAIL");
    }
    allOk = allOk && freqOk;

    // Chiral particles: one step with v0 and ω0 + σ spread, CPU vs GPU; and one free particle (CPU), which must
    // swim a circle of diameter 2·v0/|ω| (forward Euler grows the radius by O((ω dt)²) per step: ~0.1% here).
    bool chiralOk = true;
    {
        const double v0 = 0.4, w0 = 0.3;
        SimCPU cpu(args.seed + 51);
        cpu.init(1000, 0.5, w0);
        cpu.quantizeToFloat();
        gpu.Upload(cpu);
        cpu.step(model::kDt, 1.0, -0.5, def.F, def.R, CursorInput{}, 0.0, 0.0, v0);
        gpu.SetPropulsion(v0);
        gpu.Step(1, model::kDt, 1.0, -0.5, def.F, def.R, CursorInput{});
        gpu.SetPropulsion(0.0);
        std::vector<float> g;
        gpu.Readback(g);
        const MaxErr e = Compare(g, cpu);

        SimCPU one(args.seed + 52);
        one.init(1, 0.0, 0.5);  // ω = 0.5: period 4π
        const int period = (int)std::lround(kTau / 0.5 / model::kDt);
        double xmin = 1e9, xmax = -1e9;
        for (int k = 0; k < period; k++) {
            one.step(model::kDt, 1.0, 0.0, def.F, def.R, CursorInput{}, 0.0, 0.0, 0.3);
            xmin = std::min(xmin, one.x()[0]); xmax = std::max(xmax, one.x()[0]);
        }
        const double want = 2 * 0.3 / 0.5;
        const double circleErr = std::fabs((xmax - xmin) / want - 1);
        chiralOk = e.x < kOneStepTol && e.th < kOneStepTol && circleErr < 0.01;
        std::printf("chiral v0=%.1f, omega0=%.1f, sigma=0.5, 1 step: max err %.1e; free particle circle diameter %.4f "
                    "(expect %.4f)  %s\n", v0, w0, std::max(e.x, e.th), xmax - xmin, want, chiralOk ? "PASS" : "FAIL");
    }
    allOk = allOk && chiralOk;

    // Two species. (a) Equal matrices = the one-species model: CPU species-on vs species-off (double rounding
    // only), GPU species-on vs CPU species-off (1 step). (b) Non-reciprocal couplings: 1 step GPU vs CPU, and split
    // steps bit-identical. (c) Species stats from reduce.comp vs the CPU.
    bool speciesOk = true;
    {
        const double J = 1.0, K = -0.5;
        model::SpeciesCouplings eq;
        eq.on = true;
        for (int k = 0; k < 4; k++) { eq.J[k] = J; eq.K[k] = K; }
        model::SpeciesCouplings nr;
        nr.on = true;
        const double nrJ[4] = {1.0, 0.5, -0.5, 1.0}, nrK[4] = {0.3, -0.4, 0.2, -0.1};
        for (int k = 0; k < 4; k++) { nr.J[k] = nrJ[k]; nr.K[k] = nrK[k]; }

        SimCPU init(args.seed + 61);
        init.init(1000, 0.2);
        init.setSpecies(0.4);
        init.quantizeToFloat();
        SimCPU off = init, on = init;
        off.step(model::kDt, J, K, def.F, def.R, CursorInput{});
        on.setCouplings(eq);
        on.step(model::kDt, J, K, def.F, def.R, CursorInput{});
        double cpuEq = 0;
        for (int i = 0; i < 1000; i++)
            cpuEq = std::max({cpuEq, std::fabs(on.x()[i] - off.x()[i]), std::fabs(on.theta()[i] - off.theta()[i])});
        std::vector<float> g;
        gpu.Upload(init);
        gpu.SetCouplings(eq);
        gpu.Step(1, model::kDt, J, K, def.F, def.R, CursorInput{});
        gpu.Readback(g);
        const MaxErr eEq = Compare(g, off);

        SimCPU cnr = init;
        cnr.setCouplings(nr);
        cnr.step(model::kDt, J, K, def.F, def.R, CursorInput{});
        gpu.Upload(init);
        gpu.SetCouplings(nr);
        gpu.Step(1, model::kDt, J, K, def.F, def.R, CursorInput{});
        gpu.Readback(g);
        const MaxErr eNr = Compare(g, cnr);
        gpu.Reduce();
        gpu.Finish();
        GpuStats got;
        const SpeciesStats want = cnr.speciesStats();
        const bool have = gpu.Stats(got) && got.species.valid;
        const double statErr = have ? std::max({std::fabs(got.species.fracB - want.fracB), std::fabs(got.species.RA - want.RA),
                                                std::fabs(got.species.RB - want.RB)})
                                    : 1e9;

        std::vector<float> whole, sliced;
        gpu.Upload(init);
        gpu.Step(30, model::kDt, J, K, def.F, def.R, CursorInput{});
        gpu.Readback(whole);
        gpu.Upload(init);
        gpu.Step(30, model::kDt, J, K, def.F, def.R, CursorInput{}, 300);
        gpu.Readback(sliced);
        double sliceDiff = 0;
        for (size_t i = 0; i < whole.size(); i++) sliceDiff = std::max(sliceDiff, (double)std::fabs(whole[i] - sliced[i]));
        gpu.SetCouplings(model::SpeciesCouplings{});

        speciesOk = cpuEq < 1e-12 && eEq.x < kOneStepTol && eEq.th < kOneStepTol && eNr.x < kOneStepTol &&
                    eNr.th < kOneStepTol && statErr < 1e-5 && sliceDiff == 0.0;
        std::printf("two species, N=1000, fB=0.4: equal matrices vs one species CPU %.1e, GPU %.1e; non-reciprocal "
                    "1 step %.1e, stats %.1e, split steps %.1e  %s\n", cpuEq, std::max(eEq.x, eEq.th),
                    std::max(eNr.x, eNr.th), statErr, sliceDiff, speciesOk ? "PASS" : "FAIL");
    }
    allOk = allOk && speciesOk;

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
    const bool rotOk = rotErr < kRotTol && rotNet < kRotTol;
    std::printf("angular momentum after 1 step, GPU vs CPU (L relative to L_abs, and I): max error %.1e; "
                "GPU |L|/L_abs without cursor: max %.1e  %s\n", rotErr, rotNet, rotOk ? "PASS" : "FAIL");
    allOk = allOk && rotOk;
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

// Diverging blue–gray–red for f in [−1, 1] (same as points.vert diverging())
Color DivergingColor(double f) {
    f = std::clamp(f, -1.0, 1.0);
    const Color mid = {0x8a, 0x90, 0xa6, 255}, blue = {0x33, 0x8c, 0xed, 255}, red = {0xeb, 0x62, 0x63, 255};
    const Color e = f < 0 ? blue : red;
    const double t = std::fabs(f);
    auto lerp = [t](unsigned char a, unsigned char b) { return (unsigned char)std::lround(a + (b - a) * t); };
    return {lerp(mid.r, e.r), lerp(mid.g, e.g), lerp(mid.b, e.b), 255};
}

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

// Ramp record as CSV in ramps/ next to the executable; returns the path, or "" on failure / nothing to save.
std::string SaveRampCsv(const std::vector<RampSample>& log, const RampState& r, const model::Params& P, int N) {
    if (log.empty()) return std::string();
    const std::string dir = std::string(GetApplicationDirectory()) + "ramps";
    if (!DirectoryExists(dir.c_str())) MakeDirectory(dir.c_str());
    char stamp[32];
    const std::time_t now = std::time(nullptr);
    std::strftime(stamp, sizeof stamp, "%Y%m%d_%H%M%S", std::localtime(&now));
    const char* pn = r.param == 0 ? "K" : r.param == 1 ? "J" : "tau";
    std::string path = dir + "/ramp_" + pn + "_" + stamp + ".csv";
    for (int k = 2; FileExists(path.c_str()); k++) path = dir + "/ramp_" + pn + "_" + stamp + "_" + std::to_string(k) + ".csv";
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return std::string();
    std::fprintf(f, "# ramp of %s: %g -> %g -> %g at %g per unit time; J=%g K=%g sigma=%g eta=%g tau=%g dt=%g N=%d\n",
                 pn, r.from, r.to, r.from, r.rate, P.J, P.K, P.S, P.EtaEff(), P.TorqueEff(), P.DtEff(), N);
    std::fprintf(f, "t,%s,leg,Splus,Sminus,R,L_abs,Omega\n", pn);
    for (const RampSample& s : log)
        std::fprintf(f, "%.4f,%.6f,%s,%.6f,%.6f,%.6f,%.6e,%.6e\n", s.t, s.value, s.leg == 0 ? "out" : "back", s.Sp, s.Sm,
                     s.R, s.Labs, s.Om);
    const bool ok = std::fclose(f) == 0;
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
    if (args.sweep) return RunSweep(args);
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
    if (args.sigma >= 0) ui.P.S = args.sigma;
    ui.trails = args.shotTrails;
    ui.P.eta = args.eta;
    ui.P.etaOn = args.eta > 0;
    ui.P.torque = args.torque;
    ui.P.torqueOn = args.torque != 0;
    ui.P.dt = args.dt;
    ui.P.v0 = args.v0;
    ui.P.v0On = args.v0 != 0;
    ui.P.omega0 = args.omega0;
    ui.P.omega0On = args.omega0 != 0;
    ui.P.sp = args.sp;
    ui.P.fracB = args.fracB;
    ui.P.dtOn = args.dt != model::kDt;
    ui.phasePlot = args.phasePlot;
    ui.strip = args.strip;
    ui.colorMode = args.colorMode;
    ui.plotType = args.plotType;
    if (!args.ramp.empty()) {
        char pn[8] = "";
        double f, t, r;
        if (std::sscanf(args.ramp.c_str(), "%7[^:]:%lf:%lf:%lf", pn, &f, &t, &r) == 4) {
            ui.ramp.param = !std::strcmp(pn, "J") ? 1 : !std::strcmp(pn, "tau") ? 2 : 0;
            ui.ramp.from = f; ui.ramp.to = t;
            ui.ramp.rate = std::clamp(r, model::kRampRateMin, model::kRampRateMax);
            ui.ramp.startReq = true;
        }
    }
    ui.frameOn = args.frameOn;
    if (args.n > 0) ui.P.N = std::clamp(args.n, model::kNMin, ui.nMax);
    double camX = 0, camY = 0;
    // Co-rotating frame (view only): angle α of the live state, integrated from the measured Ω = L / I
    // in model time (frozen while paused). Each snapshot keeps its α, so rewinding shows it as it was.
    double frameAngle = 0;
    double appliedOmega0 = 0;       // ω0 the current ω were drawn / shifted with
    double appliedFracB = -1;       // fraction of B the current species labels were made with
    double plotRMax = 2.0;          // radius axis of the |x − COM| vs ω plot (smoothed)
    std::vector<double> histAngle;  // α per history slot
    std::vector<double> histTime;   // model time per history slot (dt can change mid-run)
    double simTime = 0;             // model time since the last (re)initialization
    std::vector<StripSample> strip; // strip-chart samples, oldest first (window: model::kStripWindow)
    std::vector<RampSample> rampLog;  // parameter-ramp record (kept across re-inits until cleared / restarted)
    double omegaNow = 0;            // swarm's mean angular velocity, last measured
    bool omegaValid = false;

    // --- rewind history (addition to the reference): one snapshot per frame that advanced ---
    HistoryRing hist;
    std::vector<double> cpuHist;  // CPU-mode snapshot storage (GPU mode keeps them on the GPU)
    long long simSteps = 0;       // steps since the last (re)initialization
    int histPos = 0;              // 0 = live, k = showing the k-th newest snapshot
    bool scrubbing = false;       // History slider held (from the panel, last frame)
    auto saveSnapshot = [&]() {
        const int slot = hist.Push(simSteps);
        if (slot < 0) return;
        histAngle[slot] = frameAngle;
        histTime[slot] = simTime;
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
        histAngle.assign(cap, 0.0);
        histTime.assign(cap, 0.0);
        simTime = 0;
        strip.clear();
        simSteps = 0;
        histPos = 0;
        saveSnapshot();
    };

    auto init = [&]() {
        sim.init((int)ui.P.N, ui.P.S, ui.P.Omega0Eff());
        appliedOmega0 = ui.P.Omega0Eff();
        sim.setSpecies(ui.P.fracB);  // labels exist either way; they only matter with two species on
        appliedFracB = ui.P.fracB;
        if (useGpu) gpu.Upload(sim);
        camX = 0; camY = 0;
        frameAngle = 0;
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
    bool gpuStatsSeen = false;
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
        // Pointer; not on the canvas while over the Menu button or its open dropdown
        const Vector2 mp = GetMousePosition();
        const bool overPopover = CheckCollisionPointRec(mp, UiMenuRect());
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
            const Vector2 m = mp;
            double notches = 0;
            if (IsCursorOnScreen() && !overPopover && m.x >= 0 && m.x < W && m.y >= 0 && m.y < H)
                notches += GetMouseWheelMove();
            if (keys && (IsKeyPressed(KEY_EQUAL) || IsKeyPressed(KEY_KP_ADD))) notches += 1;
            if (keys && (IsKeyPressed(KEY_MINUS) || IsKeyPressed(KEY_KP_SUBTRACT))) notches -= 1;
            if (notches != 0) zoom = std::clamp(zoom * std::pow(model::kZoomStep, notches), model::kZoomMin, model::kZoomMax);
            if (keys && (IsKeyPressed(KEY_ZERO) || IsKeyPressed(KEY_KP_0))) zoom = 1.0;
        }
        const double scale = std::min(W, H) / model::kScaleDivisor * zoom;

        // --- pointer ---
        const bool overCanvas = IsCursorOnScreen() && !overPopover && mp.x >= 0 && mp.x < W && mp.y >= 0 && mp.y < H;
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
        if (keys && IsKeyPressed(KEY_V)) ui.phasePlot = !ui.phasePlot;  // (φ, θ) inset
        if (keys && IsKeyPressed(KEY_C)) ui.strip = !ui.strip;          // order-parameter strip chart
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
            else if (gpu.Stats(gpuStats)) { mx = gpuStats.comX; my = gpuStats.comY; gpuStatsSeen = true; }
            camX += (mx - camX) * model::kCamFollow;
            camY += (my - camY) * model::kCamFollow;
            const RotationStats rs = useGpu ? gpuStats.rot : sim.rotation();
            omegaValid = rs.valid && rs.I > 0;
            omegaNow = omegaValid ? rs.Omega() : 0.0;
        }
        // Angle of the rotating frame for the state on screen: a rewound snapshot is Ω·(time back) earlier.
        auto viewAngle = [&]() {
            if (!ui.frameOn) return 0.0;
            return histPos > 0 ? histAngle[hist.SlotBack(histPos)] : frameAngle;
        };
        {  // toWorld(), turned back by the frame angle
            const double a = viewAngle(), ca = std::cos(a), sa = std::sin(a);
            const double dx = (lastPX - W / 2.0) / scale, dy = (lastPY - H / 2.0) / scale;
            cursor.x = camX + ca * dx - sa * dy;
            cursor.y = camY + sa * dx + ca * dy;
        }

        // --- parameter ramp requests (the ramp itself advances with the simulation below) ---
        auto setRampParam = [&]() {
            RampState& rp = ui.ramp;
            if (rp.param == 0) ui.P.K = rp.value;
            else if (rp.param == 1) ui.P.J = rp.value;
            else { ui.P.torque = rp.value; ui.P.torqueOn = true; }
            UiIncludeInRanges(ui.P);
        };
        if (ui.ramp.startReq) {
            ui.ramp.startReq = false;
            if (ui.ramp.from != ui.ramp.to) {
                ui.ramp.running = true;
                ui.ramp.leg = 0;
                ui.ramp.value = ui.ramp.from;
                rampLog.clear();
                setRampParam();
            }
        }
        if (ui.ramp.stopReq) { ui.ramp.stopReq = false; ui.ramp.running = false; }
        if (ui.ramp.clearReq) { ui.ramp.clearReq = false; ui.ramp.running = false; rampLog.clear(); }
        if (ui.ramp.saveReq) {
            ui.ramp.saveReq = false;
            const std::string path = SaveRampCsv(rampLog, ui.ramp, ui.P, useGpu ? gpu.N() : sim.N());
            toast = rampLog.empty() ? "Nothing to save: run a ramp first"
                    : path.empty()  ? "Could not write the ramp CSV"
                                    : std::string("Saved ramps/") + GetFileName(path.c_str());
            if (!path.empty()) TraceLog(LOG_INFO, "RAMP: %s", path.c_str());
            toastUntil = GetTime() + kToastSeconds;
        }

        // Mean natural frequency ω0 changed: shift every ω, keeping the draws. Snapshots carry ω, so the
        // history restarts (as for σ).
        if (ui.P.Omega0Eff() != appliedOmega0) {
            sim.shiftFreqs(ui.P.Omega0Eff() - appliedOmega0);
            appliedOmega0 = ui.P.Omega0Eff();
            if (useGpu) gpu.SetOmega(sim.omega());
            resetHistory();
        }

        // Two species: relabel when the fraction changes (labels are not in snapshots: no history restart)
        if (ui.P.fracB != appliedFracB) {
            sim.setSpecies(ui.P.fracB);
            appliedFracB = ui.P.fracB;
            if (useGpu) gpu.SetSpecies(sim.species());
        }
        sim.setCouplings(ui.P.sp);
        if (useGpu) { gpu.SetCouplings(ui.P.sp); gpu.SetRings(ui.P.sp.on); }

        // --- simulate ---
        if (!ui.paused && !reviewing) {
            if (histPos > 0) {  // resuming from an earlier point: its old future is discarded
                frameAngle = viewAngle();
                simTime = histTime[hist.SlotBack(histPos)];
                while (!strip.empty() && strip.back().t > simTime) strip.pop_back();  // that future is gone
                hist.DropNewest(histPos);
                simSteps = hist.StepBack(0);
                histPos = 0;
            }
            // Same model time per frame as the reference (5·Speed steps of 0.05) at any dt
            const double dt = ui.P.DtEff();
            const int want = std::max(1, (int)std::lround(model::kStepsPerSpeed * ui.P.V * model::kDt / dt));
            if (useGpu) {
                // The reference's 12 ms compute budget, measured with GPU timer queries. At large N
                // that buys less than one step per frame; the step is then split across frames
                // (adaptive substeps) so the frame rate holds while the simulation slows down.
                gpu.SetPhaseNoise(ui.P.EtaEff());
                gpu.SetTorque(ui.P.TorqueEff());
                gpu.SetPropulsion(ui.P.V0Eff());
                lastSteps = gpu.Advance(want, model::kStepBudgetMs, dt, ui.P.J, ui.P.K, ui.P.F,
                                        ui.P.R, cursor);
            } else {
                const double t0 = NowMs();
                lastSteps = 0;
                for (int k = 0; k < want; k++) {
                    sim.step(dt, ui.P.J, ui.P.K, ui.P.F, ui.P.R, cursor, ui.P.EtaEff(), ui.P.TorqueEff(), ui.P.V0Eff());
                    lastSteps++;
                    if (NowMs() - t0 > model::kStepBudgetMs) break;
                }
                cpuStepMs = (NowMs() - t0) / lastSteps;
            }
            perfSteps += lastSteps;
            if (ui.frameOn) frameAngle = std::remainder(frameAngle + omegaNow * dt * lastSteps, kTau);
            simTime += dt * lastSteps;
            if (lastSteps > 0) {
                simSteps += lastSteps;
                saveSnapshot();
                // Strip chart sample (GPU stats are 1–2 frames old: a fraction of a time unit)
                OrderParams o;
                bool ok = true;
                if (!useGpu) o = sim.orderParams();
                else { ok = gpuStatsSeen; o = gpuStats.op; }
                if (ok) strip.push_back({simTime, (float)o.Splus, (float)o.Sminus, (float)o.R, (float)omegaNow});
                // Parameter ramp: advance the value by rate·(model time stepped), record, turn at `to`, stop at `from`
                RampState& rp = ui.ramp;
                if (rp.running) {
                    if (ok) {
                        const RotationStats rs = useGpu ? gpuStats.rot : sim.rotation();
                        rampLog.push_back({simTime, rp.value, rp.leg, (float)o.Splus, (float)o.Sminus, (float)o.R,
                                           (float)rs.Labs, (float)omegaNow});
                    }
                    const double target = rp.leg == 0 ? rp.to : rp.from;
                    const double dir = target >= rp.value ? 1.0 : -1.0;
                    rp.value += dir * rp.rate * dt * lastSteps;
                    if (dir * (rp.value - target) >= 0) {
                        rp.value = target;
                        if (rp.leg == 0) rp.leg = 1;
                        else rp.running = false;
                    }
                    setRampParam();
                }
                while (!strip.empty() && strip.front().t < simTime - model::kStripWindow) strip.erase(strip.begin());
            }
        }
        if (!ui.frameOn) frameAngle = 0;  // switching the frame on starts from the lab orientation
        // Look: dot colors and frequency-plot axes. Frequency axes span mean ω ± max(3σ, 0.1); the radius axis
        // follows 2.5·sqrt(I) (I = mean |x − COM|², smoothed).
        const double lockTol = model::kLockTolFrac * std::max(ui.P.S, 1e-9);
        double freqCenter = 0;
        for (double w : sim.omega()) freqCenter += w;
        freqCenter /= std::max(1, sim.N());
        const double freqScale = std::max(3 * ui.P.S, 0.1);
        {
            const RotationStats rs = useGpu ? gpuStats.rot : sim.rotation();
            if (rs.valid && rs.I > 0) plotRMax += (2.5 * std::sqrt(rs.I) - plotRMax) * 0.05;
        }
        if (useGpu) {
            gpu.SetLook(ui.colorMode, freqCenter, freqScale, ui.plotType, plotRMax);
            gpu.Reduce(lockTol);  // COM + order parameters of this frame's state, read back later
        }
        auto dotColor = [&](int i) {
            if (ui.colorMode == 1) return DivergingColor((sim.omega()[i] - freqCenter) / freqScale);
            if (ui.colorMode == 2) return DivergingColor((sim.rate()[i] - freqCenter) / freqScale);
            return PhaseColor(lut, sim.theta()[i]);
        };
        const double frameA = viewAngle();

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
                gpu.Draw(camX, camY, scale, W, H, rad, frameA);  // straight from the state SSBO
            } else {
                const auto& X = sim.x();
                const auto& Y = sim.y();
                const Rectangle src = {0, 0, (float)dotTex.width, (float)dotTex.height};
                const float d = (float)(2 * rad);
                const double fc = std::cos(frameA), fs = std::sin(frameA);  // rotate by −α
                for (int i = 0; i < N; i++) {
                    const double dx = X[i] - camX, dy = Y[i] - camY;
                    const double sx = W / 2.0 + (fc * dx + fs * dy) * scale, sy = H / 2.0 + (-fs * dx + fc * dy) * scale;
                    if (sx < -10 || sy < -10 || sx > W + 10 || sy > H + 10) continue;
                    DrawTexturePro(dotTex, src, {(float)(sx - rad), (float)(sy - rad), d, d}, {0, 0}, 0,
                                   dotColor(i));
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

        // (φ, θ) phase plot inset (addition, user request): on screen, not in the canvas or screenshots
        if (ui.phasePlot) {
            const Rectangle pr = UiPhasePlotFrame({0, 0, (float)W, (float)H}, ui.plotType, freqCenter, freqScale, plotRMax);
            const double dotR = UiPx(model::kPhasePlotDotPx);
            if (useGpu) {
                const double cx = gpuStats.comX, cy = gpuStats.comY;  // reduce.comp, 1–2 frames old
                gpu.DrawPhasePlot(cx, cy, pr.x, pr.y, pr.width, pr.height, GetScreenWidth(), GetScreenHeight(), dotR,
                                  frameA);
            } else {
                double cx, cy;
                sim.centerOfMass(cx, cy);
                const Rectangle src = {0, 0, (float)dotTex.width, (float)dotTex.height};
                const float d = (float)(2 * dotR);
                for (int i = 0; i < sim.N(); i++) {
                    double fx, fy;  // 0..1, y up (as points.vert)
                    if (ui.plotType == 1) {
                        fx = (sim.omega()[i] - freqCenter) / (2 * freqScale) + 0.5;
                        fy = (sim.rate()[i] - freqCenter) / (2 * freqScale) + 0.5;
                    } else if (ui.plotType == 2) {
                        fx = (sim.omega()[i] - freqCenter) / (2 * freqScale) + 0.5;
                        fy = std::hypot(sim.x()[i] - cx, sim.y()[i] - cy) / plotRMax;
                    } else {
                        double phi = std::fmod(std::atan2(sim.y()[i] - cy, sim.x()[i] - cx) - frameA, kTau);
                        if (phi < 0) phi += kTau;
                        double th = std::fmod(sim.theta()[i], kTau);
                        if (th < 0) th += kTau;
                        fx = phi / kTau;
                        fy = th / kTau;
                    }
                    if (fx < 0 || fx > 1 || fy < 0 || fy > 1) continue;
                    const float px = pr.x + (float)fx * pr.width;
                    const float py = pr.y + (float)(1 - fy) * pr.height;
                    DrawTexturePro(dotTex, src, {px - (float)dotR, py - (float)dotR, d, d}, {0, 0}, 0, dotColor(i));
                }
            }
        }

        if (frame == 0) shotT0 = GetTime();
        perfFrames++;
        if (++frame % model::kHudEveryFrames == 0) {
            if (!useGpu) {
                const OrderParams o = sim.orderParams();
                hud.valid = true; hud.Splus = o.Splus; hud.Sminus = o.Sminus; hud.R = o.R;
                const RotationStats rs = sim.rotation();
                hud.rotValid = rs.valid; hud.Labs = rs.Labs; hud.Lnet = rs.Lnet;
                hud.locked = sim.freqStats(lockTol).locked;
                const SpeciesStats ss = sim.speciesStats();
                hud.RA = ss.RA; hud.RB = ss.RB; hud.seg = ss.seg;
            } else if (gpu.Stats(gpuStats)) {
                hud.valid = true;
                hud.Splus = gpuStats.op.Splus; hud.Sminus = gpuStats.op.Sminus; hud.R = gpuStats.op.R;
                hud.rotValid = gpuStats.rot.valid; hud.Labs = gpuStats.rot.Labs; hud.Lnet = gpuStats.rot.Lnet;
                hud.locked = gpuStats.freq.locked;
                hud.RA = gpuStats.species.RA; hud.RB = gpuStats.species.RB; hud.seg = gpuStats.species.seg;
            }
            const double now = GetTime();
            hud.fps = perfFrames / std::max(1e-6, now - perfT0);
            hud.stepsPerFrame = (double)perfSteps / std::max(1L, perfFrames);
            hud.stepMs = useGpu ? gpu.StepMs() : cpuStepMs;
            hud.gpu = useGpu;
            perfSteps = 0; perfFrames = 0; perfT0 = now;
        }
        hud.zoom = zoom;
        hud.sigma = ui.P.S;
        hud.colorMode = ui.colorMode;
        hud.freqCenter = freqCenter;
        hud.freqScale = freqScale;
        hud.eta = ui.P.EtaEff();
        hud.torque = ui.P.TorqueEff();
        hud.dt = ui.P.DtEff();
        hud.v0 = ui.P.V0Eff();
        hud.species = ui.P.sp.on;
        hud.nonReciprocal = ui.P.sp.on && ui.P.sp.NonReciprocal();
        hud.omega0 = ui.P.Omega0Eff();
        hud.frameOn = ui.frameOn;
        hud.frameOmega = omegaNow;
        if (GetTime() < toastUntil) UiToast({0, 0, (float)W, (float)H}, toast.c_str());
        UiHud({0, 0, (float)W, (float)H}, hud);
        {
            const float rampH = UiRampPlot({0, 0, (float)W, (float)H}, rampLog, ui.ramp);
            if (ui.strip) {
                const double shown = histPos > 0 ? histTime[hist.SlotBack(histPos)] : simTime;
                UiStripChart({0, 0, (float)W, (float)H}, strip, shown, rampH);
            }
        }
        UiMenu({0, 0, (float)W, (float)H}, ui, omegaNow, omegaValid);  // after the canvas overlays: on top

        ui.histCount = hist.Count();
        ui.histPos = histPos;
        ui.histBack = hist.Count() > 0 ? histTime[hist.SlotBack(0)] - histTime[hist.SlotBack(histPos)] : 0.0;
        const UiActions act = UiPanel({(float)W, 0, (float)panelW, (float)GetScreenHeight()}, ui);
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
        if (act.togglePhasePlot) ui.phasePlot = !ui.phasePlot;
        if (act.reinit || act.reset) {
            init();
        } else if (act.refreq || keySigma) {
            sim.setFreqs(ui.P.S, ui.P.Omega0Eff());  // draws new ω (and, in CPU mode, applies it)
            appliedOmega0 = ui.P.Omega0Eff();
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
