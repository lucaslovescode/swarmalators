#include "sim_gpu.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

#include "embedded.h"
#include "model.h"
#include "external/glad.h"  // raylib's GL loader (function pointers are exported by libraylib)
#include "raylib.h"
#include "rlgl.h"

namespace {

constexpr int kLocalSize = 256;  // must match local_size_x in step.comp / reduce.comp
constexpr int kResultVec4 = 6;   // reduce.comp result[] size
constexpr double kTimerSmoothing = 0.2;
constexpr long long kInitialRows = 8192;  // rows per frame before the first timer result at a new N

// Shaders are compiled into the executable (src/embedded.h); `name` is e.g. "shaders/step.comp".
unsigned int LoadCompute(const char* name) {
    const char* code = EmbeddedText(name);
    if (!code) {
        TraceLog(LOG_WARNING, "GPU: %s not embedded", name);
        return 0;
    }
    const unsigned int sh = rlCompileShader(code, RL_COMPUTE_SHADER);
    if (!sh) return 0;
    const unsigned int prog = rlLoadComputeShaderProgram(sh);
    glDeleteShader(sh);  // the program keeps it alive
    return prog;
}

unsigned int LoadDraw(const char* vsName, const char* fsName) {
    const char* vs = EmbeddedText(vsName);
    const char* fs = EmbeddedText(fsName);
    if (!vs || !fs) {
        TraceLog(LOG_WARNING, "GPU: %s / %s not embedded", vsName, fsName);
        return 0;
    }
    unsigned int prog = rlLoadShaderCode(vs, fs);
    if (prog == rlGetShaderIdDefault()) prog = 0;  // rlgl falls back to its default shader on failure
    return prog;
}

unsigned Groups(int n) { return (unsigned)((n + kLocalSize - 1) / kLocalSize); }

}  // namespace

const char* GpuDescription() {
    return TextFormat("%s | %s", (const char*)glGetString(GL_RENDERER), (const char*)glGetString(GL_VERSION));
}

SimGPU::~SimGPU() { Unload(); }

void SimGPU::Unload() {
    Release();
    for (auto& s : ring_) {
        if (s.fence) glDeleteSync((GLsync)s.fence);
        if (s.result) rlUnloadShaderBuffer(s.result);
    }
    for (auto& t : timers_)
        if (t.query) glDeleteQueries(1, &t.query);
    if (vao_) rlUnloadVertexArray(vao_);
    if (hist_) rlUnloadShaderBuffer(hist_);
    for (unsigned int* p : {&stepProg_, &reduceProg_, &drawProg_})
        if (*p) { rlUnloadShaderProgram(*p); *p = 0; }
    for (auto& s : ring_) s = Slot{};
    for (auto& t : timers_) t = Timer{};
    vao_ = 0;
    hist_ = 0;
    histBytes_ = 0;
    histCap_ = 0;
}

void SimGPU::Release() {
    for (auto& b : buf_)
        if (b) { rlUnloadShaderBuffer(b); b = 0; }
    for (auto& b : motion_)
        if (b) { rlUnloadShaderBuffer(b); b = 0; }
    motionValid_ = false;
    if (partials_) { rlUnloadShaderBuffer(partials_); partials_ = 0; }
    if (aux_) { rlUnloadShaderBuffer(aux_); aux_ = 0; }
    n_ = 0;
    cur_ = 0;
}

