#include "os.h"
#include "os_hw.h"
#include "ui_common.h"
#include "audio_player.h"
#include "radio_service.h"
#include "radio_catalog.h"
#include "radio_web.h"
#include "radio_app.h"
#include "wifi_manager.h"
#include "music_control.h"
#include "glyph.h"
#include "font_zh.h"
#include "text_marquee.h"
#include "esp_pm.h"
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern bool xiaozhi_radio_handoff_ready(void);
static bool ready, attempted, wifi_held, waiting_web, cpu_held;
static esp_pm_lock_handle_t cpu_lock;
static atomic_bool open_requested;
static radio_snapshot_t view;
static uint32_t next_meter;
enum { METER_COLUMNS=12, METER_WINDOW_MS=100, METER_LEFT=12, METER_WIDTH=213,
       METER_TOP=152, METER_HEIGHT=56, METER_BAR_HEIGHT=METER_HEIGHT-6 };
static uint16_t meter_history[METER_COLUMNS],meter_peak;
/* Q8 display motion: peak caps have inertia; these are not audio measurements. */
static int32_t meter_caps[METER_COLUMNS],meter_velocity[METER_COLUMNS];
static size_t meter_head;
static uint32_t meter_window_start;
static bool meter_running,meter_dirty;
static unsigned other_producers;
static uint64_t other_focus;
enum { STATION_LIST_ROWS=5, FULL_STATION_LIST_ROWS=6 };
typedef struct { char id[64],name[96]; } station_choice_t;
static station_choice_t station_choices[RADIO_CATALOG_MAX];
static size_t station_cursor,station_top,station_choice_count;
static uint32_t station_catalog_revision;
static bool station_cache_valid;
static bool list_mode;
static int shown_volume=-1;
static uint32_t seen_sleep_expirations, shown_sleep_minutes;
static text_marquee_t title_scroll, choice_scroll;
static char scroll_title[96],scroll_choice[96],scroll_station_id[64],scroll_choice_id[64];
static bool scroll_list_mode;
bool radio_app_audio_acquire(unsigned producer) {
    if (other_producers & producer) return true;
    /* A failed catalog/service initialization must not disable the rest of the
     * device's audio. Initialization is attempted once, before tracking owners. */
    if (!ready && !radio_app_init()) { other_producers |= producer; return true; }
    if (!other_producers) {
        other_focus=radio_service_focus_acquire(AUDIO_FOCUS_OTHER,1000);
        if (!other_focus) return false;
    }
    other_producers |= producer; return true;
}
void radio_app_audio_release(unsigned producer) {
    other_producers &= ~producer;
    if (!other_producers && other_focus) { radio_service_focus_release(AUDIO_FOCUS_OTHER,other_focus); other_focus=0; }
}
static const char *state_name(radio_state_t s) {
    static const char *names[] = {"已停止","连接中","缓冲中","播放中","已暂停","语音/应用占用","等待 WiFi","连接失败"};
    return s >= 0 && s < (int)(sizeof(names)/sizeof(*names)) ? names[s] : "未知";
}
bool radio_app_init(void) {
    if (attempted) return ready;
    attempted = true;
    if (radio_catalog_init() != ESP_OK) return false;
    size_t n=radio_catalog_count();
    radio_station_t *refs=calloc(n,sizeof(*refs));
    radio_catalog_station_t *items=calloc(n,sizeof(*items));
    if (!refs || !items) { free(refs); free(items); return false; }
    for (size_t i=0;i<n;++i) {
        if (!radio_catalog_get(i,&items[i])) { free(refs); free(items); return false; }
        refs[i]=(radio_station_t){items[i].id,items[i].name,items[i].url,items[i].disabled};
    }
    radio_service_config_t cfg={.stations=refs,.station_count=n};
    ready=radio_service_init(&cfg)==ESP_OK;
    free(refs); free(items); return ready;
}
bool radio_app_active(void) {
    radio_snapshot_t s; return radio_service_get_snapshot(&s) && s.requested;
}
static void radio_cpu_boost_set(bool on) {
    if (on && !cpu_held) {
        if (!cpu_lock && esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "radio_cpu", &cpu_lock) != ESP_OK) return;
        if (esp_pm_lock_acquire(cpu_lock) == ESP_OK) cpu_held = true;
    } else if (!on && cpu_held) {
        esp_pm_lock_release(cpu_lock);
        cpu_held = false;
    }
}
void radio_app_background_tick(void) {
    if (!radio_app_init()) return;
    bool need=radio_app_active() || radio_web_is_running() || waiting_web;
    if (need && !wifi_held) { wifi_held=os_hw_request(OS_HW_WIFI); if(wifi_held) wifi_manager_low_latency_begin(); }
    if (!need && wifi_held) { wifi_manager_low_latency_end(); os_hw_release(OS_HW_WIFI); wifi_held=false; }
}
bool radio_get_background_title(char *out,size_t cap) {
    if(!out || !cap) return false;
    out[0]=0;
    radio_snapshot_t s;
    if(!radio_service_get_snapshot(&s) || !s.requested || s.state==RADIO_STATE_ERROR || !s.station_name[0]) return false;
    snprintf(out,cap,"%s",s.station_name);
    out[utf8_align(out,strlen(out))]=0;
    return true;
}
static void management_confirm(ui_ctx_t *ctx,int result,void *ud) {
    (void)ud;
    if (result!=0) return;
    os_dialog_pop(ctx);
    if (radio_web_is_running()) { waiting_web=false; radio_web_stop(); os_dialog_toast(ctx,"电台管理已关闭"); }
    else if (!wifi_manager_is_connected()) {
        waiting_web=true; settings_wifi_connect_open(ctx);
    } else {
        esp_err_t e=radio_web_start();
        if (e==ESP_OK) {
            char url[96];
            radio_web_get_url(url,sizeof(url));
            os_dialog_toast(ctx,url);
        } else os_dialog_toast(ctx,"管理服务启动失败");
    }
}
static void management_open(ui_ctx_t *ctx) {
    bool running=radio_web_is_running();
    os_dlg_stack_t dlg={0};
    snprintf(dlg.title,sizeof(dlg.title),"%s后台管理?",running?"关闭":"开启");
    dlg.count=2; dlg.small=true; dlg.no_footer=true; dlg.cb=management_confirm;
    snprintf(dlg.items[0],sizeof(dlg.items[0]),"%s",running?"关闭":"开启");
    snprintf(dlg.items[1],sizeof(dlg.items[1]),"取消"); os_dialog_push(ctx,&dlg);
}
static void volume_cb(ui_ctx_t *ctx,int result,void *ud) {
    (void)ud; if (result<0) return;
    audio_player_set_muted(result==0);
    if (result) audio_player_set_volume(audio_player_vol_to_percent(result));
    os_dialog_pop(ctx); ctx->needs_redraw=true;
}
/* Widths mirror radio_text(): ASCII uses half of the cell, all other
 * UTF-8 characters use one square cell. */
