"""Exercise native radio UI state, selection, and meter behavior from production C."""
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
text = (ROOT / "components/apps/pages/page_radio.c").read_text(encoding="utf-8")


def extract(source, signature):
    start = source.index(signature)
    end = source.index("{", start) + 1
    depth = 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end] + "\n"


def function(signature):
    return extract(text, signature)


assert "static void meter_sample(" in text, "meter must record temporal envelopes"
assert "METER_COLUMNS=12" in text, "the player meter uses twelve columns"
assert "STATION_LIST_ROWS=5" in text, "the compact station list has five rows"
assert "FULL_STATION_LIST_ROWS=6" in text, "the standalone station list has six rows"
assert "[KEY] 切台/播停 | [BOOT] 选台 | 长按返回" in text

source = r'''
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "radio_service.h"
#include "radio_catalog.h"
#include "utf8_util.h"
#include "text_marquee.h"

#define AUDIO_VOL_STEPS 10
#define AUDIO_VOL_BASE_PCT 68

typedef struct { bool needs_redraw; void *lcd; } ui_ctx_t;
typedef int st7305_color_t;
enum { ST7305_COLOR_WHITE, ST7305_COLOR_BLACK };
enum { STATION_LIST_ROWS=5, FULL_STATION_LIST_ROWS=6, METER_COLUMNS=12, METER_WINDOW_MS=100,
       METER_LEFT=12, METER_WIDTH=213, METER_TOP=152, METER_HEIGHT=56,
       METER_BAR_HEIGHT=METER_HEIGHT-6 };
typedef struct { char id[64],name[96]; } station_choice_t;

#include "font8x16_zh.h"
#define FONT8X12 font8x16_zh
static bool capture_text_pixels;
static unsigned char text_pixels[48][64];
static int pixel_count,pixel_min_x,pixel_max_x,pixel_min_y,pixel_max_y;
static int meter_drawn_columns,meter_drawn_max_height,cap_y;
static int selected_rows,list_selected_rows,note_rects,last_note_color;
static bool glyph_render(const char *p,int size,uint8_t *out) {
    (void)p;memset(out,255,(size_t)((size+7)/8*size));return true;
}
static void ui_draw_pixel(void *lcd,int x,int y,st7305_color_t c) {
    (void)lcd;(void)c;++pixel_count;
    if(capture_text_pixels && x>=0 && x<64 && y>=0 && y<48)text_pixels[y][x]=c;
    if(x<pixel_min_x)pixel_min_x=x;
    if(x>pixel_max_x)pixel_max_x=x;
    if(y<pixel_min_y)pixel_min_y=y;
    if(y>pixel_max_y)pixel_max_y=y;
}
static void fill_rect(void *lcd,int x0,int y0,int x1,int y1,st7305_color_t color) {
    (void)lcd;
    if(x0>=METER_LEFT && x1<METER_LEFT+METER_WIDTH &&
       y0>=METER_TOP && y1<METER_TOP+METER_HEIGHT) {
        if(color==ST7305_COLOR_BLACK) {
            int h=y1-y0+1;
            if(h>2) {
                ++meter_drawn_columns;
                if(h>meter_drawn_max_height)meter_drawn_max_height=h;
            } else if(h==2) cap_y=y0;
        }
        return;
    }
    if(x0>=368 && x1<=388 && y0>=32 && y0<200) {
        ++note_rects;last_note_color=color;return;
    }
    if(color==ST7305_COLOR_BLACK && x0==239 && x1==393) {
        ++selected_rows;return;
    }
    if(color==ST7305_COLOR_BLACK && x0==0 && x1==391) {
        assert(y0>=36 && y1<=299 && y1-y0+1==44);
        ++list_selected_rows;return;
    }
}
static void draw_hline(void *lcd,int x0,int x1,int y,st7305_color_t c) {
    (void)lcd;(void)x0;(void)x1;(void)y;(void)c;
}
static void draw_vline(void *lcd,int x,int y0,int y1,st7305_color_t c) {
    (void)lcd;(void)x;(void)y0;(void)y1;(void)c;
}
static void ui_text16_song(void *lcd,int x,int y,const char *text,bool inv) {
    (void)lcd;(void)x;(void)y;(void)text;(void)inv;
}

static station_choice_t station_choices[RADIO_CATALOG_MAX];
static size_t station_cursor,station_top,station_choice_count;
static uint32_t station_catalog_revision;
static bool station_cache_valid,list_mode,statusbar=true,muted,meter_running,meter_dirty;
static int shown_volume=-1;
static text_marquee_t title_scroll,choice_scroll;
static char scroll_title[96],scroll_choice[96],scroll_station_id[64],scroll_choice_id[64];
static bool scroll_list_mode;
static radio_snapshot_t view;
static uint16_t meter_history[METER_COLUMNS],meter_peak;
static int32_t meter_caps[METER_COLUMNS],meter_velocity[METER_COLUMNS];
static size_t meter_head;
static uint32_t meter_window_start;
static volatile int32_t s_meter_peak;

static radio_catalog_station_t catalog[RADIO_CATALOG_MAX];
static size_t catalog_count;
static uint32_t catalog_revision=1;
static radio_snapshot_t snapshot;
static char played[64];
static bool submit_ok=true;
static int submit_calls,toasts,volume=80;
static radio_command_t last_command;
static int home_calls,menu_count;
static const char *menu_items[8];

size_t radio_catalog_count(void) { return catalog_count; }
bool radio_catalog_get(size_t i,radio_catalog_station_t *out) {
    if(i>=catalog_count)return false;
    *out=catalog[i];return true;
}
uint32_t radio_catalog_revision(void) { return catalog_revision; }
bool radio_catalog_play_id(const char *id) {
    snprintf(played,sizeof(played),"%s",id);
    for(size_t i=0;i<catalog_count;++i)
        if(!catalog[i].disabled && !strcmp(id,catalog[i].id))return true;
    return false;
}
bool radio_service_get_snapshot(radio_snapshot_t *out) { *out=snapshot;return true; }
bool radio_service_submit(radio_command_t command,size_t index) {
    (void)index;last_command=command;++submit_calls;return submit_ok;
}
static void os_statusbar_show(bool show) { statusbar=show; }
static void os_dialog_toast(ui_ctx_t *ctx,const char *message) {
    (void)ctx;(void)message;++toasts;
}
static void os_pop_to_main(ui_ctx_t *ctx) { (void)ctx;++home_calls; }
static void menu_cb(ui_ctx_t *ctx,int result,void *ud) { (void)ctx;(void)result;(void)ud; }
static void os_dialog_list(ui_ctx_t *ctx,const char *title,const char **items,
                           int count,int selected,
                           void (*callback)(ui_ctx_t *,int,void *),void *userdata) {
    (void)ctx;(void)title;(void)selected;(void)callback;(void)userdata;
    menu_count=count;
    for(int i=0;i<count && i<8;++i)menu_items[i]=items[i];
}
bool audio_player_is_muted(void) { return muted; }
static int audio_player_get_volume(void) { return volume; }
typedef enum { OS_ACTION_DOWN,OS_ACTION_RIGHT,OS_ACTION_UP,OS_ACTION_LEFT,
               OS_ACTION_CONFIRM,OS_ACTION_BACK,OS_ACTION_LONG_PRESS } os_action_t;

static void catalog_reset(size_t count) {
    catalog_count=count;++catalog_revision;station_cache_valid=false;
    memset(catalog,0,sizeof(catalog));
    for(size_t i=0;i<count;++i) {
        snprintf(catalog[i].id,sizeof(catalog[i].id),"station-%zu",i);
        snprintf(catalog[i].name,sizeof(catalog[i].name),"Station %zu",i);
    }
}

'''

