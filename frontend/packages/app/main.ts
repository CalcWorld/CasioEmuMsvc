import { createApp, watchEffect } from 'vue'
import { darkMode, theme } from './preferences'
import { nativeBridge } from '../sdk/transport'
import { consumeBack } from './navigation'
import './theme.css'
import App from './App.vue'
import { t } from './i18n'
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
  consumeBack(event,'dialog')
  if(dialog.dispatchEvent(new Event('cancel',{cancelable:true})))dialog.close()
},true)
const host=nativeBridge()
if(host?.mobile)watchEffect(()=>host.send('android-theme:'+theme.value))
function mount(){createApp(App).mount('#app')}
if(import.meta.env.MODE==='wasm')void import('../wasm/backend').then(m=>{
  if(m.install())mount()
  else document.getElementById('app')!.textContent=t('Web.Offline')
})
else mount()
