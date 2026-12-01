export async function validateFirmware(data, manifest) {
  if (manifest.hardware !== 'ESP32-S3-RLCD-4.2') throw new Error('固件清单硬件不匹配');
  if (Number(manifest.flash_offset) !== 0) throw new Error('完整镜像写入偏移必须为 0x0');
  if (manifest.bytes !== 16777216 || data.length !== 16777216) throw new Error('请选择 16 MB 完整镜像，不支持应用分区文件或 ZIP');
  for (const offset of [0, 0x60000]) {
    if (data[offset] !== 0xe9) throw new Error('缺少启动程序或应用镜像头');
    if ((data[offset + 12] | data[offset + 13] << 8) !== 9) throw new Error('镜像芯片不是 ESP32-S3');
  }
  const digest = await crypto.subtle.digest('SHA-256', data);
  const hash = Array.from(new Uint8Array(digest), n => n.toString(16).padStart(2, '0')).join('');
  if (hash !== manifest.sha256) throw new Error('SHA-256 不匹配，请使用本页对应的发布版本');
  return hash;
}
