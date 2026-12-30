type Value = number | string | Uint8Array | boolean;
type Die = {
  offset: number;
  tag: number;
  attrs: Map<number, Value>;
  children: Die[];
};
export type Variable = {
  name: string;
  file: string;
  address?: number;
  type: string;
  reason?: string;
  children?: Variable[];
};
class Reader {
  pos = 0;
  constructor(
    public bytes: Uint8Array,
    public end = bytes.length
  ) {}
  u8() {
    if (this.pos >= this.end) throw Error('DWARF 数据截断');
    return this.bytes[this.pos++];
  }
  u16() {
    return this.u8() | (this.u8() << 8);
  }
  u32() {
    return (this.u16() | (this.u16() << 16)) >>> 0;
  }
  uint(n: number) {
    if (n === 1) return this.u8();
    if (n === 2) return this.u16();
    if (n === 4) return this.u32();
    throw Error(`不支持 ${n} 字节 DWARF 整数`);
  }
  leb() {
    let x = 0,
      m = 1;
    for (let i = 0; i < 5; i++) {
      const b = this.u8();
      x += (b & 127) * m;
      if (!(b & 128)) return x;
      m *= 128;
    }
    throw Error('DWARF LEB128 过长');
  }
  sleb() {
    let x = 0,
      m = 1,
      b = 0;
    for (let i = 0; i < 5; i++) {
      b = this.u8();
      x += (b & 127) * m;
      m *= 128;
      if (!(b & 128)) return b & 64 ? x - m : x;
    }
    throw Error('DWARF SLEB128 过长');
  }
  str() {
    const a = this.pos;
    while (this.u8() !== 0) {}
    return new TextDecoder().decode(this.bytes.subarray(a, this.pos - 1));
  }
  block(n: number) {
    if (n < 0 || this.pos + n > this.end) throw Error('DWARF 块越界');
    const a = this.bytes.subarray(this.pos, this.pos + n);
    this.pos += n;
    return a;
  }
}
function sections(buffer: ArrayBuffer) {
  const d = new DataView(buffer),
    all = new Uint8Array(buffer);
  if (
    d.byteLength < 52 ||
    d.getUint32(0, true) !== 0x464c457f ||
    d.getUint8(4) !== 1 ||
    d.getUint8(5) !== 1
  )
    throw Error('需要 ELF32 小端文件');
  const off = d.getUint32(32, true),
    size = d.getUint16(46, true),
    count = d.getUint16(48, true),
    names = d.getUint16(50, true);
  if (
    size < 40 ||
    !count ||
    names >= count ||
    off + size * count > d.byteLength
  )
    throw Error('ELF 节表无效');
  const section = (i: number) => {
    const p = off + size * i,
      base = d.getUint32(p + 16, true),
      len = d.getUint32(p + 20, true),
      kind = d.getUint32(p + 4, true);
    if (kind !== 8 && base + len > d.byteLength) throw Error('ELF 节越界');
    return { p, base, len, kind };
  };
  const str = section(names),
    out = new Map<string, Uint8Array>();
  for (let i = 0; i < count; i++) {
    const x = section(i),
      index = d.getUint32(x.p, true);
    if (index >= str.len) throw Error('ELF 节名无效');
    const r = new Reader(all.subarray(str.base + index, str.base + str.len));
    const name = r.str();
    if (name.startsWith('.debug_')) {
      if (d.getUint32(x.p + 8, true) & 0x800)
        throw Error('不支持压缩 DWARF 节');
      out.set(name, all.subarray(x.base, x.base + x.len));
    }
  }
  return out;
}
type Abbrev = {
  tag: number;
  children: boolean;
  attrs: { name: number; form: number; implicit?: number }[];
};
function abbreviations(data: Uint8Array, offset: number) {
  const r = new Reader(data);
  r.pos = offset;
  const map = new Map<number, Abbrev>();
  while (r.pos < r.end) {
    const code = r.leb();
    if (!code) break;
    if (map.has(code)) throw Error('重复 DWARF 缩写');
    const tag = r.leb(),
      children = !!r.u8(),
      attrs: Abbrev['attrs'] = [];
    for (;;) {
      const name = r.leb(),
        form = r.leb();
      if (!name && !form) break;
      attrs.push({
        name,
        form,
        implicit: form === 0x21 ? r.sleb() : undefined
      });
      if (attrs.length > 1024) throw Error('DWARF 属性过多');
    }
    map.set(code, { tag, children, attrs });
    if (map.size > 100000) throw Error('DWARF 缩写过多');
  }
  return map;
}
function atString(data: Uint8Array | undefined, offset: number) {
  if (!data || offset >= data.length) throw Error('DWARF 字符串偏移无效');
  const r = new Reader(data);
  r.pos = offset;
  return r.str();
}
function readForm(
  r: Reader,
  form: number,
  unitStart: number,
  addrSize: number,
  sec: Map<string, Uint8Array>,
  implicit: number | undefined
): Value {
  switch (form) {
    case 0x01:
      return r.uint(addrSize);
    case 0x03:
      return r.block(r.u16());
    case 0x04:
      return r.block(r.u32());
    case 0x05:
      return r.u16();
    case 0x06:
      return r.u32();
    case 0x07: {
      const lo = r.u32(),
        hi = r.u32();
      if (hi > 0x1fffff) throw Error('DWARF 数值过大');
      return hi * 4294967296 + lo;
    }
    case 0x08:
      return r.str();
    case 0x09:
      return r.block(r.leb());
    case 0x0a:
      return r.block(r.u8());
    case 0x0b:
      return r.u8();
    case 0x0c:
      return !!r.u8();
    case 0x0d:
      return r.sleb();
    case 0x0e:
      return atString(sec.get('.debug_str'), r.u32());
    case 0x0f:
      return r.leb();
    case 0x10:
      return r.u32();
    case 0x11:
      return unitStart + r.u8();
    case 0x12:
      return unitStart + r.u16();
    case 0x13:
      return unitStart + r.u32();
    case 0x14: {
      const lo = r.u32(),
        hi = r.u32();
      if (hi) throw Error('不支持 64 位 DIE 引用');
      return unitStart + lo;
    }
    case 0x15:
      return unitStart + r.leb();
    case 0x16:
      return readForm(r, r.leb(), unitStart, addrSize, sec, undefined);
    case 0x17:
      return r.u32();
    case 0x18:
      return r.block(r.leb());
    case 0x19:
      return true;
    case 0x1a:
      return r.leb();
    case 0x1b:
      return r.leb();
    case 0x1c:
      return r.u32();
    case 0x1e:
      return r.block(16);
    case 0x1f:
      return atString(sec.get('.debug_line_str'), r.u32());
    case 0x20: {
      const lo = r.u32(),
        hi = r.u32();
      if (hi) throw Error('不支持 64 位 DWARF 引用');
      return lo;
    }
    case 0x21:
      return implicit ?? 0;
    case 0x22:
      return r.leb();
    case 0x23:
      return r.leb();
    case 0x25:
    case 0x29:
      return r.u8();
    case 0x26:
    case 0x2a:
      return r.u16();
    case 0x27:
    case 0x2b:
      return r.u8() | (r.u8() << 8) | (r.u8() << 16);
    case 0x28:
    case 0x2c:
      return r.u32();
    default:
      throw Error(`不支持 DWARF form 0x${form.toString(16)}`);
  }
}
const indexedString = new Set([0x1a, 0x25, 0x26, 0x27, 0x28]),
  indexedAddress = new Set([0x1b, 0x29, 0x2a, 0x2b, 0x2c]);
