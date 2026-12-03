#include "saved.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>

namespace {
const char* kHeader = "# Swarmalator Field saved parameters: name<TAB>J K sigma F R N speed eta torque";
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
        double v[9] = {0, 0, 0, 0, 0, 0, 0, 0, 0};
        const char* p = s.c_str() + tab + 1;
        int k = 0;
        for (; k < 7; k++) {
            char* end = nullptr;
            v[k] = std::strtod(p, &end);
            if (end == p) break;
            p = end;
        }
        if (k < 7) continue;
        {  // optional 8th field: η (older files don't have it)
            char* end = nullptr;
            const double eta = std::strtod(p, &end);
            if (end != p && eta >= 0) v[7] = eta;
            if (end != p) {  // optional 9th field: torque τ
                p = end;
                const double tq = std::strtod(p, &end);
                if (end != p) v[8] = std::clamp(tq, -model::kTorqueMax, model::kTorqueMax);
            }
        }
        e.P.J = v[0]; e.P.K = v[1]; e.P.S = v[2]; e.P.F = v[3]; e.P.R = v[4]; e.P.N = v[5]; e.P.V = v[6];
        e.P.eta = v[7];
        e.P.torque = v[8];
        e.P.etaOn = e.P.eta > 0;
        e.P.torqueOn = e.P.torque != 0;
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
        ok = ok && std::fprintf(f, "%s\t%.10g %.10g %.10g %.10g %.10g %.10g %.10g %.10g %.10g\n", e.name.c_str(),
                                P.J, P.K, P.S, P.F, P.R, P.N, P.V, P.EtaEff(), P.TorqueEff()) > 0;
    }
    ok = (std::fclose(f) == 0) && ok;
    if (!ok) { std::remove(tmp.c_str()); return false; }
    std::remove(path.c_str());  // rename() won't replace an existing file on Windows
    return std::rename(tmp.c_str(), path.c_str()) == 0;
}