static int radio_text_width(const char *text,int size) {
    int width=0;
    for(const unsigned char *p=(const unsigned char *)text;*p;++p)
        if((*p&0xc0)!=0x80)width+=*p<0x80?size/2:size;
    return width;
}
static const char *radio_programme(const radio_snapshot_t *snapshot) {
    return snapshot->title;
}
static void label_fit_size(char *out,size_t cap,const char *text,int size,int width) {
    if (!cap) return;
    snprintf(out,cap,"%s",text);
    size_t len=utf8_align(out,strlen(out)); out[len]=0;
    if(width<0)return;
    if(radio_text_width(out,size)<=width)return;
    static const char ellipsis[]="\xE2\x80\xA6";
    int ellipsis_width=radio_text_width(ellipsis,size);
    if(width<ellipsis_width || cap<=sizeof(ellipsis)) { out[0]=0; return; }
    while (len && (radio_text_width(out,size)+ellipsis_width>width || len+sizeof(ellipsis)>cap)) {
        len=utf8_drop_last(out,len); out[len]=0;
    }
    memcpy(out+len,ellipsis,sizeof(ellipsis));
}
/* Freeze displayed names and IDs while the list is open. A web reorder cannot
 * make confirmation target a different station. Deleted IDs fail visibly. */
static void station_reveal(void) {
    size_t rows=list_mode?FULL_STATION_LIST_ROWS:STATION_LIST_ROWS;
    if (station_cursor<station_top) station_top=station_cursor;
    if (station_cursor>=station_top+rows) station_top=station_cursor-rows+1;
    size_t last=station_choice_count>rows?station_choice_count-rows:0;
    if (station_top>last) station_top=last;
}
static void station_cache_refresh(const char *preferred_id) {
    char keep[64]={0};
    if(preferred_id && *preferred_id)snprintf(keep,sizeof(keep),"%s",preferred_id);
    else if(station_cache_valid && station_cursor<station_choice_count)
        snprintf(keep,sizeof(keep),"%s",station_choices[station_cursor].id);
    station_choice_count=0;
    size_t n=radio_catalog_count();if(n>RADIO_CATALOG_MAX)n=RADIO_CATALOG_MAX;
    for(size_t i=0;i<n;++i) {
        radio_catalog_station_t st;
        if(!radio_catalog_get(i,&st) || st.disabled)continue;
        station_choice_t *row=&station_choices[station_choice_count++];
        snprintf(row->id,sizeof(row->id),"%s",st.id);
        snprintf(row->name,sizeof(row->name),"%s",st.name);
    }
    station_cursor=0;
    if(keep[0])for(size_t i=0;i<station_choice_count;++i)
        if(!strcmp(station_choices[i].id,keep)) { station_cursor=i; break; }
    station_catalog_revision=radio_catalog_revision();
    station_cache_valid=true;station_reveal();
}
static void station_cache_ensure(const char *preferred_id) {
    uint32_t revision=radio_catalog_revision();
    if(!station_cache_valid || revision!=station_catalog_revision)
        station_cache_refresh(preferred_id);
}
static void station_move(int delta) {
    station_cache_ensure(NULL);
    if (!station_choice_count) return;
    if (delta>0) station_cursor=(station_cursor+1)%station_choice_count;
    else station_cursor=station_cursor?station_cursor-1:station_choice_count-1;
    station_reveal();
}
static void stations_open(ui_ctx_t *ctx) {
    list_mode=false;
    station_cache_ensure(NULL);
    if(!station_choice_count){os_dialog_toast(ctx,"暂无电台");return;}
    list_mode=true;station_reveal();os_statusbar_show(false);ctx->needs_redraw=true;
}
static bool radio_state_active(radio_state_t state) {
    return state==RADIO_STATE_CONNECTING || state==RADIO_STATE_BUFFERING || state==RADIO_STATE_PLAYING;
}
static bool station_confirm_selection(ui_ctx_t *ctx) {
    station_cache_ensure(NULL);
    if(station_cursor>=station_choice_count) {
        os_dialog_toast(ctx,"暂无可用电台");
        return false;
    }
    radio_snapshot_t snap={0};
    radio_service_get_snapshot(&snap);
    const char *id=station_choices[station_cursor].id;
    bool current=snap.station_id[0] && !strcmp(snap.station_id,id);
    bool ok;
    if(current && radio_state_active(snap.state)) ok=radio_service_submit(RADIO_CMD_PAUSE,0);
    else if(current) ok=radio_service_submit(RADIO_CMD_PLAY,0);
    else ok=radio_catalog_play_id(id);
    if(!ok && !current) {
        station_cache_refresh(NULL);
        os_dialog_toast(ctx,"电台已变化，请重新选择");
    }
    ctx->needs_redraw=true;
    return ok;
}
static void station_play(ui_ctx_t *ctx) {
    if(!station_confirm_selection(ctx))return;
    list_mode=false;os_statusbar_show(true);ctx->needs_redraw=true;
}
static void sleep_cb(ui_ctx_t *ctx,int result,void *ud) {
    (void)ud;
    if(result<0)return;
    if(!radio_service_set_sleep_timer((unsigned)result*15)) {
        os_dialog_toast(ctx,"定时设置失败");return;
    }
    os_dialog_clear_all(ctx);ctx->needs_redraw=true;
}
static void menu_cb(ui_ctx_t *ctx,int result,void *ud) {
    (void)ud;
    if(result==0) { os_dialog_clear_all(ctx); os_pop_to_main(ctx); }
    else if(result==1) { os_dialog_clear_all(ctx); stations_open(ctx); }
    else if(result==2) {
        static const char *const labels[]={"0(静音)","1","2","3","4","5","6","7","8","9"};
        os_dialog_wheel(ctx,labels,10,audio_player_is_muted()?0:audio_player_vol_to_step(audio_player_get_volume()),volume_cb);
    } else if(result==3) { radio_service_stop(); os_dialog_clear_all(ctx); os_pop_to_main(ctx); }
    else if(result==4) management_open(ctx);
    else if(result==5) {
        static const char *const labels[]={"关闭定时","15 分钟","30 分钟","45 分钟","60 分钟",
            "75 分钟","90 分钟","105 分钟","120 分钟"};
        radio_snapshot_t snap={0};radio_service_get_snapshot(&snap);
        unsigned minutes=(snap.sleep_remaining_seconds+59)/60;
        os_dialog_wheel(ctx,labels,9,(int)((minutes+14)/15),sleep_cb);
    }
}
static void menu_open(ui_ctx_t *ctx) {
    const char *items[]={"后台播放","电台列表","音量","停止并退出","电台管理","定时退出"};
    os_dialog_list(ctx,"电台操作",items,6,0,menu_cb,NULL);
}
static size_t radio_char_bytes(const char *s) {
    unsigned char c=(unsigned char)*s;
    size_t n=c<0x80?1:(c&0xe0)==0xc0?2:(c&0xf0)==0xe0?3:(c&0xf8)==0xf0?4:1;
    for(size_t i=1;i<n;++i)if(!s[i] || ((unsigned char)s[i]&0xc0)!=0x80)return 1;
    return n;
}
static void radio_badge_text(char *out,size_t cap,const char *name) {
    if(!cap)return;
    if(!name || !*name)name="电台";
    size_t used=0;
    for(int count=0;*name && count<2;++count) {
        size_t n=radio_char_bytes(name);if(n>=cap-used)break;
        memcpy(out+used,name,n);used+=n;name+=n;
    }
    out[used]=0;
}
static void radio_codec_label(char *out,size_t cap,radio_format_t format,int bitrate) {
    const char *codec=format==RADIO_FORMAT_MP3?"MP3":format==RADIO_FORMAT_AAC?"AAC":
        format==RADIO_FORMAT_HLS?"HLS":format==RADIO_FORMAT_TS?"TS/AAC":"音频";
    if(bitrate>0)snprintf(out,cap,"%s %d kbps",codec,bitrate);
    else snprintf(out,cap,"%s 统计中",codec);
}
static int radio_volume_step(void) {
    return audio_player_is_muted()?0:audio_player_vol_to_step(audio_player_get_volume());
}
/* Small text uses the native 8x16 ASCII bitmap without dropping source rows.
 * Fixed sizes keep the radio layout independent of menu font size. */
