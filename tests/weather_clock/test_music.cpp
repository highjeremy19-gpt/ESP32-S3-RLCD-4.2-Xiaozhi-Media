#include "music_control.h"
#include <cassert>
#include <cstdio>
#include <cstring>

int main() {
    // 1. Title normalization
    {
        char out[64]{};
        music_normalize_title("  夜曲.mp3 ", out, sizeof(out));
        assert(std::strcmp(out, "夜曲") == 0);

        music_normalize_title("《晴天》", out, sizeof(out));
        assert(std::strcmp(out, "晴天") == 0);

        music_normalize_title("  《Hotel California.MP3》 ", out, sizeof(out));
        assert(std::strcmp(out, "Hotel California") == 0);

        music_normalize_title("   ", out, sizeof(out));
        assert(out[0] == '\0');
    }

    // 2. Track matching: exact, case-insensitive, substring, multiple candidates, not found
    {
        const char *tracks[] = {
            "周杰伦 - 晴天.mp3",
            "晴天.mp3",
            "夜曲.MP3",
            "周杰伦 - 夜的第七章.mp3",
            "Hotel California.mp3",
            "California Dreamin.mp3",
        };
        const int count = static_cast<int>(sizeof(tracks) / sizeof(tracks[0]));
        int hits[6]{};

        // Exact title takes priority over substring matches
        int n = music_match_tracks(tracks, count, "《晴天》", hits, 6);
        assert(n == 1 && hits[0] == 1);

        // Case-insensitive exact match with extension
        n = music_match_tracks(tracks, count, "hotel california.mp3", hits, 6);
        assert(n == 1 && hits[0] == 4);

        // Unique substring match
        n = music_match_tracks(tracks, count, "第七章", hits, 6);
        assert(n == 1 && hits[0] == 3);

        // Multiple substring matches (Chinese)
        n = music_match_tracks(tracks, count, "夜", hits, 6);
        assert(n == 2 && hits[0] == 2 && hits[1] == 3);

        // Multiple substring matches (case-insensitive ASCII)
        n = music_match_tracks(tracks, count, "CALIFORNIA", hits, 6);
        assert(n == 2 && hits[0] == 4 && hits[1] == 5);

        // Not found & empty query
        assert(music_match_tracks(tracks, count, "稻香", hits, 6) == 0);
        assert(music_match_tracks(tracks, count, "  ", hits, 6) == 0);
        assert(music_match_tracks(tracks, 0, "晴天", hits, 6) == 0);
    }

    std::puts("music_control host tests passed");
    return 0;
}
