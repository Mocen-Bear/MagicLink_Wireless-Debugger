/* Shared client for the MagicLink board HTTP API, plus a fleet-aware session
 * helper used by the orchestration scripts.
 *
 * Every mutation needs the 16-hex-digit X-MagicLink-Connection of a live
 * WebSocket (and, when a fleet lease is active, the matching
 * X-MagicLink-Lease header). This module hides both and tracks the idempotency
 * key (X-MagicLink-Request) for JSON mutations and binary uploads. */
import assert from 'node:assert/strict';

export class BoardSession {
  constructor(base, {lease = null, timeoutMs = 30000, log = () => {}} = {}) {
    this.base = base.replace(/\/$/, '');
    this.lease = lease;
    this.timeoutMs = timeoutMs;
    this.log = log;
    this.connectionId = null;
    this.ws = null;
    this.serial = 0;
    this.others = [];
  }

  async connect() {
    const url = this.base.replace(/^http/, 'ws') + '/api/v1/stream';
    const ws = new WebSocket(url);
    this.ws = ws;
    ws.addEventListener('message', event => {
      let message;
      try { message = JSON.parse(event.data); } catch { return; }
      if (message.op) {
        this.others.push(message);
        if (this.others.length > 64) this.others.shift();
      }
    });
    const hello = await new Promise((resolve, reject) => {
      const timer = setTimeout(() => reject(new Error('websocket hello timeout')), 6000);
      ws.addEventListener('open', () => ws.send(JSON.stringify({op: 'hello', version: 1})), {once: true});
      ws.addEventListener('error', () => { clearTimeout(timer); reject(new Error('websocket error')); }, {once: true});
      ws.addEventListener('message', event => {
        const message = JSON.parse(event.data);
        if (message.op === 'hello') { clearTimeout(timer); resolve(message); }
        else if (message.op === 'error') { clearTimeout(timer); reject(new Error('hello rejected: ' + JSON.stringify(message))); }
      });
    });
    assert.ok(hello.connection_id, 'hello must return connection_id');
    this.connectionId = hello.connection_id;
    this.log('control', {connection_id: this.connectionId, base: this.base});
    return this.connectionId;
  }

  headers(extra = {}, {binary = false, method = 'GET'} = {}) {
    const headers = {...extra};
    if (this.connectionId) headers['X-MagicLink-Connection'] = this.connectionId;
    if (this.lease) headers['X-MagicLink-Lease'] = this.lease;
    if (method !== 'GET' && method !== 'HEAD' && method !== 'DELETE') {
      headers['X-MagicLink-Request'] ??= `fleet-${Date.now()}-${++this.serial}`;
    }
    if (binary) headers['Content-Type'] = 'application/octet-stream';
    return headers;
  }

  async request(path, {method = 'GET', body, binary = false, extra = {}, expect = 200} = {}) {
    const headers = this.headers(extra, {binary, method});
    if (body !== undefined && !binary) headers['Content-Type'] = 'application/json';
    const response = await fetch(this.base + '/api/v1' + path, {
      method,
      headers,
      body: body === undefined ? undefined : binary ? body : JSON.stringify(body),
      signal: AbortSignal.timeout(this.timeoutMs),
    });
    const text = await response.text();
    if (expect === 'any') return {status: response.status, text, json: () => text ? JSON.parse(text) : null};
    if (expect !== null && expect !== undefined) {
      if (typeof expect === 'function') {
        expect(response.status, text);
      } else if (response.status !== expect) {
        throw new Error(`${method} ${path} -> HTTP ${response.status}: ${text.slice(0, 400)}`);
      }
    }
    return {status: response.status, text, json: () => text ? JSON.parse(text) : null};
  }

  async get(path) {
    return (await this.request(path)).json();
  }

  async post(path, body = {}) {
    return (await this.request(path, {method: 'POST', body})).json();
  }

  async put(path, body) {
    return (await this.request(path, {method: 'PUT', body})).json();
  }

  async delete(path, body) {
    return (await this.request(path, {method: 'DELETE', body})).json();
  }

  /* Binary uploads need a stable X-MagicLink-Request and, for flash segments,
   * the X-MagicLink-Request is also used for dedup across retries. */
  async putBinary(path, data) {
    const response = await this.request(path, {method: 'PUT', body: data, binary: true});
    return response.json();
  }

  async reserveLease(owner, seconds = 60) {
    const result = await this.request('/fleet/lease', {method: 'POST', body: {owner, seconds}, expect: 'any'});
    const body = result.json();
    if (result.status === 200) {
      this.lease = owner; // subsequent mutations carry the matching lease header
      return {ok: true, body};
    }
    if (result.status === 409) return {ok: false, body, status: 409};
    throw new Error(`lease -> HTTP ${result.status}: ${result.text.slice(0, 300)}`);
  }

  async releaseLease(owner) {
    const result = await this.request('/fleet/lease', {method: 'DELETE', body: {owner}, expect: 'any'});
    if (result.status === 200 || result.status === 409) this.lease = null;
    return result;
  }

  async close() {
    try { this.ws?.close(); } catch {}
    this.ws = null;
    this.connectionId = null;
  }
}

export const delay = ms => new Promise(resolve => setTimeout(resolve, ms));
