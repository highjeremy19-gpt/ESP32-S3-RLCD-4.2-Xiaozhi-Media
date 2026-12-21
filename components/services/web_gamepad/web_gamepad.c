/* V1.0.67: WiFi 网页模拟手柄 (AP 热点 + 手机浏览器虚拟手柄)
 * 移植自 tigerxu255-lgtm/esp32-s3-rlcd-gb-emulator 的 web_gamepad,
 * 但 ESP-IDF v5.5 已移除 esp_http_server 的 WebSocket, 改为普通 HTTP POST 传按键状态. */
#include "web_gamepad.h"
#include "connection_status.h"

#include <inttypes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "board_battery.h"
#include "board_rlcd.h"   /* board_shim_get_lcd: 取墨水屏帧缓冲做实时预览 */
#include "esp_check.h"
#include "esp_http_server.h"   /* 只是 httpd_req_t/httpd_uri_t 类型（handler 签名） */
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "svc_nvs.h"
#include "sys/time.h"
#include "web_core.h"          /* ★ 2026-11-01: 统一 HTTP 服务 */
#include "wifi_manager.h"      /* ★ AP 热点与 STA 都由它统一管 */

static const char *TAG = "web_gamepad";

/* V1.0.67: 热点名 BBK-WIFI-handle, 无密码开放; 网关 IP 用 8.8.8.8 (简单好记),
 * 连接后 captive portal 自动弹出网页. */
#define WEB_GAMEPAD_AP_SSID        "BBK-WIFI-handle"
#define WEB_GAMEPAD_AP_PASSWORD    ""
#define WEB_GAMEPAD_AP_IP_ADDR     8, 8, 8, 8
#define WEB_GAMEPAD_AP_CHANNEL     6
#define WEB_GAMEPAD_AP_MAX_CONN    4

static volatile uint8_t s_joypad_state = 0xFF;
static int64_t s_client_last_us;
static int s_running_mode = -1;
static portMUX_TYPE s_status_mux = portMUX_INITIALIZER_UNLOCKED;
static void client_activity(int64_t us) {
    portENTER_CRITICAL(&s_status_mux);
    s_client_last_us = us;
    portEXIT_CRITICAL(&s_status_mux);
}
static void set_running_mode(int mode) {
    portENTER_CRITICAL(&s_status_mux);
    s_running_mode = mode;
    s_client_last_us = 0;
    portEXIT_CRITICAL(&s_status_mux);
}
static char s_wifi_target_ssid[33] = "";

static int wg_hex_val(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

static void wg_url_decode(const char *src, size_t len, char *dst, size_t cap) {
    size_t j = 0;
    for (size_t i = 0; i < len && j + 1 < cap; i++) {
        if (src[i] == '+') {
            dst[j++] = ' ';
        } else if (src[i] == '%' && i + 2 < len) {
            int hi = wg_hex_val(src[i + 1]), lo = wg_hex_val(src[i + 2]);
            if (hi >= 0 && lo >= 0) {
                dst[j++] = (char)((hi << 4) | lo);
                i += 2;
                continue;
            }
            dst[j++] = src[i];
        } else {
            dst[j++] = src[i];
        }
    }
    dst[j] = '\0';
}

static void wg_json_escape(const char *src, char *dst, size_t cap) {
    size_t j = 0;
    for (size_t i = 0; src[i] && j + 2 < cap; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == '"' || c == '\\') {
            dst[j++] = '\\';
            dst[j++] = (char)c;
        } else if (c >= 0x20) {
            dst[j++] = (char)c;
        }
    }
    dst[j] = '\0';
}

