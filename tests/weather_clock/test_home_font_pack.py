"""Compare retained symbols byte for byte with the original full font pack."""
from pathlib import Path
import hashlib
import json
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
EXPECTED = json.loads(Path(__file__).with_name("home_font_hashes.json").read_text())
PROGRAM = r'''#include "vendor/home_fonts.h"
#include "vendor/home_font_data.h"
#include <cassert>
#include <cstring>
#include <fstream>
#include <string>
using namespace home_fonts;
template<size_t N> void dump(const char *folder,const char *name,
                             const uint16_t (&points)[N],int size) {
    std::ofstream stream(std::string(folder)+"/"+name,std::ios::binary);
    for(auto point:points) {
        const auto *pixels=glyph(point,size,false);assert(pixels);
        assert(pixels==glyph(point,size,true));
        stream.put(char(point&255));stream.put(char(point>>8));
        stream.write(reinterpret_cast<const char*>(pixels),(size*size+7)/8);
    }
}
int main(int argc,char **argv) {
    assert(argc==2);
    dump(argv[1],"symbols16",symbol16_codepoints,16);
    dump(argv[1],"symbols20",symbol20_codepoints,20);
    dump(argv[1],"symbols24",symbol24_codepoints,24);
    assert(!glyph(0x41,16,false));assert(!glyph(0x5929,16,false));
    assert(!glyph(0x1f600,16,false));assert(!glyph(0x00b0,12,false));
    assert(glyph(0x00b0,16,false));assert(glyph(0x00b7,16,false));
    assert(glyph(0x00b0,24,false));
    const auto *a=glyph(0x00b0,16,false);
    uint8_t saved[32];std::memcpy(saved,a,sizeof(saved));
    glyph(0x00b0,24,false);glyph(0x00b7,20,false);
    assert(std::memcmp(a,saved,sizeof(saved))==0);
}
'''
with tempfile.TemporaryDirectory(prefix="home-font-pack-") as folder:
    folder = Path(folder)
    source = folder / "check.cpp"
    source.write_text(PROGRAM)
    binary = folder / "check"
    subprocess.run(["g++", "-std=c++17", "-Wall", "-Wextra", "-Werror",
                    "-fsanitize=address,undefined",
                    "-I"+str(ROOT/"components/apps/pages/weather_clock"), str(source),
                    str(ROOT/"components/apps/pages/weather_clock/home_fonts.cpp"),
                    "-o", str(binary)], check=True)
    subprocess.run([str(binary), str(folder)], check=True)
    for name, expected in EXPECTED.items():
        actual = hashlib.sha256((folder/name).read_bytes()).hexdigest()
        assert actual == expected, (name, expected, actual)
print("Desktop symbols: all retained pixels match original SHA256; stable pointers and sanitizers passed")
