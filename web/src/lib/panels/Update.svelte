<script lang="ts">
  import { useSession } from '$lib/session.svelte';
  import { Button } from '$lib/components/ui/button';
  import FileDropzone from '$lib/components/FileDropzone.svelte';
  import Panel from '$lib/components/Panel.svelte';
  const s = useSession();
</script>

<Panel
  ><h2 class="panel-title">MagicLink 固件更新</h2>

  <p>
    版本 {s.ota.version || '—'} · 分区 {s.ota.partition || '—'}{s.ota
      .pending_verify
      ? ' · 等待启动确认'
      : ''}
  </p>
  <FileDropzone
    label="MagicLink 固件 BIN"
    description="ESP32 应用 · .bin"
    name={s.otaFile?.name ?? ''}
    accept=".bin"
    disabled={s.otaBusy}
    onselect={s.chooseFirmware}
  />

  <div class="row">
    <Button variant="outline" onclick={s.refreshOta}>刷新固件状态</Button
    ><Button
      variant="default"
      disabled={!s.otaFile || s.otaBusy || !s.connection}
      onclick={s.updateFirmware}>上传并更新</Button
    >
  </div>
  <div role="status" aria-live="polite" class="text-sm">
    {#if s.otaPhase === 'transferring'}<span class="text-primary">传输中</span>
    {:else if s.otaPhase === 'validating'}<span class="text-primary"
        >校验中</span
      >
    {:else if s.otaPhase === 'complete'}<span class="text-primary"
        >完成 · {s.otaCountdown}s 后自动刷新</span
      >
    {:else if s.otaMessage}<span class:text-destructive={s.otaPhase === 'error'}
        >{s.otaMessage}</span
      >{/if}
  </div>
</Panel>
