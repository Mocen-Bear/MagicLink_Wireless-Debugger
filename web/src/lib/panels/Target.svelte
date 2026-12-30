<script lang="ts">
  import { useSession } from '$lib/session.svelte';
  import { Button } from '$lib/components/ui/button';
  import { Input } from '$lib/components/ui/input';
  import Panel from '$lib/components/Panel.svelte';
  const s = useSession();
</script>

<Panel
  ><h2 class="panel-title">目标控制</h2>
  <div class="row" aria-busy={s.actionBusy}>
    {#each ['connect', 'disconnect', 'halt', 'resume'] as op}<Button
        variant="outline"
        disabled={s.actionBusy}
        onclick={() => s.action('/target/' + op)}
        >{(
          {
            connect: '连接目标',
            disconnect: '断开目标',
            halt: '暂停',
            resume: '继续'
          } as any
        )[op]}</Button
      >{/each}<Button
      variant="outline"
      disabled={s.actionBusy}
      onclick={() => s.action('/target/reset', { run: true })}>复位运行</Button
    >
  </div>
  {#if s.actionBusy}<p role="status" class="mt-2 text-sm text-muted-foreground">正在执行，请稍候…</p>{/if}
</Panel>
