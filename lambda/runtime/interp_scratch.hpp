#pragma once

#include "lambda-root-frame.hpp"

// Both walkers borrow contiguous Item slots from a live activation (D6.3.3).
// A missing window lets ArgumentSpan reserve independent roots instead.
struct ScratchWindow {
    uint64_t* slots;
    uint32_t* top;
    uint32_t capacity;
};

class ScratchSpan {
    uint64_t* words_ = NULL;
    uint32_t* top_ = NULL;
    uint32_t first_ = 0;
    uint32_t count_;

    void clear() {
        for (uint32_t i = 0; i < count_; ++i) words_[i] = ITEM_NULL;
    }

public:
    ScratchSpan(ScratchWindow window, uint32_t count) : count_(count) {
        if (!window.top || !window.slots) return;
        first_ = *window.top;
        if (first_ > window.capacity || count > window.capacity - first_) {
            log_error("interp: planned scratch span exceeds activation window");
            return;
        }
        words_ = window.slots + first_;
        top_ = window.top;
        *top_ += count;
        clear();
    }
    ~ScratchSpan() {
        if (!top_) return;
        if (*top_ != first_ + count_) {
            log_error("interp: scratch span lifetime is not LIFO");
            return;
        }
        clear();
        *top_ = first_;
    }

    bool valid() const { return words_ != NULL; }
    uint64_t* words() { return words_; }

    ScratchSpan(const ScratchSpan&) = delete;
    ScratchSpan& operator=(const ScratchSpan&) = delete;
};
