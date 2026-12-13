// Fused desktop: one shared voice service, native launcher and contextual menus.
extern "C" {
#include "os_app_api.h"
#include "power_status.h"
#include "settings_shortcuts.h"
}
#include "alarm_memo_store.h"
#include "music_control.h"
#include "radio_app.h"
#include "pomodoro_control.h"
#include "weather_clock/weather_view.h"
#include "weather_clock/xiaozhi_service.h"
#include "home_desktop.h"
#include "home_dial_icons.h"
#include "theme_renderer.h"
#include "os_theme.h"
#include "weather_clock/home_policy.h"
#include "weather_clock/vendor/calendar_lunar.h"
#include "weather_clock/vendor/clock_digits.h"
#include "weather_clock/vendor/home_fonts.h"
#include "radio_service.h"

#include "freertos/semphr.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <cmath>
#include <algorithm>

extern "C" bool weather_clock_set_city_mcp(const char *city, char *reply, size_t reply_cap);
extern "C" void weather_clock_flush_mcp_city(void);
extern "C" void weather_clock_prepare_mcp(void);
extern "C" bool weather_clock_get_weather_mcp(char *reply, size_t reply_cap);
extern "C" bool weather_clock_get_environment_cached(float *temperature, float *humidity);
extern "C" void wp_set_idle_guard(bool (*probe)(void));
extern "C" bool weather_clock_get_home_weather(char *city, size_t capacity,
                                              weather_clock::Weather *weather);

