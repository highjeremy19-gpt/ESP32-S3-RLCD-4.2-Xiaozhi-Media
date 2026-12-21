# components/apps — L4 应用层 (V1.2 从 os/pages 拆出)
# 目录约定:
#   pages/        每个应用页一个 .c (私有 static state), 含 am_* 应用中心子模块
#   apps_registry.c 内置应用装配 (页面注册 + 内置应用表)
#   include/apps.h  对外唯一入口 apps_register_all()
#
# 分层铁律: apps 只依赖 os 内核契约与 ui_common; 绝不反向被 os 依赖.
# 新增应用页: ①此处 SRCS 加一行 ②apps_registry.c 加一行 register ③应用表加一条.
# 网页页面源码 .html 在配置阶段自动压成 .html.gz（固件里按 gzip 嵌入；不把二进制提交进仓库）
find_package(Python3 COMPONENTS Interpreter REQUIRED)
function(pack_web_gz html_rel gz_rel)
  set(_h "${CMAKE_CURRENT_LIST_DIR}/${html_rel}")
  set(_g "${CMAKE_CURRENT_LIST_DIR}/${gz_rel}")
  set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_h}")
  execute_process(COMMAND "${Python3_EXECUTABLE}" -c "import gzip,sys; data=open(sys.argv[1],'rb').read(); out=gzip.GzipFile(sys.argv[2],'wb',compresslevel=9,mtime=0); out.write(data); out.close()" "${_h}" "${_g}" RESULT_VARIABLE _rc)
  if(NOT _rc EQUAL 0)
    message(FATAL_ERROR "生成 ${gz_rel} 失败")
  endif()
endfunction()
pack_web_gz("memo_web/memo_web.html" "memo_web/memo_web.html.gz")
pack_web_gz("wifi_web/wifi_web.html" "wifi_web/wifi_web.html.gz")

idf_component_register(
    LDFRAGMENTS "linker.lf"   # ⚠ 关键: linker.lf 不会自动发现, 不在此登记则「静默失效」
    SRCS
        "apps_registry.c"
        "theme/r_carousel.c"
        "theme/r_grid.c"
        "applock/applock.c"
        "pages/am_app_core.c"      # 2026-11-03: 统一应用管理核心(发现/身份/状态/动作 唯一来源)
        "pages/am_core_logic.c"    # 2026-11-03: 核心的纯逻辑部分(可宿主机单测, tests/app_core)
        "pages/lua_exit_policy.c"  # 2026-11-23: Lua 退出收尾判据(纯逻辑, 同上可单测)
        "pages/am_asset.c"
        "pages/am_asset_multi.c"   # 2026-10-31: 资源包多文件直接下载(替代 zip 解包)
        "pages/am_lpk.c"           # 2026-11-01: type=lpk 单文件资源包(下载即完成, 不解压)
        "pages/am_lpkg.c"          # 2026-11-01: 第三方 LPK 应用安装器(manifest/统一目录/注册表)
        "pages/am_manifest.c"      # 清单解析 + 路径守卫 (纯 C, 可主机单测)
        "pages/am_lua.c"
        "pages/am_store.c"
        "pages/am_store_json.c"
        "pages/am_store_state.c"   # 2026-11-01: 商店条目状态/版本比较 (纯 C, 可主机单测)
        "pages/am_store_net.c"
        "os_sources.c"
        "pages/page_app_manager.c"
        "pages/page_book.c"
        "pages/page_engine.c"
        "pages/page_fav.c"
        "pages/page_gamepad.c"
        "pages/page_games.c"
        "pages/page_lua.c"
        # ↓ Lua 桥模块 (2026-10-02 从 page_lua.c 拆出; 加新 API 去对应模块, 不要往 page_lua.c 堆)
        "lua_bridge/lua_bridge.c"
        "lua_bridge/lua_sandbox.c"
        "lua_bridge/lua_path_guard.c"
        "lua_bridge/lua_quota.c"
        "lua_bridge/luat_lib_consts.c"
        "lua_bridge/luat_lib_gfx.c"
        "lua_bridge/luat_lib_input.c"
        "lua_bridge/luat_lib_sys.c"
        "lua_bridge/luat_lib_fs.c"
        "lua_bridge/luat_lib_store.c"
        "lua_bridge/luat_lib_net.c"
        "lua_bridge/luat_lib_json.c"
        "lua_bridge/luat_lib_wifi.c"
        "lua_bridge/luat_lib_hid.c"
        "lua_bridge/luat_lib_kbd.c"
        "lua_bridge/luat_lib_img.c"
        "lua_bridge/luat_lib_pkg.c"
        "lua_bridge/luat_lib_gps.c"
        "lua_bridge/luat_lib_espnow.c"
        "lua_bridge/luat_lib_wiki.c"
        "lua_bridge/luat_lib_util.c"
        "lua_bridge/luat_lib_rec.c"
        "lua_bridge/luat_lib_haptic.c"   # 2026-11-24: app.haptic 触觉效果库
        "pages/page_main.c"
        "pages/page_modtool.c"
        "pages/page_mp3.c"
        "pages/page_radio.c"
        "pages/music_metadata.c"
        "pages/alarm_memo_store.c"
        "pages/page_alarm.c"
        "pages/page_memo.c"
        "memo_web/memo_web.c"   # 手机网页写备忘录：备忘录页面进入时启动 /memo/
        "todo_web/todo_web.c"   # moink /api/todo 兼容层：APK 日历同步落点
        "wifi_web/wifi_web.c"   # 网络设置页 /wifi/：选热点或路由器模式、连 Wi-Fi
        "pages/page_pomodoro.c"
        "pages/page_weather_clock.cpp"
        "pages/home_desktop.cpp"
        "pages/weather_clock/home_fonts.cpp"
        "pages/weather_clock/weather_core.cpp"
        "pages/weather_clock/weather_view.cpp"
        "pages/weather_clock/weather_wallpaper_view.cpp"
        "pages/weather_clock/xiaozhi_core.cpp"
        "pages/weather_clock/xiaozhi_voice.cpp"
        "pages/weather_clock/xiaozhi_service.cpp"
        "pages/weather_clock/vendor/calendar_lunar.cpp"
        "pages/page_select_game.c"
        "pages/page_settings.c"
        "pages/page_storage.c"
        "pages/page_wallpaper.c"
        "pages/page_wifiprobe.c"
    INCLUDE_DIRS "include" "pages" "lua_bridge" "memo_web" "todo_web" "wifi_web"
    EMBED_FILES
        "memo_web/memo_web.html.gz"
        "wifi_web/wifi_web.html.gz"
        "pages/weather_clock/sounds/hourly_chime.wav"
        "pages/weather_clock/sounds/chime_1.wav"
        "pages/weather_clock/sounds/chime_2.wav"
        "pages/weather_clock/sounds/chime_3.wav"
        "pages/weather_clock/sounds/alarm_classic_bell.wav"
        "pages/weather_clock/sounds/alarm_morning_piano.wav"
        "pages/weather_clock/sounds/alarm_music_box.wav"
        "pages/weather_clock/sounds/alarm_morning_bird.wav"
        "pages/weather_clock/sounds/alarm_nokia_tune.wav"
        "pages/weather_clock/sounds/popup.pcm"
    # ★ 2026-10-13: md_emu 默认停用(省 715KB), 恢复见 os.h 的 LINTOS_ENABLE_MD
    # ★ 2026-11-28: sms_emu / lavax / sdlpal_port 裁剪释放 Flash/RAM
    PRIV_REQUIRES apppack board_shim book_reader espnow favorites gam4980 gb_emu gbc_emu gps hw_cfg lpk miniz nes_emu svc_rtc usbh_msc vid_tune virtual_keys vpet wallpapers web_core web_files web_gamepad wiki power_mgr power_status osutil
    REQUIRES
        os radio freertos netscan st7305 ui_common input touch_panel audio_player tone_player vibrator haptic engine_manager usb_hid wifi_manager fonts kbd_lib sd_scan board_battery esp_netif lwip spi_flash nvs_flash svc_cfg svc_nvs esp_system bt_ctl esp_http_client spiffs esp_timer wifi_manager lua mbedtls net_client svc_time tcp_transport esp_audio_codec esp-sr esp_pm esp_wifi esp_app_format
    )