/* 网页手柄 HTML (方向键 + A/B/Start/Select + Wi-Fi 配网 + 横竖屏切换 + 防误缩放) */
static const char s_index_html[] =
    "<!doctype html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1,minimum-scale=1,maximum-scale=1,user-scalable=no,viewport-fit=cover'>"
    "<title>LinTOS \xe6\x89\x8b\xe6\x9f\x84</title>"
    "<style>"
    "*{box-sizing:border-box;-webkit-user-select:none;user-select:none;-webkit-touch-callout:none;-webkit-tap-highlight-color:transparent;touch-action:none}"
    "html,body{margin:0;width:100%;height:100%;overflow:hidden;position:fixed;inset:0;background:#f2f4f8;color:#1f2937;font-family:system-ui,-apple-system,sans-serif;overscroll-behavior:none}"
    ".stage{position:fixed;inset:0;width:100%;height:100%;overflow:hidden}"
    ".stage.rot{left:50%;top:50%;right:auto;bottom:auto;width:100vh;height:100vw;width:100dvh;height:100dvw;transform:translate(-50%,-50%) rotate(90deg)}"
    ".topbar{position:absolute;top:max(10px,env(safe-area-inset-top));left:12px;right:12px;display:flex;flex-wrap:wrap;justify-content:space-between;align-items:center;gap:8px;z-index:5}"
    ".tb-grp{display:flex;gap:8px;align-items:center}"
    ".tb-grp.r{width:100%;justify-content:space-between}"
    ".stage.rot .topbar,.stage.land .topbar{flex-wrap:nowrap}"
    ".stage.rot .tb-grp.r,.stage.land .tb-grp.r{width:auto;justify-content:flex-end}"
    ".pill{height:38px;padding:0 13px;border:1.5px solid #cbd5e1;background:#fff;color:#1e293b;border-radius:19px;font-size:14px;font-weight:600;display:flex;align-items:center;justify-content:center;white-space:nowrap;box-shadow:0 2px 4px rgba(15,23,42,.08)}"
    ".pill.on{background:#2563eb;color:#fff;border-color:#1d4ed8}"
    ".pill.conn{background:#fff;color:#2563eb;border-color:#2563eb}"
    ".pill.ing{background:#f59e0b;color:#fff;border-color:#d97706}"
    ".pill.ok{background:#16a34a;color:#fff;border-color:#15803d}"
    ".pill.stop{background:#fef2f2;color:#dc2626;border-color:#fca5a5}"
    ".pill.stop:active{background:#dc2626;color:#fff}"
    ".btn{border:2px solid #2563eb;background:#3b82f6;border-radius:20px;font-size:28px;font-weight:700;display:flex;align-items:center;justify-content:center;color:#fff;box-shadow:0 5px 0 rgba(15,23,42,.18)}"
    ".btn.down{transform:translateY(3px);box-shadow:0 2px 0 rgba(15,23,42,.18);filter:brightness(.86)}"
    ".empty{visibility:hidden}"
    ".dpad{position:absolute;left:10px;bottom:148px;display:grid;grid-template-columns:repeat(3,clamp(58px,15.5vw,82px));grid-template-rows:repeat(3,clamp(58px,15.5vw,82px));gap:6px}"
    ".dpad .btn{border-radius:18px;font-size:26px;background:#3b82f6;border-color:#2563eb}"
    ".stick{position:absolute;left:12px;bottom:148px;width:clamp(180px,46vw,230px);height:clamp(180px,46vw,230px);border-radius:50%;border:4px solid #3b82f6;background:#e0ecff;display:none;box-shadow:inset 0 2px 8px rgba(37,99,235,.16)}"
    ".stick .knob{position:absolute;left:50%;top:50%;width:82px;height:82px;border-radius:50%;transform:translate(-50%,-50%);background:#2563eb;border:3px solid #1d4ed8;box-shadow:0 4px 10px rgba(37,99,235,.35)}"
    ".stick.down{border-color:#1d4ed8;background:#dbeafe}.stick.down .knob{background:#1d4ed8}"
    ".ab{position:absolute;right:10px;bottom:98px;width:clamp(172px,44vw,224px);height:clamp(172px,44vw,224px)}"
    ".ab .btn{position:absolute;width:clamp(84px,22vw,108px);height:clamp(84px,22vw,108px);border-radius:50%;font-size:34px}"
    ".ab .a{right:2px;top:2px;background:#22c55e;border-color:#16a34a}.ab .b{left:2px;bottom:2px;background:#ef4444;border-color:#dc2626}"
    ".sys{position:absolute;bottom:max(16px,env(safe-area-inset-bottom));left:50%;transform:translateX(-50%);display:flex;align-items:center;gap:16px;z-index:5}"
    ".sys .btn{height:50px;min-width:116px;padding:0 20px;font-size:16px;border-radius:25px;background:#6366f1;border-color:#4f46e5;white-space:nowrap}"
    ".stage.rot .dpad,.stage.land .dpad{left:4%;top:49%;bottom:auto;transform:translateY(-50%);grid-template-columns:repeat(3,clamp(72px,11.5vw,92px));grid-template-rows:repeat(3,clamp(72px,11.5vw,92px));gap:8px}"
    ".stage.rot .dpad .btn,.stage.land .dpad .btn{font-size:32px}"
    ".stage.rot .stick,.stage.land .stick{left:5%;top:49%;bottom:auto;transform:translateY(-50%);width:clamp(210px,32vw,260px);height:clamp(210px,32vw,260px)}"
    ".stage.rot .ab,.stage.land .ab{right:4%;top:49%;bottom:auto;transform:translateY(-50%);width:clamp(220px,34vw,268px);height:clamp(220px,34vw,268px)}"
    ".stage.rot .ab .btn,.stage.land .ab .btn{width:clamp(102px,16vw,122px);height:clamp(102px,16vw,122px);font-size:40px}"
    ".stage.rot .sys,.stage.land .sys{bottom:12px}"
    ".hint{position:absolute;top:max(100px,calc(env(safe-area-inset-top) + 94px));left:12px;right:12px;background:#fff;border:1px solid #cbd5e1;border-radius:10px;padding:7px 10px;font-size:12px;line-height:1.5;color:#334155;text-align:center;pointer-events:none;box-shadow:0 2px 6px rgba(15,23,42,.05)}"
    ".hint b{color:#2563eb;display:none}"
    ".hint .h-land{display:none}"
    ".stage.rot .hint,.stage.land .hint{top:49%;left:50%;right:auto;transform:translate(-50%,-50%);width:136px;padding:9px 10px;text-align:left;font-size:12px;line-height:1.65}"
    ".stage.rot .hint b,.stage.land .hint b{display:block;text-align:center;margin-bottom:4px;font-size:13px}"
    ".stage.rot .hint .h-port,.stage.land .hint .h-port{display:none}"
    ".stage.rot .hint .h-land,.stage.land .hint .h-land{display:block}"
    ".preview{position:absolute;left:50%;top:150px;transform:translateX(-50%);width:min(62vw,248px);background:#fff;border:1.5px solid #cbd5e1;border-radius:10px;padding:6px;display:none;z-index:4;box-shadow:0 3px 10px rgba(15,23,42,.12)}"
    ".preview canvas{width:100%;display:block;border-radius:6px;background:#fff;image-rendering:pixelated}"
    ".wbg{display:none;position:fixed;inset:0;background:rgba(15,23,42,.55);z-index:20;overflow-y:auto;-webkit-overflow-scrolling:touch;padding:12px}"
    ".wbg,.wbg *{touch-action:pan-y;-webkit-user-select:text;user-select:text}"
    ".wcard{width:100%;max-width:400px;margin:0 auto;background:#fff;border:1px solid #cbd5e1;border-radius:14px;padding:14px;color:#1f2937;box-shadow:0 10px 28px rgba(15,23,42,.18)}"
    ".whdr{display:flex;justify-content:space-between;align-items:center;margin-bottom:10px}"
    ".whdr b{font-size:17px}.wcls{background:#f1f5f9;color:#334155;border:1px solid #cbd5e1;border-radius:8px;padding:6px 12px;font-size:14px}"
    ".wst{background:#eff6ff;color:#1d4ed8;border-radius:8px;padding:8px 10px;font-size:13px;margin-bottom:10px;word-break:break-all}"
    ".wcard label{display:block;font-size:13px;color:#475569;margin:8px 0 4px}"
    ".wcard input{width:100%;padding:10px;border-radius:8px;border:1px solid #cbd5e1;background:#f8fafc;color:#111;font-size:16px;-webkit-appearance:none}"
    ".wrow{display:flex;gap:8px;margin-top:10px}"
    ".wrow button{flex:1;padding:10px;border:0;border-radius:8px;font-size:15px;font-weight:600}"
    ".wpri{background:#2563eb;color:#fff}.wsec{background:#e2e8f0;color:#1e293b}"
    ".wlist{margin-top:10px;max-height:36vh;overflow-y:auto;border-top:1px solid #e2e8f0}"
    ".wap{display:flex;justify-content:space-between;align-items:center;gap:8px;padding:10px 6px;border-bottom:1px solid #f1f5f9;font-size:15px}"
    ".wap:active{background:#eff6ff}.wsig{color:#64748b;font-size:12px;white-space:nowrap}"
    ".stage.closed .topbar,.stage.closed .hint,.stage.closed .dpad,.stage.closed .stick,.stage.closed .ab,.stage.closed .sys{display:none!important}"
    ".closed-wrap{display:none;position:absolute;inset:0;padding:20px;align-items:center;justify-content:center;z-index:10}"
    ".stage.closed .closed-wrap{display:flex}"
    ".closed-card{width:100%;max-width:360px;background:#fff;border:1.5px solid #cbd5e1;border-radius:18px;padding:22px 20px;text-align:center;box-shadow:0 10px 28px rgba(15,23,42,.10)}"
    ".c-ico{width:54px;height:54px;margin:0 auto 12px;border-radius:50%;background:#fef2f2;border:2px solid #fca5a5;display:flex;align-items:center;justify-content:center;color:#dc2626}"
    ".c-ico svg{width:26px;height:26px}"
    ".c-pill{display:inline-block;padding:3px 12px;border-radius:12px;background:#fef2f2;border:1px solid #fecaca;color:#dc2626;font-size:12px;font-weight:700;margin-bottom:10px}"
    ".c-tit{font-size:20px;font-weight:700;color:#1e293b;margin:0 0 6px}"
    ".c-sub{font-size:13px;color:#64748b;margin:0 0 16px}"
    ".c-tip{background:#eff6ff;border:1px solid #bfdbfe;border-radius:12px;padding:11px 13px;text-align:left;font-size:12.5px;line-height:1.65;color:#1e40af;margin-bottom:16px}"
    ".c-tip b{display:block;color:#1d4ed8;margin-bottom:3px;font-size:13px}"
    ".c-btn{width:100%;height:44px;border:0;border-radius:12px;background:#2563eb;color:#fff;font-size:15px;font-weight:700;box-shadow:0 3px 8px rgba(37,99,235,.25)}"
    ".c-btn:active{background:#1d4ed8}"
    ".stage.rot .closed-card,.stage.land .closed-card{max-width:420px;padding:16px 18px}"
    ".stage.rot .c-ico,.stage.land .c-ico{width:44px;height:44px;margin-bottom:8px}"
    ".stage.rot .c-sub,.stage.land .c-sub{margin-bottom:10px}"
    ".stage.rot .c-tip,.stage.land .c-tip{padding:9px 12px;margin-bottom:12px}"
    "</style></head><body>"
    "<div class='stage' id='stage'>"
    "<div class='topbar'>"
    "<div class='tb-grp'>"
    "<div class='pill stop' id='stopBtn'>\xe5\x85\xb3\xe9\x97\xad</div>"
    "<div class='pill conn' id='connBtn'>\xe8\xbf\x9e\xe6\x8e\xa5\xe6\x89\x8b\xe6\x9f\x84</div>"
    "</div>"
    "<div class='tb-grp r'>"
    "<div class='pill on' id='sndBtn'>\xe9\x9f\xb3\xe6\x95\x88</div>"
    "<div class='pill' id='frameBtn'>\xe5\xae\x9e\xe6\x97\xb6\xe7\x94\xbb\xe9\x9d\xa2</div>"
    "<div class='pill' id='toggle'>\xe6\x91\x87\xe6\x9d\x86</div>"
    "<div class='pill' id='rotBtn'>\xe6\xa8\xaa\xe5\xb1\x8f</div>"
    "<div class='pill' id='wifiBtn'>\xe9\x85\x8d\xe7\xbd\x91</div>"
    "</div></div>"
    "<div class='hint'><b>按键说明</b>"
    "<div class='h-port'>A:确认 · B:返回 · SEL:回桌面 · STA:确认</div>"
    "<div class='h-land'>方向:移动/选单<br>A:确认/游戏A<br>B:返回/游戏B<br>SEL:回主桌面<br>STA:确认/开始</div></div>"
    "<div class='preview' id='preview'><canvas id='screen' width='400' height='300'></canvas></div>"
    "<div class='dpad' id='dpad'>"
    "<div class='empty'></div><div class='btn' data-b='6'>&#9650;</div><div class='empty'></div>"
    "<div class='btn' data-b='5'>&#9664;</div><div class='empty'></div><div class='btn' data-b='4'>&#9654;</div>"
    "<div class='empty'></div><div class='btn' data-b='7'>&#9660;</div><div class='empty'></div>"
    "</div>"
    "<div class='stick' id='stick'><div class='knob'></div></div>"
    "<div class='ab'><div class='btn a' data-b='0'>A</div><div class='btn b' data-b='1'>B</div></div>"
    "<div class='sys'>"
    "<div class='btn' data-b='2'>SELECT</div>"
    "<div class='btn' data-b='3'>START</div>"
    "</div>"
    "<div class='closed-wrap'><div class='closed-card'>"
    "<div class='c-ico'><svg viewBox='0 0 24 24' fill='none' stroke='currentColor' stroke-width='2.4' stroke-linecap='round'><path d='M12 3v8'/><path d='M6.3 6.3a8 8 0 1 0 11.4 0'/></svg></div>"
    "<div class='c-pill'>手柄已关闭</div>"
    "<div class='c-tit'>Wi-Fi 手柄服务已关闭</div>"
    "<div class='c-sub'>设备端手柄服务已停止，按键已隐藏</div>"
    "<div class='c-tip'><b>重新连接提示：</b>1. 请先在设备系统中重新开启「Wi-Fi 手柄」功能<br>2. 确认手机已连接设备热点或同一局域网<br>3. 点击下方按钮刷新页面重新连接</div>"
    "<button class='c-btn' id='reconnBtn' type='button'>重新连接 / 刷新页面</button>"
    "</div></div></div>"
    "<div class='wbg' id='wbg'><div class='wcard'>"
    "<div class='whdr'><b>Wi-Fi \xe9\x85\x8d\xe7\xbd\x91</b><button class='wcls' id='wcls' type='button'>\xe5\x85\xb3\xe9\x97\xad</button></div>"
    "<div class='wst' id='wst'>\xe8\xaf\xbb\xe5\x8f\x96\xe7\x8a\xb6\xe6\x80\x81\xe4\xb8\xad...</div>"
    "<form id='wf'><label>Wi-Fi \xe5\x90\x8d\xe7\xa7\xb0 (SSID)</label>"
    "<input id='wssid' maxlength='32' placeholder='\xe7\x82\xb9\xe5\x87\xbb\xe4\xb8\x8b\xe6\x96\xb9\xe7\xbd\x91\xe7\xbb\x9c\xe6\x88\x96\xe6\x89\x8b\xe5\x8a\xa8\xe8\xbe\x93\xe5\x85\xa5' required>"
    "<label>\xe5\xaf\x86\xe7\xa0\x81\xef\xbc\x88\xe5\xbc\x80\xe6\x94\xbe\xe7\xbd\x91\xe7\xbb\x9c\xe5\x8f\xaf\xe7\x95\x99\xe7\xa9\xba\xef\xbc\x89</label>"
    "<input id='wpass' type='password' maxlength='63' placeholder='\xe8\xaf\xb7\xe8\xbe\x93\xe5\x85\xa5\xe5\xaf\x86\xe7\xa0\x81'>"
    "<div class='wrow'><button class='wpri' type='submit'>\xe4\xbf\x9d\xe5\xad\x98\xe5\xb9\xb6\xe8\xbf\x9e\xe6\x8e\xa5</button>"
    "<button class='wsec' id='wscan' type='button'>\xe6\x89\xab\xe6\x8f\x8f\xe7\xbd\x91\xe7\xbb\x9c</button></div></form>"
    "<div class='wlist' id='wlist'></div></div></div>"
    "<script>"
    "let state=255,pressed={},stickMode=false,stickId=null,forceRot=false,sndOn=true,actx=null;"
    "let ws=null,wantConn=false,rcTm=null,hbTm=null,lastPong=0;"
    "const stage=document.getElementById('stage'),dpad=document.getElementById('dpad'),stick=document.getElementById('stick'),knob=stick.querySelector('.knob'),toggle=document.getElementById('toggle'),rotBtn=document.getElementById('rotBtn'),connBtn=document.getElementById('connBtn'),sndBtn=document.getElementById('sndBtn');"
    "const wbg=document.getElementById('wbg'),wst=document.getElementById('wst'),wlist=document.getElementById('wlist'),wssid=document.getElementById('wssid'),wpass=document.getElementById('wpass');"
    "function inModal(t){return t&&t.closest&&t.closest('#wbg');}"
    "['gesturestart','gesturechange','gestureend','dblclick'].forEach(ev=>document.addEventListener(ev,e=>{if(!inModal(e.target))e.preventDefault();},{passive:false}));"
    "document.addEventListener('touchstart',e=>{if(!inModal(e.target)&&e.touches.length>1)e.preventDefault();},{passive:false});"
    "document.addEventListener('touchmove',e=>{if(!inModal(e.target))e.preventDefault();},{passive:false});"
    "let lastTap=0;document.addEventListener('touchend',e=>{if(!inModal(e.target)){let now=Date.now();if(now-lastTap<350)e.preventDefault();lastTap=now;}},{passive:false});"
    "function applyLayout(){let nat=window.innerWidth>window.innerHeight;stage.classList.toggle('rot',forceRot&&!nat);stage.classList.toggle('land',nat&&!forceRot);rotBtn.classList.toggle('on',forceRot);rotBtn.textContent=forceRot?'\xe7\xab\x96\xe5\xb1\x8f':'\xe6\xa8\xaa\xe5\xb1\x8f';}"
    "try{forceRot=localStorage.getItem('wg_rot')==='1';}catch(e){}applyLayout();window.addEventListener('resize',applyLayout);"
    "rotBtn.addEventListener('pointerdown',e=>{e.preventDefault();vib();forceRot=!forceRot;try{localStorage.setItem('wg_rot',forceRot?'1':'0');}catch(err){}applyLayout();});"
    "function vib(){if(navigator.vibrate)navigator.vibrate(15)}"
    "function clickSnd(hi){if(!sndOn)return;try{if(!actx){const AC=window.AudioContext||window.webkitAudioContext;if(!AC)return;actx=new AC();}if(actx.state==='suspended')actx.resume();const t=actx.currentTime,o=actx.createOscillator(),g=actx.createGain();o.type='triangle';o.frequency.setValueAtTime(hi?980:720,t);o.frequency.exponentialRampToValueAtTime(hi?520:380,t+0.022);g.gain.setValueAtTime(0.18,t);g.gain.exponentialRampToValueAtTime(0.001,t+0.026);o.connect(g);g.connect(actx.destination);o.start(t);o.stop(t+0.028);}catch(e){}}"
    "function applySnd(){sndBtn.classList.toggle('on',sndOn);sndBtn.textContent=sndOn?'\xe9\x9f\xb3\xe6\x95\x88':'\xe9\x9d\x99\xe9\x9f\xb3';}"
    "try{let v=localStorage.getItem('wg_snd');if(v!==null)sndOn=(v==='1');}catch(e){}applySnd();"
    "sndBtn.addEventListener('pointerdown',e=>{e.preventDefault();vib();sndOn=!sndOn;try{localStorage.setItem('wg_snd',sndOn?'1':'0');}catch(err){}applySnd();if(sndOn)clickSnd(1);});"
    "let frameOn=false,frameTm=null;"
    "const frameBtn=document.getElementById('frameBtn'),preview=document.getElementById('preview'),screenCvs=document.getElementById('screen'),hintEl=document.querySelector('.hint');"
    "let frameCtx=null,frameImg=null;"
    "function drawFrame(buf){if(!frameCtx){frameCtx=screenCvs.getContext('2d');frameImg=frameCtx.createImageData(400,300);}const d=frameImg.data,W=400,H=300,S=75;for(let y=0;y<H;y++){const invY=H-1-y,ry=invY&3,iy=invY>>2;for(let x=0;x<W;x++){const idx=(x>>1)*S+iy,bit=7-((ry<<1)|(x&1)),w=((buf[idx]>>bit)&1)===1,o=(y*W+x)*4;d[o]=w?255:0;d[o+1]=w?255:0;d[o+2]=w?255:0;d[o+3]=255;}}frameCtx.putImageData(frameImg,0,0);}"
    "async function pollFrame(){if(!frameOn)return;try{const r=await fetch('frame',{cache:'no-store'});if(r.ok)drawFrame(new Uint8Array(await r.arrayBuffer()));}catch(e){}if(frameOn)frameTm=setTimeout(pollFrame,2000);}"
    "function setFrame(on){frameOn=on;preview.style.display=on?'block':'none';hintEl.style.display=on?'none':'';frameBtn.classList.toggle('on',on);frameBtn.textContent=on?'\xe7\x94\xbb\xe9\x9d\xa2\xe5\xbc\x80':'\xe5\xae\x9e\xe6\x97\xb6\xe7\x94\xbb\xe9\x9d\xa2';try{localStorage.setItem('wg_frame',on?'1':'0');}catch(e){}if(on){if(!frameTm)pollFrame();}else{if(frameTm){clearTimeout(frameTm);frameTm=null;}}}"
    "frameBtn.addEventListener('pointerdown',e=>{e.preventDefault();vib();setFrame(!frameOn);});"
    "try{if(localStorage.getItem('wg_frame')==='1')setFrame(true);}catch(e){}"
    "function setConnUI(cls,txt){connBtn.className='pill '+cls;connBtn.textContent=txt;}"
    "function stopHB(){if(hbTm){clearInterval(hbTm);hbTm=null;}if(rcTm){clearTimeout(rcTm);rcTm=null;}}"
    "function wsSendState(s){if(ws&&ws.readyState===1){try{ws.send(new Uint8Array([s]));return true;}catch(e){}}return false;}"
    "function openWS(){"
    "if(!wantConn)return;stopHB();setConnUI('ing','\xe8\xbf\x9e\xe6\x8e\xa5\xe4\xb8\xad...');"
    "try{let proto=location.protocol==='https:'?'wss://':'ws://';ws=new WebSocket(proto+location.host+'/pad/ws');ws.binaryType='arraybuffer';}catch(e){ws=null;if(wantConn)rcTm=setTimeout(openWS,1500);return;}"
    "ws.onopen=()=>{lastPong=Date.now();setConnUI('ok','\xe5\xb7\xb2\xe8\xbf\x9e\xe6\x8e\xa5\xc2\xb7\xe6\x96\xad\xe5\xbc\x80');wsSendState(state);"
    "hbTm=setInterval(()=>{if(!ws||ws.readyState!==1)return;if(Date.now()-lastPong>7000){try{ws.close();}catch(e){}return;}try{ws.send('P');}catch(e){}},3000);};"
    "ws.onmessage=()=>{lastPong=Date.now();};"
    "ws.onclose=()=>{stopHB();ws=null;if(wantConn){setConnUI('ing','\xe9\x87\x8d\xe8\xbf\x9e\xe4\xb8\xad...');rcTm=setTimeout(openWS,1200);}else{setConnUI('conn','\xe8\xbf\x9e\xe6\x8e\xa5\xe6\x89\x8b\xe6\x9f\x84');}};"
    "ws.onerror=()=>{try{if(ws)ws.close();}catch(e){}};}"
    "function closeWS(){wantConn=false;stopHB();pressed={};document.querySelectorAll('.btn').forEach(b=>b.classList.remove('down'));resetStick();state=255;if(ws){wsSendState(255);try{ws.close();}catch(e){}ws=null;}setConnUI('conn','\xe8\xbf\x9e\xe6\x8e\xa5\xe6\x89\x8b\xe6\x9f\x84');}"
    "connBtn.addEventListener('pointerdown',e=>{e.preventDefault();vib();if(wantConn)closeWS();else{wantConn=true;openWS();}});"
    "function send(){let s=255;for(const id in pressed)s&=~(1<<(+id));if(s!==state){state=s;if(wantConn){wsSendState(state);}}}"
    "document.querySelectorAll('.btn[data-b]').forEach(b=>{const id=b.dataset.b;"
    "b.addEventListener('pointerdown',e=>{e.preventDefault();vib();clickSnd(id==='0'||id==='1');pressed[id]=1;b.classList.add('down');send();});"
    "b.addEventListener('pointerup',e=>{e.preventDefault();delete pressed[id];b.classList.remove('down');send();});"
    "b.addEventListener('pointercancel',e=>{delete pressed[id];b.classList.remove('down');send();});});"
    "toggle.addEventListener('pointerdown',e=>{e.preventDefault();vib();stickMode=!stickMode;dpad.style.display=stickMode?'none':'grid';stick.style.display=stickMode?'block':'none';toggle.classList.toggle('on',stickMode);toggle.textContent=stickMode?'\xe5\x8d\x81\xe5\xad\x97':'\xe6\x91\x87\xe6\x9d\x86';['4','5','6','7'].forEach(k=>delete pressed[k]);resetStick();send();});"
    "function resetStick(){stickId=null;stick.classList.remove('down');knob.style.left='50%';knob.style.top='50%';}"
    "function stickBits(e){let r=stick.getBoundingClientRect(),cx=r.left+r.width/2,cy=r.top+r.height/2,rad=r.width/2;let sx=(e.clientX-cx)/rad,sy=(e.clientY-cy)/rad;let rot=stage.classList.contains('rot');let dx=rot?sy:sx,dy=rot?-sx:sy;let len=Math.hypot(dx,dy);if(len>1){dx/=len;dy/=len;len=1}knob.style.left=(50+dx*32)+'%';knob.style.top=(50+dy*32)+'%';['4','5','6','7'].forEach(k=>delete pressed[k]);if(len>.28){if(dx>.4)pressed['4']=4;else if(dx<-.4)pressed['5']=5;if(dy>.4)pressed['7']=7;else if(dy<-.4)pressed['6']=6}stick.classList.toggle('down',len>.28);send();}"
    "stick.addEventListener('pointerdown',e=>{e.preventDefault();vib();clickSnd(0);stick.setPointerCapture(e.pointerId);stickId=e.pointerId;stickBits(e);});"
    "stick.addEventListener('pointermove',e=>{e.preventDefault();if(stickId===e.pointerId)stickBits(e);});"
    "stick.addEventListener('pointerup',e=>{e.preventDefault();if(stickId===e.pointerId){resetStick();['4','5','6','7'].forEach(k=>delete pressed[k]);send();}});"
    "stick.addEventListener('pointercancel',e=>{if(stickId===e.pointerId){resetStick();['4','5','6','7'].forEach(k=>delete pressed[k]);send();}});"
    "window.addEventListener('blur',()=>{pressed={};document.querySelectorAll('.btn').forEach(b=>b.classList.remove('down'));resetStick();send();});"
    "let wtm=null;"
    "async function wupd(){try{let r=await fetch('wifi_status',{cache:'no-store'});let d=await r.json();wst.textContent=d.connected?('\xe5\xb7\xb2\xe8\xbf\x9e\xe6\x8e\xa5: '+d.ssid+' ('+d.ip+')'):(d.connecting?('\xe6\xad\xa3\xe5\x9c\xa8\xe8\xbf\x9e\xe6\x8e\xa5 '+d.ssid+' ...'):('\xe5\xbd\x93\xe5\x89\x8d\xe7\x8a\xb6\xe6\x80\x81: '+d.status));}catch(e){}}"
    "async function wdoScan(){wlist.textContent='\xe6\x89\xab\xe6\x8f\x8f\xe4\xb8\xad...';try{await fetch('wifi_scan?start=1',{cache:'no-store'});for(let i=0;i<12;i++){await new Promise(r=>setTimeout(r,500));let r=await fetch('wifi_scan',{cache:'no-store'});let d=await r.json();if(d.done){wlist.innerHTML='';if(!d.aps.length){wlist.textContent='\xe6\x9c\xaa\xe6\x89\xab\xe6\x8f\x8f\xe5\x88\xb0\xe7\xbd\x91\xe7\xbb\x9c';return;}d.aps.forEach(a=>{let el=document.createElement('div');el.className='wap';el.innerHTML='<span></span><span class=wsig></span>';el.children[0].textContent=a.ssid;el.children[1].textContent=(a.enc?'\xf0\x9f\x94\x92 ':'')+a.rssi+'dBm';el.onclick=()=>{wssid.value=a.ssid;wpass.focus();};wlist.appendChild(el);});return;}}wlist.textContent='\xe6\x89\xab\xe6\x8f\x8f\xe8\xb6\x85\xe6\x97\xb6\xef\xbc\x8c\xe8\xaf\xb7\xe9\x87\x8d\xe8\xaf\x95';}catch(e){wlist.textContent='\xe6\x89\xab\xe6\x8f\x8f\xe5\xa4\xb1\xe8\xb4\xa5';}}"
    "document.getElementById('wifiBtn').addEventListener('pointerdown',e=>{e.preventDefault();vib();wbg.style.display='block';wupd();wdoScan();if(!wtm)wtm=setInterval(wupd,2000);});"
    "document.getElementById('wcls').onclick=()=>{wbg.style.display='none';if(wtm){clearInterval(wtm);wtm=null;}};"
    "document.getElementById('wscan').onclick=wdoScan;"
    "document.getElementById('wf').onsubmit=async e=>{e.preventDefault();wst.textContent='\xe5\xb7\xb2\xe6\x8f\x90\xe4\xba\xa4\xef\xbc\x8c\xe6\xad\xa3\xe5\x9c\xa8\xe8\xbf\x9e\xe6\x8e\xa5...';try{let body='ssid='+encodeURIComponent(wssid.value)+'&pass='+encodeURIComponent(wpass.value);let r=await fetch('wifi_connect',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body});let d=await r.json();if(!d.ok)wst.textContent='\xe6\x8f\x90\xe4\xba\xa4\xe5\xa4\xb1\xe8\xb4\xa5';}catch(err){}};"
    "document.getElementById('stopBtn').addEventListener('pointerdown',async e=>{e.preventDefault();vib();if(!confirm('\xe7\xa1\xae\xe5\xae\x9a\xe5\x85\xb3\xe9\x97\xad\xe8\xae\xbe\xe5\xa4\x87\xe4\xb8\x8a\xe7\x9a\x84 WiFi \xe6\x89\x8b\xe6\x9f\x84\xe6\x9c\x8d\xe5\x8a\xa1\xe5\x90\x97\xef\xbc\x9f'))return;closeWS();setConnUI('ing','\xe6\xad\xa3\xe5\x9c\xa8\xe5\x85\xb3\xe9\x97\xad...');try{await fetch('stop',{method:'POST',cache:'no-store'});}catch(err){}wbg.style.display='none';if(wtm){clearInterval(wtm);wtm=null;}stage.classList.add('closed');});"
    "document.getElementById('reconnBtn').addEventListener('click',()=>{vib();location.reload();});"
    "</script></body></html>";

