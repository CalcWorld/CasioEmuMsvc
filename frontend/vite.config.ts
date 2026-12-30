import { defineConfig } from 'vite'
import vue from '@vitejs/plugin-vue'
export default defineConfig(({mode})=>({
  plugins: [vue(), mode==='debugger' && {
    name:'debugger-entry',
    enforce:'post',
    transformIndexHtml:{
      order:'pre',
      handler:html=>html.replace('/packages/app/main.ts','/packages/app/debugger.ts')
    },
    generateBundle(_,bundle){
      for(const id of this.getModuleIds()){
        if(/\/packages\/(app\/(Launcher|ModelEditor)\.vue|wasm\/backend\.ts)|\/node_modules\/(@divkitframework|@codemirror)\//.test(id))
          this.error('Unexpected dependency in embedded debugger: '+id)
      }
      const files=Object.keys(bundle)
      for(const ext of ['.js','.css']){
        const outputs=files.filter(name=>name.endsWith(ext))
        if(outputs.length!==1)
          this.error(`Embedded debugger expected one ${ext} file, got ${outputs.length}: ${outputs.join(', ')}`)
      }
    }
  }],
  server: { fs:{allow:['.', '../CasioEmuMsvc/locales','../CasioEmuMsvc/icon.ico']}, proxy: {
    '/api': 'http://127.0.0.1:8796',
    '/ws': { target: 'ws://127.0.0.1:8796', ws: true }
  }}
}))