namespace {
using namespace weather_clock;

XiaozhiScreen s_screen{};
SemaphoreHandle_t s_mutex = nullptr;
os_hw_lease_t s_wifi_lease{};
bool s_wifi_leased = false;
bool s_svc_inited = false;
bool s_ntp_requested = false;
bool s_sensor_valid = false;
float s_temperature = 0.0f;
float s_humidity = 0.0f;
uint32_t s_next_sensor_ms = 0;

std::atomic<bool> s_active{false};
bool s_closing = false;
bool s_menu_paused = false;
HomeDial s_dial{};
char s_selected_id[128]{};
uint32_t s_next_home_ms = 0;
uint32_t s_next_radio_meter_ms = 0;
bool s_home_radio_meter_visible = false;
bool s_home_frame_ready = false;
std::atomic<bool> s_changed{false};
std::atomic<int> s_pending_menu{-1};
uint32_t s_snapshot_version = 0;
char s_transcript[192]{};
uint32_t s_interrupted_until = 0;

struct Guard {
    Guard() { if (s_mutex) xSemaphoreTake(s_mutex, portMAX_DELAY); }
    ~Guard() { if (s_mutex) xSemaphoreGive(s_mutex); }
};

XiaozhiDeviceStatus mcp_get_status(void *) {
    XiaozhiDeviceStatus st{};
    {
        Guard lock;
        st.sensor_valid = s_sensor_valid;
        st.temperature = s_temperature;
        st.humidity = s_humidity;
        st.battery = s_screen.battery;
    }
    st.volume = audio_player_get_volume();
    return st;
}

bool mcp_set_volume(void *, int vol) {
    if (vol < 0 || vol > 100) return false;
    if (vol > 0 && audio_player_is_muted()) audio_player_set_muted(false);
    audio_player_set_volume(vol);
    return true;
}

bool mcp_set_city(void *, const char *city, char *reply, size_t reply_cap) {
    return weather_clock_set_city_mcp(city, reply, reply_cap);
}

bool mcp_get_weather(void *, char *reply, size_t reply_cap) {
    return weather_clock_get_weather_mcp(reply, reply_cap);
}

bool mcp_pomodoro(void *, const char *action, uint32_t seconds, char *reply, size_t cap) {
    bool ok = pomodoro_control(action, seconds, reply, cap);
    if (ok && std::strcmp(action, "start") == 0) xiaozhi_service_schedule_pomodoro(true);
    else if (ok && std::strcmp(action, "cancel") == 0) xiaozhi_service_schedule_pomodoro(false);
    return ok;
}

bool mcp_radio(void *, const char *action, const char *query, char *reply, size_t cap) {
    bool ok=radio_control_mcp(action,query,reply,cap);
    if(ok && action) {
        if(!std::strcmp(action,"open") || !std::strcmp(action,"play") ||
           !std::strcmp(action,"resume") || !std::strcmp(action,"next") ||
           !std::strcmp(action,"prev")) {
            xiaozhi_service_schedule_music_handoff(true);
        } else if(!std::strcmp(action,"pause") || !std::strcmp(action,"stop")) {
            xiaozhi_service_schedule_music_handoff(false);
        }
    }
    return ok;
}

bool mcp_music(void *, const char *action, const char *query, char *reply, size_t cap) {
    bool needs_handoff = false;
    if (action && (std::strcmp(action, "play") == 0 || std::strcmp(action, "random") == 0 ||
                   std::strcmp(action, "resume") == 0 || std::strcmp(action, "next") == 0)) {
        xiaozhi_service_begin_music_command();
    }
    bool ok = music_control_mcp(action, query, reply, cap, &needs_handoff);
    if (ok && needs_handoff) {
        xiaozhi_service_schedule_music_handoff(true);
    } else if (ok && action && (std::strcmp(action, "pause") == 0 || std::strcmp(action, "stop") == 0)) {
        xiaozhi_service_schedule_music_handoff(false);
    }
    return ok;
}

bool mcp_alarm(void *, const char *action, int id, int hour, int minute,
               const char *repeat, const char *label, char *reply, size_t cap) {
    return alarm_control_mcp(action, id, hour, minute, repeat, label, reply, cap);
}

bool mcp_memo(void *, const char *action, int id, const char *text,
              bool pinned, char *reply, size_t cap) {
    return memo_control_mcp(action, id, text, pinned, reply, cap);
}

void pixel(void *ctx, int x, int y, bool black) {
    st7305_draw_pixel(static_cast<st7305_handle_t *>(ctx), x, y, static_cast<st7305_color_t>(black ? 0 : 1));
}

const uint8_t *glyph(void *, const char *s, int &width) {
    if ((unsigned char)*s < 128) {
        width = 8;
        return FONT8X12 ? FONT8X12[(*s >= 32 && *s <= 126) ? *s - 32 : 0] : nullptr;
    }
    width = 16;
    return font_zh16_ready() ? font_zh16_get_bitmap_by_index(font_zh16_find_utf8(s)) : nullptr;
}

void activate(ui_ctx_t *ctx) {
    if (s_closing) { os_dialog_toast(ctx, "语音收尾中，请稍候"); return; }
    if (s_active.load()) return;
    if (!s_mutex) s_mutex = xSemaphoreCreateMutex();
    if (!s_mutex) {
        os_dialog_toast(ctx, "内存不足");
        return;
    }
    weather_clock_prepare_mcp();
    if (!s_svc_inited) {
        XiaozhiMcpHost mcp{};
        mcp.get_status = mcp_get_status;
        mcp.set_volume = mcp_set_volume;
        mcp.set_city = mcp_set_city;
        mcp.get_weather = mcp_get_weather;
        mcp.pomodoro = mcp_pomodoro;
        mcp.music = mcp_music;
        mcp.radio = mcp_radio;
        mcp.alarm = mcp_alarm;
        mcp.memo = mcp_memo;
        xiaozhi_service_init(mcp);
        s_svc_inited = true;
    }
    if (!s_wifi_leased) {
        os_hw_lease_acquire(&s_wifi_lease, OS_HW_WIFI);
        s_wifi_leased = true;
    }
    s_ntp_requested = false;
    s_next_sensor_ms = 0;
    s_active.store(true);
    s_pending_menu.store(-1);
    s_changed.store(true);
    xiaozhi_service_set_page_active(true);
    ctx->needs_redraw = true;
}

void deactivate(ui_ctx_t *ctx) {
    if (!s_active.exchange(false)) return;
    s_closing = true;
    s_menu_paused = false;
    s_pending_menu.store(-1);
    xiaozhi_service_set_page_active(false);
    xiaozhi_service_flush_nvs();
    weather_clock_flush_mcp_city();
    xiaozhi_service_reclaim_idle();
    xiaozhi_service_reclaim_idle();
    if (ctx) ctx->needs_redraw = true;
}

void open_menu(ui_ctx_t *ctx, int selected = 0);
void open_device_menu(ui_ctx_t *ctx, int selected = 0);
XiaozhiDeviceInfo s_device_info{};

void device_poll(ui_ctx_t *ctx, os_dlg_stack_t *dialog, void *) {
    XiaozhiDeviceInfo info{};
    xiaozhi_service_get_device_info(info);
    if (info.online == s_device_info.online && info.has_credentials == s_device_info.has_credentials &&
        std::strcmp(info.status, s_device_info.status) == 0 &&
        std::strcmp(info.binding_code, s_device_info.binding_code) == 0 &&
        std::strcmp(info.device_id, s_device_info.device_id) == 0) return;
    int selected = dialog->sel;
    os_dialog_pop(ctx);
    open_device_menu(ctx, selected);
}

const char *management_message(XiaozhiManagementResult result, bool clear) {
    switch (result) {
    case XiaozhiManagementResult::Success:
        return clear ? "本地凭据已清除，云端绑定未解除" : "已请求激活信息，请查看状态";
    case XiaozhiManagementResult::Busy: return "语音任务正在运行，请结束对话后重试";
    case XiaozhiManagementResult::Offline: return "请先在系统设置中联网";
    case XiaozhiManagementResult::StorageError: return "保存失败，未完成清除";
    default: return "操作未启动，请稍后重试";
    }
}

void volume_selected(ui_ctx_t *ctx, int result, void *) {
    if (result >= 0 && result < AUDIO_VOL_STEPS) {
        int volume = audio_player_vol_to_percent(result);
        if (volume > 0) audio_player_set_muted(false);
        audio_player_set_volume(volume);
    }
    os_dialog_mark_handled(ctx);
    os_dialog_pop(ctx); // Wheel.
    os_dialog_pop(ctx); // Refresh the root's volume label.
    open_menu(ctx);
}

void clear_confirmed(ui_ctx_t *ctx, int result, void *) {
    if (result != 0) return;
    auto outcome = xiaozhi_service_clear_binding();
    os_dialog_mark_handled(ctx);
    os_dialog_pop(ctx); // Confirmation.
    os_dialog_pop(ctx); // Device info.
    open_device_menu(ctx, 6);
    os_dialog_toast_ms(ctx, management_message(outcome, true), 2500);
}

void device_selected(ui_ctx_t *ctx, int result, void *) {
    if (result < 0) return;
    if (result == 6) {
        os_dlg_stack_t dlg{};
        std::snprintf(dlg.title, sizeof(dlg.title), "仅清除本地连接凭据？");
        std::snprintf(dlg.items[0], sizeof(dlg.items[0]), "清除");
        std::snprintf(dlg.items[1], sizeof(dlg.items[1]), "取消");
        dlg.count = 2;
        dlg.sel = 1;
        dlg.small = true;
        dlg.no_footer = true;
        dlg.cb = clear_confirmed;
        os_dialog_push(ctx, &dlg);
        return;
    }
    auto outcome = XiaozhiManagementResult::Success;
    if (result == 5) outcome = xiaozhi_service_refresh_activation();
    os_dialog_mark_handled(ctx);
    os_dialog_pop(ctx);
    open_device_menu(ctx, result);
    if (result == 5) os_dialog_toast_ms(ctx, management_message(outcome, false), 2500);
}

void open_device_menu(ui_ctx_t *ctx, int selected) {
    XiaozhiDeviceInfo info{};
    xiaozhi_service_get_device_info(info);
    s_device_info = info;
    char network[40], status[64], id[48], code[48], credentials[48];
    std::snprintf(network, sizeof(network), "联网：%s", info.online ? "已连接" : "未连接");
    std::snprintf(status, sizeof(status), "状态：%s", info.status);
    // Keep the ID alone so the fixed 30-byte dialog row can show the full MAC.
    std::snprintf(id, sizeof(id), "%s", info.device_id);
    std::snprintf(code, sizeof(code), "绑定码：%s", info.binding_code[0] ? info.binding_code : "暂无");
    std::snprintf(credentials, sizeof(credentials), "本地凭据：%s", info.has_credentials ? "已保存" : "未保存");
    const char *items[] = {network, status, id, code, credentials,
                          "重新获取激活信息", "清除本地连接凭据"};
    os_dialog_list(ctx, "设备与绑定", items, 7, selected, device_selected, nullptr);
    if (auto *dialog = os_dialog_top_mut(ctx)) dialog->on_poll = device_poll;
}

void menu_selected(ui_ctx_t *ctx, int result, void *) {
    if (result == 1) {
        char labels[AUDIO_VOL_STEPS][12];
        const char *items[AUDIO_VOL_STEPS];
        for (int i = 0; i < AUDIO_VOL_STEPS; ++i) {
            std::snprintf(labels[i], sizeof(labels[i]), "%d%%", audio_player_vol_to_percent(i));
            items[i] = labels[i];
        }
        os_dialog_wheel(ctx, items, AUDIO_VOL_STEPS,
                        audio_player_vol_to_step(audio_player_get_volume()), volume_selected);
    } else if (result == 2) {
        open_device_menu(ctx);
    } else if (result == 0) {
        s_pending_menu.store(2); // Exit only after the dialog has closed.
    }
}

void open_menu(ui_ctx_t *ctx, int selected) {
    char volume[48];
    std::snprintf(volume, sizeof(volume), "音量设置 %d%%%s", audio_player_get_volume(),
                  audio_player_is_muted() ? " 静音" : "");
    const char *items[] = {"休眠小智并解锁", volume, "设备与绑定"};
    xiaozhi_service_pause_menu(true);
    s_menu_paused = true;
    os_dialog_list(ctx, "小智 AI", items, 3, selected, menu_selected, nullptr);
}

void tick(ui_ctx_t *ctx) {
    // Reclaim PSRAM task stack once an exited session finishes teardown.
    if (!s_active.load()) {
        if (s_svc_inited) xiaozhi_service_reclaim_idle();
        if (s_closing && xiaozhi_service_quiescent()) {
            s_closing = false;
            if (s_wifi_leased) {
                os_hw_lease_release(&s_wifi_lease, OS_HW_WIFI);
                s_wifi_leased = false;
            }
            ctx->needs_redraw = true;
        }
        return;
    }

    if (s_menu_paused && os_dialog_depth() == 0) {
        s_menu_paused = false;
        xiaozhi_service_pause_menu(false);
    }

    xiaozhi_service_flush_nvs();
    weather_clock_flush_mcp_city();
    xiaozhi_service_reclaim_idle();
    static bool was_busy = false;
    bool busy = xiaozhi_service_blocks_idle();
    if (busy || was_busy) input_mark_activity(); // Restart the idle timeout after conversation.
    was_busy = busy;

    static time_t s_last_sec = 0;
    static uint32_t s_last_anim = 0;
    time_t now = std::time(nullptr);
    uint32_t now_ms = os_millis();

    if (s_next_sensor_ms == 0 || int32_t(now_ms - s_next_sensor_ms) >= 0) {
        float t = 0.0f, h = 0.0f;
        bool ok = weather_clock_get_environment_cached(&t, &h);
        {
            Guard lock;
            s_sensor_valid = ok;
            if (ok) {
                s_temperature = t;
                s_humidity = h;
            }
        }
        s_next_sensor_ms = now_ms + 5000;
    }
    if (!s_ntp_requested && wifi_manager_is_connected()) {
        svc_time_ntp_sync();
        s_ntp_requested = true;
    }

    bool snap_changed = false;
    {
        XiaozhiView xz{};
        if (xiaozhi_service_get_snapshot(s_snapshot_version, xz)) {
            Guard lock;
            s_screen.xiaozhi = xz;
            if (xz.state == XiaozhiState::Connecting) s_transcript[0] = '\0';
            if (xz.state == XiaozhiState::Listening && !std::strcmp(xz.status, "正在对话"))
                std::snprintf(s_transcript, sizeof(s_transcript), "%s", xz.detail);
            snap_changed = true;
        }
    }
    bool anim_due = (xiaozhi_service_needs_fast_redraw() || audio_player_mic_active()) && int32_t(now_ms - s_last_anim) >= 250;
    if (anim_due) s_last_anim = now_ms;

    if (now / 60 != s_last_sec / 60 || s_changed.exchange(false) || snap_changed || anim_due) {
        s_last_sec = now;
        {
            Guard lock;
            localtime_r(&now, &s_screen.local);
            s_screen.time_valid = svc_time_is_valid();
            s_screen.online = wifi_manager_is_connected();
            s_screen.xiaozhi.now_ms = now_ms;
            board_battery_status_t bat{};
            if (board_battery_read_cached(&bat) == ESP_OK) s_screen.battery = bat.percent;
        }
        if (ctx->current_page == OS_PAGE_MAIN) ctx->needs_redraw = true;
    }

    if (ctx->current_page == OS_PAGE_MAIN && !os_dialog_depth() && xiaozhi_service_take_exit_request()) {
        deactivate(ctx);
        return;
    }

    if (!os_dialog_depth() &&
        s_pending_menu.exchange(-1) == 2) {
        deactivate(ctx);
        return;
    }
    if (ctx->current_page == OS_PAGE_MAIN && !os_dialog_depth() &&
        xiaozhi_service_should_open_pomodoro()) {
        deactivate(ctx);
        if (os_push(ctx, OS_PAGE_POMODORO)) return;
    }
}

const os_service_t s_service = {
    .name = "home_voice",
    .tick = tick,
    .render = nullptr,
    .touch = nullptr,
    .overlay_top = false,
};

bool idle_busy() {
    return s_closing || (s_active.load() && xiaozhi_service_blocks_idle());
}

} // namespace

