// Double-precision CPU reference simulation: a straight port of step()/init()/setFreqs()/
// orderParams() from reference/swarmalator_reference.html.
#pragma once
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

class SimCPU {
public:
    explicit SimCPU(uint64_t seed);

    // Re-initialize N agents: positions ~ U(-1.5, 1.5)², θ ~ U(0, 2π), then draw ω.
    void init(int N, double sigma);
    // Re-draw ω ~ σ·N(0,1) without touching positions or phases.
    void setFreqs(double sigma);
    // One forward-Euler step.
    void step(double dt, double J, double K, double F, double R, const CursorInput& cursor);

    // Full state as 4·N doubles (x, y, θ, ω per agent), for rewind snapshots.
    void getState(double* out) const;
    void setState(const double* in);

    // Round the state to float32, so a GPU sim uploaded from it starts from the identical state.
    void quantizeToFloat();

    void centerOfMass(double& mx, double& my) const;
    OrderParams orderParams() const;

    int N() const { return n_; }
    const std::vector<double>& x() const { return x_; }
    const std::vector<double>& y() const { return y_; }
    const std::vector<double>& theta() const { return th_; }
    const std::vector<double>& omega() const { return w_; }

private:
    double uniform();  // [0, 1), like Math.random()

    std::mt19937_64 rng_;
    int n_ = 0;
    std::vector<double> x_, y_, th_, w_;
    std::vector<double> vx_, vy_, cs_, sn_, dth_;  // per-step scratch
};