static esp_err_t web_gamepad_index_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, s_index_html, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t web_gamepad_joypad_handler(httpd_req_t *req)
{
    wifi_manager_note_net_activity();
    /* 读取 query 参数 state (0..255, 低电平有效 joypad 掩码) */
    char qs[64] = {0};
    if (httpd_req_get_url_query_str(req, qs, sizeof(qs)) == ESP_OK) {
        char val[8] = {0};
        if (httpd_query_key_value(qs, "state", val, sizeof(val)) == ESP_OK) {
            int s = atoi(val);
            if (s >= 0 && s <= 255) {
                s_joypad_state = (uint8_t)s;
                client_activity(esp_timer_get_time());
            }
        }
    }
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_sendstr(req, "ok");
    return ESP_OK;
}

#if CONFIG_HTTPD_WS_SUPPORT
static esp_err_t web_gamepad_ws_handler(httpd_req_t *req)
{
    wifi_manager_note_net_activity();
    if (req->method == HTTP_GET) {
        client_activity(esp_timer_get_time());
        ESP_LOGI(TAG, "WS 手柄客户端已连接");
        return ESP_OK;
    }

    httpd_ws_frame_t pkt;
    memset(&pkt, 0, sizeof(pkt));
    esp_err_t ret = httpd_ws_recv_frame(req, &pkt, 0);
    if (ret != ESP_OK) {
        s_joypad_state = 0xFF;
        client_activity(0);
        return ret;
    }

    uint8_t buf[16] = {0};
    if (pkt.len > 0) {
        if (pkt.len < sizeof(buf)) {
            pkt.payload = buf;
            ret = httpd_ws_recv_frame(req, &pkt, pkt.len);
            if (ret != ESP_OK) {
                s_joypad_state = 0xFF;
                return ret;
            }
            buf[pkt.len] = '\0';
        } else {
            uint8_t *tmp = (uint8_t *)malloc(pkt.len + 1);
            if (!tmp) return ESP_ERR_NO_MEM;
            pkt.payload = tmp;
            ret = httpd_ws_recv_frame(req, &pkt, pkt.len);
            free(tmp);
            if (ret != ESP_OK) {
                s_joypad_state = 0xFF;
                return ret;
            }
            return ESP_OK;
        }
    }

    if (pkt.type == HTTPD_WS_TYPE_BINARY && pkt.len >= 1) {
        s_joypad_state = buf[0];
        client_activity(esp_timer_get_time());
    } else if (pkt.type == HTTPD_WS_TYPE_TEXT && pkt.len >= 1) {
        client_activity(esp_timer_get_time());
        if (buf[0] == 'P') {
            httpd_ws_frame_t pong = {
                .final = true,
                .fragmented = false,
                .type = HTTPD_WS_TYPE_TEXT,
                .payload = (uint8_t *)"P",
                .len = 1,
            };
            return httpd_ws_send_frame(req, &pong);
        }
        int s = atoi((const char *)buf);
        if (s >= 0 && s <= 255) {
            s_joypad_state = (uint8_t)s;
        }
    } else if (pkt.type == HTTPD_WS_TYPE_PING) {
        client_activity(esp_timer_get_time());
        httpd_ws_frame_t pong = {
            .final = true,
            .fragmented = false,
            .type = HTTPD_WS_TYPE_PONG,
            .payload = pkt.len ? buf : NULL,
            .len = pkt.len,
        };
        return httpd_ws_send_frame(req, &pong);
    } else if (pkt.type == HTTPD_WS_TYPE_CLOSE) {
        s_joypad_state = 0xFF;
        client_activity(0);
        ESP_LOGI(TAG, "WS 手柄客户端已断开");
    }
    return ESP_OK;
}
#endif

