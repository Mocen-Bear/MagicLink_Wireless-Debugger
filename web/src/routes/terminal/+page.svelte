<script lang="ts">
  import { workspaces } from '$lib/workspaces';
  import ContinuousWorkspace from '$lib/components/ContinuousWorkspace.svelte';
  import { useTerminalModules } from '$lib/terminal.svelte';
  import Display from '$lib/panels/Display.svelte';
  import Log from '$lib/panels/Log.svelte';
  import Plot from '$lib/panels/Plot.svelte';
  import Channels from '$lib/panels/Channels.svelte';
  const terminal = useTerminalModules();
  const workspace = workspaces[1];
</script>

<ContinuousWorkspace {workspace}>
  <section
    id="section-display"
    data-section="display"
    aria-labelledby="tab-display"
  >
    <Display />
  </section>
  <section
    id="section-logs"
    data-section="logs"
    aria-labelledby="tab-logs"
    class="page-panels"
  >
    {#each terminal.modules.filter((module) => module.kind === 'log') as module (module.id)}<Log
        {module}
      />{/each}{#if !terminal.modules.some((module) => module.kind === 'log')}<p
        class="text-sm text-muted-foreground"
      >
        尚未添加日志模块
      </p>{/if}
  </section>
  <section
    id="section-plot"
    data-section="plot"
    aria-labelledby="tab-plot"
    class="page-panels"
  >
    {#each terminal.modules.filter((module) => module.kind === 'plot') as module (module.id)}<Plot
        {module}
      />{/each}{#if !terminal.modules.some((module) => module.kind === 'plot')}<p
        class="text-sm text-muted-foreground"
      >
        尚未添加绘图模块
      </p>{/if}
  </section>
  <section
    id="section-channels"
    data-section="channels"
    aria-labelledby="tab-channels"
  >
    <Channels />
  </section>
</ContinuousWorkspace>
