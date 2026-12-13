import { defineConfig } from 'vite'
import vue from '@vitejs/plugin-vue'
export default defineConfig({
  plugins: [vue()],
  server: { fs:{allow:['.', '../CasioEmuMsvc/locales','../CasioEmuMsvc/icon.ico']}, proxy: {
    '/api': 'http://127.0.0.1:8796',
    '/panel': 'http://127.0.0.1:8796',
    '/ws': { target: 'ws://127.0.0.1:8796', ws: true }
  }}
})
