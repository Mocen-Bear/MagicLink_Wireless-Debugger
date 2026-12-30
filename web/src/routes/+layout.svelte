<script lang="ts">
  import '../style.css';
  import { onMount, setContext } from 'svelte';
  import { page } from '$app/state';
  import { createSession, SESSION } from '$lib/session.svelte';
  import { Button } from '$lib/components/ui/button';
  import Connection from '$lib/components/Connection.svelte';
  import { workspaces, activeTab, tabHref } from '$lib/workspaces';
  let { children } = $props();
  let drawer: HTMLDialogElement;
  let drawerOpen = $state(false);
  let menuButton = $state<HTMLButtonElement | null>(null);
  function closeMenu() {
    drawer?.close();
    drawerOpen = false;
  }
  function openMenu() {
    drawer.showModal();
    drawerOpen = true;
  }
  $effect(() => {
    document.body.style.overflow = drawerOpen ? 'hidden' : '';
    return () => {
      document.body.style.overflow = '';
    };
  });
  const s = createSession();
  setContext(SESSION, s);
  const navigation = workspaces;
  let lastTabs = $state<Record<string, string>>({});
  function workspaceLink(item: (typeof workspaces)[number]) {
    return tabHref(item, lastTabs[item.href] ?? item.tabs[0].id);
  }
  const current = $derived(
    navigation.find((item) => item.href === page.route.id) ?? navigation[0]
  );
  const selectedTab = $derived(activeTab(current, page.url, page.state));
  $effect(() => {
    lastTabs[current.href] = selectedTab;
  });
  onMount(() => {
    s.start();
    const desktop = matchMedia('(min-width: 1024px)');
    const resized = () => {
      if (desktop.matches) closeMenu();
    };
    desktop.addEventListener('change', resized);
    return () => {
      desktop.removeEventListener('change', resized);
      s.dispose();
    };
  });
</script>