bool SimGPU::Load() {
    if (rlGetVersion() != RL_OPENGL_43) {
        TraceLog(LOG_WARNING, "GPU: OpenGL 4.3 context not available");
        return false;
    }
    stepProg_ = LoadCompute("shaders/step.comp");
    reduceProg_ = LoadCompute("shaders/reduce.comp");
    drawProg_ = LoadDraw("shaders/points.vert", "shaders/points.frag");
    if (!stepProg_ || !reduceProg_ || !drawProg_) {
        TraceLog(LOG_WARNING, "GPU: shader load failed (step %u, reduce %u, draw %u)", stepProg_, reduceProg_,
                 drawProg_);
        for (unsigned int* p : {&stepProg_, &reduceProg_, &drawProg_})
            if (*p) { rlUnloadShaderProgram(*p); *p = 0; }
        return false;
    }
    locN_ = rlGetLocationUniform(stepProg_, "uN");
    locDt_ = rlGetLocationUniform(stepProg_, "uDt");
    locJ_ = rlGetLocationUniform(stepProg_, "uJ");
    locK_ = rlGetLocationUniform(stepProg_, "uK");
    locF_ = rlGetLocationUniform(stepProg_, "uF");
    locR_ = rlGetLocationUniform(stepProg_, "uR");
    locMouse_ = rlGetLocationUniform(stepProg_, "uMouse");
    locCursorOn_ = rlGetLocationUniform(stepProg_, "uCursorOn");
    locRowBegin_ = rlGetLocationUniform(stepProg_, "uRowBegin");
    locRowEnd_ = rlGetLocationUniform(stepProg_, "uRowEnd");
    locNoise_ = rlGetLocationUniform(stepProg_, "uNoise");
    locNoiseSeed_ = rlGetLocationUniform(stepProg_, "uNoiseSeed");
    locTorque_ = rlGetLocationUniform(stepProg_, "uTorque");
    locTorqueCore2_ = rlGetLocationUniform(stepProg_, "uTorqueCore2");
    rlocN_ = rlGetLocationUniform(reduceProg_, "uN");
    rlocPass_ = rlGetLocationUniform(reduceProg_, "uPass");
    rlocGroups_ = rlGetLocationUniform(reduceProg_, "uGroups");
    rlocMotion_ = rlGetLocationUniform(reduceProg_, "uMotion");
    rlocLockTol_ = rlGetLocationUniform(reduceProg_, "uLockTol");
    locFreqAlpha_ = rlGetLocationUniform(stepProg_, "uFreqAlpha");
    locV0_ = rlGetLocationUniform(stepProg_, "uV0");
    locSpecies_ = rlGetLocationUniform(stepProg_, "uSpecies");
    locJm_ = rlGetLocationUniform(stepProg_, "uJm");
    locKm_ = rlGetLocationUniform(stepProg_, "uKm");
    dlocRings_ = rlGetLocationUniform(drawProg_, "uRings");
    dlocCam_ = rlGetLocationUniform(drawProg_, "uCam");
    dlocScale_ = rlGetLocationUniform(drawProg_, "uScale");
    dlocView_ = rlGetLocationUniform(drawProg_, "uView");
    dlocRadius_ = rlGetLocationUniform(drawProg_, "uRadius");
    dlocMode_ = rlGetLocationUniform(drawProg_, "uMode");
    dlocRect_ = rlGetLocationUniform(drawProg_, "uRect");
    dlocFrame_ = rlGetLocationUniform(drawProg_, "uFrame");
    dlocColorMode_ = rlGetLocationUniform(drawProg_, "uColorMode");
    dlocFreqCenter_ = rlGetLocationUniform(drawProg_, "uFreqCenter");
    dlocFreqScale_ = rlGetLocationUniform(drawProg_, "uFreqScale");
    dlocPlot_ = rlGetLocationUniform(drawProg_, "uPlot");
    dlocRMax_ = rlGetLocationUniform(drawProg_, "uRMax");

    vao_ = rlLoadVertexArray();  // empty VAO: core profile needs one bound to draw
    for (auto& s : ring_) s.result = rlLoadShaderBuffer(kResultVec4 * 4 * sizeof(float), nullptr, RL_DYNAMIC_READ);
    for (auto& t : timers_) glGenQueries(1, &t.query);

    // Rewind storage, allocated once and shared by every N (capacity = bytes / snapshot size).
    while (glGetError() != GL_NO_ERROR) {}
    for (long long bytes = model::kHistoryBytes; bytes >= (8ll << 20) && !hist_; bytes /= 2) {
        hist_ = rlLoadShaderBuffer((unsigned)bytes, nullptr, RL_DYNAMIC_COPY);
        if (hist_ && glGetError() != GL_NO_ERROR) { rlUnloadShaderBuffer(hist_); hist_ = 0; }
        if (hist_) histBytes_ = bytes;
    }
    TraceLog(LOG_INFO, "GPU: rewind history buffer %lld MB", histBytes_ >> 20);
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
        for (auto& b : motion_) b = rlLoadShaderBuffer((unsigned)(data.size() * sizeof(float)), nullptr, RL_DYNAMIC_COPY);
        partials_ = rlLoadShaderBuffer(Groups(N) * 3 * 4 * sizeof(float), nullptr, RL_DYNAMIC_COPY);
        aux_ = rlLoadShaderBuffer((unsigned)(data.size() * sizeof(float)), nullptr, RL_DYNAMIC_COPY);
        n_ = N;
        perRowMs_ = 0;  // cost per row scales with N: re-measure
        histCap_ = (int)std::min<long long>(model::kHistoryMaxSnapshots, histBytes_ / (16ll * N));
    }
    cur_ = 0;
    rowsDone_ = 0;
    motionValid_ = false;
    stepCounter_ = 0;  // noise = hash(particle, steps since this upload): reproducible per state
    rlUpdateShaderBuffer(buf_[cur_], data.data(), (unsigned)(data.size() * sizeof(float)), 0);
    {
        std::vector<float> aux(4 * (size_t)N, 0.0f);
        for (int i = 0; i < N; i++) {
            aux[4 * i + 0] = (float)cpu.species()[i];
            aux[4 * i + 1] = (float)cpu.rate()[i];
        }
        rlUpdateShaderBuffer(aux_, aux.data(), (unsigned)(aux.size() * sizeof(float)), 0);
    }
    generation_++;
    statsValid_ = false;
}

