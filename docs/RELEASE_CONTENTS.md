# 资源清单

本次按非商业用途要求，将原固件当前工作区的完整工程源码加入本目录。复制范围为顶层 `CMakeLists.txt`、`LICENSE`，以及 `main/`、`components/`、`apps/`、`tools/`、`tests/`、`docs/` 中受 Git 跟踪或未被原忽略规则排除的现存文件；保留当前未提交修改和新增实现，不复原已删除文件。

已纳入小智集成、天气时钟、桌面、驱动、系统服务、音频播放、网络电台、应用、内置素材、构建配置、分区表、工具、测试和原有技术手册。根目录 `SOURCE_MANIFEST.csv` 记录复制文件的原相对路径和 SHA-256。

另从原工程 `previews/home-clean/` 选入 2026 年 12 月 1 日更新的天气桌面、小智对话、电台播放预览，分别保存为 `image/home.png`、`image/xiaozhi.png`、`image/radio.png`，由 README 引用。图片按原样复制，来源和校验值已加入清单；未重新生成图片，也不将其作为真机验证记录。

另从原工程 `artifacts/music-radio-capture-20261201/` 原样复制 `music.png` 与 `radio-current.png`，保存为 `image/music-device.png` 和 `image/radio-device.png` 并引用到 README，来源与 SHA-256 追加到清单。该目录中的 `radio.png` 实际是闹钟页面，未作为电台图使用。仅纳入选定图片，不复制抓图日志；页面抓图不构成音频播放或本次安装包的真机验证。

以下内容未复制：

- 原仓库 `.git/` 和 CI/托管配置。网页烧录页面后续单独适配，见下文。
- `dist/`、日志、调试快照、`artifacts/`、缓存、临时文件和个人配置。
- 参考工程、浏览器资料、设备绑定状态、游戏 ROM、BIOS 和商店下载内容。
- 原 AI 规则文件 `docs/AGENTS.md`；其余上游技术手册保持原样，作为技术参考。
- `hardware/`、旧实机图片和其余独立预览内容；完整固件源码不依赖这些展示与硬件设计资料。

已新增打包入口、模型分区写入和回归检查，默认配置固定为 ESP32-S3-RLCD-4.2。`system_image/` 现提供可选数据说明；词典 ROM 等数据并非系统打包前提。ESP-IDF 与托管组件仍由开发环境获取，托管组件版本通过 `dependencies.lock` 固定。

`firmware/` 是构建产物排除规则的明确例外，保存本次生成的完整镜像、ZIP、安装说明、许可和校验清单。`release/` 另存同一完整安装 ZIP 和针对 ZIP 的 SHA-256，作为对外取用入口；本次资源整理没有重新构建固件。原导入文件的来源与初始校验仍见 `SOURCE_MANIFEST.csv`；本次修改的打包脚本和默认配置以 Git 差异及历史为准，初始校验不再代表这些修改后文件。

公开仓库为 [highjeremy19-gpt/ESP32-S3-RLCD-4.2-Xiaozhi-Media](https://github.com/highjeremy19-gpt/ESP32-S3-RLCD-4.2-Xiaozhi-Media)，本地 `origin` 指向该仓库。发布内容包括源码、选定图片和完整安装包；归档文件中关于“未公开上传”的文字记录的是此前本地打包阶段的状态，不代表当前发布状态，也不改变原有许可说明。

原工程没有被修改。此前已执行打包回归检查及独立目录的 ESP-IDF 构建与合并验证；本次上传沿用已校验的安装包，没有重新构建或进行设备操作。

`flash/` 后续参考上游网页烧录流程新增，原样保留上游串口库，重写页面与固件校验逻辑，仅下载本项目同站点的完整镜像；来源、许可和检查命令见 [网页烧录说明](../flash/README.md)。根目录 `index.html` 与 `.nojekyll` 用于 GitHub Pages 静态发布。本次页面适配没有修改固件、安装 ZIP 或原有校验清单，没有通过页面刷写设备。

`video/feature-preview.mp4` 为用户提供的功能预览视频，按原文件复制，时长约 63 秒，SHA-256 为 `b214b14b1259273aded63e11eeb05647fb0cb74d1e4c6ac7658f471eb1271179`。`image/feature-preview.jpg` 取自视频第 5 秒，作为 README 开头的播放入口封面；`video/index.html` 提供浏览器播放与原文件下载。视频仅用于功能展示，不替代本仓库安装包或网页烧录的验证记录。
