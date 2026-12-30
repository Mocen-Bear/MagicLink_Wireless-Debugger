<script lang="ts">
  let {
    accept,
    label,
    description,
    name = '',
    disabled = false,
    onselect
  }: {
    accept: string;
    label: string;
    description: string;
    name?: string;
    disabled?: boolean;
    onselect: (file: File) => void | Promise<void>;
  } = $props();
  let depth = $state(0);
  let error = $state('');
  async function select(files: FileList | null) {
    if (disabled || !files?.length) return;
    error = '';
    if (files.length !== 1) {
      error = '请每次选择一个文件';
      return;
    }
    const file = files[0];
    if (
      !accept
        .split(',')
        .some((ext) =>
          file.name.toLowerCase().endsWith(ext.trim().toLowerCase())
        )
    ) {
      error = `请选择 ${accept} 文件`;
      return;
    }
    try {
      await onselect(file);
    } catch (reason) {
      error = reason instanceof Error ? reason.message : String(reason);
    }
  }
</script>

<div class="space-y-2">
  <label
    class="relative flex min-h-52 cursor-pointer flex-col items-center justify-center gap-3 rounded-xl border border-dashed border-primary/35 bg-primary/[0.025] p-6 text-center transition-colors focus-within:outline-2 focus-within:outline-offset-2 focus-within:outline-ring hover:bg-primary/5"
    class:opacity-50={disabled}
    style:background-color={depth > 0 && !disabled
      ? 'color-mix(in srgb, var(--primary) 10%, transparent)'
      : undefined}
    ondragenter={(event) => {
      event.preventDefault();
      depth++;
    }}
    ondragover={(event) => event.preventDefault()}
    ondragleave={() => (depth = Math.max(0, depth - 1))}
    ondrop={(event) => {
      event.preventDefault();
      depth = 0;
      void select(event.dataTransfer?.files ?? null);
    }}
  >
    <input
      type="file"
      {accept}
      {disabled}
      aria-label={label}
      class="sr-only"
      onchange={(event) => {
        void select(event.currentTarget.files);
        event.currentTarget.value = '';
      }}
    />
    <span
      class="flex size-12 items-center justify-center rounded-xl bg-primary/10 text-primary"
      aria-hidden="true"
    >
      <svg
        viewBox="0 0 24 24"
        class="size-6"
        fill="none"
        stroke="currentColor"
        stroke-width="1.6"
        stroke-linecap="round"
        stroke-linejoin="round"
        ><path d="M12 16V3 M7 8l5-5 5 5 M4 16v5h16v-5" /></svg
      >
    </span>
    <span class="max-w-full break-all text-base font-semibold text-foreground"
      >{name || label}</span
    >
    <span class="text-sm text-muted-foreground"
      >{name
        ? '点击更换，或将新文件拖到这里'
        : '点击选择，也可以将文件拖到这里'}</span
    >
    <span class="text-xs text-muted-foreground">{description}</span>
  </label>
  {#if error}<p role="alert" class="text-sm text-destructive">{error}</p>{/if}
</div>
