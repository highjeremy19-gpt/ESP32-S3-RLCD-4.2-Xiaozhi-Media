# 源码与构建边界

当前目录包含两个 ESP-IDF 组件，不包含顶层工程、启动入口、完整板级驱动或资源分区，无法单独执行 `idf.py build` 生成固件。原工程 README 使用 ESP-IDF 6.0.3；本批模块没有在其他版本上重新验证。

## 已纳入模块

`components/services/radio/` 包含频道目录、播放状态、HTTP/HTTPS 传输、ICY 元数据、MP3/AAC 解码衔接、HLS 处理和网页管理。`radio_web.html.gz` 是原组件引用的嵌入资源，和 HTML 源文件一起保留。

`components/services/audio_focus/` 包含音频使用权协调状态与会话令牌，不包含 I2S 驱动或实际播放器。

组件源码与构建文件按原样复制，未为了本次文档整理修改接口、配置或程序行为。

## 缺少的依赖

电台组件的 `CMakeLists.txt` 还引用原工程的 `audio_player`、`wifi_manager`、`svc_nvs`、`web_core`、`board_battery`，以及 ESP-IDF 和组件管理器提供的 HTTP、TLS、FreeRTOS、cJSON、mDNS 与音频解码组件。此目录未包含完整的依赖闭包。

`radio/idf_component.yml` 保留原 mDNS 依赖声明。仅有该声明不足以建立完整固件工程；后续接入需要同时整理顶层依赖版本、板级配置、分区、资源生成和启动流程。

## 格式与运行限制

电台代码包含 MP3/AAC 与部分 HLS 支持。HLS 解析明确拒绝加密、`EXT-X-MAP`、`EXT-X-BYTERANGE` 等情况，不能概括为支持全部 `.m3u8` 音频源。浏览器原生 HLS 能力与设备的 HLS 解码路径不同。

频道管理网页依赖设备后端接口，直接打开 HTML 文件不能管理设备。组件中的公共播放地址只是代码内的默认示例，不保证持续有效。

## 验证记录

本次仅核对文件来源、复制一致性、文档相对链接和 Git 差异；未运行固件编译、自动化测试、浏览器验证或设备操作。不将原工程历史验证结果转记为本发布目录的验证结果。
