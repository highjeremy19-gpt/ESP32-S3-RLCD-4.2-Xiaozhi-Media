// Voice tasks only queue under Guard. HTTP and NVS stay on the internal-RAM UI task.
CityQuery city_query;
unsigned city_query_serial{};
bool city_query_pending{};
struct CityLookup {
    bool owned{};
    unsigned serial{},generation{};
    CityQuery query{};
    char url[384]{};
} city_lookup;

bool queue_city_lookup(const char *name) {
    CityQuery query{};
    if(!model || !model_mutex || !prepare_city_query(name,query))return false;
    Guard lock;city_query=query;city_query_pending=true;++city_query_serial;
    location_request=-1;
    std::strcpy(model->status,"正在查询城市，请稍候");changed=true;
    return true;
}
void cancel_city_lookup() {
    Guard lock;city_query_pending=false;++city_query_serial;
}
bool city_lookup_tick() {
    if(!model)return false;
    auto &lookup=city_lookup;
    if(lookup.owned) {
        if(std::strcmp(netc_url(),lookup.url) || netc_state()==NETC_IDLE) {
            lookup.owned=false;status("城市查询中断，请重试");return false;
        }
        bool current;
        {Guard lock;current=lookup.serial==city_query_serial;}
        current=current && lookup.generation==location_generation.load();
        auto state=netc_state();
        if(!current && state==NETC_RUN){netc_cancel();return true;}
        if(state!=NETC_DONE && state!=NETC_ERR)return true;
        CityLocation found{};CitySearchResult result=CitySearchResult::Invalid;
        if(current && state==NETC_DONE && netc_http()==200)
            result=parse_city_search(body,netc_len(),lookup.query,found);
        netc_reset();lookup.owned=false;
        if(current) {
            if(result==CitySearchResult::Found)set_location(found.latitude,found.longitude,found.name);
            else if(result==CitySearchResult::Ambiguous)status("城市重名，请补充省份后重试");
            else if(result==CitySearchResult::NotFound)status("未找到城市，请使用完整市县名称");
            else status("城市查询失败，原城市保持不变");
        }
    }
    if(http_owned || parse_pending || netc_state()!=NETC_IDLE)return false;
    {
        Guard lock;
        if(!city_query_pending)return false;
        lookup.query=city_query;lookup.serial=city_query_serial;
        lookup.generation=location_generation.load();city_query_pending=false;
    }
    if(!wifi_manager_is_connected()){status("城市查询需要连接 Wi-Fi，请联网后重试");return false;}
    if(!body)body=static_cast<char*>(heap_caps_malloc(16384,MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT));
    if(!body || !city_search_url(lookup.query,lookup.url,sizeof(lookup.url))) {
        status("内存不足，城市查询未执行");return false;
    }
    netc_req_t req{};req.url=lookup.url;req.timeout_ms=12000;req.body=body;req.body_cap=16384;
    lookup.owned=netc_start(&req);
    if(!lookup.owned) {
        if(netc_state()==NETC_ERR && !std::strcmp(netc_url(),lookup.url))netc_reset();
        status("城市查询启动失败，请重试");
    }
    return lookup.owned;
}
