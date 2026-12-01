"""Link the actual file-player minimp3 with symbols also exported by the codec."""
from pathlib import Path
import subprocess, tempfile
root = Path(__file__).resolve().parents[2]
player=(root/'components/services/audio_player/audio_player.c').read_text(encoding='utf-8')
definitions=player[player.index('#define MINIMP3_IMPLEMENTATION'):player.index('#include "audio_player.h"')]
with tempfile.TemporaryDirectory() as tmp:
    src=Path(tmp)/'decoder.c'; other=Path(tmp)/'codec.c'; exe=Path(tmp)/'test'
    src.write_text(definitions+'\n#include "minimp3.h"\nint main(void) { mp3dec_t dec; mp3dec_init(&dec); return 0; }\n')
    other.write_text('void mp3dec_init(void) {}\nint mp3dec_decode_frame(void) {return 0;}\n')
    subprocess.run(['cc','-std=c11','-I'+str(root/'components/services/audio_player'),str(src),str(other),'-lm','-o',str(exe)],check=True)
    subprocess.run([str(exe)],check=True)
print('file MP3 decoder and codec symbols coexist PASS')
