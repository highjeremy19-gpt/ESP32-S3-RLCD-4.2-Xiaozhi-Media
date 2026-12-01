#pragma once
#include <cstddef>
#include <cstdio>
#include <cstring>
namespace weather_clock {
struct CityQuery {char name[64]{},region[32]{};};
struct CityLocation {char name[32]{};float latitude{},longitude{};};
enum class CitySearchResult {Found,NotFound,Ambiguous,Invalid};
inline bool city_region_matches(const char *a,const char *b) {
    size_t x=std::strlen(a),y=std::strlen(b);
    if(x>=3 && (!std::strcmp(a+x-3,"省") || !std::strcmp(a+x-3,"市")))x-=3;
    if(y>=3 && (!std::strcmp(b+y-3,"省") || !std::strcmp(b+y-3,"市")))y-=3;
    return x==y && !std::memcmp(a,b,x);
}
inline bool prepare_city_query(const char *input,CityQuery &out) {
    if(!input || !input[0] || std::strlen(input)>=96)return false;
    for(const unsigned char *p=reinterpret_cast<const unsigned char*>(input);*p;++p)
        if(*p<32 || *p=='"' || *p=='\\')return false;
    CityQuery q{};const char *comma=std::strchr(input,',');
    size_t n=comma?size_t(comma-input):std::strlen(input);
    while(n && input[n-1]==' ')--n;
    while(n && *input==' '){++input;--n;}
    if(!n || n>=sizeof(q.name)-3)return false;
    std::memcpy(q.name,input,n);
    if(comma) {
        const char *region=comma+1;while(*region==' ')++region;
        size_t r=std::strlen(region);while(r && region[r-1]==' ')--r;
        if(!r || r>=sizeof(q.region) || std::strchr(region,','))return false;
        std::memcpy(q.region,region,r);
    }
    // Short Han city names usually need their administrative suffix in GeoNames.
    bool han=n%3==0;
    for(size_t i=0;han && i<n;i+=3) {
        const auto *p=reinterpret_cast<const unsigned char*>(q.name+i);
        unsigned cp=((p[0]&15u)<<12)|((p[1]&63u)<<6)|(p[2]&63u);
        han=p[0]>=0xe4 && p[0]<=0xe9 && (p[1]&0xc0)==0x80 &&
            (p[2]&0xc0)==0x80 && cp>=0x4e00 && cp<=0x9fff;
    }
    if(han && n<=9 && std::strcmp(q.name+n-3,"市") && std::strcmp(q.name+n-3,"县") &&
       std::strcmp(q.name+n-3,"区") && std::strcmp(q.name+n-3,"旗"))std::strcat(q.name,"市");
    out=q;return true;
}
inline bool city_search_url(const CityQuery &q,char *out,size_t capacity) {
    char encoded[192];size_t used=0;
    for(const unsigned char *p=reinterpret_cast<const unsigned char*>(q.name);*p;++p) {
        if(used+3>=sizeof(encoded))return false;
        std::snprintf(encoded+used,sizeof(encoded)-used,"%%%02X",unsigned(*p));used+=3;
    }
    encoded[used]=0;
    int n=std::snprintf(out,capacity,"https://geocoding-api.open-meteo.com/v1/search?name=%s&count=5&language=zh",encoded);
    return n>0 && size_t(n)<capacity;
}
CitySearchResult parse_city_search(const char *json,size_t length,const CityQuery &query,CityLocation &out);
}
