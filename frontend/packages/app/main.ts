import { createApp, watchEffect } from 'vue'
import { darkMode } from './preferences'
import './theme.css'
import App from './App.vue'
import './style.css'
import './debug.css'
import icon from '../../../CasioEmuMsvc/icon.ico'
document.querySelector<HTMLLinkElement>('link[rel="icon"]')!.href = icon
watchEffect(()=>{ document.documentElement.dataset.theme=darkMode.value?'dark':'light' })
// The native Android back gesture first dismisses the current modal. Its
// cancel event is honored so a running import/edit cannot be interrupted.
window.addEventListener('emu-back',event=>{
  const dialogs=document.querySelectorAll<HTMLDialogElement>('dialog[open]')
  const dialog=dialogs[dialogs.length-1]
  if(!dialog)return
  event.preventDefault()
  if(dialog.dispatchEvent(new Event('cancel',{cancelable:true})))dialog.close()
},true)
createApp(App).mount('#app')
