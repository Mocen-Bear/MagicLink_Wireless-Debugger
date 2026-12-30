import { uploadFirmware, bootOutcome } from '../ota';
import { parseTargetFile, parseFirmwareFile } from './files';
import { getContext } from 'svelte';
import { requestOptions } from '../request';
import { manifest, type Segment } from '../elf';
import { Samples, Parser, LogBuffer, packet, discontinuity } from '../streams';
import {
  scalar,
  scalarHex,
  sampleRecord,
  scalarSizes,
  type ScalarType
} from '../memory';
import type { Variable } from '../dwarf';
export const SESSION = Symbol('magiclink-session');
export type TerminalEvent =
  | { source: string; packet: ReturnType<typeof packet> }
  | { reset: true; source?: string };
export function createSession() {
  const terminalListeners = new Set<(event: TerminalEvent) => void>();
  let ota = $state.raw<any>({});
  let otaFile = $state.raw<File | null>(null);
  let otaBusy = $state.raw(false);
  let otaPhase = $state<
    'idle' | 'transferring' | 'validating' | 'complete' | 'error'
  >('idle');
  let otaCountdown = $state(0);
  let disposed = false;
  let otaMessage = $state.raw('');
  let firmwareSelection = 0;
  async function chooseFirmware(file: File) {
    if (otaBusy) return;
    otaPhase = 'idle';
    otaCountdown = 0;
    const current = ++firmwareSelection;
    otaFile = null;
    otaMessage = '正在校验 BIN';
    try {
      if (!ota.capacity) ota = await api('/ota');
      if (!Number.isSafeInteger(ota.capacity) || ota.capacity <= 0)
        throw Error('无法读取 OTA 分区容量，请刷新固件状态');
      await parseFirmwareFile(file, ota.capacity);
      if (current !== firmwareSelection) return;
      otaFile = file;
      otaMessage = 'BIN 校验通过';
    } catch (error) {
      if (current !== firmwareSelection) return;
      otaMessage = error instanceof Error ? error.message : String(error);
    }
  }
  async function refreshOta() {
    try {
      ota = await api('/ota');
    } catch (e) {
      report(e);
    }
  }
  async function updateFirmware() {
    if (!otaFile || otaBusy) return;
    otaBusy = true;
    otaPhase = 'idle';
    otaCountdown = 0;
    try {
      if (!connection) throw Error('请先建立连接，并结束 GDB / 目标烧录');
      if (role !== 'control')
        throw Error(
          '当前为只读观察者，不能升级固件；请断开后在其他客户端未占用时重新连接取得控制权。'
        );
      ota = await api('/ota');
      if (!ota.ready) throw Error('设备启动自检尚未完成');
      const previousBoot = ota.boot_id;
      const { digest } = await parseFirmwareFile(otaFile, ota.capacity);
      otaPhase = 'transferring';
      otaMessage = '';
      const result = await uploadFirmware(
        otaFile,
        connection,
        digest,
        (p) => {
          if (p >= 100) otaPhase = 'validating';
        },
        () => {
          otaPhase = 'validating';
        }
      );
      otaPhase = 'validating';
      const deadline = Date.now() + 60000;
      while (Date.now() < deadline) {
        await new Promise((r) => setTimeout(r, 1000));
        if (disposed) return;
        try {
          ota = await api('/ota');
        } catch {
          continue;
        }
        const outcome = bootOutcome(previousBoot, result.build_id, ota);
        if (outcome === 'waiting') continue;
        if (outcome === 'rollback') {
          otaPhase = 'error';
          otaMessage = '更新未生效，设备已回滚';
          return;
        }
        otaPhase = 'complete';
        for (let seconds = 5; seconds > 0; seconds--) {
          otaCountdown = seconds;
          await new Promise((r) => setTimeout(r, 1000));
          if (disposed) return;
        }
        otaCountdown = 0;
        location.reload();
        return;
      }
      otaMessage = '等待重启超时，请连接设备 AP 或确认新地址后刷新固件状态。';
      otaPhase = 'error';
    } catch (e) {
      otaPhase = 'error';
      otaMessage = e instanceof Error ? e.message : String(e);
    } finally {
      if (otaPhase !== 'complete') otaBusy = false;
    }
  }
  let status = $state.raw<any>({});
  let capabilities = $state.raw<any>({});
  let network = $state.raw<any>({ ap: {}, sta: {} });
  let scan = $state.raw<any[]>([]);
  let socket = $state.raw<WebSocket | null>(null);
  let connectionState = $state<
    'disconnected' | 'connecting' | 'connected' | 'busy' | 'error'
  >('disconnected');
  let connectionError = $state('');
  let connectionTimer: ReturnType<typeof setTimeout>;
  let connection = $state.raw('');
  let role = $state.raw<'none' | 'control' | 'observer'>('none');
  let message = $state.raw('');
  let faults = $state.raw<{ level: 'error' | 'warn'; text: string }[]>([]);
  let fileName = $state.raw('');
  let segments = $state.raw<Segment[]>([]);
  let targetEpoch = $state.raw(0);
  let job = $state.raw<any>(null);
  let apSsid = $state.raw('');
  let apPassword = $state.raw('');
  let staSsid = $state.raw('');
  let staPassword = $state.raw('');
  let staEnabled = $state.raw(true);
  let clearStaPassword = $state.raw(false);
  let networkDirty = false;
  let networkDraftVersion = 0;
  function markNetworkDirty() {
    networkDirty = true;
    networkDraftVersion++;
  }
  let channels = $state.raw<any>({});
  let source = $state.raw('uart/0/rx');
  let usage = $state.raw('log');
  let format = $state.raw<'csv' | 'justfloat'>('csv');
  let columns = $state.raw(1);
  let frequency = $state.raw(0);
  let paused = $state.raw(false);
  let visible = $state.raw(true);
  let plotSource = $state('');
  let canvas = $state.raw<HTMLCanvasElement | undefined>(undefined);
  let samples = $state.raw(new Samples(1));
  let log = $state.raw(new LogBuffer());
  let logText = $state.raw('');
  let parser = $state.raw(new Parser('csv', 1, (row) => samples.push(row)));
  let streams = $state.raw(new Map<number, string>());
  let last = $state.raw(
    new Map<number, { sequence: number; position: bigint; length: number }>()
  );
  let address = $state.raw('0x20000000');
  let type = $state.raw('u32');
  let period = $state.raw(10000);
  let readResult = $state.raw('');
  let sampler = $state.raw<any>(null);
  type ChannelState = {
    usage: string;
    format: string;
    columns: number;
    samples: Samples;
    log: LogBuffer;
    parser: Parser;
  };
  let channelStates = $state.raw(new Map<string, ChannelState>());
  let variables = $state.raw<Variable[]>([]);
  let variableRows = $state.raw<{ variable: Variable; label: string }[]>([]);
  let variableChoice = $state.raw('');
  let dwarfMessage = $state.raw('尚未选择 ELF');
  let deviceId = $state.raw('unknown');
  let curveVisible = $state.raw<boolean[]>([true]);
  let uartEnabled = $state.raw(false);
  let baudRate = $state.raw(115200);
  let dataBits = $state.raw(8);
  let parity = $state.raw('none');
  let stopBits = $state.raw(1);
  let rxGpio = $state.raw(-1);
  let uartUsage = $state.raw('log');
  let rttEnabled = $state.raw(false);
  let rttAddress = $state.raw('');
  let rttStart = $state.raw('0x20000000');
  let rttLength = $state.raw(131072);
  let rttPeriod = $state.raw(10000);
  let rttUsage0 = $state.raw('log');
  let rttUsage1 = $state.raw('data');
  let sampleType = $state.raw<ScalarType>('u32');
  function requestId() {
    return Date.now().toString(36) + '-' + Math.random().toString(36).slice(2);
  }
  let flashPhase = $state.raw<'idle' | 'uploading' | 'running' | 'succeeded' | 'failed'>('idle');
  let flashMessage = $state.raw('');
  let flashError = $state.raw('');
  let flashTotalBytes = $state.raw(0);
  let flashUploadedBytes = $state.raw(0);
  let flashDeviceState = $state.raw<
    'unknown' | 'checking' | 'running' | 'halted' | 'unconfirmed' | 'stopped'
  >('unknown');
  let flashDeviceMessage = $state.raw('');
  let messageKind = $state.raw<'info' | 'error' | 'success'>('info');
  let actionBusy = $state.raw(false);
  const EVENT_HINTS: Record<string, string> = {
    target_or_control_lost: '目标板断开或控制连接丢失',
    control_lost: '控制连接丢失',
    disabled: '通道已被关闭',
    reconfigured: '通道已重新配置',
    target_changed: '目标状态已变化（复位或重新连接）',
    flash_started: '因烧录开始而停止',
    stopped: '已停止',
    rtt_delivery_overflow: 'RTT 数据溢出，部分数据已丢弃'
  };
  function reportFault(level: 'error' | 'warn', text: string) {
    faults = [{ level, text }, ...faults].slice(0, 8);
  }
  function friendly(code: string, serverMessage: string): string {
    switch (code) {
      case 'target_epoch_changed':
        return '目标状态已变化（可能刚复位或重新连接），已自动同步，请重试刚才的操作。';
      case 'control_required':
        return '当前连接未持有控制权（例如只读观察者），请断开后在其他客户端未占用时重新连接取得控制权。';
      case 'read_only':
        return '当前为只读观察者会话，不能修改设备；请断开后在其他客户端未占用时重新连接取得控制权。';
      case 'request_cache_full':
        return '短时间操作太频繁，设备为防止重复执行暂时拒绝了这个请求。请等待约 60 秒，再只点一次按钮。';
      case 'flash_busy':
        return '烧录任务正在进行，请等待完成后再操作。';
      case 'upload_timeout':
        return '上传超时：目标未在限定时间内接收完数据，请检查连线后重试。';
      case 'upload_disconnected':
        return '上传中断：连接被关闭或数据不完整，烧录已中止。';
      case 'digest_mismatch':
        return '校验失败：写入的字节与 ELF 中的 SHA-256 不一致，烧录未生效。';
      case 'verify_failed':
        return '回读校验失败：Flash 中的内容与写入的不一致。';
      case 'write_failed':
      case 'erase_failed':
      case 'flash_begin_failed':
      case 'flash_finish_failed':
        return 'Flash 写入/擦除失败：请检查目标和电源后重试。';
      case 'control_lost':
        return '烧录过程中控制权丢失（目标被复位或被其他连接接管），烧录已中止。';
      case 'reset_run_failed':
        return 'Flash 已写完，但复位/运行动作失败：程序可能没有在目标上运行。';
      case 'invalid_range':
        return '地址不在可访问 RAM 范围内。';
      case 'read_failed':
        return '读取目标内存失败：请确认目标已连接且未处于复位状态。';
      default:
        return serverMessage || code;
    }
  }
  function parseErrorText(text: string): { status: number; code: string; message: string } {
    const statusMatch = /^(\d{3}):\s*([\s\S]*)$/.exec(text);
    const status = statusMatch ? Number(statusMatch[1]) : 0;
    let code = '';
    let serverMessage = statusMatch ? statusMatch[2] : text;
    try {
      const parsed = JSON.parse(serverMessage);
      if (parsed?.error) {
        code = String(parsed.error.code || '');
        serverMessage = String(parsed.error.message || code);
      }
    } catch {
      // plain text error
    }
    return { status, code, message: serverMessage };
  }
  function report(e: unknown) {
    const raw = e instanceof Error ? e.message : String(e);
    const parsed = parseErrorText(raw);
    const human = friendly(parsed.code, parsed.message);
    messageKind = 'error';
    message = parsed.code
      ? `${human}（${parsed.status || 409} ${parsed.code}）`
      : human;
    reportFault('error', message);
    if (parsed.code === 'target_epoch_changed') {
      void refresh().then(() => {
        if (messageKind === 'error' && parsed.code === 'target_epoch_changed') {
          messageKind = 'info';
          message = '目标状态已同步，请重试刚才的操作。';
        }
      });
    }
  }
  async function recoverTargetEpoch(): Promise<boolean> {
    await refresh();
    return !!connection && targetEpoch > 0;
  }
  async function api(
    path: string,
    method = 'GET',
    body: any = undefined,
    raw = false
  ) {
    if (method !== 'GET') {
      if (!connection) throw Error('请先建立连接');
      if (role !== 'control')
        throw Error(
          '409: ' +
            JSON.stringify({
              error: { code: 'read_only', message: '观察者会话只读' }
            })
        );
    }
    for (let attempt = 1; ; attempt++) {
      const r = await fetch(
        '/api/v1' + path,
        requestOptions(method, body, raw, connection, requestId)
      );
      if (!r.ok) {
        let t = await r.text();
        const parsed = parseErrorText(String(r.status) + ': ' + t);
        if (
          parsed.code === 'target_epoch_changed' &&
          attempt < 3 &&
          (await recoverTargetEpoch())
        ) {
          if (body && typeof body === 'object' && !raw && 'target_epoch' in body)
            body = { ...body, target_epoch: targetEpoch };
          continue;
        }
        throw Error(String(r.status) + ': ' + t);
      }
      if (r.status === 204) return null;
      return r.headers.get('content-type')?.includes('application/json')
        ? r.json()
        : r.arrayBuffer();
    }
  }
  async function refresh() {
    const draftVersion = networkDraftVersion;
    try {
      [status, capabilities, network, channels, ota] = await Promise.all(
        ['status', 'capabilities', 'network', 'channels', 'ota'].map((x) =>
          api('/' + x)
        )
      );
      if (sampler && status.target_epoch !== targetEpoch) {
        sampler = null;
        messageKind = 'info';
        message = '目标状态已变化，旧采样已失效；请确认固件后重新创建';
      }
      targetEpoch = status.target_epoch;
      deviceId = network.device_id || status.device_id || 'unknown';
      if (!networkDirty && draftVersion === networkDraftVersion) {
        apSsid = network.ap?.ssid || '';
        staSsid = network.sta?.ssid || '';
        staEnabled = network.sta?.enabled ?? false;
      }
    } catch (e) {
      report(e);
    }
  }
  function resetStreams() {
    terminalListeners.forEach((listener) => listener({ reset: true }));
    streams.clear();
    last.clear();
    for (const state of channelStates.values()) {
      state.parser.reset();
      state.log.resetDecoder();
    }
  }
  function disconnect() {
    const previous = socket;
    socket = null;
    clearTimeout(connectionTimer);
    connection = '';
    role = 'none';
    connectionState = 'disconnected';
    connectionError = '';
    resetStreams();
    previous?.close();
  }
  function failConnection(reason: string, busy = false) {
    disconnect();
    connectionState = busy ? 'busy' : 'error';
    connectionError = reason;
  }
  function openSocket(asObserver: boolean) {
    const ws = new WebSocket(
      `${location.protocol === 'https:' ? 'wss' : 'ws'}://${location.host}/api/v1/stream`
    );
    socket = ws;
    connectionTimer = setTimeout(() => {
      if (socket === ws) failConnection('连接超时，请确认设备在线后重试');
    }, 8000);
    ws.binaryType = 'arraybuffer';
    ws.onopen = () =>
      ws.send(
        JSON.stringify({
          op: 'hello',
          version: 1,
          role: asObserver ? 'observer' : 'control'
        })
      );
    ws.onclose = () => {
      if (socket !== ws) return;
      failConnection(
        connection
          ? '连接已中断，请重新连接并订阅通道'
          : '设备未接受连接，请重试'
      );
    };
    ws.onerror = () => {
      if (socket === ws) failConnection('无法连接设备，请检查网络后重试');
    };
    ws.onmessage = (e) => {
      if (socket !== ws) return;
      try {
        if (typeof e.data === 'string') {
          const v = JSON.parse(e.data);
          if (v.op === 'hello') {
            if (typeof v.connection_id !== 'string' || !v.connection_id) {
              failConnection('设备返回的连接信息无效，请重试');
              return;
            }
            clearTimeout(connectionTimer);
            connectionState = 'connected';
            connectionError = '';
            connection = v.connection_id;
            role = v.role === 'observer' ? 'observer' : 'control';
            if (role === 'observer') {
              messageKind = 'info';
              message =
                '已以只读观察者身份连接：可以查看状态并订阅数据，不能修改设备或升级固件。';
            }
            refresh();
          } else if (v.op === 'subscribed') {
            for (const s of v.streams) streams.set(s.stream_id, s.source);
            message = '订阅已确认';
          } else if (v.event === 'stream.started') {
            const id = v.data?.stream_id,
              name = v.data?.source;
            if (typeof id === 'number' && typeof name === 'string') {
              streams.set(id, name);
              last.delete(id);
              const state = channelStates.get(name);
              if (state) {
                state.parser.reset();
                state.log.resetDecoder();
              }
            }
            message = JSON.stringify(v);
          } else if (v.event === 'stream.gap' || v.event === 'stream.ended') {
            const id = v.data?.stream_id,
              name = streams.get(id),
              state = name ? channelStates.get(name) : undefined;
            terminalListeners.forEach((listener) =>
              listener({ reset: true, source: name })
            );
            if (state) {
              state.parser.reset();
              state.log.resetDecoder();
            } else {
              for (const state of channelStates.values()) {
                state.parser.reset();
                state.log.resetDecoder();
              }
            }
            if (v.event === 'stream.ended') {
              streams.delete(id);
              last.delete(id);
              const reason = String(v.data?.reason || '');
              reportFault('warn', `数据流已停止（${name || id}）：${EVENT_HINTS[reason] || reason || '未知原因'}`);
            }
            message = JSON.stringify(v);
            if (v.event === 'stream.gap') {
              const reason = String(v.data?.reason || '');
              reportFault('warn', `数据流中断（${name || id}）：${EVENT_HINTS[reason] || reason || '数据不完整'}`);
            }
          } else if (v.error || v.op === 'error') {
            if (connectionState === 'connecting') {
              const code = v.error?.code ?? v.code;
              if (code === 'connection_busy' && !asObserver) {
                // 控制权被其他客户端、GDB、烧录或维护占用时，自动尝试只读观察者。
                clearTimeout(connectionTimer);
                socket = null;
                try {
                  ws.close();
                } catch {
                  // 旧 socket 已关闭时忽略。
                }
                openSocket(true);
                return;
              }
              failConnection(
                code === 'connection_busy'
                  ? '设备控制权或观察席位已被占用（可能有其他客户端、GDB 或烧录任务），请稍后重试'
                  : '设备拒绝连接，请检查客户端版本后重试',
                code === 'connection_busy'
              );
            } else {
              const code = String(v.error?.code ?? v.code ?? 'protocol_error');
              const raw = String(v.error?.message ?? v.message ?? code);
              reportFault('error', `设备报错（${code}）：${friendly(code, raw)}`);
              message = JSON.stringify(v);
            }
          } else if (v.event === 'job.progress') {
            const d = v.data || {};
            if (job && Number(d.job_id) === Number(job.job_id))
              job = { ...job, ...d };
            else if (typeof d.job_id === 'number') job = d;
            if (
              (flashPhase === 'uploading' || flashPhase === 'running') &&
              typeof d.bytes_written === 'number'
            ) {
              const written = Number(d.bytes_written);
              const total = Number(d.bytes_total || flashTotalBytes);
              if (written > flashUploadedBytes) flashUploadedBytes = written;
              if (flashPhase === 'running' && total > 0)
                flashMessage = `正在烧录：已写入 ${written}/${total} 字节（${d.state || 'running'}）`;
            }
            if (
              d.state === 'failed' &&
              flashPhase !== 'failed' &&
              flashPhase !== 'succeeded'
            ) {
              const reason = String(d.error || 'failed');
              flashPhase = 'failed';
              flashError = friendly(reason, '烧录失败：' + reason);
              flashMessage = flashError;
              reportFault('error', flashError);
            }
            if (d.state !== 'failed') message = JSON.stringify(v);
          } else if (v.event === 'maintenance.state') {
            const active = v.data?.active === true;
            status = { ...status, maintenance: active };
            if (active) {
              messageKind = 'info';
              message =
                '固件升级维护中：RTT 与内存采样已暂停，UART 接收（如已开启）继续；升级结束前请勿刷新页面。';
              reportFault(
                'warn',
                '固件升级维护窗口开始：RTT 日志与内存采样暂停，UART 接收（如已开启）继续。'
              );
            } else {
              messageKind = 'success';
              message = '固件升级维护已结束，RTT 与内存采样可以恢复。';
            }
            refresh();
          } else if (v.event === 'target.state') {
            const d = v.data || {};
            const wasConnected = status?.target_connected === true;
            const execution =
              typeof d.target_execution === 'string'
                ? d.target_execution
                : 'unknown';
            if (wasConnected && d.target_connected === false) {
              messageKind = 'info';
              message = '目标板已断开，正在刷新状态…';
              reportFault('warn', '目标板连接已中断（复位、烧录或接线松动后会自动重连）');
            } else if (!wasConnected && d.target_connected === true) {
              messageKind = 'success';
              message =
                execution === 'running'
                  ? '目标板已连接，CPU 正在运行（硬件调试状态查询）。'
                  : execution === 'halted'
                    ? '目标板已连接，但 CPU 当前处于暂停（halted）状态。'
                    : '目标板已连接，当前运行态未知。';
            } else if (wasConnected && d.target_connected === true) {
              if (execution === 'running') {
                messageKind = 'success';
                message = '目标 CPU 正在运行（硬件调试状态查询）。';
              } else if (execution === 'halted') {
                messageKind = 'info';
                message = '目标 CPU 当前处于暂停（halted）状态，并非正在运行。';
              }
            }
            status = {
              ...status,
              ...(typeof d.target_state === 'string'
                ? { target_state: d.target_state }
                : {}),
              target_connected: d.target_connected === true,
              target_execution: execution
            };
            refresh();
          } else if (v.event === 'control.changed') {
            if (v.data?.state === 'released') {
              messageKind = 'info';
              message =
                role === 'observer'
                  ? '控制者已断开；当前仍是只读观察者，如需操作请断开后重新连接取得控制权。'
                  : '控制连接已释放，其他客户端可以接管。';
            }
            refresh();
          } else if (v.event) refresh();
          return;
        }
        const p = packet(e.data);
        draw();
        const streamSource = streams.get(p.id);
        if (!streamSource) return;
        terminalListeners.forEach((listener) =>
          listener({ source: streamSource, packet: p })
        );
        const state = channelStates.get(streamSource);
        if (!state) return;
        const prev = last.get(p.id);
        if (discontinuity(prev, p)) {
          state.parser.reset();
          state.log.resetDecoder();
          message = '数据流出现中断，已丢弃不完整帧';
        }
        last.set(p.id, {
          sequence: p.sequence,
          position: p.position,
          length: p.payload.length
        });
        if (p.kind === 1) {
          if (state.usage === 'log') {
            state.log.feed(p.payload);
            if (!paused && streamSource === source)
              logText = state.log.text.slice(-20000);
          } else {
            state.parser.feed(p.payload);
            if (!paused && streamSource === source) {
              samples = state.samples;
              draw();
            }
          }
        } else if (p.kind === 2) {
          const value = sampleRecord(p.payload, 1, sampleType);
          readResult = '采样值: ' + value;
          state.samples.push([value]);
          if (!paused && streamSource === source) {
            samples = state.samples;
            draw();
          }
        }
      } catch (err) {
        report(err);
      }
    };
  }
  function connect() {
    if (connectionState === 'connecting' || connectionState === 'connected')
      return;
    disconnect();
    connectionState = 'connecting';
    openSocket(false);
  }
  function subscribe() {
    if (!connection || !socket) throw Error('请先连接');
    let state = channelStates.get(source);
    const count = source.startsWith('memory/') ? 1 : Number(columns);
    if (
      !state ||
      state.usage !== usage ||
      state.format !== format ||
      state.columns !== count
    ) {
      const retained = new Samples(count),
        retainedLog = new LogBuffer();
      state = {
        usage,
        format,
        columns: count,
        samples: retained,
        log: retainedLog,
        parser: new Parser(format, count, (r) => retained.push(r))
      };
      channelStates.set(source, state);
    }
    samples = state.samples;
    log = state.log;
    parser = state.parser;
    logText = log.text.slice(-20000);
    curveVisible = Array(samples.columns).fill(true);
    socket.send(
      JSON.stringify({
        op: 'subscribe',
        request_id: requestId(),
        sources: [source]
      })
    );
  }
  let revision = $state(0);
  let frame = 0;
  function draw() {
    if (frame) return;
    frame = requestAnimationFrame(() => {
      frame = 0;
      revision++;
      paint();
    });
  }
  function paint() {
    const plotted = channelStates.get(plotSource);
    const displayed = plotted?.usage === 'data' ? plotted.samples : samples;
    if (paused) return;
    if (!canvas || !visible || !displayed.count) return;
    const c = canvas.getContext('2d')!;
    c.clearRect(0, 0, canvas.width, canvas.height);
    const step = Math.max(1, Math.ceil(displayed.count / canvas.width));
    let min = Infinity,
      max = -Infinity;
    for (let i = 0; i < displayed.count; i += step)
      for (const x of displayed.row(i)) {
        min = Math.min(min, x);
        max = Math.max(max, x);
      }
    if (!Number.isFinite(min)) return;
    if (max === min) max = min + 1;
    for (let col = 0; col < displayed.columns; col++) {
      if (!curveVisible[col]) continue;
      c.strokeStyle = ['#23b5a5', '#db8054', '#6589dc', '#b274c1'][col % 4];
      c.beginPath();
      for (let i = 0; i < displayed.count; i += step) {
        const x = (i / Math.max(1, displayed.count - 1)) * canvas.width,
          y =
            canvas.height -
            ((displayed.row(i)[col] - min) / (max - min)) * canvas.height;
        i === 0 ? c.moveTo(x, y) : c.lineTo(x, y);
      }
      c.stroke();
    }
  }
  function download(name: string, text: string) {
    const u = URL.createObjectURL(new Blob([text], { type: 'text/plain' }));
    const a = document.createElement('a');
    a.href = u;
    a.download = name;
    a.click();
    URL.revokeObjectURL(u);
  }
  function exportData() {
    if (usage === 'log') download('magiclink-log.txt', log.text);
    else {
      let rows: string[] = [];
      for (let i = 0; i < samples.count; i++)
        rows.push(Array.from(samples.row(i)).join(','));
      download('magiclink-data.csv', rows.join('\n'));
    }
  }
  let selection = 0;
  async function choose(file: File | null) {
    if (!file) return;
    const current = ++selection;
    segments = [];
    variables = [];
    variableRows = [];
    variableChoice = '';
    fileName = '';
    rttAddress = '';
    dwarfMessage = '正在解析 ELF';
    try {
      const parsed = await parseTargetFile(file);
      if (current !== selection) return;
      segments = parsed.segments;
      variables = parsed.variables;
      variableRows = parsed.variableRows;
      fileName = parsed.name;
      rttAddress = parsed.rttAddress;
      dwarfMessage = parsed.dwarfMessage;
      const totalBytes = segments.reduce((sum, seg) => sum + seg.data.length, 0);
      const first = Number(segments[0]?.address ?? 0);
      const lastSeg = segments[segments.length - 1];
      const lastAddr = lastSeg
        ? Number(lastSeg.address) + lastSeg.data.length - 1
        : 0;
      messageKind = 'info';
      message =
        `已解析 ${segments.length} 个可烧录段，共 ${totalBytes} 字节` +
        `（0x${first.toString(16).padStart(8, '0')}–0x${lastAddr.toString(16).padStart(8, '0')}）；` +
        dwarfMessage;
      flashPhase = 'idle';
      flashMessage = `准备就绪：整份程序 ${segments.length} 段，共 ${totalBytes} 字节（将全部写入并校验）`;
      flashError = '';
      flashTotalBytes = totalBytes;
      flashUploadedBytes = 0;
      flashDeviceState = 'unknown';
      flashDeviceMessage = '';
    } catch (error) {
      if (current !== selection) return;
      dwarfMessage = 'ELF 解析失败';
      report(error);
    }
  }
  async function verifyAfterFlash(segmentCount: number, totalBytes: number) {
    flashDeviceState = 'checking';
    flashDeviceMessage = '正在通过硬件调试查询确认目标 CPU 的运行状态…';
    const deadline = Date.now() + 8000;
    let targetState = '';
    let execution = 'unknown';
    while (Date.now() < deadline) {
      await new Promise((r) => setTimeout(r, 500));
      if (disposed) return;
      try {
        await refresh();
      } catch {
        continue;
      }
      targetState = String(status?.target_state || '');
      execution = String(status?.target_execution || 'unknown');
      if (targetState !== 'connected') continue;
      if (execution === 'running') {
        flashDeviceState = 'running';
        flashDeviceMessage = `已确认目标 CPU 正在运行（硬件调试状态查询；${segmentCount} 段，${totalBytes} 字节已写入并校验）。`;
        return;
      }
      if (execution === 'halted') {
        flashDeviceState = 'halted';
        flashDeviceMessage =
          '目标板已重新连接，但 CPU 当前处于暂停（halted）状态，并非正在运行；请检查复位/运行设置后重试。';
        return;
      }
    }
    if (targetState === 'connected') {
      flashDeviceState = 'unconfirmed';
      flashDeviceMessage =
        '目标板已连接，但无法确认 CPU 是否正在运行（运行态未知；可能仍在维护或调试后端未就绪）。请勿据此判断应用运行正常。';
    } else {
      flashDeviceState = 'stopped';
      flashDeviceMessage =
        '未检测到目标板重新连接：请检查供电和 SWD 连接，手动点击“复位运行”后再查看运行态。';
    }
  }
  async function flash() {
    if (flashPhase === 'uploading' || flashPhase === 'running') return;
    if (!connection) {
      flashPhase = 'failed';
      flashError = friendly('control_required', '');
      flashMessage = flashError;
      messageKind = 'error';
      message = flashError;
      return;
    }
    if (role !== 'control') {
      flashPhase = 'failed';
      flashError = friendly('read_only', '');
      flashMessage = flashError;
      messageKind = 'error';
      message = flashError;
      return;
    }
    flashPhase = 'uploading';
    flashError = '';
    flashUploadedBytes = 0;
    const totalBytes = segments.reduce((sum, seg) => sum + seg.data.length, 0);
    flashTotalBytes = totalBytes;
    flashMessage = '正在创建烧录任务';
    try {
      if (!segments.length) throw Error('请先选择 ELF');
      const m = await manifest(segments);
      job = await api('/flash/jobs', 'POST', {
        target_epoch: targetEpoch,
        segments: m
      });
      for (const s of segments) {
        await api(
          `/flash/jobs/${job.job_id}/segments/${s.id}`,
          'PUT',
          s.data,
          true
        );
        flashUploadedBytes += s.data.length;
        flashMessage = `正在上传 ${flashUploadedBytes}/${totalBytes} 字节`;
      }
      flashPhase = 'running';
      flashMessage = '数据已上传，目标正在擦除与写入 Flash';
      const deadline = Date.now() + 120000;
      let lastState: any = null;
      while (Date.now() < deadline) {
        try {
          job = await api('/jobs/' + job.job_id);
        } catch (e) {
          const raw = e instanceof Error ? e.message : String(e);
          if (raw.includes('target_epoch_changed')) {
            await refresh();
          } else {
            throw e;
          }
        }
        lastState = job;
        const state = String(job?.state || '');
        const written = Number(job?.bytes_written || 0);
        if (state === 'succeeded') {
          flashPhase = 'succeeded';
          flashUploadedBytes = written || totalBytes;
          const complete = job?.complete !== false && (written === 0 || written >= totalBytes);
          if (!complete) {
            flashPhase = 'failed';
            flashError = `烧录不完整：只写入 ${written}/${totalBytes} 字节，请重新烧录`;
            flashMessage = flashError;
            messageKind = 'error';
            message = flashError;
            return;
          }
          flashMessage = `烧录成功：整份程序 ${segments.length} 段共 ${totalBytes} 字节已全部写入并通过校验`;
          messageKind = 'success';
          message = flashMessage;
          await verifyAfterFlash(segments.length, totalBytes);
          return;
        }
        if (state === 'failed' || state === 'aborted' || state === 'cancelled') {
          const reason = String(job?.error || job?.failure || state);
          flashPhase = 'failed';
          flashError = friendly(reason, '烧录失败：' + reason);
          flashMessage = flashError;
          messageKind = 'error';
          message = flashError;
          return;
        }
        flashMessage = `正在烧录：已写入 ${written}/${totalBytes} 字节（${state || '处理中'}）`;
        await new Promise((r) => setTimeout(r, 400));
        if (disposed) return;
      }
      flashPhase = 'failed';
      flashError = '等待烧录结果超时，请点击“查询任务”确认目标状态。';
      flashMessage = flashError;
      messageKind = 'error';
      message = flashError;
    } catch (e) {
      const raw = e instanceof Error ? e.message : String(e);
      const parsed = parseErrorText(raw);
      const reason = parsed.code || raw;
      flashPhase = 'failed';
      flashError = friendly(reason, parsed.message || raw);
      flashMessage = flashError;
      messageKind = 'error';
      message = flashError;
      if (parsed.code === 'target_epoch_changed') {
        await refresh();
      }
    }
  }
  async function action(path: string, body: any = {}) {
    // Each click creates a new request_id on the device. Do not let a burst of
    // clicks fill the 8-slot dedup window and hide the real operation result.
    if (actionBusy) return;
    actionBusy = true;
    try {
      const result = await api(path, 'POST', body);
      const hints: Record<string, string> = {
        '/target/connect': '连接目标操作已返回，请查看“运行与故障状态”确认目标连接与运行态。',
        '/target/disconnect': '断开目标操作已返回，请查看“运行与故障状态”确认目标已断开。',
        '/target/halt': '暂停操作已返回，请查看“运行与故障状态”确认是否显示“已暂停（halted）”。',
        '/target/resume': '继续操作已返回，请查看“运行与故障状态”确认是否显示“运行中”。',
        '/target/reset': '复位并运行操作已返回，请查看“运行与故障状态”确认结果。'
      };
      messageKind = 'success';
      message = hints[path] ?? JSON.stringify(result);
      await refresh();
    } catch (e) {
      report(e);
    } finally {
      actionBusy = false;
    }
  }
  async function saveNetwork() {
    try {
      const ap: any = { ssid: apSsid },
        sta: any = { enabled: staEnabled, ssid: staSsid };
      if (apPassword) ap.password = apPassword;
      if (clearStaPassword) sta.password = '';
      else if (staPassword) sta.password = staPassword;
      await api('/network', 'PUT', { ap, sta });
      apPassword = '';
      staPassword = '';
      clearStaPassword = false;
      message = '网络变更已受理，连接可能中断。重新连接后请刷新状态。';
      networkDirty = false;
      networkDraftVersion++;
    } catch (e) {
      report(e);
    }
  }
  async function readMemory() {
    try {
      const size = scalarSizes[type as ScalarType];
      const read = () =>
        api('/memory/read', 'POST', {
          target_epoch: targetEpoch,
          address,
          length: size
        }) as Promise<ArrayBuffer>;
      let b: ArrayBuffer;
      try {
        b = await read();
      } catch (e) {
        const raw = e instanceof Error ? e.message : String(e);
        if (parseErrorText(raw).code !== 'target_epoch_changed')
          throw e;
        if (!(await recoverTargetEpoch())) throw e;
        b = await read();
      }
      const bytes = new Uint8Array(b);
      const value = scalar(bytes, type as ScalarType);
      const hex = Array.from(bytes)
        .map((x) => x.toString(16).padStart(2, '0'))
        .join(' ');
      readResult =
        `地址 ${address}（${type}）= ${value}（位模式 0x${scalarHex(bytes)}，原始字节 ${hex}）`;
    } catch (e) {
      report(e);
    }
  }
  async function sample() {
    try {
      const size = (
        {
          u8: 1,
          i8: 1,
          u16: 2,
          i16: 2,
          u32: 4,
          i32: 4,
          f32: 4,
          f64: 8
        } as Record<string, number>
      )[type];
      sampler = await api('/samplers', 'POST', {
        target_epoch: targetEpoch,
        period_us: Number(period),
        ranges: [{ id: 1, address, length: size }]
      });
      sampleType = type as ScalarType;
      source = sampler.source;

      usage = 'data';
      message = '采样器已创建，请订阅其来源';
    } catch (e) {
      report(e);
    }
  }
  async function configureUart() {
    try {
      await api('/uart/0/config', 'PUT', {
        enabled: uartEnabled,
        baud_rate: Number(baudRate),
        data_bits: Number(dataBits),
        parity,
        stop_bits: Number(stopBits),
        usage: uartUsage,
        rx_gpio: Number(rxGpio)
      });
      message = 'UART 配置已应用';
      await refresh();
    } catch (e) {
      report(e);
    }
  }
  async function configureRtt() {
    try {
      await api('/rtt/config', 'PUT', {
        enabled: rttEnabled,
        control_block_address: rttAddress || null,
        search: { address: rttStart, length: Number(rttLength) },
        poll_period_us: Number(rttPeriod),
        channels: [
          { id: 0, usage: rttUsage0 },
          { id: 1, usage: rttUsage1 }
        ]
      });
      message = 'RTT 配置已应用';
      await refresh();
    } catch (e) {
      report(e);
    }
  }
  function selectVariable() {
    if (variableChoice === '') throw Error('请先选择变量');
    const v = variableRows[Number(variableChoice)]?.variable;
    if (!v || v.address === undefined || v.reason || v.children?.length)
      throw Error('该变量不可直接观测');
    const t =
      v.type === 'pointer'
        ? 'u32'
        : v.type.startsWith('enum:')
          ? v.type.slice(5)
          : v.type;
    if (!(t in scalarSizes)) throw Error('该变量类型不支持直接读取');
    address = '0x' + v.address.toString(16);
    type = t;
  }
  return {
    get ota() {
      return ota;
    },
    set ota(value: typeof ota) {
      ota = value;
    },
    get otaFile() {
      return otaFile;
    },
    set otaFile(value: typeof otaFile) {
      otaFile = value;
    },
    get otaBusy() {
      return otaBusy;
    },
    set otaBusy(value: typeof otaBusy) {
      otaBusy = value;
    },
    get otaPhase() {
      return otaPhase;
    },
    get otaCountdown() {
      return otaCountdown;
    },
    get otaMessage() {
      return otaMessage;
    },
    set otaMessage(value: typeof otaMessage) {
      otaMessage = value;
    },
    get status() {
      return status;
    },
    set status(value: typeof status) {
      status = value;
    },
    get capabilities() {
      return capabilities;
    },
    set capabilities(value: typeof capabilities) {
      capabilities = value;
    },
    get network() {
      return network;
    },
    set network(value: typeof network) {
      network = value;
    },
    get scan() {
      return scan;
    },
    set scan(value: typeof scan) {
      scan = value;
    },
    get socket() {
      return socket;
    },
    set socket(value: typeof socket) {
      socket = value;
    },
    get connection() {
      return connection;
    },
    set connection(value: typeof connection) {
      connection = value;
    },
    get message() {
      return message;
    },
    set message(value: typeof message) {
      message = value;
    },
    get fileName() {
      return fileName;
    },
    set fileName(value: typeof fileName) {
      fileName = value;
    },
    get segments() {
      return segments;
    },
    set segments(value: typeof segments) {
      segments = value;
    },
    get targetEpoch() {
      return targetEpoch;
    },
    set targetEpoch(value: typeof targetEpoch) {
      targetEpoch = value;
    },
    get job() {
      return job;
    },
    set job(value: typeof job) {
      job = value;
    },
    get flashPhase() {
      return flashPhase;
    },
    get flashMessage() {
      return flashMessage;
    },
    get flashError() {
      return flashError;
    },
    get flashTotalBytes() {
      return flashTotalBytes;
    },
    get flashUploadedBytes() {
      return flashUploadedBytes;
    },
    get flashDeviceState() {
      return flashDeviceState;
    },
    get flashDeviceMessage() {
      return flashDeviceMessage;
    },
    get messageKind() {
      return messageKind;
    },
    set messageKind(value: typeof messageKind) {
      messageKind = value;
    },
    get faults() {
      return faults;
    },
    clearFaults() {
      faults = [];
    },
    get apSsid() {
      return apSsid;
    },
    set apSsid(value: typeof apSsid) {
      apSsid = value;
    },
    get apPassword() {
      return apPassword;
    },
    set apPassword(value: typeof apPassword) {
      apPassword = value;
    },
    get staSsid() {
      return staSsid;
    },
    set staSsid(value: typeof staSsid) {
      staSsid = value;
    },
    get staPassword() {
      return staPassword;
    },
    set staPassword(value: typeof staPassword) {
      staPassword = value;
    },
    get staEnabled() {
      return staEnabled;
    },
    set staEnabled(value: typeof staEnabled) {
      staEnabled = value;
    },
    get clearStaPassword() {
      return clearStaPassword;
    },
    set clearStaPassword(value: typeof clearStaPassword) {
      clearStaPassword = value;
    },
    get channels() {
      return channels;
    },
    set channels(value: typeof channels) {
      channels = value;
    },
    get source() {
      return source;
    },
    set source(value: typeof source) {
      source = value;
    },
    get usage() {
      return usage;
    },
    set usage(value: typeof usage) {
      usage = value;
    },
    get format() {
      return format;
    },
    set format(value: typeof format) {
      format = value;
    },
    get columns() {
      return columns;
    },
    set columns(value: typeof columns) {
      columns = value;
    },
    get frequency() {
      return frequency;
    },
    set frequency(value: typeof frequency) {
      frequency = value;
    },
    get paused() {
      return paused;
    },
    set paused(value: typeof paused) {
      paused = value;
    },
    get visible() {
      return visible;
    },
    set visible(value: typeof visible) {
      visible = value;
    },
    get canvas() {
      return canvas;
    },
    set canvas(value: typeof canvas) {
      canvas = value;
    },
    get samples() {
      revision;
      return samples;
    },
    set samples(value: typeof samples) {
      samples = value;
    },
    get log() {
      return log;
    },
    set log(value: typeof log) {
      log = value;
    },
    get logText() {
      return logText;
    },
    set logText(value: typeof logText) {
      logText = value;
    },
    get parser() {
      return parser;
    },
    set parser(value: typeof parser) {
      parser = value;
    },
    get streams() {
      return streams;
    },
    set streams(value: typeof streams) {
      streams = value;
    },
    get last() {
      return last;
    },
    set last(value: typeof last) {
      last = value;
    },
    get address() {
      return address;
    },
    set address(value: typeof address) {
      address = value;
    },
    get type() {
      return type;
    },
    set type(value: typeof type) {
      type = value;
    },
    get period() {
      return period;
    },
    set period(value: typeof period) {
      period = value;
    },
    get readResult() {
      return readResult;
    },
    set readResult(value: typeof readResult) {
      readResult = value;
    },
    get sampler() {
      return sampler;
    },
    set sampler(value: typeof sampler) {
      sampler = value;
    },
    get channelStates() {
      return channelStates;
    },
    set channelStates(value: typeof channelStates) {
      channelStates = value;
    },
    get variables() {
      return variables;
    },
    set variables(value: typeof variables) {
      variables = value;
    },
    get variableRows() {
      return variableRows;
    },
    set variableRows(value: typeof variableRows) {
      variableRows = value;
    },
    get variableChoice() {
      return variableChoice;
    },
    set variableChoice(value: typeof variableChoice) {
      variableChoice = value;
    },
    get dwarfMessage() {
      return dwarfMessage;
    },
    set dwarfMessage(value: typeof dwarfMessage) {
      dwarfMessage = value;
    },
    get deviceId() {
      return deviceId;
    },
    set deviceId(value: typeof deviceId) {
      deviceId = value;
    },
    get curveVisible() {
      return curveVisible;
    },
    set curveVisible(value: typeof curveVisible) {
      curveVisible = value;
    },
    get uartEnabled() {
      return uartEnabled;
    },
    set uartEnabled(value: typeof uartEnabled) {
      uartEnabled = value;
    },
    get baudRate() {
      return baudRate;
    },
    set baudRate(value: typeof baudRate) {
      baudRate = value;
    },
    get dataBits() {
      return dataBits;
    },
    set dataBits(value: typeof dataBits) {
      dataBits = value;
    },
    get parity() {
      return parity;
    },
    set parity(value: typeof parity) {
      parity = value;
    },
    get stopBits() {
      return stopBits;
    },
    set stopBits(value: typeof stopBits) {
      stopBits = value;
    },
    get rxGpio() {
      return rxGpio;
    },
    set rxGpio(value: typeof rxGpio) {
      rxGpio = value;
    },
    get uartUsage() {
      return uartUsage;
    },
    set uartUsage(value: typeof uartUsage) {
      uartUsage = value;
    },
    get rttEnabled() {
      return rttEnabled;
    },
    set rttEnabled(value: typeof rttEnabled) {
      rttEnabled = value;
    },
    get rttAddress() {
      return rttAddress;
    },
    set rttAddress(value: typeof rttAddress) {
      rttAddress = value;
    },
    get rttStart() {
      return rttStart;
    },
    set rttStart(value: typeof rttStart) {
      rttStart = value;
    },
    get rttLength() {
      return rttLength;
    },
    set rttLength(value: typeof rttLength) {
      rttLength = value;
    },
    get rttPeriod() {
      return rttPeriod;
    },
    set rttPeriod(value: typeof rttPeriod) {
      rttPeriod = value;
    },
    get rttUsage0() {
      return rttUsage0;
    },
    set rttUsage0(value: typeof rttUsage0) {
      rttUsage0 = value;
    },
    get rttUsage1() {
      return rttUsage1;
    },
    set rttUsage1(value: typeof rttUsage1) {
      rttUsage1 = value;
    },
    get sampleType() {
      return sampleType;
    },
    set sampleType(value: typeof sampleType) {
      sampleType = value;
    },
    refreshOta,
    get plotSource() {
      return plotSource;
    },
    set plotSource(value: string) {
      plotSource = value;
    },
    get streamRevision() {
      return revision;
    },
    invalidateStreams() {
      revision++;
    },
    chooseFirmware,
    updateFirmware,
    requestId,
    report,
    api,
    refresh,
    connect,
    listenTerminal(listener: (event: TerminalEvent) => void) {
      terminalListeners.add(listener);
      return () => {
        terminalListeners.delete(listener);
      };
    },
    subscribeSource(source: string) {
      if (!connection || !socket || socket.readyState !== WebSocket.OPEN)
        throw Error('请先连接设备');
      socket.send(
        JSON.stringify({
          op: 'subscribe',
          request_id: requestId(),
          sources: [source]
        })
      );
    },
    disconnect,
    get connectionState() {
      return connectionState;
    },
    get role() {
      return role;
    },
    get actionBusy() {
      return actionBusy;
    },
    get isObserver() {
      return role === 'observer';
    },
    get connectionError() {
      return connectionError;
    },
    subscribe,
    draw,
    download,
    exportData,
    choose,
    flash,
    action,
    saveNetwork,
    markNetworkDirty,
    readMemory,
    sample,
    configureUart,
    configureRtt,
    selectVariable,
    start() {
      void refresh();
    },
    dispose() {
      disposed = true;
      disconnect();
      terminalListeners.clear();
      if (frame) cancelAnimationFrame(frame);
    }
  };
}
export type DeviceSession = ReturnType<typeof createSession>;
export function useSession(): DeviceSession {
  return getContext<DeviceSession>(SESSION);
}
