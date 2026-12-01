# ESP32-S3-RLCD-4.2 Xiaozhi Media

[![功能预览视频：点击播放](image/feature-preview.jpg)](https://highjeremy19-gpt.github.io/ESP32-S3-RLCD-4.2-Xiaozhi-Media/video/)

[▶ 播放功能预览视频（约 63 秒）](https://highjeremy19-gpt.github.io/ESP32-S3-RLCD-4.2-Xiaozhi-Media/video/) · [下载原视频](video/feature-preview.mp4)

面向 **ESP32-S3-RLCD-4.2** 硬件的小智语音与多媒体固件项目，基于 LinTOS 适配，集成小智对话、网络电台、本地音乐、天气时钟和阅读等功能。

**当前仅支持 ESP32-S3-RLCD-4.2。** 本项目用于非商业用途；各项代码和素材仍遵循各自原有许可，详见 [第三方来源与许可](THIRD_PARTY_NOTICES.md)。

项目仓库：[highjeremy19-gpt/ESP32-S3-RLCD-4.2-Xiaozhi-Media](https://github.com/highjeremy19-gpt/ESP32-S3-RLCD-4.2-Xiaozhi-Media)。源码、界面图片与完整安装包均在本仓库中。

## 界面预览

选自原工程 `previews/home-clean/` 的最新一组图片（文件更新于 2026 年 12 月 1 日），原尺寸为 400 × 300。画面中的时间、天气、台名和对话内容用于展示界面，不作为当前设备状态或真机运行验证。

| 天气桌面 | 小智对话 | 网络电台 |
| --- | --- | --- |
| ![天气桌面与应用导航](image/home.png) | ![小智语音对话界面](image/xiaozhi.png) | ![网络电台后台播放界面](image/radio.png) |

以下音乐和电台页面抓图来自原工程 `artifacts/music-radio-capture-20261201/`，尺寸为 400 × 300。音乐图选用 `music.png`，电台图选用 `radio-current.png`；抓图中的页面状态不代表已验证音频输出，也不代表下方安装包的真机验证结果。

| 本地音乐 | 网络电台 |
| --- | --- |
| ![本地音乐页面抓图](image/music-device.png) | ![网络电台页面抓图](image/radio-device.png) |

## 功能

| 功能 | 内容 |
| --- | --- |
| 小智语音 | 设备绑定、按键对话、语音唤醒及音频交接 |
| 网络电台 | MP3/AAC、部分 HLS 音频源、网页频道管理、M3U 导入、定时停止 |
| 本地音乐 | 存储卡音乐播放与播放控制 |
| 天气时钟 | 天气、时钟、日历、温湿度与相关显示页面 |
| 日常应用 | 阅读器、闹钟、备忘录、番茄钟及原工程保留的其他应用 |

本仓库已纳入当前工作版本的完整固件工程源码，包括小智、天气时钟、桌面、板级驱动、系统服务、应用、测试与工具。源码包含上游本地工作区尚未提交的修改，不等同于上游 HEAD 的干净检出；构建与打包方法见下文；打包结果不等于真机验证。

## 硬件

| 项目 | 当前目标 |
| --- | --- |
| 硬件型号 | ESP32-S3-RLCD-4.2 |
| 主控 | ESP32-S3 |
| 显示屏 | 4.2 英寸 ST7305，400 × 300 单色反射式液晶屏（RLCD） |
| 原工程内存配置 | 16 MB Flash、8 MB Octal PSRAM |

RLCD 是反射式液晶屏。麦克风、扬声器、存储卡和温湿度传感器等功能取决于设备实际外设。不承诺兼容其他 ESP32-S3 开发板，也不将其他板型的触摸、震动、GPS 和电源电路能力计入当前支持范围。

## 编译与打包

使用 ESP-IDF **6.0.3**，先激活 ESP-IDF 环境，再在 Bash（Linux/WSL）中运行：

```sh
bash tools/package_firmware.sh
```

这一命令会准备内置商店索引、构建应用与唤醒模型、合并 16 MB 镜像，并校验各段数据，生成安装说明、许可文件、SHA-256 和 ZIP。项目路径包含空格时，脚本通过 `rsync` 自动复制到无空格的临时目录构建，输出仍写入原项目的 `dist/`；临时目录保留以便检查。

`dependencies.lock` 固定本次验证的托管组件版本。默认只支持 ESP32-S3-RLCD-4.2，使用 16 MB Flash / 8 MB Octal PSRAM。构建依赖 ESP-IDF 工具链、Python、Bash，路径含空格时还需 `rsync`。首次获取依赖需要联网。

打包内容包含启动程序、分区表、应用、中文字体、空应用文件系统和小智唤醒模型。词典 ROM 和可选模拟器数据不作为系统打包前提，说明见 [system_image](system_image/README.md)。具体流程与验证边界见 [开发与构建说明](docs/DEVELOPMENT.md)。

本仓库附带本次生成的 [完整安装 ZIP](release/ESP32-S3-RLCD-4.2-Xiaozhi-Media.zip) 和 [16 MB 镜像](firmware/ESP32-S3-RLCD-4.2-Xiaozhi-Media-16MB.bin)。`release/` 保存完整安装 ZIP 及其 [SHA-256](release/SHA256SUMS.txt)，原 `firmware/` 中的安装包副本保留；ZIP 内含镜像、安装说明、许可与各文件校验清单。安装前阅读 [安装说明](firmware/INSTALL.md) 并核对 [镜像与配套文件的 SHA-256](firmware/SHA256SUMS.txt)。整片安装会覆盖 NVS 设置和应用分区，需先备份用户数据；本次没有刷写设备。

## 使用

首次联网可用手机完成：在设备上进入“手柄 → WiFi 手柄 → AP直连”，确认“开启 AP 手柄”；手机连接无密码热点 `BBK-WIFI-handle`，再用浏览器打开 `http://8.8.8.8/pad/`，点击“配网”，选择或填写 Wi-Fi 名称、输入密码，点击“保存并连接”。等页面显示“已连接”后，再按设备提示绑定小智。AP 直连不要求设备事先联网；也可从系统设置连接 Wi-Fi。完整步骤见 [首次联网](docs/USAGE.md#首次联网用手机通过-ap-手柄配网)。

ESP32-S3-RLCD-4.2 使用 BOOT、KEY 两个按键导航，短按指按下后松开：

| 操作 | 基本规则 |
| --- | --- |
| 短按 BOOT | 桌面切换应用；普通菜单、列表中移到下一项 |
| 短按 KEY | 确认、进入或执行当前页面操作 |
| 长按 BOOT 约 2 秒 | 返回或取消；在普通桌面打开首页菜单 |
| 长按 KEY 约 2 秒 | 打开小智并请求聆听；已有小智会话时用短按 KEY 交互 |

小智、音乐、电台等页面有各自的快捷操作，以屏幕底部提示为准；退出应用时可能出现确认框。详细规则与小智桌面的操作见 [双键基本操作](docs/USAGE.md#双键基本操作)。

可使用 [网页刷机页面](https://highjeremy19-gpt.github.io/ESP32-S3-RLCD-4.2-Xiaozhi-Media/flash/)：电脑端 Chrome / Edge 打开页面，下载并校验固件，确认设备型号和数据备份，再连接串口烧录。页面仅接受本项目当前发布清单对应的 16 MB 完整镜像，不要混用上游镜像、旧分区表与应用分区文件。详见 [网页烧录说明](flash/README.md)。页面已进行浏览器流程检查，尚未通过该页面刷写真机。

## 目录

```text
CMakeLists.txt       ESP-IDF 工程入口
main/                启动与主循环
components/          应用、系统、驱动、服务、界面、引擎和基础库
apps/                原工程内的 Lua 应用与配套资源
tools/               配置、分区表、构建与资源工具
tests/               原工程测试及测试资源
docs/                项目使用说明与保留的上游开发文档
image/               README 使用的最新界面预览图
video/               功能预览原视频与在线播放页面
flash/               网页烧录页面、串口库与来源说明
release/             完整安装 ZIP 和 ZIP 的 SHA-256
firmware/            本次完整安装包、镜像、校验与安装说明
system_image/        可选模拟器数据说明
licenses/            相关许可副本
SOURCE_MANIFEST.csv  复制资源的来源路径与 SHA-256
```

## 致谢

感谢以下参考项目的作者与贡献者公开源码和实现，为本项目的适配提供基础：

- [LinIT-L/ESP32-S3-RLCD-BBK](https://github.com/LinIT-L/ESP32-S3-RLCD-BBK)：本项目的系统基础，同时提供网页烧录流程和串口库的参考实现。
- [wickenzh/ESP32-S3-RLCD-4.2](https://github.com/wickenzh/ESP32-S3-RLCD-4.2)：天气时钟适配的来源项目。
- [Espressif/esptool-js](https://github.com/espressif/esptool-js)：网页烧录使用的浏览器串口烧录库。
- 小智 AI：感谢项目作者与贡献者，为本项目的小智语音交互功能提供基础。

感谢 Codex 老师在代码修改、问题排查和文档整理过程中的协助。

也感谢工程所使用的其他组件、字体和素材的作者。各来源及许可说明见 [第三方来源与许可](THIRD_PARTY_NOTICES.md)，网页烧录相关来源见 [页面说明](flash/README.md)。

## 来源、许可与限制

系统基础来自 [LinIT-L/ESP32-S3-RLCD-BBK](https://github.com/LinIT-L/ESP32-S3-RLCD-BBK)，天气时钟适配来源为 [wickenzh/ESP32-S3-RLCD-4.2](https://github.com/wickenzh/ESP32-S3-RLCD-4.2)。保留原 [LICENSE](LICENSE)、组件许可、字体声明和素材来源。本项目名称不表示获得上游作者或硬件厂商背书。

本次按非商业用途要求完整纳入源码，没有将天气来源的非商业许可改写为 GPL，也没有把原集成说明记录的组合分发授权问题标记为已解决。上传公开仓库或分发固件时仍须核对各来源的分发条件，详见 [第三方来源与许可](THIRD_PARTY_NOTICES.md)。

电台地址、在线天气和小智服务依赖外部网络服务；支持范围和可用性可能受源站格式、网络及设备配置影响。HLS 不支持全部 `.m3u8` 格式。资源范围、保留的历史文档及本次验证边界见 [资源清单](docs/RELEASE_CONTENTS.md)。