void SimGPU::SetOmega(const std::vector<double>& w) {
    std::vector<float> data;
    Readback(data);
    for (int i = 0; i < n_ && i < (int)w.size(); i++) data[4 * i + 3] = (float)w[i];
    rlUpdateShaderBuffer(buf_[cur_], data.data(), (unsigned)(data.size() * sizeof(float)), 0);
    std::vector<float> aux;  // the smoothed θ̇ restarts at the new ω (as SimCPU::setFreqs does)
    ReadbackAux(aux);
    for (int i = 0; i < n_ && i < (int)w.size(); i++) aux[4 * i + 1] = (float)w[i];
    rlUpdateShaderBuffer(aux_, aux.data(), (unsigned)(aux.size() * sizeof(float)), 0);
    rowsDone_ = 0;  // restart a partial step so every row of it uses the new ω
}

void SimGPU::Step(int steps, double dt, double J, double K, double F, double R, const CursorInput& c,
                  int sliceRows) {
    if (steps <= 0 || n_ == 0) return;
    long long left = (long long)steps * n_ - rowsDone_;  // finishes any partial step too
    while (left > 0) {
        const long long r = sliceRows > 0 ? std::min<long long>(sliceRows, left) : left;
        RunRows(r, dt, J, K, F, R, c);
        left -= r;
    }
}

int SimGPU::Advance(int wantSteps, double budgetMs, double dt, double J, double K, double F, double R,
                    const CursorInput& c) {
    if (wantSteps <= 0 || n_ == 0) return 0;
    const long long quota = (long long)wantSteps * n_;
    const double perRow = PerRowMs();
    long long rows = perRow > 0 ? (long long)(budgetMs / perRow) : kInitialRows;
    rows = std::max<long long>(rows, kLocalSize);  // always make some progress
    rows = std::min(rows, quota);
    return RunRows(rows, dt, J, K, F, R, c);
}