static void radio_text(ui_ctx_t *ctx,int x,int y,const char *text,int size,int width,bool inv) {
    int right=x+width;
    st7305_color_t fg=inv?ST7305_COLOR_WHITE:ST7305_COLOR_BLACK;
    st7305_color_t bg=inv?ST7305_COLOR_BLACK:ST7305_COLOR_WHITE;
    for(const char *p=text;*p;) {
        size_t n=radio_char_bytes(p);int cw=n==1?size/2:size;
        if(x+cw>right)break;
        uint8_t glyph[48*6]={0};bool found=n==3 && glyph_render(p,size,glyph);
        for(int dy=0;dy<size;++dy)for(int dx=0;dx<cw;++dx) {
            bool on=false;
            if(n==1) {
                unsigned char c=(unsigned char)*p;int index=c>=32 && c<=126?c-32:'?'-32;
                on=(FONT8X12[index][dy*16/size] & (0x80u>>(dx*8/cw)))!=0;
            } else if(found) on=(glyph[dy*((size+7)/8)+dx/8] & (0x80u>>(dx%8)))!=0;
            ui_draw_pixel(ctx->lcd,x+dx,y+dy,on?fg:bg);
        }
        x+=cw;p+=n;
    }
}
static int title_width(const char *text) { return radio_text_width(text,24); }
static int choice_width(const char *text) { return radio_text_width(text,16); }
static bool marquee_update(uint32_t now) {
    bool changed=false;
    const char *title=view.station_name[0]?view.station_name:"网络电台";
    if(strcmp(scroll_title,title) || strcmp(scroll_station_id,view.station_id)) {
        snprintf(scroll_title,sizeof(scroll_title),"%s",title);
        snprintf(scroll_station_id,sizeof(scroll_station_id),"%s",view.station_id);
        text_marquee_reset(&title_scroll,now);changed=true;
    }
    const station_choice_t *choice=station_cursor<station_choice_count?&station_choices[station_cursor]:NULL;
    const char *name=choice?choice->name:"",*id=choice?choice->id:"";
    if(strcmp(scroll_choice,name) || strcmp(scroll_choice_id,id) || scroll_list_mode!=list_mode) {
        snprintf(scroll_choice,sizeof(scroll_choice),"%s",name);
        snprintf(scroll_choice_id,sizeof(scroll_choice_id),"%s",id);
        scroll_list_mode=list_mode;text_marquee_reset(&choice_scroll,now);changed=true;
    }
    if(text_marquee_tick(&title_scroll,scroll_title,151,title_width,now))changed=true;
    if(text_marquee_tick(&choice_scroll,scroll_choice,list_mode?306:99,choice_width,now))changed=true;
    return changed;
}
static void title_draw(ui_ctx_t *ctx) {
    char window[96];
    text_marquee_window(&title_scroll,scroll_title,151,title_width,window,sizeof(window));
    fill_rect(ctx->lcd,74,44,224,70,ST7305_COLOR_WHITE);
    radio_text(ctx,74,44,window,24,151,false);
}
/* Each column stores the maximum observed output envelope over 100ms.
 * audio_player_get_meter() is an attack/decay envelope in 0..1000 permille,
 * so this is sampled amplitude history, not a PCM peak or frequency spectrum. */