static esp_err_t web_gamepad_battery_handler(httpd_req_t *req)
{
    board_battery_status_t status = {0};
    esp_err_t ret = board_battery_read_cached(&status);

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    char response[80] = {0};
    if (ret != ESP_OK) {
        snprintf(response, sizeof(response), "{\"ok\":false}");
        return httpd_resp_send(req, response, HTTPD_RESP_USE_STRLEN);
    }
    snprintf(response, sizeof(response), "{\"ok\":true,\"mv\":%" PRIu32 ",\"percent\":%u}",
             status.voltage_mv, status.percent);
    return httpd_resp_send(req, response, HTTPD_RESP_USE_STRLEN);
}

/* 实时画面预览: 把墨水屏 1bpp 帧缓冲原样送出 (400x300, 2列x4行/字节),
 * 由网页 JS 解成 canvas。仅在网页打开预览时轮询, 默认不请求、不占带宽。 */
#define WG_FB_BYTES ((ST7305_WIDTH / 4) * (ST7305_HEIGHT / 2))
static esp_err_t web_gamepad_frame_handler(httpd_req_t *req)
{
    wifi_manager_note_net_activity();
    st7305_handle_t *lcd = board_shim_get_lcd();
    if (!lcd || !lcd->fb) {
        return web_core_send_err(req, "503 Service Unavailable", "no display framebuffer");
    }
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, (const char *)lcd->fb, WG_FB_BYTES);
}

