// GPU simulation: SSBO state (one vec4 x, y, θ, ω per agent) in ping-pong buffers.
//   shaders/step.comp    integration step
//   shaders/reduce.comp  COM + order parameters, read back with ≥1 frame lag (fenced ring)
//   shaders/points.*     draws the agents straight from the state SSBO
// Requires an OpenGL 4.3 context (raylib built with OPENGL_VERSION=4.3).
#pragma once
#include <vector>

#include "sim_cpu.h"

// "renderer | version" of the current GL context, for logs.
const char* GpuDescription();

struct GpuStats {
    double comX = 0, comY = 0;
    OrderParams op;
    RotationStats rot;  // angular momentum of the last completed step
    FreqStats freq;     // smoothed effective frequency: mean and locked fraction (tolerance from Reduce)
    SpeciesStats species;  // two species: fraction of B, R per species, segregation
};

class SimGPU {
public:
    SimGPU() = default;
    ~SimGPU();  // calls Unload(); call it yourself before CloseWindow() (GL needs the context)
    void Unload();
    SimGPU(const SimGPU&) = delete;
    SimGPU& operator=(const SimGPU&) = delete;

    // Compile the embedded shaders (see src/embedded.h). False if GL 4.3 or compilation fails.
    bool Load();
    bool Loaded() const { return stepProg_ != 0; }

    // Upload the full state (positions, phases, ω) from the CPU sim, reallocating for its N.
    void Upload(const SimCPU& cpu);
    // Replace ω only (σ changed): read back, patch .w, re-upload. Event-driven, not per frame.
    void SetOmega(const std::vector<double>& w);
    // Exactly `steps` full forward-Euler steps (finishing any partial step first). Tests use this.
    // `sliceRows` > 0 computes each step in slices of that many rows (to test the split path).
    void Step(int steps, double dt, double J, double K, double F, double R, const CursorInput& c,
              int sliceRows = 0);
    // Budgeted advance for the frame loop: up to `wantSteps` steps, limited to about `budgetMs` of
    // GPU time (measured with timer queries). At large N that can be a fraction of a step: rows
    // are computed in slices into the write buffer, which is swapped in once all N rows are done,
    // so drawing always sees a complete state. Returns the number of steps completed.
    int Advance(int wantSteps, double budgetMs, double dt, double J, double K, double F, double R,
                const CursorInput& c);
    // Phase noise η (model::kEtaMax comment) for the following steps; 0 = off. The noise of each
    // step is a hash of (particle, step counter), so split steps get the same noise as whole ones.
    void SetPhaseNoise(double eta) { eta_ = eta; }
    // Torque drive τ (model::kTorqueMax comment) for the following steps; 0 = off.
    void SetTorque(double torque) { torque_ = torque; }
    // Self-propulsion speed v0 (model::kV0Max comment) for the following steps; 0 = off.
    void SetPropulsion(double v0) { v0_ = v0; }
    // Two species (model::SpeciesCouplings): couplings for the following steps; labels from the CPU sim
    // (aux.x; Upload also copies them). Rings: draw species B hollow.
    void SetCouplings(const model::SpeciesCouplings& sp) { sp_ = sp; }
    void SetSpecies(const std::vector<int>& species);
    void SetRings(bool on) { rings_ = on; }
    // Read the current state back as 4·N floats (x, y, θ, ω per agent). Synchronizes: tests only.
    void Readback(std::vector<float>& out) const;
    // Per-particle extras, 4 floats each: (species, smoothed θ̇, 0, 0).
    void ReadbackAux(std::vector<float>& out) const;

    // Queue the COM/order-parameter reduction of the current state (call once per frame).
    // lockTol: tolerance on |θ̇ − mean θ̇| for the locked fraction (GpuStats::freq).
    void Reduce(double lockTol = 0.0);
    // Latest finished reduction (1–2 frames old, never blocks). False until one has arrived
    // for the current state generation (i.e. since the last Upload).
    bool Stats(GpuStats& out);

    // Block until all queued GPU work is done (tests only).
    void Finish();

    // GPU time per full step in ms (smoothed, from timer queries); 0 until measured at this N.
    double StepMs();

