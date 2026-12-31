import {defineConfig} from "vite";
import creact from "vite-plugin-creact";

export default defineConfig({
  // Every CSS variable stays changeable at runtime. By default creact bakes them in, which breaks themes.
  plugins: [creact({runtimeVarPrefix: "--"})],
  build: {rollupOptions: {input: "src/main.tsx"}},
});
