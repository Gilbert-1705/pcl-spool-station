import { vitePreprocess } from '@sveltejs/vite-plugin-svelte';

export default {
  preprocess: vitePreprocess(),
  // Runes only: a legacy component fails to compile.
  compilerOptions: { runes: true },
};
