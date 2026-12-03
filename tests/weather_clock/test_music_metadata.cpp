#include "music_metadata.h"
#include <cassert>
#include <cstring>
#include <string>
#include <vector>
using namespace std::string_literals;
static void size4(std::string &s, unsigned n, bool sync) {
    for (int i = 3; i >= 0; --i) s += char((n >> (i * (sync ? 7 : 8))) & (sync ? 127 : 255));
}
static std::string frame(const char *id, const std::string &text, int version) {
    std::string s(id); size4(s, text.size(), version == 4); s += "\0\0"s; return s + text;
}
static music_track_t read(const std::string &data, const char *name="周杰伦 - 夜曲.mp3") {
    FILE *f=tmpfile(); assert(f); fwrite(data.data(),1,data.size(),f); rewind(f);
    music_track_t t{}; music_track_read(&t,f,name); fclose(f); return t;
}
int main() {
    auto t=read(""); assert(!strcmp(t.title,"夜曲")); assert(!strcmp(t.artist,"周杰伦"));
    // Some Chinese MP3s label GBK bytes as ISO-8859-1. Keep the filename
    // rather than replace it with invisible Latin-1/C1 characters.
    for (auto raw : {"\0\xd4\xb0\xd3\xce\xbb\xe1"s,
                     "\0\xb8\xe6\xb0\xd7\xc6\xf8\xc7\xf2"s}) {
        std::string body=frame("TIT2",raw,3), header="ID3\3\0\0"s;
        size4(header,body.size(),true);
        t=read(header+body,"《园游会》-周杰伦.mp3");
        auto fallback=read("","《园游会》-周杰伦.mp3");
        assert(!strcmp(t.title,fallback.title));
    }
    // UTF-8 written under encoding 0 can be decoded without guessing GBK.
    {
        std::string body=frame("TIT2",std::string(1,0)+"告白气球",3), header="ID3\3\0\0"s;
        size4(header,body.size(),true); t=read(header+body);
        assert(!strcmp(t.title,"告白气球"));
    }
    for (int v : {3,4}) {
        std::string body=frame("TIT2",std::string(1,3)+"晴天",v)+frame("TPE1",std::string(1,3)+"周杰伦",v)+frame("TALB",std::string(1,3)+"叶惠美",v);
        std::string tag="ID3"; tag+=char(v); tag+='\0'; tag+='\0'; size4(tag,body.size(),true);
        t=read(tag+body); assert(!strcmp(t.title,"晴天")); assert(!strcmp(t.album,"叶惠美"));
    }
    std::string utf16="\1\xff\xfe"s+"\x1c\x59\xf2\x66"s;
    std::string b=frame("TIT2",utf16,3), tag="ID3\3\0\0"s; size4(tag,b.size(),true);
    t=read(tag+b); assert(!strcmp(t.title,"夜曲"));
    // v2.4 extended header length includes its own size field.
    b="\0\0\0\6\1\0"s+frame("TIT2",std::string(1,3)+"晴天",4);
    tag="ID3\4\0\x40"s; size4(tag,b.size(),true);
    t=read(tag+b); assert(!strcmp(t.title,"晴天"));
    // v2.3 extended header length excludes its size field.
    b="\0\0\0\6\0\0\0\0\0\0"s+frame("TIT2",std::string(1,3)+"晴天",3);
    tag="ID3\3\0\x40"s; size4(tag,b.size(),true);
    t=read(tag+b); assert(!strcmp(t.title,"晴天"));
    t=read("ID3\4\0\0\x7f\x7f\x7f\x7f"s); assert(!strcmp(t.title,"夜曲"));
    std::vector<music_track_t> tracks(MUSIC_TRACK_LIMIT);
    for(auto &x:tracks) music_track_read(&x,nullptr,"其他.mp3");
    music_track_read(&tracks[127],nullptr,"周杰伦 - 夜曲.mp3");
    int hits[6]; assert(music_find_tracks(tracks.data(),128,"夜曲",hits,6)==1 && hits[0]==127);
    assert(music_find_tracks(tracks.data(),128,"周杰伦 夜曲",hits,6)==1);
    assert(music_find_tracks(tracks.data(),128,"周杰伦的夜曲",hits,6)==1);
    tracks[0]=tracks[127]; assert(music_find_tracks(tracks.data(),128,"夜曲",hits,6)==2);
    strcpy(tracks[0].artist,"另一歌手");
    assert(music_find_tracks(tracks.data(),128,"周杰伦 夜曲",hits,6)==1 && hits[0]==127);
    strcpy(tracks[127].album,"十一月的萧邦");
    assert(music_find_tracks(tracks.data(),128,"十一月的萧邦",hits,6)==1 && hits[0]==127);
    // v2.2 three-byte frame IDs and lengths.
    b="TT2\0\0\7"s+std::string(1,3)+"晴天"; tag="ID3\2\0\0"s; size4(tag,b.size(),true);
    t=read(tag+b); assert(!strcmp(t.title,"晴天"));
    // Artwork is skipped rather than read into a tag-sized buffer.
    b=frame("APIC",std::string(8192,'x'),4)+frame("TIT2",std::string(1,3)+"晴天",4);
    tag="ID3\4\0\0"s; size4(tag,b.size(),true);
    t=read(tag+b); assert(!strcmp(t.title,"晴天"));
    // Malformed UTF-8 must preserve the filename fallback.
    b=frame("TIT2","\3\xff\xff"s,4); tag="ID3\4\0\0"s; size4(tag,b.size(),true);
    t=read(tag+b); assert(!strcmp(t.title,"夜曲"));
    assert(music_find_tracks(tracks.data(),128,"",hits,6)==0);
    assert(music_find_tracks(tracks.data(),128,"不存在",hits,6)==0);
    puts("music metadata and 128-track matching passed");
}
