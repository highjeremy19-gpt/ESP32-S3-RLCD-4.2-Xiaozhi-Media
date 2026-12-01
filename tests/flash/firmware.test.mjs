import { test } from 'node:test';
import assert from 'node:assert/strict';
import { readFile } from 'node:fs/promises';
import { validateFirmware } from '../../flash/firmware.mjs';

const root = new URL('../../', import.meta.url);
const manifest = JSON.parse(await readFile(new URL('firmware/manifest.json', root)));
const image = new Uint8Array(await readFile(new URL(`firmware/${manifest.image}`, root)));

test('accepts the actual published complete image and returns its SHA-256', async () => {
  assert.equal(await validateFirmware(image, manifest), manifest.sha256);
});

test('rejects truncated images and application-only files', async () => {
  await assert.rejects(validateFirmware(image.slice(0, -1), manifest), /16 MB/);
  await assert.rejects(validateFirmware(image.slice(0x60000, 0x60010), manifest), /16 MB/);
});

test('rejects a complete image for another ESP chip', async () => {
  const invalid = image.slice();
  invalid[12] = 0;
  await assert.rejects(validateFirmware(invalid, manifest), /ESP32-S3/);
});

test('rejects missing bootloader or factory application headers', async () => {
  for (const offset of [0, 0x60000]) {
    const invalid = image.slice();
    invalid[offset] = 0xff;
    await assert.rejects(validateFirmware(invalid, manifest), /镜像头/);
  }
});

test('rejects corrupted payload despite correct size and headers', async () => {
  const invalid = image.slice();
  invalid[0xfa0000] ^= 1;
  await assert.rejects(validateFirmware(invalid, manifest), /SHA-256/);
});

test('rejects a manifest describing another board or flash layout', async () => {
  await assert.rejects(validateFirmware(image, { ...manifest, hardware: 'other' }), /硬件/);
  await assert.rejects(validateFirmware(image, { ...manifest, flash_offset: '0x60000' }), /偏移/);
});
