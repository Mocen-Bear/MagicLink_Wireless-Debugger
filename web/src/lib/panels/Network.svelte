<script lang="ts">
  import { useSession } from '$lib/session.svelte';
  import { Button } from '$lib/components/ui/button';
  import { Input } from '$lib/components/ui/input';
  import { Badge } from '$lib/components/ui/badge';
  import Panel from '$lib/components/Panel.svelte';
  const s = useSession();
  let scanning = $state(false),
    scanned = $state(false),
    saving = $state(false);
  let scanError = $state('');
  const networks = $derived.by(() => {
    const found = new Map<
      string,
      { ssid: string; rssi: number; authmode: number }
    >();
    for (const item of s.scan)
      if (
        item.ssid &&
        (!found.has(item.ssid) || item.rssi > found.get(item.ssid)!.rssi)
      )
        found.set(item.ssid, item);
    return [...found.values()].sort((a, b) => b.rssi - a.rssi);
  });
  async function scan() {
    if (scanning) return;
    scanning = true;
    scanError = '';
    try {
      s.scan = (await s.api('/network/scan')).networks ?? [];
      scanned = true;
    } catch (error) {
      scanError = error instanceof Error ? error.message : String(error);
    } finally {
      scanning = false;
    }
  }
  async function save() {
    if (saving) return;
    saving = true;
    try {
      await s.saveNetwork();
    } finally {
      saving = false;
    }
  }
</script>

<Panel>
  <div class="flex flex-wrap items-center justify-between gap-3">
    <h2 class="panel-title">Wi-Fi 网络</h2>
    <span class="text-xs text-muted-foreground"
      >{s.connection ? '可配置' : '连接设备后可保存'}</span
    >
  </div>
  <form
    oninput={s.markNetworkDirty}
    class="space-y-5"
    onsubmit={(event) => {
      event.preventDefault();
      void save();
    }}
  >
    <div class="grid gap-5 xl:grid-cols-2">
      <section
        class="min-w-0 space-y-5 rounded-xl border p-4 sm:p-5"
        aria-label="AP 热点设置"
      >
        <div class="flex items-start justify-between gap-3">
          <div>
            <h3 class="!pt-0">AP 热点</h3>
            <p class="mt-1 font-mono text-xs text-muted-foreground">
              {s.network.ap?.ip || '—'}
            </p>
          </div>
          <Badge variant="secondary">{s.network.ap?.ip ? '运行中' : '—'}</Badge>
        </div>
        <fieldset class="space-y-4" disabled={saving}>
          <label
            >AP 名称<Input
              bind:value={s.apSsid}
              maxlength={32}
              autocomplete="off"
            /></label
          >
          <label
            >AP 新密码
            <div class="mt-1.5 flex gap-2">
              <Input
                type="password"
                aria-label="AP 新密码"
                bind:value={s.apPassword}
                placeholder="留空保持不变"
                autocomplete="new-password"
              />
            </div></label
          >
        </fieldset>
      </section>
      <section
        class="min-w-0 space-y-5 rounded-xl border p-4 sm:p-5"
        aria-label="STA 联网设置"
      >
        <div class="flex items-start justify-between gap-3">
          <div>
            <h3 class="!pt-0">STA 联网</h3>
            <p class="mt-1 break-all font-mono text-xs text-muted-foreground">
              {s.network.sta?.connected ? s.network.sta.ip : '—'}
            </p>
          </div>
          <Badge variant={s.network.sta?.connected ? 'default' : 'secondary'}
            >{s.network.sta?.connected
              ? '已连接'
              : s.network.sta?.enabled
                ? '未连接'
                : '未启用'}</Badge
          >
        </div>
        <label class="check !py-0"
          ><input
            type="checkbox"
            bind:checked={s.staEnabled}
            disabled={saving}
          />启用 STA</label
        >
        <fieldset
          class="space-y-4 disabled:opacity-50"
          disabled={!s.staEnabled || saving}
        >
          <div class="flex items-end gap-2">
            <label class="min-w-0 flex-1"
              >STA 名称<Input
                bind:value={s.staSsid}
                maxlength={32}
                placeholder="输入或扫描选择"
                autocomplete="off"
              /></label
            ><Button variant="outline" disabled={scanning} onclick={scan}
              >{scanning ? '扫描中…' : '扫描网络'}</Button
            >
          </div>
          {#if scanError}<p role="alert" class="text-xs text-destructive">
              {scanError}
            </p>{/if}
          {#if networks.length}<div
              class="max-h-52 overflow-y-auto rounded-lg border"
              aria-label="扫描结果"
            >
              {#each networks as network}<button
                  type="button"
                  class="flex w-full items-center justify-between gap-3 border-b px-3 py-2.5 text-left text-sm last:border-0 hover:bg-muted"
                  class:bg-accent={s.staSsid === network.ssid}
                  aria-pressed={s.staSsid === network.ssid}
                  onclick={() => {
                    s.staSsid = network.ssid;
                    s.markNetworkDirty();
                    s.clearStaPassword = network.authmode === 0;
                    s.staPassword = '';
                  }}
                  ><span class="min-w-0 truncate">{network.ssid}</span><span
                    class="shrink-0 text-xs text-muted-foreground"
                    >{network.authmode === 0 ? '开放' : '加密'} · {network.rssi} dBm</span
                  ></button
                >{/each}
            </div>{:else if scanned && !scanning}<p
              role="status"
              class="text-xs text-muted-foreground"
            >
              未发现网络，可手动输入名称
            </p>{/if}
          <label
            >STA 密码
            <div class="mt-1.5 flex gap-2">
              <Input
                type="password"
                aria-label="STA 密码"
                disabled={s.clearStaPassword}
                bind:value={s.staPassword}
                placeholder={s.clearStaPassword
                  ? '开放网络，无需密码'
                  : '留空保持不变'}
                autocomplete="new-password"
              />
            </div></label
          >
          <label class="check !py-0"
            ><input
              type="checkbox"
              bind:checked={s.clearStaPassword}
            />开放网络（清空已保存密码）</label
          >
        </fieldset>
      </section>
    </div>
    <div class="flex flex-wrap items-center justify-end gap-3 border-t pt-4">
      <Button type="submit" disabled={!s.connection || saving}
        >{saving ? '正在保存…' : '保存并应用'}</Button
      >
    </div>
  </form>
</Panel>
