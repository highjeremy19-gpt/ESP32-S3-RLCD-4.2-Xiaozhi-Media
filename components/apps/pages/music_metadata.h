#pragma once
#include <stdio.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
#define MUSIC_TRACK_LIMIT 128
typedef struct {
    char filename[128];
    char title[96];
    char artist[64];
    char album[96];
    uint8_t directory;
} music_track_t;
/* Always initializes filename fallback; reads bounded ID3v2 text frames only. */
void music_track_read(music_track_t *track, FILE *file, const char *filename);
int music_find_tracks(const music_track_t *tracks, int count, const char *query,
                      int *indices, int capacity);
void music_track_label(const music_track_t *track, char *out, size_t capacity);
#ifdef __cplusplus
}
#endif
