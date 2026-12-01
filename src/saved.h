// Named parameter sets saved by the user (addition, not in the reference: user request).
// Stored as text next to the executable, one set per line: name<TAB>J K σ F R N speed [η].
// η (phase noise) was added later; lines without it load with η = 0.
#pragma once
#include "model.h"

#include <string>
#include <vector>

struct SavedParams {
    std::string name;
    model::Params P;
};

constexpr int kSavedNameMax = 32;  // bytes (UTF-8), excluding the terminator

// Missing or unreadable file -> empty list. Malformed lines are skipped.
std::vector<SavedParams> LoadSavedParams(const std::string& path);
bool WriteSavedParams(const std::string& path, const std::vector<SavedParams>& list);