int SimGPU::RunRows(long long rows, double dt, double J, double K, double F, double R, const CursorInput& c) {
    if (!stepProg_ || n_ == 0 || rows <= 0) return 0;
    PollTimers();
    Timer& tm = timers_[timerNext_];
    const bool timing = tm.query && !tm.pending;
    if (timing) glBeginQuery(GL_TIME_ELAPSED, tm.query);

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
    const float noise = eta_ > 0 ? (float)(eta_ * std::sqrt(dt)) : 0.0f;  // Euler–Maruyama: η·sqrt(dt)
    rlSetUniform(locNoise_, &noise, RL_SHADER_UNIFORM_FLOAT, 1);
    const float alpha = (float)model::FreqSmoothAlpha(dt);
    rlSetUniform(locFreqAlpha_, &alpha, RL_SHADER_UNIFORM_FLOAT, 1);
    const float torque = (float)torque_, core2 = (float)(model::kTorqueCore * model::kTorqueCore);
    rlSetUniform(locTorque_, &torque, RL_SHADER_UNIFORM_FLOAT, 1);
    const float v0 = (float)v0_;
    rlSetUniform(locV0_, &v0, RL_SHADER_UNIFORM_FLOAT, 1);
    const int spOn = sp_.on ? 1 : 0;
    const float jm[4] = {(float)sp_.J[0], (float)sp_.J[1], (float)sp_.J[2], (float)sp_.J[3]};
    const float km[4] = {(float)sp_.K[0], (float)sp_.K[1], (float)sp_.K[2], (float)sp_.K[3]};
    rlSetUniform(locSpecies_, &spOn, RL_SHADER_UNIFORM_INT, 1);
    rlSetUniform(locJm_, jm, RL_SHADER_UNIFORM_VEC4, 1);
    rlSetUniform(locKm_, km, RL_SHADER_UNIFORM_VEC4, 1);
    rlSetUniform(locTorqueCore2_, &core2, RL_SHADER_UNIFORM_FLOAT, 1);
    int completed = 0;
    long long left = rows;
    while (left > 0) {
        const int begin = rowsDone_;
        const int end = (int)std::min<long long>(n_, begin + left);
        rlSetUniform(locRowBegin_, &begin, RL_SHADER_UNIFORM_INT, 1);
        rlSetUniform(locRowEnd_, &end, RL_SHADER_UNIFORM_INT, 1);
        rlSetUniform(locNoiseSeed_, &stepCounter_, RL_SHADER_UNIFORM_UINT, 1);
        rlBindShaderBuffer(buf_[cur_], 0);
        rlBindShaderBuffer(buf_[1 - cur_], 1);
        rlBindShaderBuffer(motion_[1 - cur_], 4);
        rlBindShaderBuffer(aux_, 5);
        rlComputeShaderDispatch(Groups(end - begin), 1, 1);
        // Make the writes visible to the next dispatch, the reduction and the draw.
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
        left -= end - begin;
        rowsDone_ = end;
        if (rowsDone_ == n_) {  // all rows of this step written: swap
            cur_ = 1 - cur_;
            rowsDone_ = 0;
            motionValid_ = true;
            stepCounter_++;
            completed++;
        }
    }
    rlDisableShader();

    if (timing) {
        glEndQuery(GL_TIME_ELAPSED);
        tm.rows = rows;
        tm.n = n_;
        tm.pending = true;
        timerNext_ = (timerNext_ + 1) % kRing;
    }
    return completed;
}

void SimGPU::PollTimers() {
    for (auto& t : timers_) {
        if (!t.pending) continue;
        GLint available = 0;
        glGetQueryObjectiv(t.query, GL_QUERY_RESULT_AVAILABLE, &available);
        if (!available) continue;
        GLuint64 ns = 0;
        glGetQueryObjectui64v(t.query, GL_QUERY_RESULT, &ns);
        t.pending = false;
        if (ns == 0 || t.rows <= 0 || t.n != n_) continue;  // per-row cost depends on N
        const double ms = (double)ns * 1e-6 / (double)t.rows;
        perRowMs_ = perRowMs_ > 0 ? perRowMs_ + (ms - perRowMs_) * kTimerSmoothing : ms;
    }
}

double SimGPU::PerRowMs() {
    PollTimers();
    return perRowMs_;
}

void SimGPU::Finish() { glFinish(); }

void SimGPU::SaveSnapshot(int slot) {
    if (!hist_ || slot < 0 || slot >= histCap_) return;
    const unsigned bytes = (unsigned)(16ll * n_);
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);  // the step's shader writes, before the copy reads
    rlCopyShaderBuffer(hist_, buf_[cur_], (unsigned)((long long)slot * bytes), 0, bytes);
}

void SimGPU::LoadSnapshot(int slot) {
    if (!hist_ || slot < 0 || slot >= histCap_) return;
    const unsigned bytes = (unsigned)(16ll * n_);
    rlCopyShaderBuffer(buf_[cur_], hist_, 0, (unsigned)((long long)slot * bytes), bytes);
    rowsDone_ = 0;
    motionValid_ = false;  // snapshots hold no velocities: angular momentum resumes after the next step
}

double SimGPU::StepMs() { return PerRowMs() * n_; }

void SimGPU::Readback(std::vector<float>& out) const {
    out.resize(4 * (size_t)n_);
    if (n_ == 0) return;
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    rlReadShaderBuffer(buf_[cur_], out.data(), (unsigned)(out.size() * sizeof(float)), 0);
}

void SimGPU::SetSpecies(const std::vector<int>& species) {
    std::vector<float> aux;
    ReadbackAux(aux);
    for (int i = 0; i < n_ && i < (int)species.size(); i++) aux[4 * i] = (float)species[i];
    rlUpdateShaderBuffer(aux_, aux.data(), (unsigned)(aux.size() * sizeof(float)), 0);
    rowsDone_ = 0;  // restart a partial step so every row of it sees the same labels
}

