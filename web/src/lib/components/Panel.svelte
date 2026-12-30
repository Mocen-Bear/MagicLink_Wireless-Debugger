<script lang="ts">
  import * as Card from '$lib/components/ui/card';
  import type { Snippet } from 'svelte';
  let { children }: { children: Snippet } = $props();
</script>

<Card.Root class="gap-0 py-0 shadow-sm">
  <Card.Content class="space-y-4 p-5 sm:p-6">{@render children()}</Card.Content>
</Card.Root>
