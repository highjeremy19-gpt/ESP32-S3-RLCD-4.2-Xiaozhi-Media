# 网页烧录

在线地址：<https://highjeremy19-gpt.github.io/ESP32-S3-RLCD-4.2-Xiaozhi-Media/flash/>。

电脑端 Chrome / Edge 通过 Web Serial 写入 ESP32-S3-RLCD-4.2 的 16 MB 完整镜像。先下载并校验，再确认设备型号和备份，最后连接串口烧录。仅支持本页 `firmware/manifest.json` 对应的发布镜像；本地文件也必须通过同一 SHA-256 校验，不能选择 ZIP、应用分区文件或其他版本。自编译固件应按构建说明使用命令行安装，或自行同步镜像和发布清单后部署页面。

本页从同站点的 `../firmware/` 下载，不请求上游固件或第三方镜像站。GitHub Pages 从 `main` 根目录发布，`.nojekyll` 保留静态文件，根页面跳转至 `flash/`。更新发布镜像时须同步清单；不应在未更新镜像校验的情况下改写清单。

连接参数与上游完整镜像烧录流程一致：115200 baud，ESP32-S3，16MB Flash，DIO，80MHz，起始地址 `0x0`，不压缩。写入前检查设备芯片和 Flash 容量，但串口不能识别板级型号，使用者仍需确认是 ESP32-S3-RLCD-4.2。完成提示表示传输结束并发送重启信号，没有读取整片 Flash 回验，也不表示设备启动已通过验证。

## 来源与许可

参考 [LinIT-L/ESP32-S3-RLCD-BBK 烧录页面](https://github.com/LinIT-L/ESP32-S3-RLCD-BBK/blob/e07b11f6b58dc76aaca8281dfb2d84bc48d37d3b/flash/index.html) 的连接、复位与写入流程，页面和固件选择逻辑针对本项目重写。上游页面的默认下载指向上游固件，不能据此安装本项目固件。

`esptool-js.bundle.js` 原样取自上游提交 `e07b11f6b58dc76aaca8281dfb2d84bc48d37d3b` 的 `flash/esptool-js.bundle.js`，其实际依赖版本以该文件为准。烧录库来自 [Espressif esptool-js](https://github.com/espressif/esptool-js)，附 [Apache-2.0 许可](LICENSE-esptool-js.txt)。包内保留 pako 2.1.0 的许可头，并附 [pako MIT / Zlib 许可](LICENSE-pako.txt)。本项目其他文件继续适用各自许可，见根目录许可与第三方声明。

## 验证

```sh
node --test tests/flash/firmware.test.mjs
python tests/flash/test_browser.py
```

浏览器检查需安装 Python Playwright 与 Chromium（`python -m playwright install chromium`）。测试在本地临时 HTTP 服务中运行，验证在线下载、本地文件、失败处理与按钮状态，不打开串口、不执行设备刷写。

也可将环境变量 `FLASH_TEST_BROWSER` 设为 `chrome` 或 `msedge`，使用本机已安装的浏览器；仍由 Playwright 创建独立临时会话。
