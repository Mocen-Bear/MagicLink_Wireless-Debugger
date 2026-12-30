<script lang="ts">
  import { useSession } from '$lib/session.svelte';
  import { Button } from '$lib/components/ui/button';
  import { Input } from '$lib/components/ui/input';
  import Panel from '$lib/components/Panel.svelte';
  const s = useSession();
</script>

<Panel
  ><h2 class="panel-title">采集配置</h2>

  <h3>UART 0</h3>
  <div class="row">
    <label class="check"
      ><input type="checkbox" bind:checked={s.uartEnabled} />启用</label
    ><label>RX GPIO<Input type="number" bind:value={s.rxGpio} /></label><label
      >波特率<Input type="number" bind:value={s.baudRate} /></label
    ><label
      >数据位<select bind:value={s.dataBits}
        ><option value={8}>8</option><option value={7}>7</option></select
      ></label
    ><label
      >校验<select bind:value={s.parity}
        ><option value="none">无</option><option value="even">偶</option><option
          value="odd">奇</option
        ></select
      ></label
    ><label
      >停止位<select bind:value={s.stopBits}
        ><option value={1}>1</option><option value={2}>2</option></select
      ></label
    ><label
      >用途<select bind:value={s.uartUsage}
        ><option value="log">日志</option><option value="data">数据</option
        ></select
      ></label
    ><Button variant="outline" onclick={s.configureUart}>应用 UART</Button>
  </div>
  <h3>RTT</h3>

  <div class="row">
    <label class="check"
      ><input type="checkbox" bind:checked={s.rttEnabled} />启用</label
    ><label>控制块地址（可选）<Input bind:value={s.rttAddress} /></label><label
      >搜索起始地址<Input bind:value={s.rttStart} /></label
    ><label>搜索长度<Input type="number" bind:value={s.rttLength} /></label
    ><label>轮询周期 μs<Input type="number" bind:value={s.rttPeriod} /></label
    ><label
      >通道 0<select bind:value={s.rttUsage0}
        ><option value="log">日志</option><option value="data">数据</option
        ></select
      ></label
    ><label
      >通道 1<select bind:value={s.rttUsage1}
        ><option value="log">日志</option><option value="data">数据</option
        ></select
      ></label
    ><Button
      variant="outline"
      disabled={!s.capabilities.rtt_available}
      onclick={s.configureRtt}>应用 RTT</Button
    >
  </div></Panel
>
