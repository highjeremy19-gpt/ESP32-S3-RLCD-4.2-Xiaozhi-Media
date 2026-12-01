#include "weather_city.h"
#include <cassert>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
using namespace weather_clock;
int main(int argc,char **argv) {
    if(argc==3) {
        std::ifstream file(argv[2]);std::string json((std::istreambuf_iterator<char>(file)),{});
        CityQuery live{};CityLocation city{};assert(prepare_city_query(argv[1],live));
        assert(parse_city_search(json.data(),json.size(),live,city)==CitySearchResult::Found);
        std::printf("Live geocoding: %s %.5f %.5f\n",city.name,double(city.latitude),double(city.longitude));
        return 0;
    }
    CityQuery q{};char url[384];
    assert(prepare_city_query("佛山",q));assert(!std::strcmp(q.name,"佛山市"));
    assert(city_search_url(q,url,sizeof(url)) && std::strstr(url,"%E4%BD%9B"));
    assert(prepare_city_query("朝阳市,辽宁",q));assert(!std::strcmp(q.region,"辽宁"));
    assert(!prepare_city_query("",q));assert(!prepare_city_query("a\n",q));
    assert(!prepare_city_query("上海\"",q));
    assert(prepare_city_query("佛山",q));
    const char *one=R"({"results":[{"name":"佛山市","latitude":23.02677,"longitude":113.13148,"admin1":"广东"}]})";
    CityLocation result{};
    assert(parse_city_search(one,std::strlen(one),q,result)==CitySearchResult::Found);
    assert(!std::strcmp(result.name,"佛山市") && result.latitude>23 && result.latitude<24);
    const char *many=R"({"results":[{"name":"朝阳市","latitude":41.57,"longitude":120.45,"admin1":"辽宁"},{"name":"朝阳市","latitude":30,"longitude":110,"admin1":"其他"}]})";
    assert(prepare_city_query("朝阳市",q));
    assert(parse_city_search(many,std::strlen(many),q,result)==CitySearchResult::Ambiguous);
    assert(prepare_city_query("朝阳市,辽宁",q));
    assert(parse_city_search(many,std::strlen(many),q,result)==CitySearchResult::Found);
    assert(result.latitude>41);
    assert(prepare_city_query("朝阳市,辽宁省",q));
    assert(parse_city_search(many,std::strlen(many),q,result)==CitySearchResult::Found);
    assert(parse_city_search("{}",2,q,result)==CitySearchResult::NotFound);
    assert(parse_city_search("bad",3,q,result)==CitySearchResult::Invalid);
    const char *bad=R"({"results":[{"name":"朝阳市","latitude":999,"longitude":120}]})";
    assert(parse_city_search(bad,std::strlen(bad),q,result)!=CitySearchResult::Found);
}