static void meter_reset(uint32_t now) {
    memset(meter_history,0,sizeof(meter_history));
    memset(meter_caps,0,sizeof(meter_caps));memset(meter_velocity,0,sizeof(meter_velocity));
    meter_head=0;meter_peak=0;meter_window_start=now;
    meter_running=false;meter_dirty=true;
}
static void meter_caps_step(void) {
    for(size_t i=0;i<METER_COLUMNS;++i) {
        int h=1+(int)((uint32_t)meter_history[(meter_head+i)%METER_COLUMNS]*(METER_BAR_HEIGHT-1)/1000);
        int32_t target=(h+5)*256;
        if(meter_caps[i]<target) {
            meter_caps[i]=target;meter_velocity[i]=h>1?14*256:0;
        } else {
            /* 100ms integration, limited fall speed, small damped rebound. */
            meter_velocity[i]-=48*256/10;
            if(meter_velocity[i]<-24*256)meter_velocity[i]=-24*256;
            meter_caps[i]+=meter_velocity[i]/10;
            if(meter_caps[i]<=target) {
                meter_caps[i]=target;
                meter_velocity[i]=meter_velocity[i]<-6*256?-meter_velocity[i]/2:0;
            }
        }
        if(meter_caps[i]>METER_HEIGHT*256) {
            meter_caps[i]=METER_HEIGHT*256;meter_velocity[i]=0;
        }
    }
}
static void meter_sample(uint32_t now,bool playing,int sample) {
    if(!playing) { if(meter_running)meter_reset(now);return; }
    if(!meter_running){meter_running=true;meter_window_start=now;}
    if(sample<0)sample=0;
    if(sample>1000)sample=1000;
    if((uint16_t)sample>meter_peak)meter_peak=(uint16_t)sample;
    uint32_t elapsed=(uint32_t)(now-meter_window_start);
    if(elapsed<METER_WINDOW_MS)return;
    /* Only clear stale history after a genuine long UI pause (>1s), not a
     * transient 200-500 ms LCD flush or network jitter that would visibly
     * collapse the waveform to zero. */
    if(elapsed>METER_WINDOW_MS*10) {
        memset(meter_history,0,sizeof(meter_history));meter_head=0;
        memset(meter_caps,0,sizeof(meter_caps));memset(meter_velocity,0,sizeof(meter_velocity));
        meter_window_start=now;
    } else if(elapsed>=METER_WINDOW_MS*2) {
        meter_window_start=now;
    } else {
        meter_window_start+=METER_WINDOW_MS;
    }
    meter_history[meter_head]=meter_peak;
    meter_head=(meter_head+1)%METER_COLUMNS;
    meter_caps_step();
    meter_peak=0;meter_dirty=true;
}
static int meter_height(int column) {
    return 1+(int)((uint32_t)meter_history[(meter_head+(size_t)column)%METER_COLUMNS]*(METER_BAR_HEIGHT-1)/1000);
}
static void meter_draw_style(ui_ctx_t *ctx,bool show_caps) {
    fill_rect(ctx->lcd,METER_LEFT,METER_TOP,METER_LEFT+METER_WIDTH-1,METER_TOP+METER_HEIGHT-1,ST7305_COLOR_WHITE);
    if(!meter_running) {
        for(int x=METER_LEFT;x<METER_LEFT+METER_WIDTH;x+=8)
            fill_rect(ctx->lcd,x,202,x+3,203,ST7305_COLOR_BLACK);
        meter_dirty=false;return;
    }
    for(int i=0;i<METER_COLUMNS;++i) {
        int h=meter_height(i);
        int x=METER_LEFT+i*(METER_WIDTH+5)/METER_COLUMNS;
        int right=i+1==METER_COLUMNS?METER_LEFT+METER_WIDTH-1:
            METER_LEFT+(i+1)*(METER_WIDTH+5)/METER_COLUMNS-6;
        int y=METER_TOP+METER_HEIGHT-h;
        fill_rect(ctx->lcd,x,y,right,METER_TOP+METER_HEIGHT-1,ST7305_COLOR_BLACK);
        int cap=(int)((meter_caps[i]+128)/256);
        if(show_caps && meter_running && (h>1 || cap>6)) {
            int cap_y=METER_TOP+METER_HEIGHT-cap;
            fill_rect(ctx->lcd,x,cap_y,right,cap_y+1,ST7305_COLOR_BLACK);
        }
    }
    meter_dirty=false;
}
static void meter_draw(ui_ctx_t *ctx) { meter_draw_style(ctx,true); }
void radio_app_meter_draw_plain(ui_ctx_t *ctx) { meter_draw_style(ctx,false); }
void radio_app_meter_reset(uint32_t now) { meter_reset(now); }
bool radio_app_meter_sample(uint32_t now,bool playing,int sample) {
    meter_sample(now,playing,sample);
    return meter_dirty;
}
void radio_app_meter_draw(ui_ctx_t *ctx) { meter_draw(ctx); }

