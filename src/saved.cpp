#include "saved.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace {
const char* kHeader = "# Swarmalator Field saved parameters: name<TAB>J K sigma F R N speed eta torque dt v0 omega0 species fracB JAA JAB JBA JBB KAA KAB KBA KBB";
}

std::vector<SavedParams> LoadSavedParams(const std::string& path) {
    std::vector<SavedParams> out;
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return out;
    char line[512];
    while (std::fgets(line, sizeof line, f)) {
        std::string s(line);
        while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
        if (s.empty() || s[0] == '#') continue;
        const size_t tab = s.find('\t');
        if (tab == 0 || tab == std::string::npos) continue;
        SavedParams e;
        e.name = s.substr(0, tab).substr(0, kSavedNameMax);
        // J K σ F R N speed, then optional fields older files don't have: η, τ, dt, v0, ω0, two species
        // (on, fraction of B, J matrix, K matrix)
        constexpr int kRequired = 7, kMax = 22;
        double v[kMax] = {0, 0, 0, 0, 0, 0, 0, 0, 0, model::kDt, 0, 0, 0, model::kSpeciesFracDefault};
        const char* p = s.c_str() + tab + 1;
        int k = 0;
        for (; k < kMax; k++) {
            char* end = nullptr;
            const double x = std::strtod(p, &end);
            if (end == p) break;
            v[k] = x;
            p = end;
        }
        if (k < kRequired) continue;
        e.P.J = v[0]; e.P.K = v[1]; e.P.S = v[2]; e.P.F = v[3]; e.P.R = v[4]; e.P.N = v[5]; e.P.V = v[6];
        e.P.eta = std::clamp(v[7], 0.0, model::kEtaMax);
        e.P.torque = std::clamp(v[8], -model::kTorqueMax, model::kTorqueMax);
        e.P.dt = std::clamp(v[9], model::kDtMin, model::kDtMax);
        e.P.etaOn = e.P.eta > 0;
        e.P.torqueOn = e.P.torque != 0;
        e.P.dtOn = e.P.dt != model::kDt;
        e.P.v0 = std::clamp(v[10], -model::kV0Max, model::kV0Max);
        e.P.v0On = e.P.v0 != 0;
        e.P.omega0 = std::clamp(v[11], -model::kOmega0Max, model::kOmega0Max);
        e.P.omega0On = e.P.omega0 != 0;
        e.P.sp.on = v[12] != 0;
        e.P.fracB = std::clamp(v[13], 0.0, 1.0);
        for (int m = 0; m < 4; m++) {
            e.P.sp.J[m] = k > 14 + m ? v[14 + m] : e.P.J;  // missing matrix entries: the plain J, K
            e.P.sp.K[m] = k > 18 + m ? v[18 + m] : e.P.K;
        }
        out.push_back(e);
    }
    std::fclose(f);
    return out;
}

bool WriteSavedParams(const std::string& path, const std::vector<SavedParams>& list) {
    // Write a temp file first so a failed write can't destroy the existing list.
    const std::string tmp = path + ".tmp";
    FILE* f = std::fopen(tmp.c_str(), "wb");
    if (!f) return false;
    bool ok = std::fprintf(f, "%s\n", kHeader) > 0;
    for (const auto& e : list) {
        const auto& P = e.P;
        ok = ok && std::fprintf(f, "%s\t%.10g %.10g %.10g %.10g %.10g %.10g %.10g %.10g %.10g %.10g %.10g %.10g"
                                " %d %.10g %.10g %.10g %.10g %.10g %.10g %.10g %.10g %.10g\n",
                                e.name.c_str(), P.J, P.K, P.S, P.F, P.R, P.N, P.V, P.EtaEff(), P.TorqueEff(),
                                P.DtEff(), P.V0Eff(), P.Omega0Eff(), P.sp.on ? 1 : 0, P.fracB, P.sp.J[0],
                                P.sp.J[1], P.sp.J[2], P.sp.J[3], P.sp.K[0], P.sp.K[1], P.sp.K[2], P.sp.K[3]) > 0;
    }
    ok = (std::fclose(f) == 0) && ok;
    if (!ok) { std::remove(tmp.c_str()); return false; }
    std::remove(path.c_str());  // rename() won't replace an existing file on Windows
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}