    // Draw the particles into the currently bound render target (canvas of W×H px).
    // Dot color and inset plot type (see points.vert): colorMode 0 phase, 1 ω, 2 θ̇ on center ± scale;
    // plot 0 (φ, θ), 1 θ̇ vs ω, 2 |x − COM| vs ω (radius axis 0..rMax).
    void SetLook(int colorMode, double center, double scale, int plot, double rMax) {
        colorMode_ = colorMode; freqCenter_ = center; freqScale_ = scale; plot_ = plot; rMax_ = rMax;
    }
    // frameAngle: rotating-frame angle α (view only), the world turned by −α about the camera.
    void Draw(double camX, double camY, double scale, int W, int H, double radiusPx, double frameAngle = 0);
    // (φ, θ) scatter into the rectangle (x, y, w, h) px of a W×H target: φ = angle about (comX, comY)
    // across, θ up, both 0 → 2π.
    void DrawPhasePlot(double comX, double comY, float x, float y, float w, float h, int W, int H,
                       double radiusPx, double frameAngle = 0);

    int N() const { return n_; }

    // Rewind snapshots: slots in one big GPU buffer, copied GPU-side (no readback).
    int HistoryCapacity() const { return histCap_; }  // slots available at the current N
    void SaveSnapshot(int slot);   // current state -> slot
    void LoadSnapshot(int slot);   // slot -> current state (abandons any partial step)

private:
    static constexpr int kRing = 3;  // reduction results / timer queries in flight

    void Release();
    void PollTimers();
    double PerRowMs();
    int RunRows(long long rows, double dt, double J, double K, double F, double R, const CursorInput& c);

    unsigned int stepProg_ = 0, reduceProg_ = 0, drawProg_ = 0, vao_ = 0;
    int locN_ = -1, locDt_ = -1, locJ_ = -1, locK_ = -1, locF_ = -1, locR_ = -1, locMouse_ = -1,
        locCursorOn_ = -1, locRowBegin_ = -1, locRowEnd_ = -1, locNoise_ = -1, locNoiseSeed_ = -1,
        locTorque_ = -1, locTorqueCore2_ = -1;
    int rlocN_ = -1, rlocPass_ = -1, rlocGroups_ = -1, rlocMotion_ = -1, rlocLockTol_ = -1, locFreqAlpha_ = -1;
    int dlocCam_ = -1, dlocScale_ = -1, dlocView_ = -1, dlocRadius_ = -1, dlocMode_ = -1, dlocRect_ = -1, dlocFrame_ = -1,
        dlocColorMode_ = -1, dlocFreqCenter_ = -1, dlocFreqScale_ = -1, dlocPlot_ = -1, dlocRMax_ = -1;
    int colorMode_ = 0, plot_ = 0;
    double freqCenter_ = 0, freqScale_ = 1, rMax_ = 2;
    void ApplyLook();  // look uniforms + aux binding, for both draw modes
    double eta_ = 0;
    double torque_ = 0;
    double v0_ = 0;
    model::SpeciesCouplings sp_;
    bool rings_ = false;
    int locSpecies_ = -1, locJm_ = -1, locKm_ = -1, dlocRings_ = -1;
    int locV0_ = -1;
    unsigned int stepCounter_ = 0;  // completed steps, seeds the phase noise

    unsigned int buf_[2] = {0, 0};  // ping-pong state
    int cur_ = 0;
    unsigned int motion_[2] = {0, 0};  // (x0, y0, ẋ, ẏ) of the step that wrote buf_[k]
    bool motionValid_ = false;         // motion_[cur_] belongs to buf_[cur_]
    int n_ = 0;
    int rowsDone_ = 0;  // rows of the in-progress step already written to buf_[1 - cur_]
    unsigned int partials_ = 0;
    unsigned int aux_ = 0;  // vec4 per particle: (species, smoothed θ̇, 0, 0); only step invocation i writes aux[i]
    unsigned int hist_ = 0;          // snapshot storage
    long long histBytes_ = 0;
    int histCap_ = 0;
    int generation_ = 0;  // bumped on Upload: drop reductions of a replaced state

    struct Slot {
        unsigned int result = 0;  // 3 × vec4
        void* fence = nullptr;    // GLsync
        int generation = -1;
    };
    Slot ring_[kRing];
    int ringNext_ = 0;
    GpuStats stats_;
    bool statsValid_ = false;

    struct Timer {
        unsigned int query = 0;
        long long rows = 0;  // agent rows computed inside the query
        int n = 0;           // N at the time
        bool pending = false;
    };
    Timer timers_[kRing];
    int timerNext_ = 0;
    double perRowMs_ = 0;  // GPU ms per agent row (one row = one agent against all N)
};