static esp_err_t web_gamepad_wifi_status_handler(httpd_req_t *req)
{
    char ssid[36] = "", ip[24] = "";
    char esc_ssid[72] = "", esc_st[96] = "";
    bool conn = wifi_manager_is_connected();
    bool ing = wifi_manager_is_connecting();
    if (conn) {
        wifi_manager_get_ssid(ssid, sizeof(ssid));
        wifi_manager_get_ip(ip, sizeof(ip));
    } else if (s_wifi_target_ssid[0]) {
        snprintf(ssid, sizeof(ssid), "%s", s_wifi_target_ssid);
    }
    wg_json_escape(ssid, esc_ssid, sizeof(esc_ssid));
    wg_json_escape(wifi_manager_get_status(), esc_st, sizeof(esc_st));
    char json[256];
    snprintf(json, sizeof(json),
             "{\"connected\":%s,\"connecting\":%s,\"ssid\":\"%s\",\"ip\":\"%s\",\"status\":\"%s\"}",
             conn ? "true" : "false", ing ? "true" : "false", esc_ssid, ip, esc_st);
    return web_core_send_json(req, json);
}

static esp_err_t web_gamepad_wifi_scan_handler(httpd_req_t *req)
{
    char q[32] = "";
    if (httpd_req_get_url_query_str(req, q, sizeof(q)) == ESP_OK && strstr(q, "start=1")) {
        wifi_manager_scan_start();
        return web_core_send_json(req, "{\"done\":false,\"aps\":[]}");
    }
    if (!wifi_manager_is_scan_done()) {
        return web_core_send_json(req, "{\"done\":false,\"aps\":[]}");
    }
    int n = wifi_manager_get_scan_count();
    const wifi_ap_record_t *recs = wifi_manager_get_scan_records();
    char *buf = (char *)malloc(2048);
    if (!buf) return web_core_send_err(req, "500 Internal Server Error", "oom");
    size_t pos = (size_t)snprintf(buf, 2048, "{\"done\":true,\"aps\":[");
    int emitted = 0;
    for (int i = 0; i < n && recs && emitted < 16 && pos + 96 < 2048; i++) {
        const char *raw = (const char *)recs[i].ssid;
        if (!raw[0]) continue;
        char esc[72];
        wg_json_escape(raw, esc, sizeof(esc));
        pos += (size_t)snprintf(buf + pos, 2048 - pos, "%s{\"ssid\":\"%s\",\"rssi\":%d,\"enc\":%d}",
                                emitted ? "," : "", esc, (int)recs[i].rssi,
                                recs[i].authmode == WIFI_AUTH_OPEN ? 0 : 1);
        emitted++;
    }
    snprintf(buf + pos, 2048 - pos, "]}");
    esp_err_t err = web_core_send_json(req, buf);
    free(buf);
    return err;
}

