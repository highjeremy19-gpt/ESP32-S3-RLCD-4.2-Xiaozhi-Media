"""Exercise the production duration estimator with real MPEG headers and large ID3 tags."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
src = (ROOT / "components/services/audio_player/audio_player.c").read_text(encoding="utf-8")
start = src.index("static int64_t estimate_total_samples(")
brace = src.index("{", start)
depth, end = 1, brace + 1
while depth:
    depth += (src[end] == "{") - (src[end] == "}")
    end += 1
estimator = src[start:end]
start = src.index("static void mp3_update_progress(")
end = src.index("\n}", start) + 2
progress = src[start:end]
prefix = r'''
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#define MINIMP3_IMPLEMENTATION
#include "minimp3.h"
struct NativeAllocation {
    void *pointer;
    template<class T> operator T*() const { return static_cast<T*>(pointer); }
};
#define malloc(n) NativeAllocation{std::malloc(n)}
#define MALLOC_CAP_SPIRAM 0
#define heap_caps_malloc(n,c) malloc(n)
#define ESP_LOGD(...) ((void)0)
#define ESP_LOGI(...) ((void)0)
static int s_mp3_sample_rate;
static int64_t s_mp3_audio_offset, s_file_size, s_elapsed_samples, s_total_samples;
static int s_mp3_buf_len, s_mp3_buf_pos, s_progress;
static FILE *s_mp3_file;
'''
main = r'''
int main() {
    for (int tag_size : {0, 128, 65536, 524288}) {
        std::string data;
        if (tag_size) {
            data="ID3"; data+=char(3); data+=char(0); data+=char(0);
            for (int shift : {21,14,7,0}) data+=char((tag_size>>shift)&127);
            data+=std::string(tag_size,0);
        }
        std::string frame(417,0);
        frame[0]=char(0xff); frame[1]=char(0xfb); frame[2]=char(0x90); frame[3]=char(0x64);
        for (int i=0;i<100;++i) data+=frame;
        FILE *f=tmpfile(); assert(f); fwrite(data.data(),1,data.size(),f);
        s_mp3_sample_rate=0;
        auto samples=estimate_total_samples(f,data.size()); fclose(f);
        fprintf(stderr,"ID3 bytes=%d, estimated samples=%lld\n",tag_size,(long long)samples);
        assert(samples==100*1152);
        assert(s_mp3_sample_rate==44100);
        s_total_samples=samples; s_elapsed_samples=0; s_progress=0;
        mp3_update_progress(1152*25); assert(s_progress==250);
        mp3_update_progress(1152*25); assert(s_progress==500);
        mp3_update_progress(1152*50); assert(s_progress==1000);
    }
    // An unavailable duration still follows consumed audio, excluding read-ahead and tags.
    s_mp3_file=tmpfile(); assert(s_mp3_file);
    s_file_size=110000; s_mp3_audio_offset=10000;
    s_total_samples=0; s_elapsed_samples=0; s_progress=0;
    s_mp3_buf_len=4096; s_mp3_buf_pos=0;
    fseek(s_mp3_file,39096,SEEK_SET); mp3_update_progress(1152); assert(s_progress==250);
    fseek(s_mp3_file,64096,SEEK_SET); mp3_update_progress(1152); assert(s_progress==500);
    fclose(s_mp3_file); s_mp3_file=nullptr;
    puts("music progress: plain, small and oversized ID3 tags passed");
}
'''
with tempfile.TemporaryDirectory() as d:
    p=Path(d); (p/"test.cpp").write_text(prefix+estimator+progress+main,encoding="utf-8")
    subprocess.run(["g++","-std=c++17","-Wall","-Wextra","-Werror","-Wno-unused-function",
                    "-g","-fsanitize=address,undefined","-I"+str(ROOT/"components/services/audio_player"),
                    str(p/"test.cpp"),"-o",str(p/"test")],check=True)
    subprocess.run([str(p/"test")],check=True)