static void volume_draw(ui_ctx_t *ctx) {
    fill_rect(ctx->lcd,12,249,224,264,ST7305_COLOR_WHITE);
    char line[24];shown_volume=radio_volume_step();snprintf(line,sizeof(line),"VOL %d/9",shown_volume);
    radio_text(ctx,12,249,line,16,72,false);
    for(int i=0;i<9;++i) {
        int x=146+i*9;
        if(i<shown_volume)fill_rect(ctx->lcd,x,252,x+6,258,ST7305_COLOR_BLACK);
        else draw_rect_outline(ctx->lcd,x,252,x+6,258,ST7305_COLOR_BLACK);
    }
}
static void station_note_draw(ui_ctx_t *ctx,int x,int y,st7305_color_t color) {
    fill_rect(ctx->lcd,x+5,y,x+6,y+10,color);
    fill_rect(ctx->lcd,x,y+9,x+5,y+12,color);
    fill_rect(ctx->lcd,x+7,y+1,x+10,y+3,color);
}
static void station_list_draw(ui_ctx_t *ctx) {
    os_statusbar_show(false);
    ui_text16_song(ctx->lcd,16,11,"电台列表",false);
    char label[24];snprintf(label,sizeof(label),"%02u/%02u",(unsigned)station_cursor+1,(unsigned)station_choice_count);
    ui_text16_song(ctx->lcd,336,11,label,false);
    draw_hline(ctx->lcd,0,399,35,ST7305_COLOR_BLACK);
    for(size_t row=0;row<FULL_STATION_LIST_ROWS && station_top+row<station_choice_count;++row) {
        size_t i=station_top+row;bool selected=i==station_cursor;int y=36+(int)row*44;
        bool current=view.station_id[0] && !strcmp(view.station_id,station_choices[i].id);
        if(selected)fill_rect(ctx->lcd,0,y,391,y+43,ST7305_COLOR_BLACK);
        st7305_color_t color=selected?ST7305_COLOR_WHITE:ST7305_COLOR_BLACK;
        snprintf(label,sizeof(label),"%02u",(unsigned)i+1);
        radio_text(ctx,16,y+14,label,16,24,selected);
        char name[96];
        if(selected)text_marquee_window(&choice_scroll,scroll_choice,306,choice_width,name,sizeof(name));
        else label_fit_size(name,sizeof(name),station_choices[i].name,16,306);
        radio_text(ctx,48,y+14,name,16,306,selected);
        if(current)station_note_draw(ctx,372,y+15,color);
        if(row+1<FULL_STATION_LIST_ROWS && station_top+row+1<station_choice_count)
            for(int x=8;x<392;x+=5)draw_hline(ctx->lcd,x,x+2,y+43,color);
    }
    if(station_choice_count>FULL_STATION_LIST_ROWS) {
        draw_vline(ctx->lcd,395,36,299,ST7305_COLOR_BLACK);
        int track=264;
        int h=track*FULL_STATION_LIST_ROWS/(int)station_choice_count;if(h<12)h=12;
        int y=36+(track-h)*(int)station_top/(int)(station_choice_count-FULL_STATION_LIST_ROWS);
        fill_rect(ctx->lcd,394,y,398,y+h-1,ST7305_COLOR_BLACK);
    }
}
/* Draw symbols directly: menu fonts may not include Unicode play/pause. */
static bool radio_state_icon(ui_ctx_t *ctx,radio_state_t state) {
    if(state==RADIO_STATE_PLAYING) {
        for(int x=0;x<12;++x)fill_rect(ctx->lcd,12+x,230+x/2,12+x,242-x/2,ST7305_COLOR_BLACK);
        return true;
    }
    if(state==RADIO_STATE_PAUSED) {
        fill_rect(ctx->lcd,12,230,15,242,ST7305_COLOR_BLACK);
        fill_rect(ctx->lcd,20,230,23,242,ST7305_COLOR_BLACK);
        return true;
    }
    return false;
}
static void sidebar_draw(ui_ctx_t *ctx) {
    station_cache_ensure(NULL);
    station_reveal();
    draw_vline(ctx->lcd,238,32,269,ST7305_COLOR_BLACK);
    for(size_t row=0;row<STATION_LIST_ROWS && station_top+row<station_choice_count;++row) {
        size_t i=station_top+row;int y=32+(int)row*238/5;
        int bottom=32+(int)(row+1)*238/5-1;
        bool selected=i==station_cursor;
        bool current=view.station_id[0] && !strcmp(view.station_id,station_choices[i].id);
        st7305_color_t color=selected?ST7305_COLOR_WHITE:ST7305_COLOR_BLACK;
        if(selected)fill_rect(ctx->lcd,239,y,393,bottom,ST7305_COLOR_BLACK);
        char number[12];snprintf(number,sizeof(number),"%02u",(unsigned)i+1);
        radio_text(ctx,245,y+15,number,16,20,selected);
        char name[96];
        if(selected)text_marquee_window(&choice_scroll,scroll_choice,99,choice_width,name,sizeof(name));
        else label_fit_size(name,sizeof(name),station_choices[i].name,16,99);
        radio_text(ctx,269,y+15,name,16,99,selected);
        if(current)station_note_draw(ctx,376,y+17,color);
        if(row+1<STATION_LIST_ROWS && station_top+row+1<station_choice_count)
            for(int x=244;x<393;x+=5)draw_hline(ctx->lcd,x,x+2,bottom,color);
    }
    draw_vline(ctx->lcd,395,32,269,ST7305_COLOR_BLACK);
    if(station_choice_count>STATION_LIST_ROWS) {
        int track=238;
        int h=track*STATION_LIST_ROWS/(int)station_choice_count;if(h<26)h=26;
        int y=32+(track-h)*(int)station_top/(int)(station_choice_count-STATION_LIST_ROWS);
        fill_rect(ctx->lcd,396,y,398,y+h-1,ST7305_COLOR_BLACK);
    }
}
static void sleep_draw(ui_ctx_t *ctx) {
    shown_sleep_minutes=(view.sleep_remaining_seconds+59)/60;
    if(!shown_sleep_minutes)return;
    char text[48];snprintf(text,sizeof(text),"定时退出 %u 分钟",(unsigned)shown_sleep_minutes);
    int width=radio_text_width(text,16);
    radio_text(ctx,12+(213-width)/2,132,text,16,width,false);
}
static void radio_tag_fill(ui_ctx_t *ctx,int x0,int y0,int x1,int y1) {
    static const int inset[]={3,1,1,0};
    fill_rect(ctx->lcd,x0,y0+4,x1,y1-4,ST7305_COLOR_BLACK);
    for(int row=0;row<4;++row) {
        draw_hline(ctx->lcd,x0+inset[row],x1-inset[row],y0+row,ST7305_COLOR_BLACK);
        draw_hline(ctx->lcd,x0+inset[row],x1-inset[row],y1-row,ST7305_COLOR_BLACK);
    }
}
static void render(ui_ctx_t *ctx) {
    st7305_clear(ctx->lcd,ST7305_COLOR_WHITE);
    if(!radio_service_get_snapshot(&view)){ui_text16c(ctx->lcd,200,120,"电台初始化失败",false);return;}
    station_cache_ensure(NULL);
    marquee_update(os_millis());
    if(list_mode){station_list_draw(ctx);return;}
    os_statusbar_show(true);
    draw_hline(ctx->lcd,0,399,31,ST7305_COLOR_BLACK);
    radio_catalog_station_t st={0};
    /* Only use a matching catalog row when a concurrent web save changed order. */
    for(size_t i=0;i<radio_catalog_count();++i)if(radio_catalog_get(i,&st) && !strcmp(st.id,view.station_id))break;
    if(strcmp(st.id,view.station_id))memset(&st,0,sizeof(st));
    char badge[16];radio_badge_text(badge,sizeof(badge),view.station_name);
    radio_tag_fill(ctx,12,42,63,93);
    int badge_width=radio_text_width(badge,20);
    radio_text(ctx,38-badge_width/2,48,badge,20,52,true);
    radio_text(ctx,18,76,"RADIO",16,40,true);
    title_draw(ctx);
    char line[80];snprintf(line,sizeof(line),"%02u/%02u",(unsigned)view.station_index+1,(unsigned)view.station_count);
    int counter_width=radio_text_width(line,16);
    int category_width=225-counter_width-4-74-12;
    if(category_width>96)category_width=96;
    char category[64];label_fit_size(category,sizeof(category),st.category[0]?st.category:"网络电台",14,category_width);
    int tag_w=radio_text_width(category,14)+12;
    radio_tag_fill(ctx,74,75,74+tag_w,96);
    radio_text(ctx,80,79,category,14,category_width,true);
    radio_text(ctx,225-counter_width,78,line,16,counter_width,false);
    char subline_raw[sizeof(st.note)+sizeof(view.title)+8],subline[288];
    if(st.note[0] && radio_programme(&view)[0])snprintf(subline_raw,sizeof(subline_raw),"%s · %s",st.note,radio_programme(&view));
    else if(st.note[0])snprintf(subline_raw,sizeof(subline_raw),"%s",st.note);
    else if(radio_programme(&view)[0])snprintf(subline_raw,sizeof(subline_raw),"%s",radio_programme(&view));
    else snprintf(subline_raw,sizeof(subline_raw),"网络直播");
    label_fit_size(subline,sizeof(subline),subline_raw,16,213);
    radio_text(ctx,12,109,subline,16,213,false);
    for(int x=12;x<225;x+=4)draw_hline(ctx->lcd,x,x+1,129,ST7305_COLOR_BLACK);
    sleep_draw(ctx);
    meter_sample(os_millis(),view.requested && view.state==RADIO_STATE_PLAYING && !audio_player_is_muted(),audio_player_get_meter());
    meter_draw(ctx);
    const char *status=view.state==RADIO_STATE_SUSPENDED?"音频占用":
        view.state==RADIO_STATE_WAIT_WIFI?"等待联网":state_name(view.state);
    radio_text(ctx,radio_state_icon(ctx,view.state)?28:12,228,status,16,100,false);
    radio_codec_label(line,sizeof(line),view.format,view.bitrate_kbps);
    int codec_width=radio_text_width(line,16);
    radio_text(ctx,225-codec_width,228,line,16,codec_width,false);
    volume_draw(ctx);
    sidebar_draw(ctx);
    draw_hline(ctx->lcd,0,399,270,ST7305_COLOR_BLACK);
    const char *hint="[KEY] 切台/播停 | [BOOT] 选台 | 长按返回";
    int hint_width=radio_text_width(hint,16);
    radio_text(ctx,(400-hint_width)/2,278,hint,16,hint_width,false);
    next_meter=os_millis()+METER_WINDOW_MS;
}
static void enter(ui_ctx_t *ctx) {
    list_mode=false;os_statusbar_show(true);meter_reset(os_millis());
    radio_app_init();radio_app_background_tick();
    radio_snapshot_t snap={0};
    if(radio_service_get_snapshot(&snap))station_cache_refresh(snap.station_id);
    else station_cache_refresh(NULL);
    if(!wifi_manager_is_connected())settings_wifi_connect_open(ctx);
    ctx->needs_redraw=true;
}
static void action(ui_ctx_t *ctx,os_action_t a) {
    if(list_mode) {
        if(a==OS_ACTION_DOWN || a==OS_ACTION_RIGHT)station_move(1);
        else if(a==OS_ACTION_UP || a==OS_ACTION_LEFT)station_move(-1);
        else if(a==OS_ACTION_CONFIRM)station_play(ctx);
        else if(a==OS_ACTION_BACK || a==OS_ACTION_LONG_PRESS){list_mode=false;os_statusbar_show(true);}
        ctx->needs_redraw=true;return;
    }
    if(a==OS_ACTION_DOWN || a==OS_ACTION_RIGHT)station_move(1);
    else if(a==OS_ACTION_BACK || a==OS_ACTION_LONG_PRESS)menu_open(ctx);
    else if(a==OS_ACTION_UP || a==OS_ACTION_LEFT)station_move(-1);
    else if(a==OS_ACTION_CONFIRM)station_confirm_selection(ctx);
    ctx->needs_redraw=true;
}
static void poll(ui_ctx_t *ctx) {
    radio_snapshot_t snap={0};
    bool available=radio_service_get_snapshot(&snap);
    uint32_t now=os_millis();
    if(available && snap.version!=view.version)ctx->needs_redraw=true;
    if(radio_catalog_revision()!=station_catalog_revision)ctx->needs_redraw=true;
    if(strcmp(snap.station_id,view.station_id))meter_reset(now);
    meter_sample(now,available && snap.requested && snap.state==RADIO_STATE_PLAYING && !audio_player_is_muted(),audio_player_get_meter());
    if(ctx->modal_active || ctx->needs_redraw)return;
    size_t prev_title_off=title_scroll.offset,prev_choice_off=choice_scroll.offset;
    if(marquee_update(now)) {
        if(list_mode){ctx->needs_redraw=true;return;}
        bool title_moved=title_scroll.offset!=prev_title_off;
        bool choice_moved=choice_scroll.offset!=prev_choice_off;
        if(title_moved || !choice_moved) {
            title_draw(ctx);
            st7305_set_window(ctx->lcd,74,44,151,27);st7305_flush(ctx->lcd);st7305_set_full_window(ctx->lcd);
        }
        if(choice_moved || !title_moved) {
            sidebar_draw(ctx);
            st7305_set_window(ctx->lcd,239,32,161,238);st7305_flush(ctx->lcd);st7305_set_full_window(ctx->lcd);
        }
    }
    if(list_mode)return;
    if(shown_volume!=radio_volume_step()) {
        volume_draw(ctx);st7305_set_window(ctx->lcd,12,249,213,16);st7305_flush(ctx->lcd);st7305_set_full_window(ctx->lcd);
    }
    if((int32_t)(now-next_meter)>=0 && meter_dirty) {
        next_meter=now+METER_WINDOW_MS;
        meter_draw(ctx);st7305_set_window(ctx->lcd,METER_LEFT,METER_TOP,METER_WIDTH,METER_HEIGHT);st7305_flush(ctx->lcd);st7305_set_full_window(ctx->lcd);
    }
}
static void sleep_tick(ui_ctx_t *ctx) {
    radio_snapshot_t snap={0};
    if(!radio_service_get_snapshot(&snap))return;
    if(snap.sleep_expirations!=seen_sleep_expirations) {
        seen_sleep_expirations=snap.sleep_expirations;
        atomic_store(&open_requested,false);
        if(ctx->current_page==OS_PAGE_RADIO) {
            list_mode=false;os_statusbar_show(true);
            os_dialog_clear_all(ctx);os_pop_to_main(ctx);
        }
    }
    if(ctx->current_page==OS_PAGE_RADIO && !list_mode && (snap.sleep_remaining_seconds+59)/60!=shown_sleep_minutes)
        ctx->needs_redraw=true;
}
static void tick(ui_ctx_t *ctx) {
    sleep_tick(ctx);
    radio_app_background_tick();
    radio_cpu_boost_set(ctx->current_page == OS_PAGE_RADIO || radio_app_active() ||
                        radio_web_is_running() || waiting_web);
    if(waiting_web) {
        if(wifi_manager_is_connected()) {
            waiting_web=false;
            esp_err_t e=radio_web_start();
            os_dialog_clear_all(ctx);
            if(e==ESP_OK) {
                char url[96];
                radio_web_get_url(url,sizeof(url));
                os_dialog_toast(ctx,url);
            } else os_dialog_toast(ctx,"管理服务启动失败");
        } else if(ctx->current_page!=OS_PAGE_RADIO || !ctx->modal_active) waiting_web=false;
    }
    if(atomic_load(&open_requested) && xiaozhi_radio_handoff_ready() && atomic_exchange(&open_requested,false)) { os_dialog_clear_all(ctx); os_push(ctx,OS_PAGE_RADIO); }
}
bool radio_control_mcp(const char *a,const char *q,char *reply,size_t cap) {
    if(!a || !ready) { snprintf(reply,cap,"电台尚未就绪"); return false; }
    bool ok=false;
    if(!strcmp(a,"list")) { size_t used=0; for(size_t i=0;i<radio_catalog_count() && used+16<cap;++i) { radio_catalog_station_t st; if(radio_catalog_get(i,&st)) { int n=snprintf(reply+used,cap-used,"%s%s",used?"、":"",st.name); if(n<0 || (size_t)n>=cap-used) break; used+=(size_t)n; }} return true; }
    if(!strcmp(a,"sleep") || !strcmp(a,"cancel_sleep")) {
        unsigned minutes=0;
        if(!strcmp(a,"sleep")) {
            if(!q || !*q){snprintf(reply,cap,"请指定15至120分钟");return false;}
            for(const char *p=q;*p;++p) {
                if(*p<'0' || *p>'9' || minutes>120){snprintf(reply,cap,"定时范围为15至120分钟");return false;}
                minutes=minutes*10+(unsigned)(*p-'0');
            }
            if(minutes<15 || minutes>120){snprintf(reply,cap,"定时范围为15至120分钟");return false;}
        }
        bool set=radio_service_set_sleep_timer(minutes);
        if(!set)snprintf(reply,cap,"电台定时设置失败");
        else if(minutes)snprintf(reply,cap,"已设置电台%u分钟后停止并退出，后台播放时仍有效",minutes);
        else snprintf(reply,cap,"已取消电台定时退出");
        return set;
    }
    if(!strcmp(a,"status")) {
        radio_snapshot_t s;if(!radio_service_get_snapshot(&s))return false;
        if(s.sleep_remaining_seconds)snprintf(reply,cap,"%s：%s，定时退出剩余%u分钟",s.station_name,state_name(s.state),(unsigned)((s.sleep_remaining_seconds+59)/60));
        else snprintf(reply,cap,"%s：%s，未设置定时退出",s.station_name,state_name(s.state));
        return true;
    }
    if(!strcmp(a,"open")) { atomic_store(&open_requested,true); ok=radio_service_submit(RADIO_CMD_PLAY,0); }
    else if(!strcmp(a,"play") && q && *q) {
        size_t match=0, cand_used=0; char selected_id[64]={0}, candidates[192]={0};
        for(size_t i=0;i<radio_catalog_count();++i) {
            radio_catalog_station_t st;
            if(radio_catalog_get(i,&st) && (!strcmp(q,st.id)||strstr(st.name,q))) {
                ++match;
                if(match==1) snprintf(selected_id,sizeof(selected_id),"%s",st.id);
                if(match<=3 && cand_used+16<sizeof(candidates)) {
                    int n=snprintf(candidates+cand_used,sizeof(candidates)-cand_used,"%s%s",cand_used?"、":"",st.name);
                    if(n>0 && (size_t)n<sizeof(candidates)-cand_used) cand_used+=(size_t)n;
                }
            }
        }
        if(match==1) ok=radio_catalog_play_id(selected_id);
        else {
            if(match) snprintf(reply,cap,"匹配多个电台：%s，请提供完整台名",candidates);
            else snprintf(reply,cap,"未找到本地电台，可在电台管理中添加");
            return false;
        }
    } else if(!strcmp(a,"play")||!strcmp(a,"resume")) ok=radio_service_submit(RADIO_CMD_PLAY,0);
    else if(!strcmp(a,"next")) ok=radio_service_submit(RADIO_CMD_NEXT,0);
    else if(!strcmp(a,"prev")) ok=radio_service_submit(RADIO_CMD_PREV,0);
    else if(!strcmp(a,"pause")) {
        ok=radio_service_submit(RADIO_CMD_PAUSE,0);
        snprintf(reply,cap,"%s",ok?"已暂停电台":"暂停电台失败");
        return ok;
    } else if(!strcmp(a,"stop")) {
        radio_service_stop();
        snprintf(reply,cap,"已关闭电台");
        return true;
    }
    snprintf(reply,cap,"%s",ok?"电台指令已接受，语音结束后播放":"电台指令失败"); return ok;
}
/* Listening without input must not trigger the OS idle return to desktop. */
static const os_module_t module={.name="radio",.page_id=OS_PAGE_RADIO,.on_enter=enter,.render=render,.action=action,.poll=poll,.keep_on_idle=true};
static const os_service_t service={.name="radio",.tick=tick};
void os_page_radio_register(void) { os_register(&module); os_register_service(&service); }