static esp_err_t web_gamepad_wifi_connect_handler(httpd_req_t *req)
{
    char body[256];
    int len = req->content_len;
    if (len <= 0 || len >= (int)sizeof(body)) {
        return web_core_send_err(req, "400 Bad Request", "body");
    }
    int got = httpd_req_recv(req, body, (size_t)len);
    if (got <= 0) return web_core_send_err(req, "400 Bad Request", "recv");
    body[got] = '\0';

    char ssid[33] = "", pass[65] = "";
    char *p = body;
    while (p && *p) {
        char *amp = strchr(p, '&');
        size_t seg_len = amp ? (size_t)(amp - p) : strlen(p);
        char *eq = (char *)memchr(p, '=', seg_len);
        if (eq) {
            size_t klen = (size_t)(eq - p);
            const char *val = eq + 1;
            size_t vlen = seg_len - klen - 1;
            if (klen == 4 && memcmp(p, "ssid", 4) == 0) wg_url_decode(val, vlen, ssid, sizeof(ssid));
            else if (klen == 4 && memcmp(p, "pass", 4) == 0) wg_url_decode(val, vlen, pass, sizeof(pass));
        }
        p = amp ? amp + 1 : NULL;
    }
    if (!ssid[0]) return web_core_send_err(req, "400 Bad Request", "ssid");

    snprintf(s_wifi_target_ssid, sizeof(s_wifi_target_ssid), "%s", ssid);
    wifi_manager_set_want_on(true);
    bool ok = wifi_manager_connect(ssid, pass);
    ESP_LOGI(TAG, "手柄页配网提交: ssid=%s ok=%d", ssid, ok);
    return web_core_send_json(req, ok ? "{\"ok\":true}" : "{\"ok\":false,\"err\":\"connect\"}");
}