extern "C" void xiaozhi_screensaver_tick(ui_ctx_t *ctx) {
    if (s_closing) { os_screensaver_reset(); return; }
    if (!s_active.load()) {
        if (s_svc_inited) xiaozhi_service_reclaim_idle();
        return;
    }
    if (xiaozhi_service_blocks_idle()) {
        os_screensaver_reset(); // A wake request won the race with screensaver entry.
        return;
    }
    // Standby timed out: close dialogs and leave the app; leave() stops WakeNet.
    os_dialog_clear_all(ctx);
    deactivate(ctx);
}

extern "C" void home_desktop_register(void) {
    wp_set_idle_guard(idle_busy);
    os_register_service(&s_service);
}

extern "C" bool xiaozhi_prepare_notification(bool active) {
    return weather_clock::xiaozhi_service_notification(active);
}

extern "C" void home_desktop_open_listen(ui_ctx_t *ctx) {
    if (!ctx) return;
    if (s_active.load() || s_closing) return;
    os_quickbar_close();
    os_dialog_clear_all(ctx);
    if (ctx->current_page != OS_PAGE_MAIN) os_pop_to_main(ctx);
    activate(ctx);
    if (!s_active.load()) return; // Page initialization failed.
    weather_clock::xiaozhi_service_request_listen();
    ctx->needs_redraw = true;
}

extern "C" bool xiaozhi_radio_handoff_ready(void) {
    return !s_active.load() && !s_closing;
}

extern "C" bool home_desktop_active(void) { return s_active.load(); }
extern "C" bool home_desktop_locked(void) { return s_active.load() || s_closing; }
extern "C" int home_desktop_status_badge(void) {
    if (s_active.load() && audio_player_mic_active()) return 1;
    radio_snapshot_t radio{};
    return radio_service_get_snapshot(&radio) && radio.state == RADIO_STATE_PLAYING ? 2 : 0;
}
extern "C" void home_desktop_enter(ui_ctx_t *ctx) {
    weather_clock_prepare_mcp();
    s_next_home_ms = 0;
    ctx->needs_redraw = true;
}
extern "C" void home_desktop_leave(ui_ctx_t *ctx) {
    // OS dialogs are overlays; they must not close their underlying voice owner.
    deactivate(ctx);
}

