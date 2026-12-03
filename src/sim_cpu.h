// Double-precision CPU reference simulation: a straight port of step()/init()/setFreqs()/
// orderParams() from reference/swarmalator_reference.html.
#pragma once
#include "model.h"
#include <cstdint>
#include <random>
#include <vector>

struct CursorInput {
    double x = 0, y = 0;  // world units
    bool active = false;  // pointer over the canvas
};

struct OrderParams {
    double Splus = 0, Sminus = 0, R = 0;
};

// Angular momentum about the center of mass (addition, not in the reference: user request).
// With unit masses, l_i = (x_i − X) × (v_i − V), where X is the COM, V the mean velocity and v_i the
// velocity the last step used, all at the state before that step.
//   Lnet = (1/N) Σ l_i     exactly 0 without the cursor (pair terms are symmetric and central)
//   Labs = (1/N) Σ |l_i|   how much the agents circulate, in either direction
// Undefined (valid = false) until a step has been taken from the current state.
struct RotationStats {
    bool valid = false;
    double Labs = 0, Lnet = 0;
    double I = 0;  // moment of inertia per particle, mean |x0 − COM0|²
    // Mean angular velocity of the swarm: the rigid rotation with the same L, Ω = L / I (rad per unit time).
    double Omega() const { return I > 0 ? Lnet / I : 0.0; }
};

// Effective-frequency statistics (addition, see model::kFreqSmoothT): mean smoothed θ̇ and the fraction of
// particles within tol of it (frequency-locked).
struct FreqStats { double mean = 0, locked = 0; };

// Two-species diagnostics (addition): fraction of B, sync R of each species, and segregation: the distance
// between the species' centers of mass over the swarm's rms radius (0 mixed, ≳ 1 separated).
struct SpeciesStats { bool valid = false; double fracB = 0, RA = 0, RB = 0, seg = 0; };

class SimCPU {
public:
    explicit SimCPU(uint64_t seed);

    // Re-initialize N agents: positions ~ U(-1.5, 1.5)², θ ~ U(0, 2π), then draw ω.
    void init(int N, double sigma, double omega0 = 0.0);
    // Re-draw ω ~ σ·N(0,1) without touching positions or phases.
    // ω_i = omega0 + σ·N(0,1) (omega0: addition, model::kV0Max comment; 0 = the reference).
    void setFreqs(double sigma, double omega0 = 0.0);
    // Add delta to every ω (and the smoothed θ̇): a change of ω0 that keeps the random draws.
    void shiftFreqs(double delta);
    // One forward-Euler step; with eta > 0, Euler–Maruyama phase noise (model::kEtaMax comment);
    // with torque != 0, the vortex drive about the COM (model::kTorqueMax comment).
    void step(double dt, double J, double K, double F, double R, const CursorInput& cursor, double eta = 0.0,
              double torque = 0.0, double v0 = 0.0);

    // Full state as 4·N doubles (x, y, θ, ω per agent), for rewind snapshots.
    void getState(double* out) const;
    void setState(const double* in);

    // Round the state to float32, so a GPU sim uploaded from it starts from the identical state.
    void quantizeToFloat();

    void centerOfMass(double& mx, double& my) const;
    OrderParams orderParams() const;
    RotationStats rotation() const;  // of the last step (see RotationStats)
    FreqStats freqStats(double tol) const;
    SpeciesStats speciesStats() const;

    // Two species (addition): label the first round(fracB·N) particles B; set the pair couplings used by step()
    // (with sp.on false, step() uses its J and K arguments: the reference).
    void setSpecies(double fracB);
    void setCouplings(const model::SpeciesCouplings& sp) { sp_ = sp; }
    const std::vector<int>& species() const { return species_; }

    int N() const { return n_; }
    const std::vector<double>& x() const { return x_; }
    const std::vector<double>& y() const { return y_; }
    const std::vector<double>& theta() const { return th_; }
    const std::vector<double>& omega() const { return w_; }
    const std::vector<double>& rate() const { return rate_; }  // smoothed θ̇ (model::kFreqSmoothT)

private:
    double uniform();  // [0, 1), like Math.random()

    std::mt19937_64 rng_;
    int n_ = 0;
    std::vector<double> x_, y_, th_, w_;
    std::vector<double> rate_;  // smoothed effective frequency θ̇ (a diagnostic; not in snapshots)
    std::vector<int> species_;  // 0 = A, 1 = B (constant per init; not in snapshots)
    model::SpeciesCouplings sp_;
    std::vector<double> vx_, vy_, cs_, sn_, dth_;  // per-step scratch
    std::vector<double> ox_, oy_, ux_, uy_;        // last step: start positions and velocities
    bool motion_ = false;                          // ox_.. describe the step that made this state
};