audio = (ROOT / "components/services/audio_player/audio_player.c").read_text(encoding="utf-8")
for signature in (
    "int audio_player_vol_to_percent(",
    "int audio_player_vol_to_step(",
    "static void audio_meter_feed(",
    "int32_t audio_player_get_meter(",
):
    source += extract(audio, signature)

for signature in (
    "static int radio_text_width(",
    "static void label_fit_size(",
    "static void station_reveal(",
    "static void station_cache_refresh(",
    "static void station_cache_ensure(",
    "static void station_move(",
    "static void stations_open(",
    "static bool radio_state_active(",
    "static bool station_confirm_selection(",
    "static void station_play(",
    "static size_t radio_char_bytes(",
    "static void radio_badge_text(",
    "static void radio_codec_label(",
    "static int radio_volume_step(",
    "static void radio_text(",
    "static int title_width(",
    "static int choice_width(",
    "static bool marquee_update(",
    "static void meter_reset(",
    "static void meter_caps_step(",
    "static void meter_sample(",
    "static int meter_height(",
    "static void meter_draw_style(",
    "static void meter_draw(",
    "static bool radio_state_icon(",
    "static void station_note_draw(",
    "static void station_list_draw(",
    "static void sidebar_draw(",
    "static void menu_open(",
    "static void action(",
):
    source += function(signature)

