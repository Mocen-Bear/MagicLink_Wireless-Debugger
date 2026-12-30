<script lang="ts">
  import Panel from '$lib/components/Panel.svelte';
  import TerminalActions from '$lib/components/TerminalActions.svelte';
  import type { TerminalModule } from '$lib/terminal.svelte';
  let { module }: { module: TerminalModule } = $props();
</script>

<article aria-label={module.title} data-module={module.id}>
  <Panel
    ><TerminalActions {module} />
    <pre class="log">{module.logText}</pre></Panel
  >
</article>
