// Model constants, defaults and presets, all taken from reference/swarmalator_reference.html.
#pragma once
#include <cmath>

namespace model {

// --- dynamics (reference: step()) ---
constexpr double kDt = 0.05;              // loop(): const dt = 0.05
constexpr double kSoftening = 1e-4;       // r2 = dx² + dy² + 1e-4
constexpr double kCursorEps = 1e-3;       // r = |d| + 1e-3
constexpr double kCursorRange = 2.5;      // if (r < R * 2.5)
constexpr double kInitHalfWidth = 1.5;    // init(): x, y ~ U(-1.5, 1.5)
constexpr double kGaussEps = 1e-12;       // setFreqs(): log(random() + 1e-12)

// --- loop / view (reference: loop(), resize(), draw()) ---
constexpr double kStepsPerSpeed = 5.0;    // want = max(1, round(5 * P.V))
constexpr double kStepBudgetMs = 12.0;    // break when performance.now() - t0 > 12
constexpr double kCamFollow = 0.08;       // camX += (mx/N - camX) * 0.08
constexpr double kScaleDivisor = 3.2;     // scale = min(W, H) / 3.2
constexpr int kHudEveryFrames = 10;       // if (++frame % 10 === 0)
constexpr double kDotScale = 0.028;       // rad = clamp(scale * 0.028 * sqrt(500/N), 2.2, 5)
constexpr double kDotRefN = 500.0;
constexpr double kDotMinPx = 2.2;
// Phase 4 (CLAUDE.md: "use a smaller floor at very large N"): above the reference's N range the
// floor shrinks as 1/sqrt(N), down to this. The reference's range (N <= 1000) is unchanged.
constexpr double kDotFloorRefN = 1000.0;
constexpr double kDotMinPxLargeN = 1.2;
inline double DotMinPx(int N) {
    if (N <= kDotFloorRefN) return kDotMinPx;
    const double f = kDotMinPx * std::sqrt(kDotFloorRefN / N);
    return f > kDotMinPxLargeN ? f : kDotMinPxLargeN;
}
constexpr double kDotMaxPx = 5.0;
constexpr double kDotSat = 0.85;          // hsl(h 85% 62%)
constexpr double kDotLight = 0.62;
constexpr float kTrailFade = 0.14f;       // rgba(11,13,18,0.14)
constexpr float kCursorGlowRadius = 1.4f; // createRadialGradient(..., rr * 1.4)
constexpr float kCursorDotPx = 2.5f;      // arc(cx, cy, 2.5, ...)
constexpr float kDashOn = 4.f, kDashOff = 5.f;  // setLineDash([4, 5])
constexpr int kPanelWidth = 300;          // aside { width: 300px } (CSS px; × UI scale on screen)
constexpr float kUiScaleMin = 0.75f, kUiScaleMax = 3.0f;

// --- scale (Phase 4) ---
constexpr int kNMin = 50;                 // reference N slider min
constexpr int kNMaxCpu = 1000;            // reference N slider max: the CPU (--cpu) path keeps it
constexpr int kNMaxGpu = 50000;           // GPU path (CLAUDE.md Phase 4: ≥ 50,000), log-mapped slider
constexpr int kNStepSmall = 10;           // reference step below 1000; 2 significant digits above

// --- rewind (addition, not in the reference: user request) ---
constexpr long long kHistoryBytes = 256ll << 20;  // snapshot memory cap (GPU buffer / CPU RAM)
constexpr int kHistoryMaxSnapshots = 3600;        // 60 s of frames at 60 fps when N is small
constexpr int kRewindFastFactor = 4;              // Shift + ←/→

// --- zoom (addition, not in the reference: user request) ---
// The view scale is min(W, H) / 3.2 × zoom, zoomed about the canvas center (the camera follows the COM).
constexpr double kZoomStep = 1.1;         // per mouse-wheel notch / key press
constexpr double kZoomMin = 0.1;
constexpr double kZoomMax = 10.0;

// --- phase noise (addition, not in the reference: user request) ---
// Opt-in, off by default: dθ_i = (ω_i + K/N Σ ...) dt + η dW_i, integrated with Euler–Maruyama
// (θ += drift·dt + η·sqrt(dt)·ξ, ξ ~ N(0,1) per particle per step). It gives unstable fixed points
// (e.g. sync at K < 0) a physical perturbation instead of float rounding.
constexpr double kEtaMax = 0.5;
constexpr double kEtaStep = 0.005;

// --- torque drive τ (addition, not in the reference: user request) ---
// Opt-in, off by default. Every particle feels the same external torque τ about the center of mass
// of the step's start positions: a softened point vortex,
//   ẋ_i += τ · ẑ×d_i / (|d_i|² + c²),   d_i = x_i − COM,
// so each particle's angular momentum d × ẋ gains τ·r²/(r² + c²) ≈ τ and the net L ≈ τ (the pair
// terms add exactly 0). A rigid rotation (ẋ += Ω ẑ×d) would only be a frame change, since the pair
// forces are rotation invariant; the vortex is differential (inner particles turn faster), so it shears.
// The vortex part is integrated exactly (a rotation of d about the COM by τ·dt/(r² + c²)) instead of
// with forward Euler, which would push particles outward by ~u²dt/2r per step.
constexpr double kTorqueMax = 1.0;
constexpr double kTorqueStep = 0.01;
constexpr double kTorqueCore = 0.2;  // c: vortex core radius, world units

// --- chiral particles (addition, user request): phase-steered self-propulsion, opt-in ---
//   ẋ_i += v0 · (cos θ_i, sin θ_i),   ω_i = ω0 + σ·N(0,1)
// Each particle swims along its phase direction, so alone it circles with radius v0/|ω_i|, handedness
// sign(ω_i): the chirality comes from the frequencies. With v0 = 0, ω0 changes nothing physical (the pair terms
// only see phase differences), so v0 = ω0 = 0 is the reference model. Momentum is no longer conserved:
// Σ ẋ = v0·N·⟨e^{iθ}⟩, so a synchronized swarm swims; and v0 Σ (x − COM) × e^{iθ} is a self-generated torque.
constexpr double kV0Max = 1.0, kV0Step = 0.01;
constexpr double kOmega0Max = 2.0, kOmega0Step = 0.01;

// --- two species (addition, user request): opt-in ---
// A fraction fB of the particles (the first round(fB·N) indices: positions are random, so this is a random
// subset) is species B, the rest A. Each pair uses the couplings of (receiver i's species a, source j's b):
//   ẋ_i += 1/N Σ x̂_ij (1 + J_ab cos Δθ)/|x_ij| − x_ij/|x_ij|²,   θ̇_i = ω_i + 1/N Σ K_ab sin Δθ / |x_ij|
// With J_AB ≠ J_BA (or K) the interactions are non-reciprocal: momentum and angular momentum are no longer
// conserved (chasing states). Matrices are stored row = receiver: {J_AA, J_AB, J_BA, J_BB}.
constexpr double kSpeciesFracDefault = 0.5;
struct SpeciesCouplings {
    bool on = false;
    double J[4] = {1, 1, 1, 1};  // AA, AB (A feels B), BA (B feels A), BB
    double K[4] = {0, 0, 0, 0};
    bool NonReciprocal() const { return J[1] != J[2] || K[1] != K[2]; }
};

// --- time step dt (addition, user request): opt-in, kDt (the reference's) by default ---
// For checking that a pattern is physics and not forward-Euler error (large J or K). Model time per frame
// stays 5·Speed·kDt, so a smaller dt takes more steps per frame (within the 12 ms budget).
constexpr double kDtMin = 0.005;
constexpr double kDtMax = 0.1;
constexpr double kDtStep = 0.005;

// --- J / K slider bounds (addition, user request): editable in the panel, up to ±this ---
// Large J or K make the forward-Euler step with dt = 0.05 coarse (|J|·dt, |K|·dt·⟨1/r⟩ per step).
constexpr double kCouplingBoundMax = 10.0;

// --- effective frequency (addition, user request): per-particle θ̇, smoothed ---
// θ̇_i (drift ω_i + K/N Σ ..., without noise) averaged with an exponential moving average of time constant
// kFreqSmoothT model time units. A particle counts as frequency-locked when |θ̇_i − ⟨θ̇⟩| < kLockTolFrac·σ.
constexpr double kFreqSmoothT = 2.0;
constexpr double kLockTolFrac = 0.1;
inline double FreqSmoothAlpha(double dt) { return std::fmin(1.0, dt / kFreqSmoothT); }

// --- strip chart (addition, user request): S+, S−, R and Ω over the last kStripWindow units of model time ---
constexpr double kStripWindow = 100.0;
constexpr float kStripW = 380.f, kStripH = 230.f;  // CSS px (× UI scale), bottom-right of the canvas

// --- parameter ramp (addition, user request): sweeps K, J or τ from → to → from at a fixed rate ---
constexpr double kRampRateMin = 0.0001, kRampRateMax = 0.05;  // per unit model time
constexpr float kRampPlotW = 380.f, kRampPlotH = 230.f;  // CSS px (× UI scale), bottom-right of the canvas

// --- (φ, θ) phase plot (addition, user request): inset over the canvas, top-right ---
constexpr float kPhasePlotPx = 240.f;     // CSS px square (× UI scale)
constexpr float kPhasePlotMargin = 16.f;  // CSS px from the canvas edges
constexpr float kPhasePlotDotPx = 1.6f;   // dot radius (× UI scale)

// --- defaults (reference: const P = {...}) ---
struct Params {
    double J = 1.0;    // phase -> space coupling
    double K = 0.0;    // phase sync
    double S = 0.0;    // frequency spread sigma
    double F = 1.0;    // cursor repulsion strength
    double R = 0.35;   // cursor radius
    double N = 400;    // swarmalators
    double V = 1.0;    // speed
    double eta = 0.0;  // phase noise (addition, user request; 0 = the reference model, see kEtaMax)
    double torque = 0.0;  // torque drive τ (addition, user request; 0 = the reference model, see kTorqueMax)
    // On/off switches for η and τ (addition, user request): off keeps the slider value but applies 0.
    bool etaOn = false;
    bool torqueOn = false;
    double EtaEff() const { return etaOn ? eta : 0.0; }
    double TorqueEff() const { return torqueOn ? torque : 0.0; }
    double dt = kDt;   // time step (addition, user request; see kDtMin)
    bool dtOn = false;
    double DtEff() const { return dtOn ? dt : kDt; }
    double v0 = 0.0;      // self-propulsion speed (addition, user request; see kV0Max)
    bool v0On = false;
    double V0Eff() const { return v0On ? v0 : 0.0; }
    double omega0 = 0.0;  // mean natural frequency
    bool omega0On = false;
    double Omega0Eff() const { return omega0On ? omega0 : 0.0; }
    // Two species (addition, user request; see SpeciesCouplings). While on, J and K above are not used.
    SpeciesCouplings sp;
    double fracB = kSpeciesFracDefault;
};

struct Preset { const char* name; double J, K; };
constexpr Preset kPresets[] = {
    {"Static sync", 0.1, 1.0},
    {"Static async", 0.1, -1.0},
    {"Phase wave", 1.0, 0.0},
    {"Splintered wave", 1.0, -0.2},  // deviation (user decision): the reference has K = −0.5
    {"Active wave", 1.0, -0.75},
    {"Clumping", -0.5, 0.2},
};
constexpr int kNumPresets = sizeof(kPresets) / sizeof(kPresets[0]);
constexpr double kPresetMatchTol = 1e-6;  // markPreset(): Math.abs(...) < 1e-6
// Deviation from the reference (user request): presets also set σ = 0, since the named states
// are for identical oscillators and don't appear at larger frequency spreads.
constexpr double kPresetSigma = 0.0;

}  // namespace model
