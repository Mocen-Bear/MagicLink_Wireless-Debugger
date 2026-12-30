<script lang="ts">
  import { useSession } from '$lib/session.svelte';
  import { Button } from '$lib/components/ui/button';
  import FileDropzone from '$lib/components/FileDropzone.svelte';
  import Panel from '$lib/components/Panel.svelte';
  const s = useSession();
</script>

<Panel
  ><h2 class="panel-title">固件烧录</h2>

  <FileDropzone
    label="目标 ELF 文件"
    description="ARM ELF · .elf / .axf"
    accept=".elf,.axf"
    name={s.fileName}
    onselect={s.choose}
  />
  {#if s.segments.length}
    {@const total = s.segments.reduce((sum, seg) => sum + seg.data.length, 0)}
    {@const first = Number(s.segments[0]?.address ?? 0)}
    {@const lastSeg = s.segments[s.segments.length - 1]}
    {@const end = lastSeg
      ? Number(lastSeg.address) + lastSeg.data.length - 1
      : 0}
    <p class="text-sm">
      可烧录程序：{s.segments.length} 段，共 {total} 字节，地址
      0x{first.toString(16).padStart(8, '0')}–0x{end.toString(16).padStart(8, '0')}（整份程序会一次写入并校验）
    </p>
  {:else}
    <p class="text-sm text-muted-foreground">尚未加载 ELF</p>
  {/if}
  <Button
    variant="default"
    disabled={!s.segments.length ||
      s.flashPhase === 'uploading' ||
      s.flashPhase === 'running'}
    onclick={s.flash}
    >{s.flashPhase === 'uploading' || s.flashPhase === 'running'
      ? '烧录中…'
      : '开始烧录'}</Button
  >
  {#if s.flashMessage}
    <p
      role="status"
      class="rounded-md px-3 py-2 text-sm {s.flashPhase === 'succeeded'
        ? 'border border-green-300 bg-green-50 text-green-800'
        : s.flashPhase === 'failed'
          ? 'border border-destructive/40 bg-destructive/5 text-destructive'
          : 'border border-primary/20 bg-primary/5'}"
    >
      {s.flashMessage}
    </p>
  {/if}
  {#if s.flashDeviceState !== 'unknown'}
    <p
      role="status"
      class="rounded-md px-3 py-2 text-sm {s.flashDeviceState === 'running'
        ? 'border border-green-300 bg-green-50 text-green-800'
        : s.flashDeviceState === 'halted' ||
            s.flashDeviceState === 'unconfirmed' ||
            s.flashDeviceState === 'stopped'
          ? 'border border-amber-300 bg-amber-50 text-amber-900'
          : 'border border-primary/20 bg-primary/5'}"
    >
      {s.flashDeviceState === 'checking'
        ? '⏳ ' + s.flashDeviceMessage
        : s.flashDeviceState === 'running'
          ? '✅ ' + s.flashDeviceMessage
          : '⚠️ ' + s.flashDeviceMessage}
    </p>
  {/if}
  {#if s.flashTotalBytes > 0}
    <progress
      class="h-2 w-full"
      max={s.flashTotalBytes}
      value={s.flashUploadedBytes}
    ></progress>
  {/if}
  {#if s.job}<details class="text-xs"
      ><summary>技术细节（任务 {s.job.job_id} · {s.job.state}）</summary
      ><pre>{JSON.stringify(s.job, null, 2)}</pre></details
    >
    <Button
      variant="outline"
      onclick={async () => {
        try {
          s.job = await s.api('/jobs/' + s.job.job_id);
          if (s.job?.state === 'succeeded') {
            s.messageKind = 'success';
            s.message = `烧录成功：已写入 ${s.job.bytes_written} 字节并通过校验`;
          }
        } catch (e) {
          s.report(e);
        }
      }}>查询任务</Button
    >{/if}</Panel
>
