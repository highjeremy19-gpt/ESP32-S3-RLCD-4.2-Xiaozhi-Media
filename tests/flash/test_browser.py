"""Real Chromium checks; never request a serial port or flash a device."""
import functools
import http.server
import os
import tempfile
import threading
from pathlib import Path
from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[2]


class QuietHandler(http.server.SimpleHTTPRequestHandler):
    def log_message(self, *_args):
        pass


server = http.server.ThreadingHTTPServer(
    ('127.0.0.1', 0), functools.partial(QuietHandler, directory=str(ROOT)))
threading.Thread(target=server.serve_forever, daemon=True).start()
try:
    with sync_playwright() as playwright, tempfile.TemporaryDirectory() as tmp:
        browser = playwright.chromium.launch(headless=True, channel=os.environ.get('FLASH_TEST_BROWSER', 'chromium'))
        page = browser.new_page()
        errors = []
        page.on('pageerror', lambda error: errors.append(str(error)))
        page.goto(f'http://127.0.0.1:{server.server_port}/flash/')
        page.wait_for_function("document.querySelector('#prepare').textContent.includes('下载')")
        assert page.locator('#flash').is_disabled()
        page.locator('#prepare').click()
        page.wait_for_function("document.querySelector('#status').textContent.startsWith('校验通过')")
        assert page.locator('#flash').is_disabled()
        page.locator('#consent').check()
        assert page.locator('#flash').is_enabled()
        page.locator('#source').select_option('local')
        assert page.locator('#flash').is_disabled()
        image = ROOT / 'firmware/ESP32-S3-RLCD-4.2-Xiaozhi-Media-16MB.bin'
        page.locator('#local').set_input_files(str(image))
        page.locator('#prepare').click()
        page.wait_for_function("document.querySelector('#status').textContent.startsWith('校验通过')")
        assert page.locator('#flash').is_enabled()
        invalid = Path(tmp) / 'invalid.bin'
        invalid.write_bytes(b'not a full image')
        page.locator('#local').set_input_files(str(invalid))
        assert page.locator('#flash').is_disabled()
        page.locator('#prepare').click()
        page.wait_for_function("document.querySelector('#status').textContent.includes('请选择 16 MB')")
        assert page.locator('#flash').is_disabled()
        page.locator('#source').select_option('online')
        page.route('**/firmware/manifest.json', lambda route: route.fulfill(status=503, body='unavailable'))
        page.locator('#prepare').click()
        page.wait_for_function("document.querySelector('#status').textContent.includes('HTTP 503')")
        assert page.locator('#flash').is_disabled()
        assert not errors, errors
        # Replace only the serial library and device chooser to exercise write guards.
        simulation = browser.new_page()
        simulation.on('pageerror', lambda error: errors.append(str(error)))
        simulation.add_init_script("""
            window.testChip = 'ESP32-S3'; window.testSize = '16MB'; window.writes = [];
            Object.defineProperty(navigator, 'serial', {value: {requestPort: async () => ({})}});
        """)
        simulation.route('**/esptool-js.bundle.js', lambda route: route.fulfill(
            content_type='text/javascript', body="""
            export class Transport {
                async connect() {} async disconnect() {} async setRTS() {} async setDTR() {}
            }
            export class ESPLoader {
                async main() { this.chip = {CHIP_NAME: window.testChip}; }
                async detectFlashSize() { return window.testSize; }
                async writeFlash(options) {
                    window.writes.push({address: options.fileArray[0].address,
                        bytes: options.fileArray[0].data.length, size: options.flashSize,
                        mode: options.flashMode, freq: options.flashFreq, compress: options.compress});
                    const bytes = options.fileArray[0].data.length;
                    options.reportProgress(0, bytes, bytes);
                }
            }
        """))
        simulation.goto(f'http://127.0.0.1:{server.server_port}/flash/')
        simulation.locator('#prepare').click()
        simulation.wait_for_function("document.querySelector('#status').textContent.startsWith('校验通过')")
        simulation.locator('#consent').check()
        for chip, size, message in [('ESP32', '16MB', '设备芯片不是'), ('ESP32-S3', '8MB', '检测到 Flash')]:
            simulation.evaluate('([chip, size]) => {window.testChip=chip; window.testSize=size}', [chip, size])
            simulation.locator('#flash').click()
            simulation.wait_for_function('(text) => document.querySelector("#status").textContent.includes(text)', arg=message)
            assert simulation.evaluate('window.writes.length') == 0
            simulation.wait_for_function('!document.querySelector("#prepare").disabled')
        simulation.evaluate("window.testSize='16MB'")
        simulation.locator('#flash').click()
        simulation.wait_for_function("document.querySelector('#status').textContent.includes('完整镜像传输完成')")
        assert simulation.evaluate('window.writes') == [dict(address=0, bytes=16777216, size='16MB', mode='dio', freq='80m', compress=False)]
        assert not errors, errors
        browser.close()
        print('PASS: download/local validation, consent, invalidation, failure; simulated chip/size guards and write parameters; no real serial access')
finally:
    server.shutdown()
    server.server_close()
