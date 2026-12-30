import { useSession, type DeviceSession } from './session.svelte';
import { Samples, Parser, LogBuffer, discontinuity } from '../streams';
import { sampleRecord } from '../memory';

export type TerminalConfig = {
  id: string;
  kind: 'log' | 'plot';
  title: string;
  source: string;
  format?: 'csv' | 'justfloat';
  columns?: number;
  frequency?: number;
};
const subscribers = new WeakMap<
  DeviceSession,
  Set<{ readonly active: boolean; readonly appliedSource: string }>
>();
export function createTerminalModule(
  base: DeviceSession,
  config: TerminalConfig
) {
  let owners = subscribers.get(base);
  if (!owners) {
    owners = new Set();
    subscribers.set(base, owners);
  }
  function release(source: string) {
    if (
      !source ||
      [...owners!].some(
        (module) => module.active && module.appliedSource === source
      )
    )
      return;
    if (base.connection && base.socket?.readyState === WebSocket.OPEN)
      base.socket.send(
        JSON.stringify({
          op: 'unsubscribe',
          sources: [source],
          request_id: base.requestId()
        })
      );
  }
  let title = $state(config.title),
    source = $state(config.source),
    format = $state<'csv' | 'justfloat'>(config.format ?? 'csv');
  let columns = $state(config.columns ?? 1),
    frequency = $state(config.frequency ?? 0),
    paused = $state(false),
    active = $state(false);
  let revision = $state(0),
    frozen = '',
    frame = 0,
    appliedSource = $state('');
  let samples = $state.raw(new Samples(1, 1)),
    log = new LogBuffer();
  let parser = new Parser('csv', 1, (row) => samples.push(row));
  let previous:
    { sequence: number; position: bigint; length: number } | undefined;
  let streamId = -1,
    appliedKey = '';
  let canvas = $state.raw<HTMLCanvasElement | undefined>();
  let curves = $state<boolean[]>([true]);
  function paint() {
    if (config.kind !== 'plot' || !canvas || paused) return;
    const c = canvas.getContext('2d');
    if (!c) return;
    c.clearRect(0, 0, canvas.width, canvas.height);
    if (!samples.count) return;
    const step = Math.max(1, Math.ceil(samples.count / canvas.width));
    let min = Infinity,
      max = -Infinity;
    for (let i = 0; i < samples.count; i += step)
      for (const value of samples.row(i)) {
        min = Math.min(min, value);
        max = Math.max(max, value);
      }
    if (!Number.isFinite(min)) return;
    if (max === min) max = min + 1;
    for (let column = 0; column < samples.columns; column++) {
      if (!curves[column]) continue;
      c.strokeStyle = ['#23b5a5', '#db8054', '#6589dc', '#b274c1'][column % 4];
      c.beginPath();
      for (let i = 0; i < samples.count; i += step) {
        const x = (i / Math.max(1, samples.count - 1)) * canvas.width,
          y =
            canvas.height -
            ((samples.row(i)[column] - min) / (max - min)) * canvas.height;
        i === 0 ? c.moveTo(x, y) : c.lineTo(x, y);
      }
      c.stroke();
    }
  }
  function draw() {
    if (frame) return;
    frame = requestAnimationFrame(() => {
      frame = 0;
      revision++;
      paint();
    });
  }
  function clear() {
    canvas?.getContext('2d')?.clearRect(0, 0, canvas.width, canvas.height);
    samples.count = 0;
    samples.start = 0;
    log.text = '';
    log.resetDecoder();
    parser.reset();
    previous = undefined;
    frozen = '';
    draw();
  }
  function subscribe() {
    if (config.kind === 'log' && source.startsWith('memory/'))
      throw Error('内存采样请使用绘图模块');
    const count = source.startsWith('memory/') ? 1 : Number(columns);
    if (!Number.isInteger(count) || count < 1 || count > 64)
      throw Error('列数必须为 1–64');
    if (!Number.isFinite(frequency) || frequency < 0)
      throw Error('采样频率无效');
    const key = JSON.stringify([source, format, count]);
    const nextSamples =
      key !== appliedKey && config.kind === 'plot'
        ? new Samples(count)
        : samples;
    base.subscribeSource(source);
    const old = active ? appliedSource : '';
    if (key !== appliedKey) {
      samples = nextSamples;
      log = new LogBuffer();
      parser = new Parser(format, count, (row) => samples.push(row));
      previous = undefined;
      streamId = -1;
      curves = Array(count).fill(true);
      frozen = '';
    }
    appliedKey = key;
    appliedSource = source;
    active = true;
    if (old && old !== source) release(old);
    draw();
  }
  const unlisten = base.listenTerminal((event) => {
    if ('reset' in event) {
      if (!event.source || event.source === appliedSource) {
        parser.reset();
        log.resetDecoder();
        previous = undefined;
        if (!event.source) active = false;
      }
      return;
    }
    if (!active || event.source !== appliedSource) return;
    const p = event.packet;
    if (streamId !== p.id || discontinuity(previous, p)) {
      parser.reset();
      log.resetDecoder();
    }
    streamId = p.id;
    previous = {
      sequence: p.sequence,
      position: p.position,
      length: p.payload.length
    };
    if (p.kind === 1) {
      if (config.kind === 'log') log.feed(p.payload);
      else parser.feed(p.payload);
    } else if (config.kind === 'plot') {
      // Memory samples arrive every period even when the value never changes.
      // When the sampler's period is the only timing we have, use it here so
      // the plot can show the sample rate even if the user left the Hz field
      // at 0.
      if (!(frequency > 0) && base.sampler && base.sampler.period_us > 0)
        frequency = 1e6 / base.sampler.period_us;
      samples.push([sampleRecord(p.payload, 1, base.sampleType)]);
    }
    draw();
  });
  function exportData() {
    if (config.kind === 'log') base.download(title + '.txt', log.text);
    else {
      const rows: string[] = [];
      for (let i = 0; i < samples.count; i++)
        rows.push(Array.from(samples.row(i)).join(','));
      base.download(title + '.csv', rows.join('\n'));
    }
  }
  const module = {
    id: config.id,
    kind: config.kind,
    get title() {
      return title;
    },
    set title(value: string) {
      title = value;
    },
    get source() {
      return source;
    },
    set source(value: string) {
      source = value;
    },
    get format() {
      return format;
    },
    set format(value: 'csv' | 'justfloat') {
      format = value;
    },
    get columns() {
      return columns;
    },
    set columns(value: number) {
      columns = value;
    },
    get frequency() {
      return frequency;
    },
    set frequency(value: number) {
      frequency = value;
    },
    get paused() {
      return paused;
    },
    set paused(value: boolean) {
      frozen = log.text.slice(-20000);
      paused = value;
      if (!value) draw();
    },
    get samples() {
      revision;
      return samples;
    },
    get logText() {
      revision;
      return paused ? frozen : log.text.slice(-20000);
    },
    get curveVisible() {
      return curves;
    },
    set curveVisible(value: boolean[]) {
      curves = value;
    },
    get canvas() {
      return canvas;
    },
    set canvas(value: HTMLCanvasElement | undefined) {
      canvas = value;
    },
    get active() {
      return active && !!base.connection;
    },
    get appliedSource() {
      return appliedSource;
    },
    get sampler() {
      return base.sampler;
    },
    subscribe,
    clear,
    draw,
    exportData,
    report: base.report,
    dispose() {
      active = false;
      owners!.delete(module);
      unlisten();
      cancelAnimationFrame(frame);
      canvas = undefined;
      release(appliedSource);
    }
  };
  owners.add(module);
  return module;
}
export type TerminalModule = ReturnType<typeof createTerminalModule>;
const collections = new WeakMap<
  DeviceSession,
  ReturnType<typeof createCollection>
>();
function createCollection(base: DeviceSession) {
  let serial = 0,
    logSerial = 0,
    plotSerial = 0;
  let modules = $state.raw<TerminalModule[]>([]);
  function add(kind: 'log' | 'plot') {
    const number = ++serial;
    const module = createTerminalModule(base, {
      id: 'terminal-' + number,
      kind,
      title: kind === 'log' ? '日志 ' + ++logSerial : '绘图 ' + ++plotSerial,
      source: kind === 'log' ? 'uart/0/rx' : 'rtt/up/1'
    });
    modules = [...modules, module];
    return module;
  }
  function remove(id: string) {
    const target = modules.find((module) => module.id === id);
    modules = modules.filter((module) => module.id !== id);
    target?.dispose();
  }
  add('log');
  add('plot');
  return {
    get modules() {
      return modules;
    },
    add,
    remove
  };
}
export function useTerminalModules() {
  const base = useSession();
  let collection = collections.get(base);
  if (!collection) {
    collection = createCollection(base);
    collections.set(base, collection);
  }
  return collection;
}
