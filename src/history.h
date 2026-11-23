// Rewind bookkeeping: a ring of snapshot slots (newest first) plus the simulation step count each
// was taken at. Storage lives in the backend (SimGPU buffer or a CPU array); this only tracks slots.
#pragma once
#include <algorithm>
#include <vector>

class HistoryRing {
public:
    void Reset(int capacity) {
        cap_ = std::max(0, capacity);
        head_ = 0;
        count_ = 0;
        stepAt_.assign(cap_, 0);
    }
    // Claim the slot for a new newest snapshot (overwrites the oldest when full).
    int Push(long long step) {
        if (cap_ == 0) return -1;
        const int slot = head_;
        stepAt_[slot] = step;
        head_ = (head_ + 1) % cap_;
        count_ = std::min(count_ + 1, cap_);
        return slot;
    }
    // Slot of the k-th newest snapshot (k = 0 is the newest).
    int SlotBack(int k) const { return ((head_ - 1 - k) % cap_ + cap_) % cap_; }
    long long StepBack(int k) const { return stepAt_[SlotBack(k)]; }
    // Drop the k newest snapshots (resuming from an older one discards its future).
    void DropNewest(int k) {
        k = std::min(k, count_ - 1);
        if (k <= 0) return;
        head_ = ((head_ - k) % cap_ + cap_) % cap_;
        count_ -= k;
    }
    int Count() const { return count_; }
    int Capacity() const { return cap_; }

private:
    int cap_ = 0, head_ = 0, count_ = 0;
    std::vector<long long> stepAt_;
};
