<script lang="ts">
  import { page } from '$app/state';
  import { workspaces, activeTab } from '$lib/workspaces';
  import ContinuousWorkspace from '$lib/components/ContinuousWorkspace.svelte';
  import { Button } from '$lib/components/ui/button';
  import Panel from '$lib/components/Panel.svelte';
  import { useSession } from '$lib/session.svelte';
  import Target from '$lib/panels/Target.svelte';
  import Flash from '$lib/panels/Flash.svelte';
  import Variables from '$lib/panels/Variables.svelte';
  import Status from '$lib/panels/Status.svelte';
  const s = useSession();
  const workspace = workspaces[0];
  const tab = $derived(activeTab(workspace, page.url));
</script>

<ContinuousWorkspace {workspace}>
  <section
    id="section-control"
    data-section="control"
    aria-labelledby="tab-control"
  >
    <Target />
  </section>
  <section
    id="section-firmware"
    data-section="firmware"
    aria-labelledby="tab-firmware"
  >
    <Flash />
  </section>
  <section
    id="section-variables"
    data-section="variables"
    aria-labelledby="tab-variables"
    class="space-y-4"
  >
    <Variables /><Button href="/#/terminal?tab=plot" variant="outline"
      >在终端中查看</Button
    >
  </section>
  <section
    id="section-status"
    data-section="status"
    aria-labelledby="tab-status"
    class="space-y-4"
  >
    <Status />
  </section>
</ContinuousWorkspace>