namespace {
struct HomeInk {
    ui_ctx_t *ctx;
    bool inverted=false;
    int bottom=300;
    void dot(int x,int y,bool black=true) const {
        if (x>=0 && x<400 && y>=OS_STATUS_H && y<bottom)
            pixel(ctx->lcd,x,y,black != inverted);
    }
    void box(int x,int y,int w,int h,bool black=true) const {
        for(int j=0;j<h;++j)for(int i=0;i<w;++i)dot(x+i,y+j,black);
    }
    void frame(int x,int y,int w,int h,int thick=1) const {
        box(x,y,w,thick);box(x,y+h-thick,w,thick);
        box(x,y,thick,h);box(x+w-thick,y,thick,h);
    }
    void round_box(int x,int y,int w,int h,int thick=1,bool fill=false) const {
        // Integer 4px corners; every edge remains exactly one display pixel wide.
        for(int j=0;j<h;++j)for(int i=0;i<w;++i) {
            int edge=std::min(j,h-1-j),inset=edge==0?4:edge==1?2:edge==2?1:0;
            if(i<inset || i>=w-inset)continue;
            bool ink=j<thick || j>=h-thick || i<inset+thick || i>=w-inset-thick;
            if(ink || fill)dot(x+i,y+j,ink);
        }
    }
    void round_fill(int x,int y,int w,int h,bool black=true) const {
        for(int j=0;j<h;++j) {
            int edge=std::min(j,h-1-j),inset=edge==0?4:edge==1?2:edge==2?1:0;
            box(x+inset,y+j,w-2*inset,1,black);
        }
    }
    void dashed(int x,int y,int w) const {
        for(int i=0;i<w;++i)if(i%5<3)dot(x+i,y);
    }
    void face(int x,int y,int w,int h,int expression=0) const {
        // A shared 48x36 robot silhouette for the large face and sleep badge.
        auto rect=[&](int xx,int yy,int ww,int hh,bool black=true) {
            int x0=xx*w/48,y0=yy*h/36;
            box(x+x0,y+y0,std::max(1,(xx+ww)*w/48-x0),
                std::max(1,(yy+hh)*h/36-y0),black);
        };
        rect(22,1,4,3);rect(23,4,2,4); // Antenna.
        rect(0,15,3,11);rect(45,15,3,11); // Ear pieces.
        for(int j=0;j<28;++j) {
            int edge=std::min(j,27-j),inset=edge==0?5:edge==1?3:edge==2?2:edge==3?1:0;
            rect(3+inset,7+j,42-2*inset,1);
        }
        rect(7,13,1,13,false);rect(40,13,1,13,false);
        rect(9,11,30,1,false);rect(9,29,30,1,false);
        rect(9,12,1,1,false);rect(38,12,1,1,false);
        rect(9,28,1,1,false);rect(38,28,1,1,false);
        if(expression==1) { // Closed eyelids and a quiet mouth.
            rect(13,19,7,1,false);rect(28,19,7,1,false);rect(22,25,5,1,false);
        } else if(expression==2) { // Uneven eyes while thinking.
            rect(14,16,5,5,false);rect(29,18,5,2,false);rect(22,25,5,1,false);
        } else {
            rect(14,16,5,6,false);rect(29,16,5,6,false);
            rect(16,17,2,2);rect(31,17,2,2); // Small eye highlights.
            rect(20,25,9,expression==3?3:1,false);
            if(expression==3){rect(23,25,1,2);rect(26,25,1,2);}
        }
        rect(5,20,1,2,false);rect(42,20,1,2,false);
    }
    void line(int x,int y,int xx,int yy) const {
        int dx=std::abs(xx-x),sx=x<xx?1:-1,dy=-std::abs(yy-y),sy=y<yy?1:-1,e=dx+dy;
        for(;;){dot(x,y);if(x==xx && y==yy)break;int q=2*e;if(q>=dy){e+=dy;x+=sx;}if(q<=dx){e+=dx;y+=sy;}}
    }
    void radio_icon(int cx,int cy,int size) const {
        const int left=cx-size/2,top=cy-size/2;
        auto stroke=[&](float x,float y,float xx,float yy) {
            line(left+int(std::lround(x*size/36)),top+int(std::lround(y*size/36)),
                 left+int(std::lround(xx*size/36)),top+int(std::lround(yy*size/36)));
        };
        auto arc=[&](float x,float y,float r,float from,float to) {
            constexpr float rad=3.14159265f/180;
            for(float a=from;a<to;a+=12) {
                float b=std::min(a+12,to);
                stroke(x+r*std::cos(a*rad),y+r*std::sin(a*rad),x+r*std::cos(b*rad),y+r*std::sin(b*rad));
            }
        };
        // The prototype's 36-unit radio silhouette, including antenna signal arcs.
        stroke(9.5f,14.5f,23.2f,9.1f);arc(24.2f,8.7f,1.4f,0,360);
        arc(24.5f,9.7f,4.4f,-120,0);arc(24.2f,10.6f,7.3f,-95,0);
        int x=left+size*5/36,y=top+size*15/36,w=size*26/36,h=size*15/36;
        round_box(x,y,w,h);frame(left+size*8/36,top+size*18/36,std::max(3,size*13/36),std::max(3,size*9/36));
        for(int i=0;i<4;++i)stroke(10.4f+i*2.7f,26.8f,10.4f+i*2.7f,i==1?19.3f:i==2?21.2f:i==3?23.2f:22.5f);
        arc(26.3f,19.5f,2.2f,0,360);stroke(24.2f,24.1f,28.5f,24.1f);stroke(24.2f,26.4f,28.5f,26.4f);
    }
    static int bytes(const char *s) {
        unsigned c=static_cast<unsigned char>(*s);
        int n=c<128?1:(c&0xe0)==0xc0?2:(c&0xf0)==0xe0?3:(c&0xf8)==0xf0?4:1;
        for(int i=1;i<n;++i)if((static_cast<unsigned char>(s[i])&0xc0)!=0x80)return 1;
        return n;
    }
    static bool half_cell(const char *s,int n) {
        return n==1 || (n==2 && static_cast<unsigned char>(s[0])==0xc2 &&
                       (static_cast<unsigned char>(s[1])==0xb0 || static_cast<unsigned char>(s[1])==0xb7));
    }
    int width(const char *s,int size=16) const {
        int w=0;while(*s){int n=bytes(s);w+=(half_cell(s,n)?size/2:size);s+=n;}return w;
    }
    const char *text(int x,int y,const char *s,int size=16,int right=232,bool inverse=false,bool bold=false) const {
        while(*s && *s!='\n') {
            int n=bytes(s),gw=n==1?8:16,cw=half_cell(s,n)?size/2:size;
            if(x+cw>right)break;
            uint32_t cp=static_cast<unsigned char>(*s);
            if(n>1) {
                cp&=(1u<<(7-n))-1;
                for(int i=1;i<n;++i)cp=(cp<<6)|(static_cast<unsigned char>(s[i])&0x3f);
            }
            // Use the same system bitmap and sampling as the weather wallpaper.
            // At 16px every source pixel is copied without rasterization.
            // The system callback accepts ASCII or three-byte CJK, not ° / ·.
            const uint8_t *bits=size>=16 && (n==1 || n==3)?glyph(nullptr,s,gw):nullptr;
            if(bits) {
                for(int yy=0;yy<size;++yy)for(int xx=0;xx<cw;++xx) {
                    int sx=xx*16/size,sy=yy*16/size;
                    if(bits[sy*((gw+7)/8)+sx/8]&(0x80>>(sx%8)))dot(x+xx,y+yy,!inverse);
                }
            } else if(const uint8_t *native=home_fonts::glyph(cp,size,bold)) {
                for(int yy=0;yy<size;++yy)for(int xx=0;xx<cw;++xx) {
                    int bit=yy*size+xx;
                    if(native[bit/8]&(0x80>>(bit%8)))dot(x+xx,y+yy,!inverse);
                }
            }
            x+=cw;s+=n;
        }
        return s;
    }
    void centered(int cx,int y,const char *s,int size=16,int right=232,bool bold=false) const {
        text(cx-width(s,size)/2,y,s,size,right,false,bold);
    }
    void wrapped(int x,int y,const char *s,int right,int bottom,int size=16) const {
        while(*s && y+size<=bottom){
            const char *next=text(x,y,s,size,right);
            if(next==s && *s!='\n')break;
            s=*next=='\n'?next+1:next;y+=size+3;
        }
    }
    void subtitle(int x,int y,const char *s,int right,int bottom) const {
        const char *lines[64]{};int count=0;
        while(*s && count<64) {
            lines[count++]=s;int width=0;
            while(*s && *s!='\n') {
                int n=bytes(s),cw=half_cell(s,n)?8:16;
                if(width+cw>right-x)break;
                width+=cw;s+=n;
            }
            if(*s=='\n')++s;
        }
        int visible=(bottom-y+3)/19;
        if(count)wrapped(x,y,lines[std::max(0,count-visible)],right,bottom);
    }
    void digit70(int x,int y,int value) const {
        // Existing 70px clock glyphs are copied at native resolution.
        if(value<0 || value>10)return;
        const auto &g=kClock70Glyphs[value];
        for(int yy=0;yy<g.height;++yy)for(int xx=0;xx<g.width;++xx) {
            int bit=yy*g.width+xx;
            if(kClock70Bitmaps[g.bitmap_offset+bit/8]&(0x80>>(bit%8)))
                dot(x+(44-g.width)/2+xx,y+(61-g.height)/2+yy);
        }
    }
    void thermometer_icon(int x,int y) const {
        frame(x+3,y+1,3,8);
        for(int j=-3;j<=3;++j)for(int i=-3;i<=3;++i)if(i*i+j*j<=9)dot(x+4+i,y+10+j);
        dot(x+4,y+10,false);
        line(x+4,y+4,x+4,y+9);
    }
    void drop_icon(int x,int y) const {
        line(x+4,y+1,x+1,y+7);line(x+4,y+1,x+7,y+7);
        for(int j=-3;j<=3;++j)for(int i=-3;i<=3;++i) {
            int d=i*i+j*j;
            if(d<=9 && d>=4)dot(x+4+i,y+8+j);
        }
        box(x+3,y+5,3,2,false);
    }
};

int selected() {
    const auto *host=os_theme_host();
    return host ? home_wrap(s_dial.target,host->count()) : -1;
}
void remember_selection() {
    const auto *host=os_theme_host();int i=selected();
    std::snprintf(s_selected_id,sizeof(s_selected_id),"%s",i>=0 && host->id?host->id(i):"");
}
void reconcile_selection() {
    const auto *host=os_theme_host();if(!host)return;
    int n=host->count(),index=selected();
    if(index>=0 && host->id && s_selected_id[0] && std::strcmp(host->id(index),s_selected_id)) {
        for(int i=0;i<n;++i)if(!std::strcmp(host->id(i),s_selected_id)){s_dial.snap(i);return;}
        s_dial.snap(0);
    }
    if(n==0)s_dial.snap(0);
    remember_selection();
}

void sleep_badge(const HomeInk &p,int top) {
    p.round_box(171,top+9,18,14);
    p.box(175,top+15,3,1);p.box(182,top+15,3,1);
    p.box(178,top+19,4,1);p.box(179,top+6,1,3);
    p.text(194,top+8,"休眠",16,230);
}

void ambient(const HomeInk &p,int top) {
    char city[32]="天气",value[96];Weather weather{};
    bool valid=weather_clock_get_home_weather(city,sizeof(city),&weather);
    // Row 1: City (left) + original Xiaozhi robot icon & sleep badge (right).
    p.text(16,top+8,city,16,159);sleep_badge(p,top);
    p.box(16,top+31,214,1);
    // Row 2: Large 70px-class clock centered across the card + lunar date below.
    time_t now=std::time(nullptr);tm local{};localtime_r(&now,&local);
    if(svc_time_is_valid()) {
        const int digits[]={local.tm_hour/10,local.tm_hour%10,local.tm_min/10,local.tm_min%10};
        const int xs[]={23,69,131,177};
        for(int i=0;i<4;++i)p.digit70(xs[i],top+42,digits[i]);
        p.box(120,top+59,5,5);p.box(120,top+79,5,5);
        CalendarDayInfo info{};
        char lunar[64];
        if(calendar_day_info(local,&info) && calendar_format_lunar_date(info,lunar,sizeof(lunar))) {
            std::snprintf(value,sizeof(value),"农历 %s",lunar);
            p.centered(123,top+112,value,16,230);
        }
    } else p.centered(123,top+64,"时间待同步",20,230);
    // Row 3: Centered weather icon + condition & outdoor temperature.
    if(valid) {
        std::snprintf(value,sizeof(value),"%s %.0f°C",condition(weather.code),double(weather.temperature));
        int tw=p.width(value,16);
        int icon_sz=28,gap=8,total=icon_sz+gap+tw;
        int sx=123-total/2;
        render_weather_icon(Canvas{p.ctx->lcd,pixel,glyph},sx,top+138,icon_sz,weather.code);
        p.text(sx+icon_sz+gap,top+144,value,16,230);
    } else {
        p.centered(123,top+144,"天气待同步",16,230);
    }
    // Row 4: Compact horizontal indoor bar with 1 horizontal & 1 vertical divider.
    float t=0,h=0;bool sensor=weather_clock_get_environment_cached(&t,&h);
    p.box(16,top+178,214,1);
    p.box(115,top+193,1,22);
    p.thermometer_icon(17,top+197);
    if(sensor)std::snprintf(value,sizeof(value),"%.1f°C",double(t));else std::strcpy(value,"--°C");
    p.text(30,top+194,value,20,112);
    p.drop_icon(124,top+197);
    if(sensor)std::snprintf(value,sizeof(value),"%.0f%%",double(h));else std::strcpy(value,"--%");
    p.text(136,top+194,value,20,186);
    const char *comfort=!sensor?"--":h<40?"偏干":h>70?"偏湿":"舒适";
    if(sensor) {
        p.round_fill(190,top+194,38,20);
        p.text(193,top+196,comfort,16,227,true);
    } else {
        p.centered(209,top+196,comfort,16,230);
    }
}

void voice_card(const HomeInk &p,int top) {
    XiaozhiView snap{};{Guard lock;snap=s_screen.xiaozhi;}
    const bool listening=snap.state==XiaozhiState::Listening;
    const bool speaking=snap.state==XiaozhiState::Speaking;
    const bool thinking=snap.state==XiaozhiState::Connecting ||
        (listening && !std::strcmp(snap.status,"正在对话"));
    const char *title=s_closing?"正在休眠":thinking && listening?"思考中":listening?"聆听中":speaking?"回复中":
        snap.state==XiaozhiState::Ready?"小智待命":snap.status;
    p.box(8,top+2,230,25);
    if(audio_player_mic_active() && (os_millis()/500)%2==0) {
        p.box(18,top+7,5,10,false);p.box(14,top+12,1,6,false);
        p.box(26,top+12,1,6,false);p.box(15,top+18,11,1,false);p.box(20,top+19,1,3,false);
    }
    p.text(33,top+6,title,16,164,true);
    char value[24];std::snprintf(value,sizeof(value),"VOL %d/9",audio_player_is_muted()?0:audio_player_vol_to_step(audio_player_get_volume()));
    p.text(171,top+6,value,16,231,true);
    p.round_box(16,top+35,214,53);
    render_xiaozhi_face(Canvas{p.ctx->lcd,pixel,glyph},snap,25,top+43,48,36);
    int level=std::clamp(int(audio_player_get_meter()),0,1000);
    for(int i=0;i<19;++i) {
        int height=2;
        if(thinking) {
            if(i>=7 && i<=11)height=(i==7+int(os_millis()/250%5))?10:3;
        } else if(listening || speaking) {
            int envelope=10-std::abs(i-9);
            height=2+level*envelope*25/10000;
            // Activity trace marks live capture; playback bars use the real output meter.
            if(listening)height=4+int((os_millis()/180+unsigned(i*3))%7)*2;
        }
        p.box(87+i*7,top+61-height/2,4,height);
    }
    p.round_box(16,top+95,214,98);
    if(snap.state==XiaozhiState::Binding && snap.binding_code[0]) {
        p.text(24,top+101,"设备绑定码",16,222);
        p.centered(122,top+121,snap.binding_code,20,225);
        p.text(24,top+170,"BOOT 查看设备管理",16,224);
    } else {
        char transcript[192];std::snprintf(transcript,sizeof(transcript),"%s",s_transcript[0]?s_transcript:
            listening?"正在收音，请直接说话":snap.state==XiaozhiState::Ready?"等待唤醒词或按 KEY":"小智语音助手");
        p.text(24,top+102,transcript,16,222);
        p.dashed(24,top+122,198);
        char detail[224]{};
        if(speaking)xiaozhi_progressive_subtitle(snap.detail,uint32_t(os_millis()-snap.detail_since_ms),80,detail,sizeof(detail));
        else std::snprintf(detail,sizeof(detail),"%s",thinking?"思考中...":listening?"请直接说话，无需唤醒词":snap.detail);
        p.subtitle(24,top+130,detail,222,top+188);
    }
    bool interrupted=int32_t(s_interrupted_until-os_millis())>0;
    if(interrupted){p.box(16,top+201,214,22);p.text(23,top+205,"已打断，可直接说话",16,225,true);}
    else if(snap.state==XiaozhiState::Ready || s_menu_paused) {
        p.dashed(16,top+201,214);p.text(17,top+205,s_menu_paused?"菜单操作中":"等待唤醒词",16,229);
    } else {
        p.box(16,top+201,214,22);p.text(48,top+204,"对话进行中",16,225,true);
    }
}

void radio_card(const HomeInk &p,int top,const radio_snapshot_t &r) {
    p.box(16,top+7,92,23);
    // Draw the note directly so the small status badge needs no fallback glyph.
    p.box(25,top+13,1,10,false);p.box(26,top+13,4,2,false);
    p.box(22,top+21,4,3,false);
    p.text(35,top+11,r.state==RADIO_STATE_PLAYING?"后台播放":"电台缓冲",16,106,true);
    sleep_badge(p,top);
    p.box(7,top+34,232,1);
    p.wrapped(16,top+48,r.station_name,230,top+84,16);
    const char *codec=r.format==RADIO_FORMAT_MP3?"MP3":r.format==RADIO_FORMAT_AAC?"AAC":
        r.format==RADIO_FORMAT_HLS?"HLS":r.format==RADIO_FORMAT_TS?"TS/AAC":"音频";
    char metadata[64];
    if(r.bitrate_kbps>0)std::snprintf(metadata,sizeof(metadata),"%s %dk",codec,r.bitrate_kbps);
    else std::snprintf(metadata,sizeof(metadata),"%s · 码率统计中",codec);
    p.text(16,top+90,metadata,16,230);
    radio_app_meter_sample(os_millis(),r.requested && r.state==RADIO_STATE_PLAYING &&
                           !audio_player_is_muted(),audio_player_get_meter());
    radio_app_meter_draw_plain(p.ctx);
    s_next_radio_meter_ms=os_millis()+333;
    int step=audio_player_is_muted()?0:audio_player_vol_to_step(audio_player_get_volume());
    char value[32];std::snprintf(value,sizeof(value),"VOL %d/9",step);
    p.text(16,top+209,value,16,85);
    for(int i=0;i<9;++i){int x=88+i*16;if(i<step)p.box(x,top+214,13,8);else p.frame(x,top+214,13,8);}
}

void dial_draw(const HomeInk &ink,int /*top*/) {
    const HomeInk p{ink.ctx,ink.inverted,274};
    const auto *host=os_theme_host();int n=host?host->count():0,cy=OS_STATUS_H+124;
    constexpr float pi=3.14159265358979323846f;
    // Rasterize a continuous 2px annulus; degree samples leave gaps at this radius.
    for(int y=-124;y<=124;++y) {
        int outer=std::min(124,int(std::ceil(std::sqrt(float(125*125-y*y))))-1);
        int inner=y*y>=123*123?0:int(std::ceil(std::sqrt(float(123*123-y*y))));
        for(int x=inner;x<=outer;++x)p.dot(398-x,cy+y);
    }
    for(int tick=-6;tick<=6;++tick) {
        float a=(tick*15.f-(s_dial.position-std::floor(s_dial.position))*29.f)*pi/180.f;
        if(std::abs(a)>1.57f)continue;
        p.line(398-int(122*std::cos(a)),cy+int(122*std::sin(a)),
               398-int(116*std::cos(a)),cy+int(116*std::sin(a)));
    }
    int center=int(std::floor(s_dial.position));
    for(int k=center-3;k<=center+3 && n>0;++k) {
        float angle=(k-s_dial.position)*29.f;
        if(std::abs(angle)>88.4f)continue;
        if(n<7 && (k<center-n/2 || k>=center+(n+1)/2))continue;
        float distance=std::abs(angle)/29.f;
        float scale=distance<=1?1-distance*.18f:distance<=2?.82f-(distance-1)*.09f:std::max(.64f,.73f-(distance-2)*.09f);
        float a=angle*pi/180.f;int size=int(std::round(44*scale));
        int x=398-int(124*std::cos(a)),y=cy+int(124*std::sin(a));
        bool focus=k==s_dial.target;
        if(focus) {
            p.round_fill(x-size/2-3,y-size/2-3,size+6,size+6,false);
            p.round_fill(x-size/2,y-size/2,size,size);
        } else p.round_box(x-size/2,y-size/2,size,size,1,true);
        HomeInk icon{p.ctx,focus,274};
        int index=home_wrap(k,n);const char *id=host->id?host->id(index):nullptr;
        int icon_id=host->icon_idx(index);
        int side=distance<0.5f?32:24;
        const uint8_t *dial_bits=home_dial_icon_lookup(id,icon_id,side);
        if(dial_bits) {
            int stride=(side+7)/8;
            for(int yy=0;yy<side;++yy)for(int xx=0;xx<side;++xx)
                if(dial_bits[yy*stride+xx/8]&(0x80>>(xx%8)))icon.dot(x-side/2+xx,y-side/2+yy);
        } else {
            int width=0,height=0;
            const uint8_t *bits=ui_main_icon_bitmap(icon_id,&width,&height);
            if(bits && width>0 && height>0) {
                int stride=(width+7)/8;
                for(int yy=0;yy<side;++yy)for(int xx=0;xx<side;++xx) {
                    int x0=xx*width/side,x1=std::max(x0+1,(xx+1)*width/side);
                    int y0=yy*height/side,y1=std::max(y0+1,(yy+1)*height/side);
                    bool on=false;
                    for(int sy=y0;sy<y1 && !on;++sy)for(int sx=x0;sx<x1;++sx)
                        if(bits[sy*stride+sx/8]&(0x80>>(sx%8))){on=true;break;}
                    if(on)icon.dot(x-side/2+xx,y-side/2+yy);
                }
            }
        }
    }
    int i=selected();char value[32];std::snprintf(value,sizeof(value),"%02d / %02d",i+1,n);
    const char *label=i>=0?host->label(i):"暂无应用";
    int size=p.width(label,20)>84?16:20;
    p.centered(355,cy-22,label,size,398);
    p.box(343,cy+3,24,1);
    // Native 16px numbers with 2px tracking stay legible on the 1-bit panel.
    int x=355-(int(std::strlen(value))*10-2)/2;
    for(const char *ch=value;*ch;++ch,x+=10) {
        char one[]={*ch,0};p.text(x,cy+9,one,16,398);
    }
    if(n>0 && !home_desktop_locked()) {
        for(int r=0;r<5;++r)p.line(302+r,cy-r,302+r,cy+r);
    }
    if(home_desktop_locked()) {
        // 1-bit equivalent of a translucent hatch, retaining the wheel silhouette.
        for(int y=OS_STATUS_H;y<274;++y)for(int x=242;x<400;++x) {
            if((x+y)%4!=0)p.dot(x,y,false);
            if((x+y)%9==0 && x%2==0)p.dot(x,y);
        }
        p.round_box(296,cy-30,98,84,2,true);
        p.box(302,cy-22,86,22);
        p.box(308,cy-17,5,1,false);p.box(307,cy-16,1,5,false);p.box(313,cy-16,1,5,false);
        p.box(306,cy-12,9,7,false);p.box(310,cy-10,1,3);
        p.text(319,cy-18,"转盘锁定",16,386,true);
        p.centered(345,cy+7,"休眠小智",16,389);
        p.centered(345,cy+26,"即可解锁",16,389);
    }
}

void fusion_render(ui_ctx_t *ctx) {
    reconcile_selection();s_dial.sample(os_millis());
    HomeInk p{ctx};int top=os_statusbar_height()+8;
    if(s_home_frame_ready && s_dial.moving && !ctx->modal_active && !home_desktop_locked()) {
        // Keep the left card intact during the 240ms transition. The final frame
        // redraws the whole desktop; the display driver's flush path is unchanged.
        p.box(242,OS_STATUS_H+1,158,274-OS_STATUS_H-1,false);
        dial_draw(p,top);
        p.box(0,OS_STATUS_H,400,1);
        return;
    }
    p.box(0,OS_STATUS_H,400,300-OS_STATUS_H,false);
    p.round_box(6,top,234,232,1,true);
    s_home_radio_meter_visible=false;
    if(home_desktop_locked())voice_card(p,top);
    else {
        radio_snapshot_t r{};
        if(radio_service_get_snapshot(&r) && r.requested && r.state!=RADIO_STATE_ERROR) {
            s_home_radio_meter_visible=true;radio_card(p,top,r);
        }
        else ambient(p,top);
    }
    dial_draw(p,top);
    p.box(0,OS_STATUS_H,400,1);
    p.box(0,274,400,26,false);p.box(0,274,400,1);
    const char *left=home_desktop_locked()?"打断 · 待命":"进入 · 长按小智";
    const char *right=home_desktop_locked()?"小智菜单":"切换 · 长按菜单";
    p.box(7,279,30,19);p.text(10,280,"KEY",16,35,true);
    p.text(43,280,left,16,199);
    p.box(205,279,38,19);p.text(208,280,"BOOT",16,241,true);
    p.text(249,280,right,16,396);
    s_home_frame_ready=!ctx->modal_active;
}

void sound_menu(ui_ctx_t *ctx);
void sound_volume_selected(ui_ctx_t *ctx,int result,void *) {
    if(result>=0 && result<AUDIO_VOL_STEPS) {
        audio_player_set_muted(result==0);
        if(result>0)audio_player_set_volume(audio_player_vol_to_percent(result));
    }
    os_dialog_mark_handled(ctx);
    os_dialog_pop(ctx);
    os_dialog_pop(ctx);
    sound_menu(ctx);
}
void sound_selected(ui_ctx_t *ctx,int result,void *) {
    if(result<0)return;
    os_dialog_mark_handled(ctx);
    if(result==0) {
        audio_player_set_muted(!audio_player_is_muted());
        os_dialog_pop(ctx);sound_menu(ctx);
    } else if(result==1) {
        static const char *steps[]={"静音","1","2","3","4","5","6","7","8","9"};
        int current=audio_player_is_muted()?0:audio_player_vol_to_step(audio_player_get_volume());
        os_dialog_wheel(ctx,steps,AUDIO_VOL_STEPS,current,sound_volume_selected);
    }
}
void sound_menu(ui_ctx_t *ctx) {
    char volume[32];
    int step=audio_player_is_muted()?0:audio_player_vol_to_step(audio_player_get_volume());
    std::snprintf(volume,sizeof(volume),"音量：%d / 9",step);
    const char *items[]={audio_player_is_muted()?"声音：关":"声音：开",volume};
    os_dialog_list(ctx,"声音设置",items,2,0,sound_selected,nullptr);
}
void system_selected(ui_ctx_t *ctx,int result,void *) {
    if(result<0)return;
    os_dialog_mark_handled(ctx);
    os_dialog_clear_all(ctx);
    s_home_frame_ready=false;
    if(result==0)sound_menu(ctx);
    else if(result==1)settings_wifi_toggle(ctx);
    else if(result==2)settings_battery_info_open(ctx);
    else if(result==3)os_screensaver_force_enter();
}
void system_menu(ui_ctx_t *ctx) {
    bool wifi_on=wifi_manager_is_enabled() || os_hw_is_active(OS_HW_WIFI);
    const char *items[]={"声音设置",wifi_on?"WiFi开关：开":"WiFi开关：关","电池信息","立即进入壁纸"};
    os_dialog_list(ctx,"首页菜单",items,4,0,system_selected,nullptr);
}
bool fusion_action(ui_ctx_t *ctx,os_action_t a) {
    if(home_desktop_locked()) {
        if(s_closing)return true;
        if(a==OS_ACTION_CONFIRM) {
            if(s_screen.xiaozhi.state==XiaozhiState::Ready)xiaozhi_service_request_listen();
            else {
                s_interrupted_until=os_millis()+1800;
                s_transcript[0]='\0';
                xiaozhi_service_interrupt_to_listen();
            }
        } else if(a==OS_ACTION_RIGHT || a==OS_ACTION_DOWN || a==OS_ACTION_LEFT || a==OS_ACTION_UP || a==OS_ACTION_BACK || a==OS_ACTION_LONG_PRESS)open_menu(ctx);
        return true;
    }
    if(a==OS_ACTION_CONFIRM) {
        int i=selected();s_dial.snap(s_dial.target);remember_selection();
        if(i>=0)os_theme_host()->launch(ctx,i);
        return true;
    }
    if(a==OS_ACTION_BACK || a==OS_ACTION_LONG_PRESS){system_menu(ctx);return true;}
    int delta=(a==OS_ACTION_RIGHT || a==OS_ACTION_DOWN)?1:(a==OS_ACTION_LEFT || a==OS_ACTION_UP)?-1:0;
    if(delta){if(os_theme_host()->count()>1){s_dial.step(delta,os_millis());remember_selection();ctx->needs_redraw=true;}return true;}
    return false;
}
void fusion_poll(ui_ctx_t *ctx) {
    uint32_t now=os_millis();
    if(s_dial.moving && uint32_t(now-s_dial.painted)>=33) {
        s_dial.painted=now;s_dial.sample(now);ctx->needs_redraw=true;
    }
    radio_snapshot_t r{};bool radio=radio_service_get_snapshot(&r);
    bool show_meter=s_home_radio_meter_visible && !home_desktop_locked() && radio &&
                    r.requested && r.state!=RADIO_STATE_ERROR;
    bool meter_dirty=radio_app_meter_sample(now,show_meter && r.state==RADIO_STATE_PLAYING &&
                                            !audio_player_is_muted(),audio_player_get_meter());
    if(int32_t(now-s_next_home_ms)>=0) {
        s_next_home_ms=now+1000;
        // Compare shared clock snapshots; sampling and network I/O stay in the
        // weather service. A new reading must not wait for the next clock minute.
        struct Data {
            char city[48]{};
            Weather weather{};
            float temperature{},humidity{};
            bool weather_valid{},sensor_valid{};
        };
        static Data last{};
        Data data{};
        data.weather_valid=weather_clock_get_home_weather(data.city,sizeof(data.city),&data.weather);
        data.sensor_valid=weather_clock_get_environment_cached(&data.temperature,&data.humidity);
        bool data_changed=std::strcmp(data.city,last.city) || data.weather_valid!=last.weather_valid ||
            data.sensor_valid!=last.sensor_valid ||
            (data.weather_valid && (data.weather.code!=last.weather.code || data.weather.temperature!=last.weather.temperature)) ||
            (data.sensor_valid && (data.temperature!=last.temperature || data.humidity!=last.humidity));
        if(data_changed){ctx->needs_redraw=true;s_home_frame_ready=false;}
        last=data;
        static time_t minute=-1;static uint32_t radio_version=0;static int shown_volume=-1;
        time_t m=std::time(nullptr)/60;
        if(m!=minute || (radio && r.version!=radio_version)){ctx->needs_redraw=true;minute=m;radio_version=r.version;}
        int volume=audio_player_is_muted()?0:audio_player_vol_to_step(audio_player_get_volume());
        if(show_meter && volume!=shown_volume){shown_volume=volume;ctx->needs_redraw=true;}
        reconcile_selection();
    }
    if(show_meter && meter_dirty && !ctx->modal_active && !ctx->needs_redraw &&
       !s_dial.moving && int32_t(now-s_next_radio_meter_ms)>=0) {
        s_next_radio_meter_ms=now+333;
        // Repaint only the shared meter. Keep the existing full-frame SPI path.
        radio_app_meter_draw_plain(ctx);
        st7305_flush(ctx->lcd);
    }
}
bool fusion_touch(ui_ctx_t *ctx,int x,int y) {
    if(y>=275)return fusion_action(ctx,x<200?OS_ACTION_CONFIRM:OS_ACTION_BACK);
    if(home_desktop_locked()){if(x<240)return fusion_action(ctx,OS_ACTION_CONFIRM);open_menu(ctx);return true;}
    if(x>=310)return fusion_action(ctx,OS_ACTION_CONFIRM);
    if(x>=240)return fusion_action(ctx,y<150?OS_ACTION_UP:OS_ACTION_DOWN);
    return false;
}
void fusion_enter(ui_ctx_t *ctx) {
    s_home_frame_ready=false;
    radio_app_meter_reset(os_millis());s_home_radio_meter_visible=false;
    s_next_home_ms=0;s_next_radio_meter_ms=0;
    reconcile_selection();ctx->needs_redraw=true;
}
}

extern "C" const theme_renderer_t r_fusion = {
    .id="fusion",.enter=fusion_enter,.exit=nullptr,.render=fusion_render,
    .poll=fusion_poll,.action=fusion_action,.touch=fusion_touch,
};
