<script lang="ts">
  import { useSession } from '$lib/session.svelte';
  import { Button } from '$lib/components/ui/button';
  import Panel from '$lib/components/Panel.svelte';
  const s = useSession();
</script>

<Panel
  ><div class="flex items-center justify-between">
    <h2 class="panel-title">运行与故障状态</h2>{#if s.faults.length}<Button
        variant="outline"
        size="sm"
        onclick={() => s.clearFaults()}>清除记录</Button
      >{/if}
  </div>
  <dl class="grid grid-cols-2 gap-3 text-sm">
    <dt>目标板连接</dt>
    <dd>
      {s.status.target_state === 'connected'
        ? s.status.target_execution === 'running'
          ? '已连接 · 运行中（硬件调试查询）'
          : s.status.target_execution === 'halted'
            ? '已连接 · 已暂停（halted）'
            : '已连接 · 运行态未知'
        : s.status.target_state === 'disconnected'
          ? '未连接（可能断电或未附着）'
          : s.status.target_state === 'unavailable'
            ? '调试后端不可用'
            : '未知'}
    </dd>
    <dt>运行态查询</dt>
    <dd>{s.status.target_execution || '—'}</dd>
    <dt>最近烧录</dt>
    <dd>
      {s.flashPhase === 'succeeded'
        ? '成功'
        : s.flashPhase === 'failed'
          ? '失败'
          : s.flashPhase === 'idle'
            ? '未烧录'
            : '进行中'}
    </dd>
  </dl>
  {#if s.faults.length}
    <ul class="space-y-1 text-sm">
      {#each s.faults as fault, i (i)}
        <li
          class="rounded-md px-2 py-1 {fault.level === 'error'
            ? 'bg-destructive/10 text-destructive'
            : 'bg-amber-50 text-amber-900'}"
        >
          {fault.level === 'error' ? '❌' : '⚠️'} {fault.text}
        </li>
      {/each}
    </ul>
  {:else}
    <p class="text-sm text-muted-foreground">
      暂无故障。目标板断开、数据通道停止或设备报错时会显示在这里。
    </p>
  {/if}
  <p class="text-xs text-muted-foreground">
    注：电机不转、舵机转反等硬件故障需要目标板程序主动上报才能诊断。
  </p></Panel
>