export function dwarfVariables(buffer: ArrayBuffer): Variable[] {
  const sec = sections(buffer),
    info = sec.get('.debug_info'),
    ab = sec.get('.debug_abbrev');
  if (!info || !ab) throw Error('ELF 不含 DWARF 调试信息');
  const r = new Reader(info),
    result: Variable[] = [];
  let total = 0;
  while (r.pos < r.end) {
    const unitStart = r.pos,
      length = r.u32();
    if (length === 0xffffffff) throw Error('不支持 DWARF64');
    const end = r.pos + length;
    if (end > r.end || length < 7) throw Error('DWARF 编译单元长度无效');
    const version = r.u16();
    if (version !== 4 && version !== 5) throw Error(`不支持 DWARF ${version}`);
    let addrSize: number, abOffset: number;
    if (version === 5) {
      const unitType = r.u8();
      addrSize = r.u8();
      abOffset = r.u32();
      if (unitType !== 1) throw Error('仅支持普通 DWARF 编译单元');
    } else {
      abOffset = r.u32();
      addrSize = r.u8();
    }
    if (addrSize !== 4) throw Error('仅支持 32 位 DWARF 地址');
    const table = abbreviations(ab, abOffset),
      dies = new Map<number, Die>(),
      stack: Die[] = [],
      roots: Die[] = [],
      indexed: { die: Die; name: number; form: number; index: number }[] = [];
    while (r.pos < end) {
      const offset = r.pos,
        code = r.leb();
      if (!code) {
        if (!stack.length) break;
        stack.pop();
        continue;
      }
      const a = table.get(code);
      if (!a) throw Error('DWARF 缩写不存在');
      const die: Die = { offset, tag: a.tag, attrs: new Map(), children: [] };
      for (const attr of a.attrs) {
        const value = readForm(
          r,
          attr.form,
          unitStart,
          addrSize,
          sec,
          attr.implicit
        );
        die.attrs.set(attr.name, value);
        if (
          typeof value === 'number' &&
          (indexedString.has(attr.form) || indexedAddress.has(attr.form))
        )
          indexed.push({ die, name: attr.name, form: attr.form, index: value });
      }
      if (r.pos > end) throw Error('DWARF DIE 越界');
      dies.set(offset, die);
      if (stack.length) stack[stack.length - 1].children.push(die);
      else roots.push(die);
      if (a.children) stack.push(die);
      if (++total > 200000) throw Error('DWARF DIE 数量超出限制');
    }
    r.pos = end;
    const root = roots[0];
    if (!root) continue;
    const num = (v: Value | undefined) =>
      typeof v === 'number' ? v : undefined;
    for (const item of indexed) {
      const isString = indexedString.has(item.form),
        base = num(root.attrs.get(isString ? 0x72 : 0x73));
      const data = sec.get(isString ? '.debug_str_offsets' : '.debug_addr');
      if (
        base === undefined ||
        !data ||
        base + item.index * 4 + 4 > data.length
      )
        throw Error('DWARF 索引表缺失或越界');
      const val = new DataView(
        data.buffer,
        data.byteOffset + base + item.index * 4,
        4
      ).getUint32(0, true);
      item.die.attrs.set(
        item.name,
        isString ? atString(sec.get('.debug_str'), val) : val
      );
    }
    const file = String(root.attrs.get(0x03) || '未知文件');
    const get = (die: Die, n: number) => die.attrs.get(n);
    const ref = (die: Die) => dies.get(num(get(die, 0x49)) ?? -1);
    const name = (die: Die) => String(get(die, 0x03) || '匿名');
    function byteSize(die: Die | undefined, depth = 0): number | undefined {
      if (!die || depth > 12) return undefined;
      return (
        num(get(die, 0x0b)) ??
        ([0x16, 0x26, 0x35, 0x37].includes(die.tag)
          ? byteSize(ref(die), depth + 1)
          : undefined)
      );
    }
    function describe(
      die: Die | undefined,
      address: number | undefined,
      label: string,
      depth = 0,
      seen = new Set<number>()
    ): Variable {
      if (!die)
        return {
          name: label,
          file,
          address,
          type: '未知',
          reason: '类型信息缺失'
        };
      if (depth > 12 || seen.has(die.offset))
        return {
          name: label,
          file,
          address,
          type: name(die),
          reason: '递归或嵌套过深'
        };
      seen = new Set(seen);
      seen.add(die.offset);
      const tag = die.tag,
        n = name(die),
        size = num(get(die, 0x0b));
      if (tag === 0x16 || tag === 0x26 || tag === 0x35 || tag === 0x37)
        return describe(ref(die), address, label, depth + 1, seen);
      if (tag === 0x0f)
        return {
          name: label,
          file,
          address,
          type: 'pointer',
          reason: address === undefined ? '无固定地址' : undefined
        };
      if (tag === 0x04) {
        const underlying = ref(die);
        if (!underlying)
          return {
            name: label,
            file,
            address,
            type: `enum ${n}`,
            reason: '枚举底层类型缺失'
          };
        const v = describe(underlying, address, label, depth + 1, seen);
        return { ...v, type: `enum:${v.type}` };
      }
      if (tag === 0x24) {
        const encoding = num(get(die, 0x3e)),
          type =
            encoding === 4
              ? `f${(size || 0) * 8}`
              : encoding === 5 || encoding === 6
                ? `i${(size || 0) * 8}`
                : encoding === 7 || encoding === 8 || encoding === 2
                  ? `u${(size || 0) * 8}`
                  : n;
        return {
          name: label,
          file,
          address,
          type,
          reason: address === undefined ? '无固定地址' : undefined
        };
      }
      if (tag === 0x13 || tag === 0x17) {
        const children = die.children
          .filter((c) => c.tag === 0x0d)
          .map((c) => {
            const offset = num(get(c, 0x38)) ?? (tag === 0x17 ? 0 : undefined);
            if (
              get(c, 0x0d) !== undefined ||
              get(c, 0x0c) !== undefined ||
              get(c, 0x6b) !== undefined
            )
              return {
                name: name(c),
                file,
                type: 'bitfield',
                reason: '不支持位域'
              };
            return describe(
              ref(c),
              address !== undefined && offset !== undefined
                ? address + offset
                : undefined,
              name(c),
              depth + 1,
              seen
            );
          });
        return {
          name: label,
          file,
          address,
          type: `${tag === 0x13 ? 'struct' : 'union'} ${n}`,
          children,
          reason: address === undefined ? '无固定地址' : undefined
        };
      }
      if (tag === 0x01) {
        const element = ref(die),
          sub = die.children.find((c) => c.tag === 0x21),
          count = sub
            ? (num(get(sub, 0x37)) ?? (num(get(sub, 0x2f)) ?? -1) + 1)
            : 0,
          step = byteSize(element);
        if (count < 0 || count > 256 || step === undefined)
          return {
            name: label,
            file,
            address,
            type: 'array',
            reason: '数组大小或元素布局不可解析'
          };
        return {
          name: label,
          file,
          address,
          type: `array[${count}]`,
          children: Array.from({ length: count }, (_, i) =>
            describe(
              element,
              address === undefined ? undefined : address + i * step,
              `${label}[${i}]`,
              depth + 1,
              seen
            )
          )
        };
      }
      return {
        name: label,
        file,
        address,
        type: n,
        reason: `不支持类型标签 0x${tag.toString(16)}`
      };
    }
    function walk(d: Die, inFunction: boolean) {
      const local = inFunction || d.tag === 0x2e || d.tag === 0x0b;
      if (d.tag === 0x34) {
        const loc = get(d, 0x02);
        if (
          local &&
          !(loc instanceof Uint8Array && loc.length === 5 && loc[0] === 0x03)
        ) {
          for (const c of d.children) walk(c, local);
          return;
        }
        let address: number | undefined, reason: string | undefined;
        if (loc instanceof Uint8Array && loc.length === 5 && loc[0] === 0x03)
          address = new DataView(loc.buffer, loc.byteOffset + 1, 4).getUint32(
            0,
            true
          );
        else
          reason =
            loc === undefined ? '变量被优化或没有位置' : '不支持的位置表达式';
        const v = describe(ref(d), address, name(d));
        if (reason) v.reason = reason;
        result.push(v);
      }
      for (const c of d.children) walk(c, local);
    }
    for (const rootDie of roots) walk(rootDie, false);
  }
  return result;
}
