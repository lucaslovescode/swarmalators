// GPU simulation: SSBO state (one vec4 x, y, θ, ω per agent) in ping-pong buffers, stepped by
// shaders/step.comp. Requires an OpenGL 4.3 context (raylib built with OPENGL_VERSION=4.3).
#pragma once
#include <vector>

#include "sim_cpu.h"

// "renderer | version" of the current GL context, for logs.
const char* GpuDescription();

class SimGPU {
public:
    SimGPU() = default;
    ~SimGPU();
    SimGPU(const SimGPU&) = delete;
    SimGPU& operator=(const SimGPU&) = delete;

    // Compile the compute shaders from `shaderDir` (with trailing slash). False if unavailable.
    bool Load(const char* shaderDir);
    bool Loaded() const { return stepProg_ != 0; }

    // Upload the full state (positions, phases, ω) from the CPU sim, reallocating for its N.
    void Upload(const SimCPU& cpu);
    // Replace ω only (σ changed): read back, patch .w, re-upload. Event-driven, not per frame.
    void SetOmega(const std::vector<double>& w);
    // `steps` forward-Euler steps (dispatch + barrier + swap each).
    void Step(int steps, double dt, double J, double K, double F, double R, const CursorInput& c);
    // Read the current state back as 4·N floats (x, y, θ, ω per agent). Synchronizes.
    void Readback(std::vector<float>& out) const;

    int N() const { return n_; }
    unsigned int StateBuffer() const { return buf_[cur_]; }  // current state SSBO

private:
    void Release();

    unsigned int stepProg_ = 0;
    int locN_ = -1, locDt_ = -1, locJ_ = -1, locK_ = -1, locF_ = -1, locR_ = -1, locMouse_ = -1,
        locCursorOn_ = -1;
    unsigned int buf_[2] = {0, 0};
    int cur_ = 0;
    int n_ = 0;
};
