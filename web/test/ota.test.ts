import { describe, it, expect } from 'vitest';
import { createHash } from 'node:crypto';
import { firmwareDigest, bootOutcome } from '../src/ota';

describe('OTA firmware and boot confirmation', () => {
  it('hashes the complete binary, including the tail', () => {
    const bytes = new Uint8Array(6000); bytes[0] = 0xe9; bytes[5999] = 42;
    expect(firmwareDigest(bytes, 4096 * 1024)).toBe(createHash('sha256').update(bytes).digest('hex'));
    bytes[5999]++;
    expect(firmwareDigest(bytes, 4096 * 1024)).toBe(createHash('sha256').update(bytes).digest('hex'));
  });
  it('rejects ELF, undersized and oversized files', () => {
    expect(() => firmwareDigest(new Uint8Array(100), 1000)).toThrow();
    expect(() => firmwareDigest(new Uint8Array(1000), 1000)).toThrow();
    const bytes = new Uint8Array(1000); bytes[0] = 0xe9;
    expect(() => firmwareDigest(bytes, 999)).toThrow();
  });
  it('does not mistake upload completion or pending verification for success', () => {
    expect(bootOutcome(1, 'new', {boot_id:1, ready:true, build_id:'new'})).toBe('waiting');
    expect(bootOutcome(1, 'new', {boot_id:2, ready:false, build_id:'new'})).toBe('waiting');
    expect(bootOutcome(1, 'new', {boot_id:2, ready:true, pending_verify:true, build_id:'new'})).toBe('waiting');
    expect(bootOutcome(1, 'new', {boot_id:2, ready:true, build_id:'new'})).toBe('updated');
    expect(bootOutcome(1, 'new', {boot_id:3, ready:true, build_id:'old'})).toBe('rollback');
  });
});
