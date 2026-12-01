# 第三方来源与许可

本项目用于非商业用途。完整纳入源码不会改变上游许可；不同代码与素材的许可分别保留，不能用一份新增的非商业声明覆盖原有 GPL 或其他许可。

## 系统基础与本地修改

基础工程来自 [LinIT-L/ESP32-S3-RLCD-BBK](https://github.com/LinIT-L/ESP32-S3-RLCD-BBK)。复制时本地 HEAD 为 `f7bd7ef26160108eddec91cb4dc1b411292f71fe`，同时包含原工作区已修改但未提交的文件和新增源码。因此源码快照不是该提交的原样检出。

根目录 `LICENSE` 原样保留原工程的 GPL 文本与版权声明。其中历史项目名和路径不作为本目录结构说明。引擎、基础库和其他组件内原有的 `LICENSE`、`COPYING`、版权头及来源文件均随源码保留，具体适用范围以各文件说明为准。逐文件来源路径与复制时 SHA-256 见 `SOURCE_MANIFEST.csv`。

## 天气时钟与小智集成

天气时钟来源为 [wickenzh/ESP32-S3-RLCD-4.2](https://github.com/wickenzh/ESP32-S3-RLCD-4.2)。原集成说明标注的天气来源提交为 `4bdace25b0075f137f28509c6467eb73a9d6c3c2`，本次没有重新核验远端状态。

本次按用户指定的非商业用途纳入天气时钟、小智集成、页面、内置图像、字体数据与声音资源；没有改写其来源说明或许可。天气许可原文位于 `components/apps/pages/weather_clock/vendor/WEATHER-CLOCK-LICENSE.txt`，并保留根目录 `licenses/` 下的副本。该许可限制商业使用，并对复制分发提出条件。

原集成说明记录的天气非商业许可与 LinTOS GPL 组合分发授权问题仍未标记为已解决。本次完成本地源码归档，没有获得新的上游授权，也没有执行公开上传或固件发布。

天气目录中同时保留 Roboto Mono、首页字体、LVGL 数字和 jsmn 等许可文件。声音目录保留已有素材清单；其中部分新增闹钟声音没有独立许可说明，后续公开分发前仍需核对其逐项来源，不能把“已纳入源码”写成“已完成授权审查”。

## 游戏、数据与外部依赖

网页烧录参考 LinIT-L/ESP32-S3-RLCD-BBK 的页面流程，使用上游原样提供的 esptool-js 浏览器包。相关来源提交、Espressif Apache-2.0 许可和包内 pako MIT / Zlib 许可见 [flash/README.md](flash/README.md) 与 `flash/LICENSE-*.txt`。原页面的上游固件下载与镜像站已移除。

保留原工程已有模拟器源码与组件许可，不额外添加游戏 ROM、BIOS、商店下载包或未知来源的系统数据。`system_image/` 仅包含可选数据说明，没有附带词典 ROM，参阅开发说明。

ESP-IDF 和托管组件源码由开发环境获取，版本通过开发环境和 `dependencies.lock` 固定。安装包包含这些依赖参与构建的二进制内容，并收集 ESP-IDF、托管组件及工程内的许可文件，各自许可仍然适用。Radio Browser、音频流、小智与天气等服务的地址不授予对节目、服务或数据的额外权利；本次不附带设备激活凭据和用户运行数据。
