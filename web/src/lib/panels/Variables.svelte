<script lang="ts">
  import { useSession } from '$lib/session.svelte';
  import { Button } from '$lib/components/ui/button';
  import { Input } from '$lib/components/ui/input';
  import Panel from '$lib/components/Panel.svelte';
  const s = useSession();
</script>

<Panel
  ><h2 class="panel-title">内存观测</h2>

  <p>{s.dwarfMessage}</p>
  <div class="row">
    <select aria-label="ELF 变量" bind:value={s.variableChoice}
      ><option value="">选择 ELF 变量</option
      >{#each s.variableRows as row, i}<option value={String(i)}
          >{row.label}</option
        >{/each}</select
    ><Button
      variant="outline"
      onclick={() => {
        try {
          s.selectVariable();
        } catch (e) {
          s.report(e);
        }
      }}>使用变量地址</Button
    >
  </div>
  <div class="row">
    <label>地址<Input bind:value={s.address} /></label><label
      >类型<select bind:value={s.type}
        >{#each ['u8', 'i8', 'u16', 'i16', 'u32', 'i32', 'f32', 'f64'] as t}<option
            >{t}</option
          >{/each}</select
      ></label
    ><label>周期 μs<Input type="number" bind:value={s.period} /></label><Button
      variant="outline"
      onclick={s.readMemory}>读取一次</Button
    ><Button variant="outline" onclick={s.sample}>创建采样</Button
    >{#if s.sampler}<Button
        variant="outline"
        onclick={async () => {
          try {
            await s.api('/samplers/' + s.sampler.sampler_id, 'DELETE');
            s.sampler = null;
          } catch (e) {
            s.report(e);
          }
        }}>停止采样</Button
      >{/if}
  </div>
  {#if s.readResult}
    {@const hex = /0x[0-9a-fA-F]+/.exec(s.readResult)?.[0] ?? ''}
    {@const raw = /原始字节\s*([^）]*)/.exec(s.readResult)?.[1]?.trim() ?? ''}
    <p
      role="status"
      class="rounded-md border border-primary/20 bg-primary/5 px-3 py-2 font-mono text-sm break-all"
    >
      {s.readResult}
    </p>
    <details class="text-xs text-muted-foreground">
      <summary>原始十六进制与字节</summary>
      <pre>{hex || '—'} {raw || ''}</pre>
    </details>
  {:else}
    <p class="text-xs text-muted-foreground">
      点击“读取一次”读取当前地址；结果为十进制数值，并附原始位模式的十六进制表示与原始字节，便于对照内存。
    </p>
  {/if}</Panel
>