static void wg_async_stop_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(150));
    web_gamepad_stop();
    vTaskDelete(NULL);
}

static esp_err_t web_gamepad_stop_handler(httpd_req_t *req)
{
    ESP_LOGI(TAG, "收到网页端关闭手柄请求，150ms 后停止服务");
    esp_err_t err = web_core_send_json(req, "{\"ok\":true}");
    xTaskCreate(wg_async_stop_task, "wg_stop", 3072, NULL, 2, NULL);
    return err;
}

/* ---------- 向 web_core 注册本应用的页面与接口 ----------
 * URI 写**相对路径**，由 web_core 拼成 /pad/...（不依赖前缀通配，见 web_core.h）。
 * is_default=true：访问 http://8.8.8.8/ 会被 302 到 /pad/，captive 门户照旧弹网页。 */
static const httpd_uri_t s_pad_uris[] = {
    { .uri = "/",             .method = HTTP_GET,  .handler = web_gamepad_index_handler,        .user_ctx = NULL },
#if CONFIG_HTTPD_WS_SUPPORT
    { .uri = "/ws",           .method = HTTP_GET,  .handler = web_gamepad_ws_handler,           .user_ctx = NULL, .is_websocket = true, .handle_ws_control_frames = true },
#endif
    { .uri = "/joypad",       .method = HTTP_POST, .handler = web_gamepad_joypad_handler,       .user_ctx = NULL },
    { .uri = "/battery",      .method = HTTP_GET,  .handler = web_gamepad_battery_handler,      .user_ctx = NULL },
    { .uri = "/frame",        .method = HTTP_GET,  .handler = web_gamepad_frame_handler,        .user_ctx = NULL },
    { .uri = "/wifi_status",  .method = HTTP_GET,  .handler = web_gamepad_wifi_status_handler,  .user_ctx = NULL },
    { .uri = "/wifi_scan",    .method = HTTP_GET,  .handler = web_gamepad_wifi_scan_handler,    .user_ctx = NULL },
    { .uri = "/wifi_connect", .method = HTTP_POST, .handler = web_gamepad_wifi_connect_handler, .user_ctx = NULL },
    { .uri = "/stop",         .method = HTTP_POST, .handler = web_gamepad_stop_handler,         .user_ctx = NULL },
};
static const web_app_t s_pad_app = {
    .name       = "pad",
    .prefix     = "/pad",
    .uris       = s_pad_uris,
    .n_uris     = sizeof(s_pad_uris) / sizeof(s_pad_uris[0]),
    .need_auth  = false,   /* 手柄页保持"连上就能玩"，不加 PIN（与原体验一致） */
    .is_default = true,
};