void SimGPU::ReadbackAux(std::vector<float>& out) const {
    out.resize(4 * (size_t)n_);
    if (n_ == 0) return;
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    rlReadShaderBuffer(aux_, out.data(), (unsigned)(out.size() * sizeof(float)), 0);
}

void SimGPU::Reduce(double lockTol) {
    if (!reduceProg_ || n_ == 0) return;
    Slot& slot = ring_[ringNext_];
    if (slot.fence) { glDeleteSync((GLsync)slot.fence); slot.fence = nullptr; }  // unread: superseded

    const int groups = (int)Groups(n_);
    rlEnableShader(reduceProg_);
    rlSetUniform(rlocN_, &n_, RL_SHADER_UNIFORM_INT, 1);
    rlSetUniform(rlocGroups_, &groups, RL_SHADER_UNIFORM_INT, 1);
    const int motion = motionValid_ ? 1 : 0;
    rlSetUniform(rlocMotion_, &motion, RL_SHADER_UNIFORM_INT, 1);
    const float tol = (float)lockTol;
    rlSetUniform(rlocLockTol_, &tol, RL_SHADER_UNIFORM_FLOAT, 1);
    rlBindShaderBuffer(buf_[cur_], 0);
    rlBindShaderBuffer(motion_[cur_], 4);
    rlBindShaderBuffer(aux_, 5);
    rlBindShaderBuffer(partials_, 2);
    rlBindShaderBuffer(slot.result, 3);
    for (int pass = 0; pass < 4; pass++) {
        rlSetUniform(rlocPass_, &pass, RL_SHADER_UNIFORM_INT, 1);
        rlComputeShaderDispatch((pass == 0 || pass == 2) ? (unsigned)groups : 1u, 1, 1);
        glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
    }
    rlDisableShader();
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);  // for the later glGetBufferSubData
    slot.fence = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    slot.generation = generation_;
    ringNext_ = (ringNext_ + 1) % kRing;
}

bool SimGPU::Stats(GpuStats& out) {
    // Newest finished slot wins; older ones are superseded. Never waits on the GPU.
    for (int k = 1; k <= kRing; k++) {
        Slot& s = ring_[(ringNext_ - k + kRing) % kRing];
        if (!s.fence) continue;
        const GLenum st = glClientWaitSync((GLsync)s.fence, 0, 0);
        if (st != GL_ALREADY_SIGNALED && st != GL_CONDITION_SATISFIED) continue;
        float r[kResultVec4 * 4];
        rlReadShaderBuffer(s.result, r, sizeof(r), 0);
        const bool current = s.generation == generation_;
        for (int j = k; j <= kRing; j++) {  // drop this and everything older
            Slot& o = ring_[(ringNext_ - j + kRing) % kRing];
            if (o.fence) { glDeleteSync((GLsync)o.fence); o.fence = nullptr; }
        }
        if (!current) break;
        stats_.comX = r[0];
        stats_.comY = r[1];
        stats_.op.Splus = std::hypot(r[4], r[5]);
        stats_.op.Sminus = std::hypot(r[6], r[7]);
        stats_.op.R = std::hypot(r[8], r[9]);
        stats_.rot.valid = r[14] != 0.0f;
        stats_.rot.Lnet = r[10];
        stats_.rot.Labs = r[11];
        stats_.rot.I = r[15];
        stats_.freq.mean = r[16];
        stats_.freq.locked = r[17];
        {  // two species, from the B sums and the totals (A = total − B)
            SpeciesStats& sp = stats_.species;
            const double fB = r[18], fA = 1 - fB;
            sp.valid = fB > 0 && fA > 0;
            if (sp.valid) {
                sp.fracB = fB;
                sp.RB = std::hypot(r[22], r[23]) / fB;
                sp.RA = std::hypot(r[8] - r[22], r[9] - r[23]) / fA;
                const double bx = r[20] / fB, by = r[21] / fB;
                const double ax = (r[0] - r[20]) / fA, ay = (r[1] - r[21]) / fA;
                const double rms = stats_.rot.I > 0 ? std::sqrt(stats_.rot.I) : 0;
                sp.seg = rms > 0 ? std::hypot(ax - bx, ay - by) / rms : 0;
            }
        }
        statsValid_ = true;
        break;
    }
    out = stats_;
    return statsValid_;
}

