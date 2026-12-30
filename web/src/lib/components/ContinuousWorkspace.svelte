<script lang="ts">
  import { afterNavigate, replaceState } from '$app/navigation';
  import { page } from '$app/state';
  import { onMount, tick, type Snippet } from 'svelte';
  import { activeTab, tabHref, type Workspace } from '$lib/workspaces';
  import WorkspaceTabs from './WorkspaceTabs.svelte';
  let { workspace, children }: { workspace: Workspace; children: Snippet } =
    $props();
  let root: HTMLDivElement;
  let locked = true;
  let jumpVersion = 0;
  let timer: ReturnType<typeof setTimeout>;
  function offset() {
    return 80;
  }
  async function jump(smooth = false) {
    const version = ++jumpVersion;
    locked = true;
    clearTimeout(timer);
    await tick();
    if (version !== jumpVersion) return;
    const target = root?.querySelector<HTMLElement>(
      `[data-section="${activeTab(workspace, page.url, page.state)}"]`
    );
    target?.scrollIntoView({
      block: 'start',
      behavior:
        smooth && !matchMedia('(prefers-reduced-motion:reduce)').matches
          ? 'smooth'
          : 'instant'
    });
    timer = setTimeout(() => {
      locked = false;
      window.dispatchEvent(new Event('scroll'));
    }, 1500);
  }
  afterNavigate((navigation) => {
    void jump(
      navigation.type !== 'popstate' &&
        navigation.from?.route.id === navigation.to?.route.id
    );
  });
  onMount(() => {
    let frame = 0;
    const spy = () => {
      if (locked || frame || document.querySelector('dialog[open]')) return;
      frame = requestAnimationFrame(() => {
        frame = 0;
        const sections = Array.from(
          root.querySelectorAll<HTMLElement>('[data-section]')
        );
        let section = sections[0];
        for (const candidate of sections)
          if (candidate.getBoundingClientRect().top <= offset() + 24)
            section = candidate;
        if (
          section &&
          section.dataset.section !== activeTab(workspace, page.url, page.state)
        )
          replaceState(tabHref(workspace, section.dataset.section!), {
            ...page.state,
            section: { workspace: workspace.href, id: section.dataset.section! }
          });
      });
    };
    const ended = () => {
      locked = false;
      clearTimeout(timer);
      spy();
    };
    const repeat = () => {
      void jump(true);
    };
    const manual = () => {
      jumpVersion++;
      locked = false;
      clearTimeout(timer);
    };
    window.addEventListener('scroll', spy, { passive: true });
    window.addEventListener('scrollend', ended);
    window.addEventListener('workspace-jump', repeat);
    window.addEventListener('wheel', manual, { passive: true });
    window.addEventListener('touchstart', manual, { passive: true });
    return () => {
      clearTimeout(timer);
      cancelAnimationFrame(frame);
      window.removeEventListener('scroll', spy);
      window.removeEventListener('scrollend', ended);
      window.removeEventListener('workspace-jump', repeat);
      window.removeEventListener('wheel', manual);
      window.removeEventListener('touchstart', manual);
    };
  });
</script>

<WorkspaceTabs {workspace} />
<div bind:this={root} class="page-panels">{@render children()}</div>

<style>
  div :global([data-section]) {
    scroll-margin-top: 80px;
  }
  div :global([data-section]:last-child) {
    min-height: calc(100dvh - 80px - 10rem - env(safe-area-inset-bottom));
  }
  @media (min-width: 1024px) {
    div :global([data-section]) {
      scroll-margin-top: 80px;
    }
    div :global([data-section]:last-child) {
      min-height: calc(100dvh - 120px);
    }
  }
</style>
