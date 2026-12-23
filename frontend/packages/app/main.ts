import { createApp, watchEffect } from 'vue'
import { darkMode } from './preferences'
import './theme.css'
import App from './App.vue'
import './style.css'
import './debug.css'
import icon from '../../../CasioEmuMsvc/icon.ico'
document.querySelector<HTMLLinkElement>('link[rel="icon"]')!.href = icon
watchEffect(()=>{ document.documentElement.dataset.theme=darkMode.value?'dark':'light' })
createApp(App).mount('#app')
