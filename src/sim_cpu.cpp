#include "sim_cpu.h"

#include <algorithm>
#include <cmath>

#include "model.h"

namespace {
constexpr double kTau = 6.283185307179586476925286766559;
}

SimCPU::SimCPU(uint64_t seed) : rng_(seed) {}

double SimCPU::uniform() {
    return std::uniform_real_distribution<double>(0.0, 1.0)(rng_);
}

void SimCPU::init(int N, double sigma, double omega0) {
    n_ = N;
    x_.assign(N, 0); y_.assign(N, 0); th_.assign(N, 0); w_.assign(N, 0);
    vx_.assign(N, 0); vy_.assign(N, 0); cs_.assign(N, 0); sn_.assign(N, 0); dth_.assign(N, 0);
    ox_.assign(N, 0); oy_.assign(N, 0); ux_.assign(N, 0); uy_.assign(N, 0);
    motion_ = false;
    for (int i = 0; i < N; i++) {
        x_[i] = (uniform() * 2 - 1) * model::kInitHalfWidth;
        y_[i] = (uniform() * 2 - 1) * model::kInitHalfWidth;
        th_[i] = uniform() * kTau;
    }
    species_.assign(N, 0);
    setFreqs(sigma, omega0);
}

void SimCPU::setSpecies(double fracB) {
    const int nB = (int)std::lround(std::clamp(fracB, 0.0, 1.0) * n_);
    species_.assign(n_, 0);
    for (int i = 0; i < nB; i++) species_[i] = 1;
}

SpeciesStats SimCPU::speciesStats() const {
    SpeciesStats st;
    int nB = 0;
    double ax = 0, ay = 0, bx = 0, by = 0, ac = 0, as = 0, bc = 0, bs = 0, cx = 0, cy = 0;
    for (int i = 0; i < n_; i++) {
        const double c = std::cos(th_[i]), s = std::sin(th_[i]);
        cx += x_[i]; cy += y_[i];
        if (species_[i]) { nB++; bx += x_[i]; by += y_[i]; bc += c; bs += s; }
        else { ax += x_[i]; ay += y_[i]; ac += c; as += s; }
    }
    const int nA = n_ - nB;
    if (nA == 0 || nB == 0) return st;
    cx /= n_; cy /= n_;
    double r2 = 0;
    for (int i = 0; i < n_; i++) r2 += (x_[i] - cx) * (x_[i] - cx) + (y_[i] - cy) * (y_[i] - cy);
    const double rms = std::sqrt(r2 / n_);
    st.valid = true;
    st.fracB = (double)nB / n_;
    st.RA = std::hypot(ac, as) / nA;
    st.RB = std::hypot(bc, bs) / nB;
    st.seg = rms > 0 ? std::hypot(ax / nA - bx / nB, ay / nA - by / nB) / rms : 0;
    return st;
}

void SimCPU::shiftFreqs(double delta) {
    for (double& w : w_) w += delta;
    for (double& r : rate_) r += delta;
}

void SimCPU::setFreqs(double sigma, double omega0) {
    for (int i = 0; i < n_; i++) {
        // Box–Muller, exactly as the reference
        const double u = uniform(), v = uniform();
        const double g = std::sqrt(-2 * std::log(u + model::kGaussEps)) * std::cos(kTau * v);
        w_[i] = g * sigma + omega0;
    }
    rate_ = w_;  // the smoothed θ̇ starts at ω
}

