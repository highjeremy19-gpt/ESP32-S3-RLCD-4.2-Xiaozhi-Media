#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Pure host-testable filename helpers (zero ESP-IDF dependencies). */

static inline char music_ascii_lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + ('a' - 'A')) : c;
}

static inline bool music_is_space(char c) {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

/* Strips trailing ".mp3" (case-insensitive) and trims ASCII whitespace / 《》 brackets. */
static inline void music_normalize_title(const char *src, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (!src) return;

    const char *s = src;
    size_t len = strlen(s);
    while (len > 0 && music_is_space(*s)) { s++; len--; }
    while (len > 0 && music_is_space(s[len - 1])) { len--; }

    /* Strip UTF-8 《 (E3 80 8A) and 》 (E3 80 8B) if wrapped */
    if (len >= 3 && (unsigned char)s[0] == 0xE3 && (unsigned char)s[1] == 0x80 && (unsigned char)s[2] == 0x8A) {
        s += 3; len -= 3;
    }
    if (len >= 3 && (unsigned char)s[len - 3] == 0xE3 && (unsigned char)s[len - 2] == 0x80 && (unsigned char)s[len - 1] == 0x8B) {
        len -= 3;
    }
    while (len > 0 && music_is_space(*s)) { s++; len--; }
    while (len > 0 && music_is_space(s[len - 1])) { len--; }

    /* Strip trailing .mp3 (case-insensitive) */
    if (len > 4 && s[len - 4] == '.' &&
        music_ascii_lower(s[len - 3]) == 'm' &&
        music_ascii_lower(s[len - 2]) == 'p' &&
        s[len - 1] == '3') {
        len -= 4;
    }
    while (len > 0 && music_is_space(s[len - 1])) { len--; }

    if (len >= cap) len = cap - 1;
    memcpy(out, s, len);
    out[len] = '\0';
}

static inline bool music_eq_ci(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (music_ascii_lower(*a) != music_ascii_lower(*b)) return false;
        a++; b++;
    }
    return *a == '\0' && *b == '\0';
}

static inline bool music_contains_ci(const char *haystack, const char *needle) {
    if (!haystack || !needle || !needle[0]) return false;
    size_t nlen = strlen(needle);
    size_t hlen = strlen(haystack);
    if (nlen > hlen) return false;
    for (size_t i = 0; i <= hlen - nlen; ++i) {
        size_t j = 0;
        while (j < nlen && music_ascii_lower(haystack[i + j]) == music_ascii_lower(needle[j])) {
            ++j;
        }
        if (j == nlen) return true;
    }
    return false;
}

/* Matches `query` against `names[0..count-1]`.
 * Priority:
 *   1. Exact case-insensitive match on normalized title -> returns 1, out_indices[0] = idx.
 *   2. Substring case-insensitive match on normalized title -> returns total match count,
 *      storing up to `max_out` indices in `out_indices`.
 * Returns 0 if no match or query is empty. */
static inline int music_match_tracks(const char *const *names, int count,
                                     const char *query,
                                     int *out_indices, int max_out) {
    if (!names || count <= 0 || !query) return 0;
    char norm_q[128];
    music_normalize_title(query, norm_q, sizeof(norm_q));
    if (!norm_q[0]) return 0;

    char norm_name[128];
    /* Pass 1: exact match */
    for (int i = 0; i < count; ++i) {
        if (!names[i]) continue;
        music_normalize_title(names[i], norm_name, sizeof(norm_name));
        if (music_eq_ci(norm_name, norm_q)) {
            if (out_indices && max_out > 0) out_indices[0] = i;
            return 1;
        }
    }
    /* Pass 2: substring match */
    int matched = 0;
    for (int i = 0; i < count; ++i) {
        if (!names[i]) continue;
        music_normalize_title(names[i], norm_name, sizeof(norm_name));
        if (music_contains_ci(norm_name, norm_q)) {
            if (out_indices && matched < max_out) out_indices[matched] = i;
            matched++;
        }
    }
    return matched;
}

/* Runtime control API (implemented in page_mp3.c). */

/* Called by Xiaozhi network worker. Executes synchronously on the main task via semaphore handoff.
 * Sets `*out_needs_handoff = true` when playback should begin/resume after Xiaozhi's TTS finishes. */
bool music_control_mcp(const char *action, const char *query,
                       char *reply, size_t cap, bool *out_needs_handoff);

/* Main task only (OS service tick + screensaver loop). Drives MCP handoff and background auto-next. */
void music_background_tick(void);

/* Main task only. Saves active playback state/progress and stops MP3 cleanly before Xiaozhi uses audio. */
void music_suspend_for_xiaozhi(void);

/* Main task only. Called after Xiaozhi releases audio; starts deferred track or resumes suspended music. */
void music_resume_after_xiaozhi(void);

/* Main task only. Cancel a voice-selected track without losing the previous saved position. */
void music_cancel_pending_playback(void);

/* True while MP3 is playing or transitioning to the next track. */
bool music_is_active_playback(void);

/* Copies the current playing song title (ID3 label or normalized filename) when active. */
bool music_get_current_title(char *out, size_t cap);

/* Consumes a pending one-shot toast (e.g. "正在播放：歌名"). */
bool music_take_toast(char *out, size_t cap);

#ifdef __cplusplus
}
#endif
