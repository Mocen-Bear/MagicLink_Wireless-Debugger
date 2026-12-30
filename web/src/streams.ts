export class Samples {
  data: Float64Array;
  count = 0;
  start = 0;
  constructor(
    public columns: number,
    public capacity = 600000
  ) {
    if (!Number.isInteger(columns) || columns < 1 || columns > 64)
      throw Error('列数必须为 1–64');
    this.data = new Float64Array(columns * capacity);
  }
  push(row: number[]) {
    if (row.length !== this.columns || row.some((x) => !Number.isFinite(x)))
      return;
    let i = (this.start + this.count) % this.capacity;
    if (this.count === this.capacity) {
      i = this.start;
      this.start = (this.start + 1) % this.capacity;
    } else this.count++;
    this.data.set(row, i * this.columns);
  }
  row(i: number) {
    return this.data.subarray(
      ((this.start + i) % this.capacity) * this.columns,
      (((this.start + i) % this.capacity) + 1) * this.columns
    );
  }
}
export class Parser {
  pending = new Uint8Array(0);
  line = '';
  constructor(
    public kind: 'csv' | 'justfloat',
    public columns: number,
    public emit: (row: number[]) => void
  ) {}
  reset() {
    this.pending = new Uint8Array(0);
    this.line = '';
  }
  feed(bytes: Uint8Array) {
    if (this.kind === 'csv') {
      this.line += new TextDecoder().decode(bytes);
      const lines = this.line.split('\n');
      this.line = lines.pop()!;
      if (
        this.line.length > 65536 ||
        lines.some((line) => line.length > 65536)
      ) {
        this.reset();
        throw Error('CSV 行过长');
      }
      for (const line of lines) {
        const fields = line.trim().split(',');
        if (
          fields.length === this.columns &&
          fields.every((x) => x.trim() !== '' && Number.isFinite(Number(x)))
        )
          this.emit(fields.map(Number));
      }
      return;
    }
    const all = new Uint8Array(this.pending.length + bytes.length);
    all.set(this.pending);
    all.set(bytes, this.pending.length);
    let pos = 0;
    const size = this.columns * 4 + 4;
    while (all.length - pos >= size) {
      if (
        all[pos + size - 4] === 0 &&
        all[pos + size - 3] === 0 &&
        all[pos + size - 2] === 128 &&
        all[pos + size - 1] === 127
      ) {
        const d = new DataView(all.buffer, pos, size);
        this.emit(
          Array.from({ length: this.columns }, (_, i) =>
            d.getFloat32(i * 4, true)
          )
        );
        pos += size;
      } else pos++;
    }
    this.pending = all.slice(pos);
  }
}
export class LogBuffer {
  text = '';
  decoder = new TextDecoder();
  constructor(public limit = 1048576) {}
  resetDecoder() {
    this.decoder = new TextDecoder();
  }
  feed(bytes: Uint8Array) {
    this.text += this.decoder.decode(bytes, { stream: true });
    let b = new TextEncoder().encode(this.text);
    if (b.length > this.limit) {
      let start = b.length - this.limit;
      while (start < b.length && (b[start] & 0xc0) === 0x80) start++;
      this.text = new TextDecoder().decode(b.slice(start));
    }
  }
}
export function packet(buffer: ArrayBuffer) {
  const d = new DataView(buffer);
  if (
    d.byteLength < 40 ||
    d.getUint16(0, true) !== 0x4c4d ||
    d.getUint8(2) !== 1 ||
    d.getUint16(6, true) !== 40 ||
    d.getUint32(36, true) !== 0 ||
    (d.getUint16(4, true) & ~1) !== 0 ||
    ![1, 2].includes(d.getUint8(3)) ||
    d.getUint32(32, true) !== d.byteLength - 40
  )
    throw Error('不支持或损坏的流数据');
  return {
    kind: d.getUint8(3),
    gap: !!(d.getUint16(4, true) & 1),
    id: d.getUint32(8, true),
    sequence: d.getUint32(12, true),
    position: d.getBigUint64(24, true),
    payload: new Uint8Array(buffer, 40)
  };
}

export function discontinuity(
  previous: { sequence: number; position: bigint; length: number } | undefined,
  current: { sequence: number; position: bigint; kind: number; gap: boolean }
): boolean {
  return (
    current.gap ||
    (!!previous &&
      (current.sequence !== (previous.sequence + 1) >>> 0 ||
        (current.kind === 1 &&
          current.position !== previous.position + BigInt(previous.length))))
  );
}
