# 开发与构建说明

当前仓库包含 ESP32-S3-RLCD-4.2 固件工程及配套打包工具。原工程的其他硬件分支和默认排除的引擎源码仍保留，但当前默认配置只支持 ESP32-S3-RLCD-4.2。

## 一条命令打包

安装并激活 ESP-IDF 6.0.3，在 Linux/WSL 的 Bash 中从项目根目录运行：

```sh
bash tools/package_firmware.sh
```

脚本使用当前 Python 环境，可以用 `PYTHON` 指定解释器；`IDF_PATH` 应由已激活的开发环境提供。已提交的 `dependencies.lock` 固定托管组件版本，源码中各组件许可继续适用。

流程依次为：准备内置商店索引、ESP-IDF 构建、合并全部系统必需分区、逐段读回比对、检查 NVS 与 PHY 区域没有带入设备数据、生成清单和 ZIP。无本地商店索引时生成空内置索引，设备仍沿用原有在线商店逻辑。

目录名包含空格时，脚本要求安装 `rsync`，自动在临时目录创建不含空格的构建副本，结果返回原项目 `dist/`。构建副本保留，终端会打印路径。也可将仓库克隆到无空格路径直接构建；`PACKAGE_OUTPUT_DIR` 可指定结果目录。

## 打包资源

`tools/merge_flash.sh` 按 `tools/partitions.csv` 解析偏移和容量，必须提供本次构建的 bootloader、分区表、应用与 `build/srmodels/srmodels.bin`。模型缺失或越界会停止打包，不用全空模型生成安装包。

中文字体来自 `components/ui/fonts/`；文曲星字体从保留的源数组提取。应用分区默认生成空 SPIFFS，不带入旧运行数据。完整镜像默认保留 NVS 和 PHY 区域为擦除态，不读取连接设备的数据。

`system_image/` 中的词典 ROM、像素表和运算表属于可选模拟器数据，不是小智与多媒体系统启动的打包前提。没有相关数据时对应槽位留空，相关模拟器能力不完整。参阅该目录的说明；不使用全空文件冒充有效 ROM。

原 `tools/build.sh` 和 `tools/build_weather_clock_wsl.sh` 作为上游工具保留，包含作者环境和历史构建约定。当前推荐入口为 `tools/package_firmware.sh`。

## 输出与校验

`dist/` 输出 16 MB 合并镜像、`manifest.json`、`SHA256SUMS.txt`、`INSTALL.md`、许可文件及 ZIP。清单记录合并镜像和各段大小、偏移与 SHA-256，以及构建输入和依赖锁文件的摘要。

仓库 `firmware/` 保存本次交付的安装包。整片镜像写入 `0x0` 会覆盖原有设置和应用数据，应按安装说明备份；应用升级与首次整片安装不同，不能混用。

## 检查命令

```sh
python3 tests/packaging/test_merge_flash.py
```

该检查调用真实合并脚本，用小型测试输入验证带空格路径、模型写入、字体写入、用户分区擦除态、模型缺失保留旧产物及模型越界拒绝。测试替代 SPIFFS 生成器以聚焦合并逻辑；正式构建使用 ESP-IDF 自带的真实 SPIFFS 生成器。

原技术手册与天气集成 README 保留了历史阶段记录、旧项目名称及其他板型描述。当前项目范围与打包方式以根 README 和本文为准。本次没有刷写设备，不把构建或结构校验视为实际使用验证。