void SimCPU::step(double dt, double J, double K, double F, double R, const CursorInput& cursor, double eta,
                  double torque, double v0) {
    const int N = n_;
    const double invN = 1.0 / N;
    std::fill(vx_.begin(), vx_.end(), 0.0);
    std::fill(vy_.begin(), vy_.end(), 0.0);
    std::fill(dth_.begin(), dth_.end(), 0.0);
    for (int i = 0; i < N; i++) { cs_[i] = std::cos(th_[i]); sn_[i] = std::sin(th_[i]); }

    // Pairwise interactions, using the antisymmetry of each pair term (j > i only).
    if (sp_.on) {
        // Two species: i feels j with (J, K)[a b], j feels i with (J, K)[b a]; the geometric parts are shared.
        for (int i = 0; i < N; i++) {
            const double xi = x_[i], yi = y_[i], ci = cs_[i], si = sn_[i];
            const int a = species_[i];
            double ax = 0, ay = 0, at = 0;
            for (int j = i + 1; j < N; j++) {
                const int b = species_[j];
                const double dx = x_[j] - xi, dy = y_[j] - yi;
                const double r2 = dx * dx + dy * dy + model::kSoftening;
                const double r = std::sqrt(r2);
                const double cj = cs_[j], sj = sn_[j];
                const double cosD = cj * ci + sj * si;
                const double sinD = sj * ci - cj * si;
                const double ai = (1 + sp_.J[2 * a + b] * cosD) / r - 1 / r2;  // on i, from j
                const double aj = (1 + sp_.J[2 * b + a] * cosD) / r - 1 / r2;  // on j, from i
                ax += dx * ai; ay += dy * ai; vx_[j] -= dx * aj; vy_[j] -= dy * aj;
                const double s = sinD / r;
                at += sp_.K[2 * a + b] * s; dth_[j] -= sp_.K[2 * b + a] * s;
            }
            vx_[i] += ax; vy_[i] += ay; dth_[i] += at;
        }
    } else
    for (int i = 0; i < N; i++) {
        const double xi = x_[i], yi = y_[i], ci = cs_[i], si = sn_[i];
        double ax = 0, ay = 0, at = 0;
        for (int j = i + 1; j < N; j++) {
            const double dx = x_[j] - xi, dy = y_[j] - yi;
            const double r2 = dx * dx + dy * dy + model::kSoftening;
            const double r = std::sqrt(r2);
            const double cj = cs_[j], sj = sn_[j];
            const double cosD = cj * ci + sj * si;  // cos(θj − θi)
            const double sinD = sj * ci - cj * si;  // sin(θj − θi)
            const double a = (1 + J * cosD) / r - 1 / r2;
            const double fx = dx * a, fy = dy * a;
            ax += fx; ay += fy; vx_[j] -= fx; vy_[j] -= fy;
            const double s = sinD / r;
            at += s; dth_[j] -= s;
        }
        vx_[i] += ax; vy_[i] += ay; dth_[i] += at;
    }

    const bool on = cursor.active && F > 0;
    const double kick = eta > 0 ? eta * std::sqrt(dt) : 0.0;  // Euler–Maruyama: η·sqrt(dt)·ξ
    const double alpha = model::FreqSmoothAlpha(dt);
    std::normal_distribution<double> gauss(0.0, 1.0);
    double cx = 0, cy = 0;  // vortex center: COM of the start positions
    if (torque != 0) { centerOfMass(cx, cy); }
    const double c2 = model::kTorqueCore * model::kTorqueCore;
    for (int i = 0; i < N; i++) {
        double ux = vx_[i] * invN, uy = vy_[i] * invN;
        if (on) {
            const double dx = x_[i] - cursor.x, dy = y_[i] - cursor.y;
            const double r = std::sqrt(dx * dx + dy * dy) + model::kCursorEps;
            if (r < R * model::kCursorRange) {
                const double m = F * std::exp(-(r * r) / (R * R)) / r;
                ux += dx / r * m; uy += dy / r * m;
            }
        }
        if (v0 != 0) { ux += v0 * cs_[i]; uy += v0 * sn_[i]; }  // self-propulsion along the phase
        ox_[i] = x_[i]; oy_[i] = y_[i];
        if (torque != 0) {
            // Vortex: velocity w·ẑ×d with w = τ/(r² + c²); moved by an exact rotation of d by w·dt.
            const double dx = x_[i] - cx, dy = y_[i] - cy;
            const double w = torque / (dx * dx + dy * dy + c2);
            const double ca = std::cos(w * dt), sa = std::sin(w * dt);
            ux_[i] = ux - w * dy; uy_[i] = uy + w * dx;
            x_[i] = cx + ca * dx - sa * dy + ux * dt;
            y_[i] = cy + sa * dx + ca * dy + uy * dt;
        } else {
            ux_[i] = ux; uy_[i] = uy;
            x_[i] += ux * dt; y_[i] += uy * dt;
        }
        const double drift = w_[i] + (sp_.on ? invN * dth_[i] : K * invN * dth_[i]);  // species: K inside the sum
        th_[i] += drift * dt;
        rate_[i] += alpha * (drift - rate_[i]);
        if (kick > 0) th_[i] += kick * gauss(rng_);
    }
    motion_ = true;
}