/* 网页服务模式 (NVS "web_svc_mode"): 0=AP直连(自建热点) 1=局域网(WiFi共享).
 * 默认 1 (联网/局域网), 用户不需手动切; 仅当显式设 0 才走 AP. */
int web_gamepad_svc_mode(void) {
    int m = 1;   /* 默认联网模式 (局域网共享) */
    nvs_handle_t h;
    if (svc_nvs_open("web_svc", NVS_READONLY, &h) == ESP_OK) {
        int32_t v = 0;
        if (svc_nvs_get_i32(h, "mode", &v) == ESP_OK && v == 0) m = 0;
        svc_nvs_close(h);
    }
    return m;
}
void web_gamepad_svc_mode_set(int lan) {
    nvs_handle_t h;
    if (svc_nvs_open("web_svc", NVS_READWRITE, &h) == ESP_OK) {
        svc_nvs_set_i32(h, "mode", lan ? 1 : 0);
        svc_nvs_commit(h);
        svc_nvs_close(h);
    }
}

static esp_err_t web_gamepad_init_nvs(void)
{
    esp_err_t ret = svc_nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_RETURN_ON_ERROR(svc_nvs_flash_erase(), TAG, "erase nvs failed");
        ret = svc_nvs_flash_init();
    }
    return ret;
}

static esp_err_t begin_ap(void);

esp_err_t web_gamepad_start(void)
{
    if (web_gamepad_is_running()) return ESP_OK;

    ESP_RETURN_ON_ERROR(web_gamepad_init_nvs(), TAG, "init nvs failed");

    /* ① 局域网模式：复用 wifi_manager 已连接的 STA，不碰射频 */
    const int mode = web_gamepad_svc_mode();
    if (mode == 1 && wifi_manager_is_connected()) {
        char ip[20] = "-";
        wifi_manager_get_ip(ip, sizeof(ip));
        ESP_RETURN_ON_ERROR(board_battery_init(), TAG, "init battery monitor failed");
        ESP_RETURN_ON_ERROR(web_core_start(0), TAG, "web_core start failed");
        ESP_RETURN_ON_ERROR(web_core_register(&s_pad_app), TAG, "register pad failed");
        s_joypad_state = 0xFF;
        set_running_mode(mode);
        wifi_manager_low_latency_begin();
        ESP_LOGI(TAG, "网页手柄[局域网模式] http://%s/pad/ (同网设备访问)", ip);
        return ESP_OK;
    }
    if (mode == 1) {
        ESP_LOGI(TAG, "STA 未连接: 网页手柄回退 AP 直连模式");
    }

    /* ② AP 直连：热点交给 wifi_manager（内部 APSTA，不会踢掉已连接的 STA） */
    ESP_RETURN_ON_ERROR(wifi_manager_ap_start(WEB_GAMEPAD_AP_SSID, WEB_GAMEPAD_AP_PASSWORD,
                                              WEB_GAMEPAD_AP_CHANNEL, WEB_GAMEPAD_AP_MAX_CONN,
                                              true), TAG, "ap start failed");
    ESP_RETURN_ON_ERROR(board_battery_init(), TAG, "init battery monitor failed");

    esp_err_t e = web_core_start(0);            /* 0 = 默认端口 80 */
    if (e != ESP_OK) { return e; }
    e = web_core_register(&s_pad_app);
    if (e != ESP_OK) { web_core_stop(); return e; }

    s_joypad_state = 0xFF;
    client_activity(0);
    set_running_mode(mode);
    wifi_manager_low_latency_begin();
    ESP_LOGI(TAG, "网页手柄已就绪: 热点 '%s'（无密码），连上后浏览器打开 http://8.8.8.8/pad/",
             WEB_GAMEPAD_AP_SSID);
    return ESP_OK;
}

void web_gamepad_stop(void)
{
    if (!web_gamepad_is_running()) return;
    const int mode = web_gamepad_status().mode;
    set_running_mode(-1);
    s_joypad_state = 0xFF;
    client_activity(0);
    wifi_manager_low_latency_end();
    /* 只注销自己、只减自己的引用 —— 别人还在用同一个 server 时不会被关掉 */
    web_core_unregister(&s_pad_app);
    web_core_stop();
    /* 仅 AP 直连模式才关热点（局域网模式下射频归 wifi_manager 的 STA，动不得） */
    if (mode == 0) wifi_manager_ap_stop();
    ESP_LOGI(TAG, "网页手柄已停止");
}

web_gamepad_status_t web_gamepad_status(void)
{
    portENTER_CRITICAL(&s_status_mux);
    int mode = s_running_mode;
    int64_t last = s_client_last_us;
    portEXIT_CRITICAL(&s_status_mux);
    return (web_gamepad_status_t){ .mode = mode,
        .connected = connection_status_web_active(mode >= 0, last, esp_timer_get_time()) };
}
bool web_gamepad_is_running(void) { return web_gamepad_status().mode >= 0; }
bool web_gamepad_is_connected(void) { return web_gamepad_status().connected; }

uint8_t web_gamepad_get_joypad_state(void)
{
    return s_joypad_state;
}
