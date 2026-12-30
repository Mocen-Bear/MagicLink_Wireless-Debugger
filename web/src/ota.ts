import { sha256 } from '@noble/hashes/sha256';

export function firmwareDigest(bytes: Uint8Array, capacity: number): string {
  if (bytes.length < 288 || bytes.length > capacity)
    throw Error('固件大小不符合 OTA 分区容量');
  if (bytes[0] !== 0xe9)
    throw Error('请选择 ESP32 应用 BIN，不接受 ELF 或整片 Flash 镜像');
  return Array.from(sha256(bytes), (b) => b.toString(16).padStart(2, '0')).join(
    ''
  );
}

export function uploadFirmware(
  file: File,
  connection: string,
  digest: string,
  progress: (percent: number) => void,
  transferred: () => void = () => {}
): Promise<{ build_id: string }> {
  return new Promise((resolve, reject) => {
    const xhr = new XMLHttpRequest();
    xhr.open('POST', '/api/v1/ota');
    xhr.timeout = 360000;
    xhr.setRequestHeader('Content-Type', 'application/octet-stream');
    xhr.setRequestHeader('X-MagicLink-Connection', connection);
    xhr.setRequestHeader('X-MagicLink-SHA256', digest);
    xhr.upload.onprogress = (e) => {
      if (e.lengthComputable) progress(Math.floor((e.loaded / e.total) * 100));
    };
    xhr.upload.onload = transferred;
    xhr.onload = () => {
      if (xhr.status !== 200) {
        reject(Error(`OTA 失败 (${xhr.status})：${xhr.responseText}`));
        return;
      }
      try {
        const result = JSON.parse(xhr.responseText);
        if (!result.build_id) throw Error('升级响应缺少版本标识');
        resolve(result);
      } catch (e) {
        reject(e);
      }
    };
    xhr.onerror = xhr.ontimeout = () =>
      reject(
        Error('升级连接中断，结果尚未确认；请刷新固件状态，勿直接重复上传')
      );
    xhr.send(file);
  });
}

export function bootOutcome(
  previousBoot: number,
  expectedBuild: string,
  status: any
): 'waiting' | 'updated' | 'rollback' {
  if (status.boot_id === previousBoot || !status.ready || status.pending_verify)
    return 'waiting';
  return status.build_id === expectedBuild ? 'updated' : 'rollback';
}
