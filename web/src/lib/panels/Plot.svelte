<script lang="ts">
  import { untrack } from 'svelte';
  import Panel from '$lib/components/Panel.svelte';
  import TerminalActions from '$lib/components/TerminalActions.svelte';
  import type { TerminalModule } from '$lib/terminal.svelte';
  let { module }: { module: TerminalModule } = $props();
  $effect(() => {
    if (module.canvas) untrack(() => module.draw());
  });
</script>

<article aria-label={module.title} data-module={module.id}>
  <Panel
    ><TerminalActions {module} />
    <div class="row">
      {#each module.curveVisible as shown, i}<label class="check"
          ><input
            type="checkbox"
            checked={shown}
            onchange={(event) => {
              module.curveVisible[i] = event.currentTarget.checked;
              module.draw();
            }}
          />曲线 {i + 1}</label
        >{/each}
    </div>
    <canvas width="1000" height="240" bind:this={module.canvas}></canvas>
    <p class="text-xs text-muted-foreground">
      {module.samples.count} 组已保留 · {module.frequency > 0
        ? `${(Math.max(0, module.samples.count - 1) / module.frequency).toFixed(3)} 秒`
        : '采样序号'}
    </p>
  </Panel>
</article>
