<script lang="ts">
  import { useTerminalModules } from '$lib/terminal.svelte';
  import { Button } from '$lib/components/ui/button';
  import { Input } from '$lib/components/ui/input';
  import Panel from '$lib/components/Panel.svelte';
  const terminal = useTerminalModules();
</script>

<Panel>
  <div class="flex flex-wrap items-center justify-between gap-3">
    <h2 class="panel-title">显示配置</h2>
    <div class="row">
      <Button variant="outline" onclick={() => terminal.add('log')}
        >添加日志</Button
      ><Button variant="outline" onclick={() => terminal.add('plot')}
        >添加绘图</Button
      >
    </div>
  </div>
  <div class="space-y-4">
    {#each terminal.modules as module (module.id)}
      <form
        aria-label={`${module.title}配置`}
        class="space-y-3 rounded-xl border p-4"
        onsubmit={(event) => {
          event.preventDefault();
          try {
            module.subscribe();
          } catch (error) {
            module.report(error);
          }
        }}
      >
        <div class="flex items-center justify-between">
          <span class="text-sm font-medium"
            >{module.kind === 'log' ? '日志' : '绘图'}</span
          ><Button
            variant="ghost"
            size="sm"
            aria-label={`移除 ${module.title}`}
            onclick={() => terminal.remove(module.id)}>移除</Button
          >
        </div>
        <div class="row">
          <label>名称<Input bind:value={module.title} /></label><label
            >数据来源<select bind:value={module.source}
              ><option value="uart/0/rx">UART 0</option><option value="rtt/up/0"
                >RTT 0</option
              ><option value="rtt/up/1">RTT 1</option
              >{#if module.kind === 'plot' && module.sampler}<option
                  value={module.sampler.source}>{module.sampler.source}</option
                >{/if}</select
            ></label
          >
          {#if module.kind === 'plot'}<label
              >解析格式<select bind:value={module.format}
                ><option value="csv">CSV</option><option value="justfloat"
                  >JustFloat</option
                ></select
              ></label
            ><label
              >列数<Input
                type="number"
                min="1"
                max="64"
                bind:value={module.columns}
              /></label
            ><label
              >采样频率 Hz<Input
                type="number"
                min="0"
                bind:value={module.frequency}
              /></label
            >{/if}
          <Button type="submit">{module.active ? '应用并订阅' : '订阅'}</Button>
        </div>
      </form>
    {/each}
  </div>
</Panel>