{#snippet navLinks()}
  {#each navigation as item}
    <div class="space-y-1">
      <a
        href={workspaceLink(item)}
        onclick={closeMenu}
        aria-current={page.route.id === item.href ? 'page' : undefined}
        class="nav-link flex items-center gap-3 rounded-lg px-4 py-2 text-sm font-semibold text-muted-foreground hover:bg-muted"
        ><svg
          class="size-5"
          viewBox="0 0 24 24"
          fill="none"
          stroke="currentColor"
          stroke-width="1.6"
          aria-hidden="true"><path d={item.icon} /></svg
        >{item.title}</a
      >
      <div class="ml-6 space-y-0.5 border-l pl-3">
        {#each item.tabs as tab}<a
            href={tabHref(item, tab.id)}
            data-sveltekit-noscroll
            onclick={() => {
              closeMenu();
              if (page.route.id === item.href && selectedTab === tab.id)
                window.dispatchEvent(new Event('workspace-jump'));
            }}
            aria-current={page.route.id === item.href && selectedTab === tab.id
              ? 'location'
              : undefined}
            class="block rounded-md px-3 py-1.5 text-xs text-muted-foreground hover:bg-muted aria-[current=location]:bg-accent aria-[current=location]:font-medium aria-[current=location]:text-primary"
            >{tab.title}</a
          >{/each}
      </div>
    </div>
  {/each}
{/snippet}

<svelte:head
  ><title>{current.title} · MagicLink</title><meta
    name="theme-color"
    content="#f7f8fa"
  /></svelte:head
>

<header
  class="sticky top-0 z-30 flex h-16 items-center justify-between gap-3 border-b bg-card px-4 sm:px-6"
>
  <div class="flex min-w-0 items-center gap-3">
    <Button
      bind:ref={menuButton}
      class="lg:hidden"
      variant="ghost"
      size="icon"
      aria-label="打开菜单"
      aria-expanded={drawerOpen}
      aria-controls="mobile-menu"
      onclick={openMenu}
    >
      <svg
        class="size-5"
        viewBox="0 0 24 24"
        fill="none"
        stroke="currentColor"
        stroke-width="1.8"
        stroke-linecap="round"
        aria-hidden="true"><path d="M4 6h16 M4 12h16 M4 18h16" /></svg
      >
    </Button>
    <a href="/#/" class="flex items-center gap-2.5" aria-label="MagicLink 首页"
      ><span
        class="flex size-9 items-center justify-center rounded-lg bg-primary font-bold text-primary-foreground"
        >M</span
      ><strong class="text-base tracking-tight max-[380px]:hidden"
        >MagicLink</strong
      ></a
    >
    <span class="hidden border-l pl-4 text-sm text-muted-foreground sm:block"
      >远程调试与观测</span
    >
  </div>
  <div class="flex items-center gap-3 text-sm">
    <span class="hidden text-muted-foreground sm:block"
      >{s.deviceId === 'unknown' ? '等待设备' : s.deviceId}</span
    >
    <Connection />
    <Button
      class="hidden lg:inline-flex"
      variant="outline"
      size="sm"
      onclick={s.refresh}>刷新状态</Button
    >
    <Button
      class="lg:hidden"
      variant="ghost"
      size="icon"
      aria-label="刷新状态"
      onclick={s.refresh}
    >
      <svg
        class="size-5"
        viewBox="0 0 24 24"
        fill="none"
        stroke="currentColor"
        stroke-width="1.8"
        stroke-linecap="round"
        stroke-linejoin="round"
        aria-hidden="true"
        ><path
          d="M20 7v5h-5 M4 17v-5h5 M6 7a7 7 0 0 1 12-1l2 3 M18 17a7 7 0 0 1-12 1l-2-3"
        /></svg
      >
    </Button>
  </div>
</header>

<div
  class="min-h-[calc(100dvh-4rem)] lg:grid lg:grid-cols-[260px_minmax(0,1fr)]"
>
  <aside
    class="sticky top-16 hidden h-[calc(100dvh-4rem)] flex-col border-r bg-card lg:flex"
  >
    <div class="min-h-0 flex-1 overflow-y-auto px-3 py-6">
      <p
        class="mb-3 px-4 text-xs font-medium tracking-widest text-muted-foreground"
      >
        工作空间
      </p>
      <nav aria-label="功能导航" class="space-y-2">{@render navLinks()}</nav>
    </div>
    <p class="border-t px-6 py-3 text-xs text-muted-foreground">
      本地网络 · 浏览器工作台
    </p>
  </aside>

  <main
    id="workspace"
    class="mx-auto w-full min-w-0 max-w-6xl space-y-6 px-4 pt-7 pb-[calc(10rem+env(safe-area-inset-bottom))] sm:px-8 sm:pt-10 lg:pb-10"
  >
    <div>
      <p class="mb-2 text-xs font-medium tracking-[0.16em] text-primary">
        MAGICLINK / DEVICE CONSOLE
      </p>
      <h1 class="text-2xl font-semibold tracking-tight sm:text-3xl">
        {current.title}
      </h1>
      <p class="mt-2 text-sm leading-6 text-muted-foreground">
        {current.description}
      </p>
    </div>
    {#if s.status.maintenance === true}
      <div
        role="status"
        class="flex items-start gap-3 rounded-lg border border-amber-300 bg-amber-50 px-4 py-3 text-sm text-amber-900"
      >
        <span class="min-w-0 flex-1"
          >固件升级维护中：RTT 与内存采样已暂停，UART
          接收（如已开启）继续；升级完成前请勿刷新页面。</span
        >
      </div>
    {/if}
    {#if s.isObserver}
      <div
        role="status"
        class="flex items-start gap-3 rounded-lg border border-sky-300 bg-sky-50 px-4 py-3 text-sm text-sky-900"
      >
        <span class="min-w-0 flex-1"
          >只读观察者模式：可查看状态并订阅数据；修改设备、烧录与固件升级已禁用。如需操作，请断开后在其他客户端未占用时重新连接。</span
        >
      </div>
    {/if}
    {#if s.message}<div
        role="status"
        class="flex items-start gap-3 rounded-lg border px-4 py-3 text-sm {s.messageKind === 'error'
          ? 'border-destructive/40 bg-destructive/5 text-destructive'
          : s.messageKind === 'success'
            ? 'border-green-300 bg-green-50 text-green-800'
            : 'border-primary/20 bg-primary/5'}"
      >
        <span class="min-w-0 flex-1 break-words">{s.message}</span><Button
          variant="ghost"
          size="sm"
          class="-my-1 shrink-0"
          onclick={() => (s.message = '')}
          aria-label="关闭提示">×</Button
        >
      </div>{/if}
    {@render children()}
  </main>
</div>

<dialog
  id="mobile-menu"
  bind:this={drawer}
  aria-label="设备菜单"
  onclose={() => {
    drawerOpen = false;
    menuButton?.focus();
  }}
  onclick={(event) => {
    if (event.target === drawer) closeMenu();
  }}
  class="fixed inset-y-0 left-0 m-0 h-dvh max-h-none w-[min(85vw,360px)] max-w-none border-0 bg-card p-0 text-foreground shadow-xl backdrop:bg-black/35"
>
  <div class="flex h-full flex-col">
    <div class="flex h-16 shrink-0 items-center justify-between border-b px-5">
      <strong>MagicLink 菜单</strong><Button
        variant="ghost"
        size="icon"
        aria-label="关闭菜单"
        onclick={closeMenu}>×</Button
      >
    </div>
    <div class="min-h-0 flex-1 space-y-6 overflow-y-auto p-4">
      <nav aria-label="菜单导航" class="space-y-2">{@render navLinks()}</nav>
    </div>
    <div class="shrink-0 border-t px-5 py-4 text-xs text-muted-foreground">
      设备 {s.deviceId} · 目标代次 {s.targetEpoch ?? '—'}
    </div>
  </div>
</dialog>

<footer
  class="fixed inset-x-0 bottom-0 z-20 border-t bg-card pb-[env(safe-area-inset-bottom)] lg:hidden"
>
  <nav aria-label="底部导航" class="grid h-16 grid-cols-3">
    {#each navigation as item}<a
        href={workspaceLink(item)}
        aria-current={page.route.id === item.href ? 'page' : undefined}
        class="nav-link flex flex-col items-center gap-1 px-1 py-3 text-[11px] text-muted-foreground"
        ><svg
          class="size-5"
          viewBox="0 0 24 24"
          fill="none"
          stroke="currentColor"
          stroke-width="1.6"
          stroke-linecap="round"
          stroke-linejoin="round"
          aria-hidden="true"><path d={item.icon} /></svg
        >{item.title}</a
      >{/each}
  </nav>
</footer>
