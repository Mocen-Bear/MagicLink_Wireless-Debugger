<script lang="ts">
  import { Button } from '$lib/components/ui/button';
  import type { TerminalModule } from '$lib/terminal.svelte';
  let { module }: { module: TerminalModule } = $props();
</script>

<div class="flex flex-wrap items-center justify-between gap-3">
  <div>
    <h3 class="!pt-0 text-base font-semibold">{module.title}</h3>
    <span class="text-xs text-muted-foreground"
      >{module.active ? module.appliedSource : '未订阅'}</span
    >
  </div>
  <div class="row">
    <Button variant="outline" onclick={() => (module.paused = !module.paused)}
      >{module.paused ? '恢复显示' : '暂停显示'}</Button
    ><Button variant="outline" onclick={module.clear}>清空</Button><Button
      variant="outline"
      onclick={module.exportData}>导出</Button
    >
  </div>
</div>
