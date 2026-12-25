import { defineConfig } from "vitest/config";
import react from "@vitejs/plugin-react";

// https://vitejs.dev/config/
export default defineConfig({
  plugins: [react()],

  // Prevent Vite from clearing the terminal — Tauri logs share the same console.
  clearScreen: false,

  server: {
    // Must match the devUrl in tauri.conf.json.
    port: 5174,
    strictPort: true,
  },
  test: { setupFiles: ['./test/setup.ts'], testTimeout: 30_000 },     // the checks run beside each other on a busy machine
});
