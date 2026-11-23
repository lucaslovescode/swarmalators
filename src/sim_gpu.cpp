#include "sim_gpu.h"

#include <cstring>

#include "external/glad.h"  // raylib's GL loader (function pointers are exported by libraylib)
#include "raylib.h"
#include "rlgl.h"

namespace {

constexpr int kLocalSize = 256;  // must match local_size_x in step.comp

unsigned int LoadCompute(const char* path) {
    char* code = LoadFileText(path);
    if (!code) {
        TraceLog(LOG_WARNING, "GPU: cannot read %s", path);
        return 0;
    }
    const unsigned int sh = rlCompileShader(code, RL_COMPUTE_SHADER);
    UnloadFileText(code);
    if (!sh) return 0;
    const unsigned int prog = rlLoadComputeShaderProgram(sh);
    glDeleteShader(sh);  // the program keeps it alive
    return prog;
}

}  // namespace

const char* GpuDescription() {
    return TextFormat("%s | %s", (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION));
}

SimGPU::~SimGPU() {
    Release();
    if (stepProg_) rlUnloadShaderProgram(stepProg_);
}

void SimGPU::Release() {
    for (auto& b : buf_)
        if (b) { rlUnloadShaderBuffer(b); b = 0; }
    n_ = 0;
    cur_ = 0;
}

bool SimGPU::Load(const char* shaderDir) {
    if (rlGetVersion() != RL_OPENGL_43) {
        TraceLog(LOG_WARNING, "GPU: OpenGL 4.3 context not available");
        return false;
    }
    stepProg_ = LoadCompute(TextFormat("%sstep.comp", shaderDir));
    if (!stepProg_) return false;
    locN_ = rlGetLocationUniform(stepProg_, "uN");
    locDt_ = rlGetLocationUniform(stepProg_, "uDt");
    locJ_ = rlGetLocationUniform(stepProg_, "uJ");
    locK_ = rlGetLocationUniform(stepProg_, "uK");
    locF_ = rlGetLocationUniform(stepProg_, "uF");
    locR_ = rlGetLocationUniform(stepProg_, "uR");
    locMouse_ = rlGetLocationUniform(stepProg_, "uMouse");
    locCursorOn_ = rlGetLocationUniform(stepProg_, "uCursorOn");
    return true;
}

void SimGPU::Upload(const SimCPU& cpu) {
    const int N = cpu.N();
    std::vector<float> data(4 * (size_t)N);
    for (int i = 0; i < N; i++) {
        data[4 * i + 0] = (float)cpu.x()[i];
        data[4 * i + 1] = (float)cpu.y()[i];
        data[4 * i + 2] = (float)cpu.theta()[i];
        data[4 * i + 3] = (float)cpu.omega()[i];
    }
    if (N != n_) {
        Release();
        for (auto& b : buf_) b = rlLoadShaderBuffer((unsigned)(data.size() * sizeof(float)), nullptr, RL_DYNAMIC_COPY);
        n_ = N;
    }
    cur_ = 0;
    rlUpdateShaderBuffer(buf_[cur_], data.data(), (unsigned)(data.size() * sizeof(float)), 0);
}

void SimGPU::SetOmega(const std::vector<double>& w) {
    std::vector<float> data;
    Readback(data);
    for (int i = 0; i < n_ && i < (int)w.size(); i++) data[4 * i + 3] = (float)w[i];
    rlUpdateShaderBuffer(buf_[cur_], data.data(), (unsigned)(data.size() * sizeof(float)), 0);
}

void SimGPU::Step(int steps, double dt, double J, double K, double F, double R, const CursorInput& c) {
    if (!stepProg_ || n_ == 0 || steps <= 0) return;
    rlEnableShader(stepProg_);
    const float fdt = (float)dt, fJ = (float)J, fK = (float)K, fF = (float)F, fR = (float)R;
    const float mouse[2] = {(float)c.x, (float)c.y};
    const int on = (c.active && F > 0) ? 1 : 0;
    rlSetUniform(locN_, &n_, RL_SHADER_UNIFORM_INT, 1);
    rlSetUniform(locDt_, &fdt, RL_SHADER_UNIFORM_FLOAT, 1);
    rlSetUniform(locJ_, &fJ, RL_SHADER_UNIFORM_FLOAT, 1);
    rlSetUniform(locK_, &fK, RL_SHADER_UNIFORM_FLOAT, 1);
    rlSetUniform(locF_, &fF, RL_SHADER_UNIFORM_FLOAT, 1);
    rlSetUniform(locR_, &fR, RL_SHADER_UNIFORM_FLOAT, 1);
    rlSetUniform(locMouse_, mouse, RL_SHADER_UNIFORM_VEC2, 1);
    rlSetUniform(locCursorOn_, &on, RL_SHADER_UNIFORM_INT, 1);
    const unsigned groups = (unsigned)((n_ + kLocalSize - 1) / kLocalSize);
    for (int s = 0; s < steps; s++) {
        rlBindShaderBuffer(buf_[cur_], 0);
        rlBindShaderBuffer(buf_[1 - cur_], 1);
        rlComputeShaderDispatch(groups, 1, 1);
        // Make this step's writes visible to the next dispatch (and to later SSBO reads).
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        cur_ = 1 - cur_;
    }
    rlDisableShader();
}

void SimGPU::Readback(std::vector<float>& out) const {
    out.resize(4 * (size_t)n_);
    if (n_ == 0) return;
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    rlReadShaderBuffer(buf_[cur_], out.data(), (unsigned)(out.size() * sizeof(float)), 0);
}
