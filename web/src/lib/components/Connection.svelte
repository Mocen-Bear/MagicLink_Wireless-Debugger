<script lang="ts">
  import { useSession } from '$lib/session.svelte';
  import { Button } from '$lib/components/ui/button';
  const s = useSession();
  const label = $derived(
    s.connectionState === 'connected'
      ? s.role === 'observer'
        ? '只读观察'
        : '已连接'
      : s.connectionState === 'busy'
        ? '已占用'
        : '未连接'
  );
  const hint = $derived(
    s.connectionState === 'connecting'
      ? '正在连接，点击取消'
      : s.connectionState === 'connected'
        ? s.role === 'observer'
          ? '只读观察者：点击断开后可重新尝试取得控制权'
          : '已持有控制权，点击断开连接'
        : s.connectionError || '点击连接设备'
  );
</script>

<Button
  size="sm"
  variant="outline"
  class="gap-2 rounded-full"
  title={hint}
  aria-busy={s.connectionState === 'connecting'}
  onclick={() => {
    if (s.connectionState === 'connected' || s.connectionState === 'connecting')
      s.disconnect();
    else s.connect();
  }}
>
  <span
    class="size-1.5 rounded-full"
    class:bg-emerald-500={s.connectionState === 'connected' &&
      s.role !== 'observer'}
    class:bg-sky-500={s.connectionState === 'connected' &&
      s.role === 'observer'}
    class:bg-amber-500={s.connectionState === 'busy'}
    class:bg-zinc-400={s.connectionState !== 'connected' &&
      s.connectionState !== 'busy'}
    class:animate-pulse={s.connectionState === 'connecting'}
    aria-hidden="true"
  ></span>
  {label}
</Button>
