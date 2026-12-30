import { vitePreprocess } from '@sveltejs/vite-plugin-svelte';
import adapter from '@sveltejs/adapter-static';

export default {
  preprocess: vitePreprocess(),
  kit: {
    adapter: adapter({ pages: 'dist', assets: 'dist' }),
    // Hash routing emits index.html and disables SSR without a device-side fallback.
    router: { type: 'hash' }
  }
};