void SimCPU::getState(double* out) const {
    for (int i = 0; i < n_; i++) {
        out[4 * i] = x_[i]; out[4 * i + 1] = y_[i]; out[4 * i + 2] = th_[i]; out[4 * i + 3] = w_[i];
    }
}

void SimCPU::setState(const double* in) {
    for (int i = 0; i < n_; i++) {
        x_[i] = in[4 * i]; y_[i] = in[4 * i + 1]; th_[i] = in[4 * i + 2]; w_[i] = in[4 * i + 3];
    }
    motion_ = false;  // the stored velocities belong to another state
}

void SimCPU::quantizeToFloat() {
    for (auto* v : {&x_, &y_, &th_, &w_})
        for (double& d : *v) d = (double)(float)d;
}

void SimCPU::centerOfMass(double& mx, double& my) const {
    mx = 0; my = 0;
    for (int i = 0; i < n_; i++) { mx += x_[i]; my += y_[i]; }
    if (n_ > 0) { mx /= n_; my /= n_; }
}

FreqStats SimCPU::freqStats(double tol) const {
    FreqStats f;
    if (n_ == 0) return f;
    for (double r : rate_) f.mean += r;
    f.mean /= n_;
    for (double r : rate_) f.locked += std::fabs(r - f.mean) < tol ? 1 : 0;
    f.locked /= n_;
    return f;
}

OrderParams SimCPU::orderParams() const {
    double mx, my;
    centerOfMass(mx, my);
    double pr = 0, pi = 0, mr = 0, mi = 0, sr = 0, si = 0;
    for (int i = 0; i < n_; i++) {
        const double phi = std::atan2(y_[i] - my, x_[i] - mx);
        pr += std::cos(phi + th_[i]); pi += std::sin(phi + th_[i]);
        mr += std::cos(phi - th_[i]); mi += std::sin(phi - th_[i]);
        sr += std::cos(th_[i]); si += std::sin(th_[i]);
    }
    OrderParams o;
    if (n_ > 0) {
        o.Splus = std::hypot(pr, pi) / n_;
        o.Sminus = std::hypot(mr, mi) / n_;
        o.R = std::hypot(sr, si) / n_;
    }
    return o;
}

RotationStats SimCPU::rotation() const {
    RotationStats st;
    if (!motion_ || n_ == 0) return st;
    double cx = 0, cy = 0, vx = 0, vy = 0;
    for (int i = 0; i < n_; i++) { cx += ox_[i]; cy += oy_[i]; vx += ux_[i]; vy += uy_[i]; }
    cx /= n_; cy /= n_; vx /= n_; vy /= n_;
    for (int i = 0; i < n_; i++) {
        const double l = (ox_[i] - cx) * (uy_[i] - vy) - (oy_[i] - cy) * (ux_[i] - vx);
        st.Lnet += l;
        st.Labs += std::fabs(l);
        st.I += (ox_[i] - cx) * (ox_[i] - cx) + (oy_[i] - cy) * (oy_[i] - cy);
    }
    st.Lnet /= n_;
    st.Labs /= n_;
    st.I /= n_;
    st.valid = true;
    return st;
}
