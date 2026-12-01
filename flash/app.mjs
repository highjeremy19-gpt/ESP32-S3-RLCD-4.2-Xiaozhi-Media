import { ESPLoader, Transport } from './esptool-js.bundle.js';
import { validateFirmware } from './firmware.mjs';

const $ = id => document.getElementById(id);
const source = $('source'), local = $('local'), prepare = $('prepare'), flash = $('flash');
const consent = $('consent'), status = $('status'), progress = $('progress'), log = $('log');
const supported = isSecureContext && 'serial' in navigator;
let data = null, busy = false;
const sleep = ms => new Promise(resolve => setTimeout(resolve, ms));
function append(message) { log.textContent += `${message}\n`; log.scrollTop = log.scrollHeight; }
function controls() {
  source.disabled = local.disabled = prepare.disabled = consent.disabled = busy;
  flash.disabled = busy || !supported || !data || !consent.checked;
}
function invalidate() {
  data = null; progress.value = 0;
  local.hidden = source.value !== 'local';
  prepare.textContent = source.value === 'local' ? '1. 校验本地固件' : '1. 下载并校验固件';
  status.textContent = '等待准备固件。'; controls();
}
source.addEventListener('change', invalidate);
local.addEventListener('change', invalidate);
consent.addEventListener('change', controls);
if (!supported) append('当前浏览器不支持 Web Serial。请用电脑端 Chrome / Edge，通过 HTTPS 或 localhost 打开。');
async function get(url, json = false) {
  const response = await fetch(url, { cache: 'no-store' });
  if (!response.ok) throw new Error(`下载失败：HTTP ${response.status}`);
  return json ? response.json() : new Uint8Array(await response.arrayBuffer());
}
prepare.addEventListener('click', async () => {
  data = null; busy = true; controls(); status.textContent = '正在读取并校验固件…';
  try {
    const manifest = await get('../firmware/manifest.json', true);
    if (!/^[A-Za-z0-9._-]+\.bin$/.test(manifest.image)) throw new Error('固件文件名无效');
    let candidate;
    if (source.value === 'local') {
      if (!local.files[0]) throw new Error('请先选择完整 .bin 文件');
      if (local.files[0].size !== 16777216) throw new Error('请选择 16 MB 完整镜像');
      candidate = new Uint8Array(await local.files[0].arrayBuffer());
    } else candidate = await get(`../firmware/${manifest.image}`);
    const hash = await validateFirmware(candidate, manifest);
    data = candidate; status.textContent = `校验通过：16 MB，ESP32-S3，SHA-256 ${hash}`;
    append('固件校验通过。确认型号与备份后可连接设备。');
  } catch (error) { status.textContent = error.message; append(error.message); }
  finally { busy = false; controls(); }
});

async function bootloader(transport) {
  await transport.setRTS(false); await transport.setDTR(false); await sleep(100);
  await transport.setDTR(true); await transport.setRTS(false); await sleep(100);
  await transport.setRTS(true); await transport.setDTR(false); await transport.setRTS(true); await sleep(100);
  await transport.setRTS(false); await transport.setDTR(false); await sleep(500);
}
flash.addEventListener('click', async () => {
  if (!data || busy || !supported || !consent.checked) return;
  busy = true; controls(); progress.value = 0;
  let transport, device;
  try {
    device = await navigator.serial.requestPort();
    let loader, connectionError;
    for (let attempt = 1; attempt <= 3; attempt++) {
      try {
        status.textContent = `正在连接设备（${attempt}/3）…`;
        transport = new Transport(device, false);
        await transport.connect(115200, {}); await bootloader(transport);
        await transport.disconnect(); await sleep(200);
        transport = new Transport(device, false);
        loader = new ESPLoader({ transport, baudrate: 115200, debugLogging: false });
        await loader.main('no_reset'); connectionError = null; break;
      } catch (error) {
        connectionError = error;
        try { await transport?.disconnect(); } catch {}
      }
    }
    if (connectionError) throw connectionError;
    if (loader.chip.CHIP_NAME !== 'ESP32-S3') throw new Error('设备芯片不是 ESP32-S3，已停止写入');
    const size = await loader.detectFlashSize();
    if (size !== '16MB') throw new Error(`检测到 Flash ${size}，需要 16MB，已停止写入`);
    append('芯片与 Flash 容量检查通过，开始从 0x0 写入完整镜像。');
    status.textContent = '正在写入，请保持设备连接…';
    let written = 0;
    await loader.writeFlash({
      fileArray: [{ data, address: 0 }], flashSize: '16MB', flashMode: 'dio', flashFreq: '80m',
      eraseAll: false, compress: false,
      reportProgress: (_file, current, total) => { written = current; progress.value = current / total * 100; },
    });
    if (written !== data.length) throw new Error('写入长度未达到完整镜像大小，请重新烧录');
    await transport.setRTS(true); await sleep(100); await transport.setRTS(false);
    status.textContent = '完整镜像传输完成，已发送重启信号。请观察设备是否正常启动。';
    append(status.textContent);
  } catch (error) {
    status.textContent = `未完成：${error.message}。如已开始写入，请重新烧录完整镜像。`;
    append(status.textContent);
  } finally {
    try { await transport?.disconnect(); } catch {}
    if (device?.readable || device?.writable) { try { await device.close(); } catch {} }
    busy = false; controls();
  }
});
controls();