void SimGPU::ApplyLook() {
    const float c = (float)freqCenter_, sc = (float)std::max(freqScale_, 1e-6), rm = (float)std::max(rMax_, 1e-6);
    rlSetUniform(dlocColorMode_, &colorMode_, RL_SHADER_UNIFORM_INT, 1);
    rlSetUniform(dlocFreqCenter_, &c, RL_SHADER_UNIFORM_FLOAT, 1);
    rlSetUniform(dlocFreqScale_, &sc, RL_SHADER_UNIFORM_FLOAT, 1);
    rlSetUniform(dlocPlot_, &plot_, RL_SHADER_UNIFORM_INT, 1);
    rlSetUniform(dlocRMax_, &rm, RL_SHADER_UNIFORM_FLOAT, 1);
    const int rings = rings_ ? 1 : 0;
    rlSetUniform(dlocRings_, &rings, RL_SHADER_UNIFORM_INT, 1);
    rlBindShaderBuffer(aux_, 5);
}

void SimGPU::Draw(double camX, double camY, double scale, int W, int H, double radiusPx, double frameAngle) {
    if (!drawProg_ || n_ == 0) return;
    rlDrawRenderBatchActive();  // flush raylib's queued 2D draws (e.g. the trail fade) first
    rlEnableShader(drawProg_);
    const float cam[2] = {(float)camX, (float)camY};
    const float view[2] = {(float)W, (float)H};
    const float fs = (float)scale, fr = (float)radiusPx;
    rlSetUniform(dlocCam_, cam, RL_SHADER_UNIFORM_VEC2, 1);
    rlSetUniform(dlocScale_, &fs, RL_SHADER_UNIFORM_FLOAT, 1);
    rlSetUniform(dlocView_, view, RL_SHADER_UNIFORM_VEC2, 1);
    rlSetUniform(dlocRadius_, &fr, RL_SHADER_UNIFORM_FLOAT, 1);
    const int mode = 0;
    const float fa = (float)frameAngle;
    rlSetUniform(dlocMode_, &mode, RL_SHADER_UNIFORM_INT, 1);
    rlSetUniform(dlocFrame_, &fa, RL_SHADER_UNIFORM_FLOAT, 1);
    ApplyLook();
    rlBindShaderBuffer(buf_[cur_], 0);
    rlEnableVertexArray(vao_);
    rlDisableBackfaceCulling();  // quad winding flips with the y-down mapping
    glDrawArrays(GL_TRIANGLES, 0, 6 * n_);
    rlEnableBackfaceCulling();
    rlDisableVertexArray();
    rlDisableShader();
}

void SimGPU::DrawPhasePlot(double comX, double comY, float x, float y, float w, float h, int W, int H,
                           double radiusPx, double frameAngle) {
    if (!drawProg_ || n_ == 0) return;
    rlDrawRenderBatchActive();  // the inset frame drawn by the UI goes first
    rlEnableShader(drawProg_);
    const float com[2] = {(float)comX, (float)comY};
    const float view[2] = {(float)W, (float)H};
    const float rect[4] = {x, y, w, h};
    const float fs = 1.0f, fr = (float)radiusPx;
    const int mode = 1;
    rlSetUniform(dlocCam_, com, RL_SHADER_UNIFORM_VEC2, 1);  // uCam = the COM in this mode
    rlSetUniform(dlocScale_, &fs, RL_SHADER_UNIFORM_FLOAT, 1);
    rlSetUniform(dlocView_, view, RL_SHADER_UNIFORM_VEC2, 1);
    rlSetUniform(dlocRadius_, &fr, RL_SHADER_UNIFORM_FLOAT, 1);
    rlSetUniform(dlocMode_, &mode, RL_SHADER_UNIFORM_INT, 1);
    rlSetUniform(dlocRect_, rect, RL_SHADER_UNIFORM_VEC4, 1);
    const float fa = (float)frameAngle;
    rlSetUniform(dlocFrame_, &fa, RL_SHADER_UNIFORM_FLOAT, 1);
    ApplyLook();
    rlBindShaderBuffer(buf_[cur_], 0);
    rlEnableVertexArray(vao_);
    rlDisableBackfaceCulling();
    glDrawArrays(GL_TRIANGLES, 0, 6 * n_);
    rlEnableBackfaceCulling();
    rlDisableVertexArray();
    rlDisableShader();
}
