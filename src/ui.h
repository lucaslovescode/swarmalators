// raygui control panel + HUD, styled after the reference's palette and layout.
#pragma once
#include "model.h"
#include "raylib.h"
#include "saved.h"

#include <string>
#include <vector>

namespace pal {  // reference :root palette
constexpr Color bg = {0x0b, 0x0d, 0x12, 255};
constexpr Color panel = {0x12, 0x15, 0x1d, 255};
constexpr Color line = {0x23, 0x28, 0x38, 255};
constexpr Color fg = {0xe6, 0xe8, 0xef, 255};
constexpr Color muted = {0x8a, 0x90, 0xa6, 255};
constexpr Color accent = {0x8f, 0xb4, 0xff, 255};
}  // namespace pal

// Parameter ramp (addition, user request): drives K, J or τ from → to and back at `rate` per unit model
// time while recording the order parameters, so hysteresis loops draw themselves. The UI edits the settings
// and sets the *Req flags; main.cpp runs it.
struct RampState {
    int param = 0;            // 0 K, 1 J, 2 τ
    double from = 0.5, to = -0.5, rate = 0.005;
    bool show = true;         // ramp plot inset
    bool running = false;     // set by main
    int leg = 0;              // 0 from → to, 1 back to from (set by main)
    double value = 0;         // current ramped value (set by main)
    bool startReq = false, stopReq = false, saveReq = false, clearReq = false;
};
struct RampSample { double t, value; int leg; float Sp, Sm, R, Labs, Om; };
const char* RampParamName(int param);  // "K", "J", "τ"

struct UiState {
    model::Params P;
    bool paused = false;
    bool trails = false;
    bool phasePlot = false;  // (φ, θ) inset (addition, user request)
    bool strip = false;      // order-parameter strip chart (addition, user request)
    int colorMode = 0;       // dots: 0 phase (the reference), 1 natural frequency ω, 2 smoothed θ̇ (addition)
    int plotType = 0;        // inset: 0 (φ, θ), 1 θ̇ vs ω, 2 |x − COM| vs ω (addition)
    RampState ramp;
    // co-rotating frame (addition, user request; view only): the view turns at the swarm's Ω = L / I
    bool frameOn = false;
    int nMax = model::kNMaxGpu;  // N slider max (kNMaxCpu in --cpu mode)
    // rewind (set by main each frame)
    int histCount = 0;     // snapshots available
    int histPos = 0;       // 0 = live, k = k snapshots back
    double histBack = 0;   // model time back from the newest snapshot
    std::vector<SavedParams> saved;  // user-named parameter sets (the panel edits this list)
};


// What the panel asked for this frame (applied by main after drawing).
struct UiActions {
    bool reinit = false;        // N changed or a preset was picked
    bool refreq = false;        // σ changed
    bool reset = false;         // Reset button
    bool togglePause = false;
    bool toggleTrails = false;
    bool togglePhasePlot = false;
    int scrubTo = -1;           // History slider moved to this position (snapshots back)
    bool scrubbing = false;     // History slider held
    bool savedChanged = false;  // the saved list was added to / deleted from: write it to disk
    std::string savedMsg;       // status for a toast ("Saved “x”"), empty if none
};

struct HudValues {
    bool valid = false;  // reference HUD is empty until the first refresh
    double Splus = 0, Sminus = 0, R = 0;
    // angular momentum about the COM (addition, see RotationStats): mean |l_i| and net / that
    bool rotValid = false;
    double Labs = 0, Lnet = 0;
    double zoom = 1;     // shown when ≠ 1 (live, not on the 10-frame refresh)
    double sigma = 0;    // frequency spread: the locked fraction is shown when σ > 0
    double locked = 0;   // fraction of particles with |θ̇ − ⟨θ̇⟩| < model::kLockTolFrac·σ
    int colorMode = 0;   // non-phase color modes get a color-scale line
    double freqCenter = 0, freqScale = 1;
    double eta = 0;      // phase noise, shown when > 0 (it changes the model)
    double torque = 0;   // torque drive τ; when != 0 the HUD shows L and τ
    double dt = model::kDt;  // shown when not the reference's
    double v0 = 0, omega0 = 0;  // chiral particles, shown when ≠ 0
    bool species = false, nonReciprocal = false;  // two species: R per species, segregation
    double RA = 0, RB = 0, seg = 0;
    bool frameOn = false;  // co-rotating frame: shows its Ω
    double frameOmega = 0;
    // performance line (Phase 4), refreshed with the rest
    double fps = 0, stepsPerFrame = 0, stepMs = 0;
    bool gpu = true;
};

// After InitWindow: loads fonts and applies the raygui style. `scale` multiplies every UI size
// (the reference's CSS px), normally the monitor's DPI scale, like a browser would.
void UiInit(float scale);
void UiSetScale(float scale);  // re-rasterizes the fonts if the scale changed
float UiScale();
int UiPanelWidth();            // 300 CSS px × scale
void UiUnload();
UiActions UiPanel(Rectangle area, UiState& s);
void UiHud(Rectangle canvas, const HudValues& h);
void UiToast(Rectangle canvas, const char* msg);  // small status box, top-left of the canvas (below Menu)
// One strip-chart sample: model time and the diagnostics at that time.
struct StripSample { double t; float Sp, Sm, R, Om; };
// Strip chart inset, bottom-right of the canvas: S+, S−, R (0–1) and Ω = L / I over the model-time window
// ending at tNow (the shown state; samples after it are skipped while rewinding).
void UiStripChart(Rectangle canvas, const std::vector<StripSample>& samples, double tNow, float bottomOffset = 0);
// Ramp plot inset, bottom-right: S+, S−, R against the ramped parameter, out leg solid, back leg dashed.
// Returns its height + margin in px (0 when nothing is drawn) so the strip chart can sit above it.
float UiRampPlot(Rectangle canvas, const std::vector<RampSample>& log, const RampState& r);
// Widen the J / K slider bounds (custom ranges) to include P's values, like loading a saved set.
void UiIncludeInRanges(const model::Params& P);

// "Menu" button + dropdown at the top-left of the canvas (addition, user request): checkable phase noise η,
// torque τ (checked = on, with its slider), co-rotating frame (shows frameOmega = L / I) and custom J, K ranges.
void UiMenu(Rectangle canvas, UiState& s, double frameOmega, bool frameOmegaValid);
Rectangle UiMenuRect();  // the button and open dropdown in screen px: not canvas (last frame)
// (φ, θ) phase-plot inset, top-right of the canvas: draws the frame and axes, returns the plot area
// the particles go in (φ = 0 → 2π left to right, θ = 0 → 2π bottom to top).
// type 0: (φ, θ); 1: θ̇ vs ω; 2: |x − COM| vs ω. Frequency axes: center ± scale; radius axis 0..rMax.
Rectangle UiPhasePlotFrame(Rectangle canvas, int type = 0, double center = 0, double scale = 1, double rMax = 1);
float UiPx(float cssPx);  // CSS px × UI scale
Texture2D UiDiscTexture();  // shared anti-aliased disc sprite (owned by the UI)
// Step J ('J'), K ('K') or σ ('S') by one slider step (dir = ±1), same as its − / + buttons.
// Returns true if the value changed.
bool UiStepParam(model::Params& P, char which, int dir);
bool UiPresetActive(const model::Params& P, int i);
bool UiSavedActive(const model::Params& P, const SavedParams& e);
bool UiTextEditing();  // a text box has keyboard focus: main skips its key shortcuts
