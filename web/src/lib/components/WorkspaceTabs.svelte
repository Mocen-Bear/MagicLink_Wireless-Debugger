<script lang="ts">
  import { page } from '$app/state';
  import { activeTab, tabHref, type Workspace } from '$lib/workspaces';
  let { workspace }: { workspace: Workspace } = $props();
  let selected = $derived(activeTab(workspace, page.url, page.state));
  function keys(event: KeyboardEvent, index: number) {
    const count = workspace.tabs.length;
    const next =
      event.key === 'ArrowRight'
        ? (index + 1) % count
        : event.key === 'ArrowLeft'
          ? (index + count - 1) % count
          : event.key === 'Home'
            ? 0
            : event.key === 'End'
              ? count - 1
              : -1;
    if (next < 0) return;
    event.preventDefault();
    const link = event.currentTarget as HTMLAnchorElement;
    const tabs =
      link.parentElement!.querySelectorAll<HTMLAnchorElement>(
        'a[aria-controls]'
      );
    tabs[next].focus();
    tabs[next].click();
  }
</script>

<div
  role="navigation"
  aria-label={`${workspace.title}选项卡`}
  class="fixed inset-x-0 bottom-[calc(4rem+env(safe-area-inset-bottom))] z-20 flex h-14 items-center justify-center gap-1 overflow-x-auto border-y bg-card px-2 max-lg:!m-0 lg:hidden"
>
  {#each workspace.tabs as tab, i}<a
      id={`tab-${tab.id}`}
      aria-current={selected === tab.id ? 'location' : undefined}
      aria-controls={`section-${tab.id}`}
      data-sveltekit-noscroll
      href={tabHref(workspace, tab.id)}
      onclick={() => {
        if (selected === tab.id)
          window.dispatchEvent(new Event('workspace-jump'));
      }}
      onkeydown={(event) => keys(event, i)}
      class="shrink-0 rounded-lg px-4 py-2.5 text-sm font-medium text-muted-foreground aria-[current=location]:bg-accent aria-[current=location]:text-primary"
      >{tab.title}</a
    >{/each}
</div>
