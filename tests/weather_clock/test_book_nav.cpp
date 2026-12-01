#include "book_nav_policy.h"

#include <cassert>
#include <cstdio>

int main() {
    // 1. Wrap navigation (empty, single, multi)
    assert(book_nav_wrap(0, +1, 0) == 0);
    assert(book_nav_wrap(0, -1, 0) == 0);
    assert(book_nav_wrap(0, +1, 1) == 0);
    assert(book_nav_wrap(0, -1, 1) == 0);
    assert(book_nav_wrap(0, +1, 6) == 1);
    assert(book_nav_wrap(5, +1, 6) == 0);
    assert(book_nav_wrap(0, -1, 6) == 5);

    // 2. TOC grouping: 0, 1, 20, 21, 56, 3000 chapters
    assert(book_toc_group_count(0, 20) == 0);
    assert(book_toc_group_count(1, 20) == 1);
    assert(book_toc_group_count(20, 20) == 1);
    assert(book_toc_group_count(21, 20) == 2);
    assert(book_toc_group_count(56, 20) == 3);
    assert(book_toc_group_count(3000, 20) == 150);

    bool hp = false, hn = false;
    uint32_t st = 0, cc = 0;

    // 20 chapters: single group, no prev/next
    assert(book_toc_group_entries(20, 20, 0, &hp, &hn, &st, &cc) == 20);
    assert(!hp && !hn && st == 0 && cc == 20);

    // 56 chapters: group 0 -> 20 chaps + next = 21
    assert(book_toc_group_entries(56, 20, 0, &hp, &hn, &st, &cc) == 21);
    assert(!hp && hn && st == 0 && cc == 20);
    int kind = 0;
    uint32_t ch = 0;
    assert(book_toc_entry_decode(56, 20, 0, 0, &kind, &ch) && kind == BOOK_TOC_ENTRY_CHAP && ch == 0);
    assert(book_toc_entry_decode(56, 20, 0, 20, &kind, &ch) && kind == BOOK_TOC_ENTRY_NEXT);
    assert(!book_toc_entry_decode(56, 20, 0, 21, &kind, &ch));

    // 56 chapters: group 1 -> prev + 20 chaps + next = 22
    assert(book_toc_group_entries(56, 20, 1, &hp, &hn, &st, &cc) == 22);
    assert(hp && hn && st == 20 && cc == 20);
    assert(book_toc_entry_decode(56, 20, 1, 0, &kind, &ch) && kind == BOOK_TOC_ENTRY_PREV);
    assert(book_toc_entry_decode(56, 20, 1, 1, &kind, &ch) && kind == BOOK_TOC_ENTRY_CHAP && ch == 20);
    assert(book_toc_entry_decode(56, 20, 1, 20, &kind, &ch) && kind == BOOK_TOC_ENTRY_CHAP && ch == 39);
    assert(book_toc_entry_decode(56, 20, 1, 21, &kind, &ch) && kind == BOOK_TOC_ENTRY_NEXT);

    // 56 chapters: group 2 (last) -> prev + 16 chaps = 17
    assert(book_toc_group_entries(56, 20, 2, &hp, &hn, &st, &cc) == 17);
    assert(hp && !hn && st == 40 && cc == 16);
    assert(book_toc_entry_decode(56, 20, 2, 16, &kind, &ch) && kind == BOOK_TOC_ENTRY_CHAP && ch == 55);

    // 3. Auto-locate current chapter group & row
    int row = -1;
    assert(book_toc_group_for_chapter(0, 56, 20, &row) == 0 && row == 0);
    assert(book_toc_group_for_chapter(19, 56, 20, &row) == 0 && row == 19);
    assert(book_toc_group_for_chapter(20, 56, 20, &row) == 1 && row == 1); // row 0 is Prev
    assert(book_toc_group_for_chapter(55, 56, 20, &row) == 2 && row == 16);
    assert(book_toc_group_for_chapter(999, 56, 20, &row) == 2 && row == 16);

    // 4. Percent jump wheel step mapping
    assert(book_pct_wheel_step_for(-5) == 0);
    assert(book_pct_wheel_step_for(0) == 0);
    assert(book_pct_wheel_step_for(2) == 0);
    assert(book_pct_wheel_step_for(3) == 1);
    assert(book_pct_wheel_step_for(36) == 7);
    assert(book_pct_wheel_step_for(100) == 20);
    assert(book_pct_wheel_step_for(120) == 20);

    std::puts("book_nav_policy host tests passed");
    return 0;
}