# os_app_t has a C ABI field named `requires` (a C++20 keyword).
# Keep the native adapter on C++17 without changing the system's public ABI.
set_source_files_properties("pages/page_weather_clock.cpp" "pages/home_desktop.cpp" "pages/weather_clock/xiaozhi_voice.cpp" "pages/weather_clock/xiaozhi_service.cpp" PROPERTIES COMPILE_OPTIONS "-std=gnu++17;-Wno-c++20-compat")
target_compile_options(${COMPONENT_LIB} PRIVATE
    # ★ 2026-10-02 版本管理整合: 撤掉下面两条屏蔽 —— 它们曾让"定义了从未被调用"的静态函数长期不报警
    #   (全仓实测 25+ 个)。本项目自研代码要保持这层闸门; 第三方引擎目录另论。
    -Wno-error=format-truncation
)

# ============ 测试渠道源 (2026-11-08 linit) ============
# 需求: 新增应用先发「测试渠道」自测, 测过了再转正; 只有测试版固件连得上测试渠道。
# 做法: URL **只从环境变量读**, 源码/sdkconfig 里都不出现 (仓库是公开的, 不能带出去)。
#   LINTOS_TEST_SRC="https://bbk.linit.cn/p/<token>" idf.py build   → 测试固件
#   不给环境变量                                                    → 正式固件(二进制里没这个 URL)
# ⚠ 环境变量变化不会自动触发重编: 换源/去掉源都要先 `idf.py reconfigure`。
#   tools/store_channel.py build-fw 已经帮你处理了这一步。
if(DEFINED ENV{LINTOS_TEST_SRC} AND NOT "$ENV{LINTOS_TEST_SRC}" STREQUAL "")
    target_compile_definitions(${COMPONENT_LIB} PRIVATE
        LINTOS_TEST_SRC="$ENV{LINTOS_TEST_SRC}")
    message(STATUS "[apps] ★ 测试固件: 测试渠道源 = $ENV{LINTOS_TEST_SRC}")
else()
    message(STATUS "[apps] 正式固件: 无测试渠道源")
endif()
