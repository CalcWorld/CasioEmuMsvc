import { createApp } from 'vue'
import App from './App.vue'
import './style.css'
import './debug.css'
import icon from '../../../CasioEmuMsvc/icon.ico'
document.querySelector<HTMLLinkElement>('link[rel="icon"]')!.href = icon
createApp(App).mount('#app')
