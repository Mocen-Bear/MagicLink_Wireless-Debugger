<script lang="ts">
  import { page } from '$app/state';
  import { workspaces, activeTab } from '$lib/workspaces';
  import ContinuousWorkspace from '$lib/components/ContinuousWorkspace.svelte';
  import { Button } from '$lib/components/ui/button';
  import Panel from '$lib/components/Panel.svelte';
  import { useSession } from '$lib/session.svelte';
  import Network from '$lib/panels/Network.svelte';
  import Update from '$lib/panels/Update.svelte';
  const s = useSession();
  const workspace = workspaces[2];
  const tab = $derived(activeTab(workspace, page.url));
</script>

<ContinuousWorkspace {workspace}>
  <section
    id="section-overview"
    data-section="overview"
    aria-labelledby="tab-overview"
  >
    <Panel
      ><h2 class="panel-title">MagicLink 设备</h2>
      <dl class="grid grid-cols-2 gap-3 text-sm">
        <dt>设备 ID</dt>
        <dd>{s.deviceId}</dd>
        <dt>固件版本</dt>
        <dd>{s.ota.version || '—'}</dd>
        <dt>运行分区</dt>
        <dd>{s.ota.partition || '—'}</dd>
        <dt>启动状态</dt>
        <dd>{s.ota.ready ? '就绪' : '等待设备'}</dd>
        <dt>AP 地址</dt>
        <dd>{s.network.ap?.ip || '—'}</dd>
        <dt>STA 地址</dt>
        <dd>{s.network.sta?.ip || '未连接'}</dd>
      </dl>
      <details>
        <summary>设备状态与能力</summary>
        <pre>{JSON.stringify(
            { status: s.status, capabilities: s.capabilities },
            null,
            2
          )}</pre>
      </details></Panel
    >
  </section>
  <section
    id="section-network"
    data-section="network"
    aria-labelledby="tab-network"
  >
    <Network />
  </section>
  <section
    id="section-update"
    data-section="update"
    aria-labelledby="tab-update"
  >
    <Update />
  </section>
</ContinuousWorkspace>
