export type ScalarType =
  'u8' | 'i8' | 'u16' | 'i16' | 'u32' | 'i32' | 'f32' | 'f64';
export const scalarSizes: Record<ScalarType, number> = {
  u8: 1,
  i8: 1,
  u16: 2,
  i16: 2,
  u32: 4,
  i32: 4,
  f32: 4,
  f64: 8
};
export function scalar(bytes: Uint8Array, type: ScalarType): number {
  if (bytes.length !== scalarSizes[type]) throw Error('读取长度不匹配');
  const d = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  switch (type) {
    case 'u8':
      return d.getUint8(0);
    case 'i8':
      return d.getInt8(0);
    case 'u16':
      return d.getUint16(0, true);
    case 'i16':
      return d.getInt16(0, true);
    case 'u32':
      return d.getUint32(0, true);
    case 'i32':
      return d.getInt32(0, true);
    case 'f32':
      return d.getFloat32(0, true);
    case 'f64':
      return d.getFloat64(0, true);
  }
}
// Show the exact little-endian bit pattern without JavaScript's 32-bit
// bitwise conversion truncating u32 values or mangling floats and signed types.
export function scalarHex(bytes: Uint8Array): string {
  return Array.from(bytes, (byte) => byte.toString(16).padStart(2, '0'))
    .reverse()
    .join('');
}
export function sampleRecord(
  payload: Uint8Array,
  id: number,
  type: ScalarType
): number {
  const d = new DataView(
    payload.buffer,
    payload.byteOffset,
    payload.byteLength
  );
  if (d.byteLength < 4 || d.getUint32(0, true) !== 1)
    throw Error('采样记录数不匹配');
  if (
    d.byteLength < 32 ||
    d.getUint32(4, true) !== id ||
    d.getUint16(10, true) !== 0
  )
    throw Error('采样记录无效');
  const status = d.getUint16(8, true),
    length = d.getUint32(28, true);
  if (status !== 0) throw Error(`采样读取失败：状态 ${status}`);
  if (length !== scalarSizes[type] || d.byteLength !== 32 + length)
    throw Error('采样长度不匹配');
  return scalar(payload.subarray(32), type);
}
