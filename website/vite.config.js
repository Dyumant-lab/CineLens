import { defineConfig } from 'vite'
import react from '@vitejs/plugin-react'

// base './' so the built site works from any folder or sub-path on the host.
export default defineConfig({
  base: './',
  plugins: [react()],
})