source += r'''
int main(void) {
    ui_ctx_t ctx={0};
    char out[96];
    assert(title_width("电台")==48);
    list_mode=false;assert(choice_width("电台")==32);
    list_mode=true;assert(choice_width("电台")==32);
    list_mode=false;

    radio_badge_text(out,sizeof(out),"ABC");
    assert(!strcmp(out,"AB"));
    radio_badge_text(out,sizeof(out),
        "\xE5\xB9\xBF\xE4\xB8\x9C\xE9\x9F\xB3\xE4\xB9\x90\xE4\xB9\x8B\xE5\xA3\xB0");
    assert(!strcmp(out,"\xE5\xB9\xBF\xE4\xB8\x9C"));

    pixel_count=0;pixel_min_x=pixel_min_y=999;pixel_max_x=pixel_max_y=-1;
    radio_text(&ctx,300,47,"ABCDEFGHIJ",30,40,false);
    assert(pixel_count==2*30*15);
    assert(pixel_min_x==300 && pixel_max_x==329 && pixel_min_y==47 && pixel_max_y==76);
    capture_text_pixels=true;
    for(int c=33;c<=126;++c){
        char letter[2]={(char)c,0};memset(text_pixels,0,sizeof(text_pixels));
        radio_text(&ctx,0,0,letter,16,8,false);
        for(int y=0;y<16;++y)for(int x=0;x<8;++x)
            assert(text_pixels[y][x]==((FONT8X12[c-32][y]&(0x80u>>x))?ST7305_COLOR_BLACK:ST7305_COLOR_WHITE));
    }
    capture_text_pixels=false;

    label_fit_size(out,sizeof(out),
        "\xE8\xB6\x85\xE9\x95\xBF\xE4\xB8\xAD\xE6\x96\x87\xE7\x94\xB5\xE5\x8F\xB0",
        16,48);
    assert(utf8_align(out,strlen(out))==strlen(out));
    assert(radio_text_width(out,16)<=48);
    assert(strlen(out)>=3 && !memcmp(out+strlen(out)-3,"\xE2\x80\xA6",3));

    radio_codec_label(out,sizeof(out),RADIO_FORMAT_MP3,0);
    assert(strstr(out,"MP3") && strstr(out,"统计中") && !strstr(out,"0k"));
    radio_codec_label(out,sizeof(out),RADIO_FORMAT_HLS,128);
    assert(!strcmp(out,"HLS 128 kbps"));
    radio_codec_label(out,sizeof(out),RADIO_FORMAT_TS,320);
    assert(radio_text_width(out,16)<=120);
    assert(radio_text_width("[KEY] 切台/播停 | [BOOT] 选台 | 长按返回",16)<=400);

    volume=80;muted=false;assert(radio_volume_step()==4);
    muted=true;assert(radio_volume_step()==0);
    muted=false;volume=100;assert(radio_volume_step()==9);

    catalog_reset(8);
    snapshot.requested=false;snapshot.state=RADIO_STATE_PAUSED;
    snprintf(snapshot.station_id,sizeof(snapshot.station_id),"station-1");
    station_cache_refresh(snapshot.station_id);
    assert(station_cursor==1 && station_choice_count==8);
    station_move(1);
    assert(station_cursor==2 && !strcmp(station_choices[station_cursor].id,"station-2"));

    radio_catalog_station_t first=catalog[0];
    for(size_t i=0;i<catalog_count-1;++i)catalog[i]=catalog[i+1];
    catalog[catalog_count-1]=first;++catalog_revision;
    station_cache_ensure(NULL);
    assert(station_cursor==1 && !strcmp(station_choices[station_cursor].id,"station-2"));

    view=snapshot;
    selected_rows=note_rects=0;last_note_color=-1;
    marquee_update(0);sidebar_draw(&ctx);
    assert(selected_rows==1 && note_rects==3 && last_note_color==ST7305_COLOR_BLACK);

    snprintf(snapshot.station_id,sizeof(snapshot.station_id),"station-2");
    view=snapshot;
    selected_rows=note_rects=0;last_note_color=-1;
    marquee_update(0);sidebar_draw(&ctx);
    assert(selected_rows==1 && note_rects==3 && last_note_color==ST7305_COLOR_WHITE);

    snprintf(snapshot.station_id,sizeof(snapshot.station_id),"station-1");
    view=snapshot;
    list_selected_rows=note_rects=0;last_note_color=-1;
    list_mode=true;marquee_update(0);station_list_draw(&ctx);list_mode=false;
    assert(list_selected_rows==1 && note_rects==3 && last_note_color==ST7305_COLOR_BLACK);
    list_mode=true;station_top=0;station_cursor=5;station_reveal();
    assert(station_top==0); /* sixth row remains on the first page */
    station_cursor=6;station_reveal();assert(station_top==1);
    station_cursor=7;station_reveal();assert(station_top==2);
    list_selected_rows=0;station_list_draw(&ctx);assert(list_selected_rows==1);
    list_mode=false;station_reveal();assert(station_top==3); /* compact sidebar still five */

    catalog_reset(3);
    catalog[1].disabled=true;++catalog_revision;
    station_cache_refresh(NULL);
    assert(station_choice_count==2);
    assert(!strcmp(station_choices[0].id,"station-0"));
    assert(!strcmp(station_choices[1].id,"station-2"));
    snprintf(snapshot.station_id,sizeof(snapshot.station_id),"station-2");
    station_cache_refresh(snapshot.station_id);
    assert(station_cursor==1);

    station_cursor=0;last_command=RADIO_CMD_STOP;submit_calls=0;
    action(&ctx,OS_ACTION_DOWN);
    assert(station_cursor==1 && submit_calls==0 && last_command==RADIO_CMD_STOP);
    action(&ctx,OS_ACTION_RIGHT);
    assert(station_cursor==0 && submit_calls==0);
    action(&ctx,OS_ACTION_UP);
    assert(station_cursor==1 && submit_calls==0);
    action(&ctx,OS_ACTION_LEFT);
    assert(station_cursor==0 && submit_calls==0);

    snprintf(snapshot.station_id,sizeof(snapshot.station_id),"station-2");
    snapshot.requested=true;snapshot.state=RADIO_STATE_PLAYING;
    played[0]=0;submit_calls=0;
    action(&ctx,OS_ACTION_CONFIRM);
    assert(!strcmp(played,"station-0") && submit_calls==0);

    snprintf(snapshot.station_id,sizeof(snapshot.station_id),"station-0");
    snapshot.requested=true;snapshot.state=RADIO_STATE_CONNECTING;
    submit_calls=0;last_command=RADIO_CMD_STOP;
    action(&ctx,OS_ACTION_CONFIRM);
    assert(submit_calls==1 && last_command==RADIO_CMD_PAUSE);

    snapshot.requested=true;snapshot.state=RADIO_STATE_BUFFERING;
    submit_calls=0;last_command=RADIO_CMD_STOP;
    action(&ctx,OS_ACTION_CONFIRM);
    assert(submit_calls==1 && last_command==RADIO_CMD_PAUSE);

    snapshot.requested=false;snapshot.state=RADIO_STATE_PAUSED;
    submit_calls=0;last_command=RADIO_CMD_STOP;
    action(&ctx,OS_ACTION_CONFIRM);
    assert(submit_calls==1 && last_command==RADIO_CMD_PLAY);

    snprintf(snapshot.station_id,sizeof(snapshot.station_id),"station-2");
    station_cursor=0;list_mode=false;submit_calls=0;played[0]=0;
    stations_open(&ctx);
    assert(list_mode && !statusbar && station_cursor==0);
    action(&ctx,OS_ACTION_CONFIRM);
    assert(!strcmp(played,"station-0") && !list_mode && statusbar);

    menu_count=0;list_mode=false;
    action(&ctx,OS_ACTION_BACK);
    assert(menu_count==6 && !strcmp(menu_items[0],"后台播放"));
    assert(!strcmp(menu_items[3],"停止并退出") && !strcmp(menu_items[4],"电台管理") && !strcmp(menu_items[5],"定时退出"));

    meter_reset(0);meter_caps_step();meter_caps_step();
    assert(meter_caps[0]==6*256 && meter_velocity[0]==0);
    meter_reset(0);
    meter_sample(0,true,0);meter_sample(50,true,500);meter_sample(100,true,30);
    int loud=meter_height(METER_COLUMNS-1);
    assert(loud>meter_height(METER_COLUMNS-2));
    meter_sample(200,true,0);
    assert(meter_caps[METER_COLUMNS-1]>6*256);
    assert(meter_height(METER_COLUMNS-2)==loud && meter_height(METER_COLUMNS-1)==1);
    meter_sample(300,true,1000);
    assert(meter_height(METER_COLUMNS-1)==METER_BAR_HEIGHT);
    assert(meter_height(METER_COLUMNS-2)==1 && meter_height(METER_COLUMNS-3)==loud);

    for(int i=0;i<METER_COLUMNS*2;++i)meter_sample((uint32_t)i*100,true,1000);
    meter_drawn_columns=meter_drawn_max_height=cap_y=0;
    meter_draw(&ctx);
    assert(meter_drawn_columns==METER_COLUMNS);
    assert(meter_drawn_max_height==METER_BAR_HEIGHT && !meter_dirty);
    int full_cap=cap_y;
    meter_reset(0);meter_sample(0,true,500);meter_sample(100,true,500);
    meter_drawn_columns=meter_drawn_max_height=cap_y=0;
    meter_draw(&ctx);
    assert(cap_y>full_cap && cap_y>=METER_TOP);

    meter_history[(meter_head+METER_COLUMNS-1)%METER_COLUMNS]=0;
    int32_t held_cap=meter_caps[METER_COLUMNS-1];
    meter_caps_step();
    assert(meter_caps[METER_COLUMNS-1]>=held_cap-3*256);
    assert(meter_caps[METER_COLUMNS-1]>6*256);
    bool bounced=false;
    int32_t old_velocity=meter_velocity[METER_COLUMNS-1];
    for(int i=0;i<100;++i) {
        meter_caps_step();
        assert(meter_caps[METER_COLUMNS-1]>=6*256);
        assert(meter_caps[METER_COLUMNS-1]<=METER_HEIGHT*256);
        if(old_velocity<0 && meter_velocity[METER_COLUMNS-1]>0)bounced=true;
        old_velocity=meter_velocity[METER_COLUMNS-1];
    }
    assert(bounced && meter_caps[METER_COLUMNS-1]==6*256);

    meter_reset(UINT32_MAX-50);
    meter_sample(UINT32_MAX-50,true,500);
    meter_sample(60,true,0);
    assert(meter_height(METER_COLUMNS-1)>1);
    meter_sample(160,true,1000);
    meter_sample(260,true,0);
    assert(meter_height(METER_COLUMNS-1)==1);
    assert(meter_height(METER_COLUMNS-2)==METER_BAR_HEIGHT);
    /* Transient 300ms UI hiccup must preserve history instead of collapsing the meter. */
    meter_sample(560,true,500);
    assert(meter_height(METER_COLUMNS-3)==METER_BAR_HEIGHT);
    meter_sample(1900,true,1000);
    for(int i=0;i<METER_COLUMNS-1;++i)assert(meter_height(i)==1);
    meter_sample(1950,false,1000);
    for(int i=0;i<METER_COLUMNS;++i)assert(meter_height(i)==1);

    meter_drawn_columns=0;meter_draw(&ctx);assert(meter_drawn_columns==0);
    strcpy(view.station_name,"Long station title with several words");
    marquee_update(0);assert(title_scroll.offset==0);
    assert(marquee_update(1200) && title_scroll.offset>0);
    text_marquee_window(&title_scroll,scroll_title,151,title_width,out,sizeof(out));
    assert(title_width(out)<=151 && utf8_align(out,strlen(out))==strlen(out));
    strcpy(view.station_name,"Short");marquee_update(1400);assert(title_scroll.offset==0);
    assert(!marquee_update(10000));
    assert(radio_state_icon(&ctx,RADIO_STATE_PLAYING));
    assert(radio_state_icon(&ctx,RADIO_STATE_PAUSED));
    assert(!radio_state_icon(&ctx,RADIO_STATE_BUFFERING));

    int16_t pcm[]={-16384,8192};
    audio_meter_feed(pcm,2);
    assert(audio_player_get_meter()==500);

    (void)os_pop_to_main;(void)home_calls;(void)menu_items;(void)shown_volume;
    (void)station_top;(void)meter_window_start;(void)meter_peak;
    puts("native radio: 12-column meter, five-row sidebar/six-row standalone, no navigation submit, "
         "KEY play/pause, revision-stable selection, UTF-8 ellipsis PASS");
    return 0;
}
'''

with tempfile.TemporaryDirectory() as tmp:
    c_file = Path(tmp) / "test.c"
    exe = Path(tmp) / "test"
    c_file.write_text(source, encoding="utf-8")
    subprocess.run(
        [
            "cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
            "-fsanitize=address,undefined",
            "-I" + str(ROOT / "tests/radio/service_fakes"),
            "-I" + str(ROOT / "components/services/radio"),
            "-I" + str(ROOT / "components/services/audio_focus"),
            "-I" + str(ROOT / "components/ui/fonts"),
            "-I" + str(ROOT / "components/system/os/include"),
            str(c_file), str(ROOT / "components/ui/fonts/utf8_util.c"),
            "-o", str(exe),
        ],
        check=True,
    )
    subprocess.run([str(exe)], check=True)
