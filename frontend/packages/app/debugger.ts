import { createApp, watchEffect } from 'vue'
import { attachDebugger } from '../wasm/connection'
import { t } from './i18n'
import { darkMode } from './preferences'
import { pageParams } from './navigation'
import './theme.css'
import Device from './Device.vue'
import CpuPanel from './CpuPanel.vue'
import './style.css'
import './debug.css'

watchEffect(()=>{ document.documentElement.dataset.theme=darkMode.value?'dark':'light' })
if(attachDebugger())createApp(Device,{id:pageParams().get('id') || '1',debug:true,cpuPanel:CpuPanel}).mount('#app')
else document.getElementById('app')!.textContent=t('Web.Offline')
