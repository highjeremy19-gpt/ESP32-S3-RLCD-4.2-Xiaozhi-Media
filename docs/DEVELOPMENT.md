# 开发与构建说明

当前目录已包含完整固件工程源码，支持范围仅为 ESP32-S3-RLCD-4.2。源码复制自原工程当前工作区，保留未提交修改与新增实现，没有改动程序逻辑、板级配置或资源内容。

## 开发环境

原工程 README 和工具使用 ESP-IDF 6.0.3，目标为 ESP32-S3、16 MB Flash、8 MB Octal PSRAM。ESP-IDF 和组件管理器依赖不直接打包到本仓库，应在开发环境中安装并按组件清单获取。

在已激活 ESP-IDF 的 Linux、WSL 或适配终端中，从项目根目录开始：

```sh
mkdir -p store
[ -f store/index.json ] || printf '%s\n' '{"pkgs":[]}' > store/index.json
python tools/gen_store_index_builtin.py
idf.py set-target esp32s3
idf.py build
```

前两条为没有商店数据的首次构建准备空列表，不覆盖已有索引；空列表不包含离线商店内容。`tools/gen_store_index_builtin.py` 本身要求 `store/index.json` 存在。`tools/sdkconfig.defaults` 由顶层 CMake 默认指定，分区表使用 `tools/partitions.csv`。本次未运行这些命令，构建结果仍待实际验证。

## 原构建与打包工具

`tools/build.sh` 包含原作者环境默认路径，可用 `IDF_PATH`、`IDF_PYTHON_ENV_PATH` 和 `TOOLCHAIN_BIN_DIR` 覆盖。脚本还会调用 `tools/merge_flash.sh`；后者依赖资源分区内容，不宜把脚本最后的合并步骤等同于单独编译应用。

`tools/build_weather_clock_wsl.sh` 是原工作区的 WSL 辅助工具，包含独立构建目录和环境约定。源码按原样保留，不保证复制后可直接适用于新的目录。实际使用前应检查脚本内容与环境变量。

`system_image/` 在原工程被排除出 Git，当前本地固件目录也没有此目录。`tools/merge_flash.sh` 会引用该目录下的系统数据与查找表，以及源码内的字库文件。没有相应合法来源的资源时，不能宣称完整安装包已经可复现；本次没有生成占位 ROM 或复制未知来源数据。

## 组件说明

`components/apps/` 包含设备页面、小智与天气集成、桌面以及应用注册。`components/services/` 包含电台、音频、网络和存储等服务；`components/drivers/` 与 `components/system/` 保留原板级与系统实现。

原工程仍保留其他硬件分支和部分默认排除的模拟器源码。保留这些代码用于完整保存源码，不表示当前项目承诺兼容相应硬件或开启全部引擎。以顶层 `CMakeLists.txt`、组件构建文件和配置为准。

HLS 代码明确拒绝加密、`EXT-X-MAP`、`EXT-X-BYTERANGE` 等情况。网页原生 HLS 试听与设备 HLS 解码不同，不能互相替代验证。

## 文档与验证边界

原工程技术手册保留在本目录，包含旧项目名、多板型描述、作者本机路径与历史验证记录；查阅时以本项目 README 的支持范围为准。源码内的天气集成 README 也有阶段性描述，不能把其中早期“未包含小智”或“尚未烧录”的记录视作当前全部源码的状态。

本次只完成文件范围核对、复制一致性、发布文档链接与 Git 差异检查，没有运行编译、测试、浏览器验证、抓日志、设备命令或烧录。
