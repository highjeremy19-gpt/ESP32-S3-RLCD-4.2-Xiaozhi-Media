"""Run the actual player scanner against a temporary 129-song library."""
from pathlib import Path
import re
import subprocess
import tempfile
ROOT = Path(__file__).resolve().parents[2]
s = (ROOT / "components/apps/pages/page_mp3.c").read_text(encoding="utf-8")
a = s.index("static void mp3_scan_files(void)")
b = s.index("/* 旋转光盘", a)
scanner = s[a:b]
prefix = r'''
#include "music_metadata.h"
#include <cassert>
#include <cstring>
#include <cstdlib>
#include <dirent.h>
#include <strings.h>
#include <string>
static const char *s_mp3_dirs[2];
#define MP3_DIR_COUNT 2
#define MAX_MP3_FILES MUSIC_TRACK_LIMIT
#define MP3_FNAME_LEN 128
#define MALLOC_CAP_SPIRAM 1
#define TAG "test"
#define ESP_LOGW(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
static int fail_after = 999;
music_track_t *heap_caps_malloc(size_t n, int) { return --fail_after < 0 ? nullptr : static_cast<music_track_t *>(malloc(n)); }
long long esp_timer_get_time() { return 2000000; }
static music_track_t *s_tracks = nullptr;
static int s_count=0, s_capacity=0, s_logged_count=-1;
static unsigned s_last_scan_ms=0;
static bool s_scanned=false;
'''
main = r'''
int main(int argc, char **argv) {
    assert(argc == 2);
    s_mp3_dirs[0]=argv[1]; s_mp3_dirs[1]=argv[1];
    for (int i=0;i<129;++i) {
        std::string path=std::string(argv[1])+"/song"+std::to_string(i)+".mp3";
        FILE *f=fopen(path.c_str(),"wb"); assert(f); fclose(f);
    }
    mp3_scan_files();
    assert(s_count==128 && s_capacity==128);
    for (int i=0;i<128;++i) {
        assert(s_tracks[i].directory==0 && s_tracks[i].title[0]);
        for (int j=0;j<i;++j) assert(strcmp(s_tracks[i].filename,s_tracks[j].filename));
    }
    free(s_tracks); s_tracks=nullptr; s_capacity=0; s_count=0;
    s_scanned=false; s_last_scan_ms=0; fail_after=1;
    mp3_scan_files();
    assert(s_count==16 && s_capacity==16); // Allocation failure retains a usable library.
    free(s_tracks);
}
'''
with tempfile.TemporaryDirectory() as tmp:
    source=Path(tmp)/"scan.cpp"
    source.write_text(prefix+scanner+main, encoding="utf-8")
    binary=Path(tmp)/"scan"
    subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror","-fsanitize=address,undefined",
                    "-I"+str(ROOT/"components/apps/pages"),str(source),
                    str(ROOT/"components/apps/pages/music_metadata.c"),"-o",str(binary)],check=True)
    subprocess.run([str(binary),tmp],check=True)
print("music scanner: 128-song cap, duplicate directories, PSRAM allocation failure passed")
