#ifndef BOOK_NAV_POLICY_H
#define BOOK_NAV_POLICY_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define BOOK_TOC_GROUP_SIZE 20u

enum {
    BOOK_TOC_ENTRY_PREV = -1,
    BOOK_TOC_ENTRY_CHAP = 0,
    BOOK_TOC_ENTRY_NEXT = 1,
};

static inline int book_nav_wrap(int cur, int delta, int count) {
    if (count <= 0) return 0;
    int next = (cur + delta) % count;
    if (next < 0) next += count;
    return next;
}

static inline uint32_t book_toc_group_count(uint32_t total, uint32_t page_size) {
    if (total == 0 || page_size == 0) return 0;
    return (total + page_size - 1u) / page_size;
}

static inline uint32_t book_toc_group_entries(uint32_t total, uint32_t page_size, uint32_t group,
                                              bool *has_prev, bool *has_next,
                                              uint32_t *start_idx, uint32_t *chap_count) {
    uint32_t gc = book_toc_group_count(total, page_size);
    if (gc == 0) {
        if (has_prev) *has_prev = false;
        if (has_next) *has_next = false;
        if (start_idx) *start_idx = 0;
        if (chap_count) *chap_count = 0;
        return 0;
    }
    if (group >= gc) group = gc - 1u;
    uint32_t st = group * page_size;
    uint32_t rem = total - st;
    uint32_t cc = (rem > page_size) ? page_size : rem;
    bool hp = (group > 0);
    bool hn = (st + cc < total);
    if (has_prev) *has_prev = hp;
    if (has_next) *has_next = hn;
    if (start_idx) *start_idx = st;
    if (chap_count) *chap_count = cc;
    return cc + (hp ? 1u : 0u) + (hn ? 1u : 0u);
}

static inline bool book_toc_entry_decode(uint32_t total, uint32_t page_size, uint32_t group,
                                         int row, int *out_kind, uint32_t *out_chap_idx) {
    bool hp = false, hn = false;
    uint32_t st = 0, cc = 0;
    uint32_t cnt = book_toc_group_entries(total, page_size, group, &hp, &hn, &st, &cc);
    if (row < 0 || (uint32_t)row >= cnt) return false;
    int r = row;
    if (hp) {
        if (r == 0) {
            if (out_kind) *out_kind = BOOK_TOC_ENTRY_PREV;
            if (out_chap_idx) *out_chap_idx = 0;
            return true;
        }
        r--;
    }
    if ((uint32_t)r < cc) {
        if (out_kind) *out_kind = BOOK_TOC_ENTRY_CHAP;
        if (out_chap_idx) *out_chap_idx = st + (uint32_t)r;
        return true;
    }
    if (hn && (uint32_t)r == cc) {
        if (out_kind) *out_kind = BOOK_TOC_ENTRY_NEXT;
        if (out_chap_idx) *out_chap_idx = 0;
        return true;
    }
    return false;
}

static inline uint32_t book_toc_group_for_chapter(uint32_t chap_idx, uint32_t total,
                                                  uint32_t page_size, int *out_row) {
    if (total == 0 || page_size == 0) {
        if (out_row) *out_row = 0;
        return 0;
    }
    if (chap_idx >= total) chap_idx = total - 1u;
    uint32_t g = chap_idx / page_size;
    int offset = (int)(chap_idx % page_size);
    if (out_row) *out_row = (g > 0 ? 1 : 0) + offset;
    return g;
}

static inline int book_pct_wheel_step_for(int pct) {
    if (pct <= 0) return 0;
    if (pct >= 100) return 20;
    return (pct + 2) / 5;
}

#ifdef __cplusplus
}
#endif

#endif /* BOOK_NAV_POLICY_H */
