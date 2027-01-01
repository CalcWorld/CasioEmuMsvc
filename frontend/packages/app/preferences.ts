import { computed, shallowRef, getCurrentScope, onScopeDispose } from 'vue'

// Store each preference separately so concurrent windows cannot overwrite unrelated changes.
export function preference<T extends string|number|boolean>(name:string,parse:(raw:string|null)=>T) {
  const key='casioemu.'+name
  function read() {
    try { return parse(localStorage.getItem(key)) }
    catch { return parse(null) }
  }
  const current=shallowRef<T>(read())
  const sync=(event:StorageEvent)=>{
    if (event.key===key || event.key===null) current.value=read()
  }
  window.addEventListener('storage',sync)
  if(getCurrentScope())onScopeDispose(()=>window.removeEventListener('storage',sync))
  return computed({
    get:()=>current.value,
    set:(value:T)=>{
      current.value=parse(String(value))
      try { localStorage.setItem(key,String(current.value)) }
      catch { /* Keep the current window usable when persistence is blocked. */ }
    }
  })
}

export const theme=preference('theme',raw=>raw==='light'||raw==='dark'?raw:'system' as const)
const systemDark=window.matchMedia('(prefers-color-scheme: dark)')
const prefersDark=shallowRef(systemDark.matches)
window.addEventListener('emu-system-theme',event=>{
  prefersDark.value=(event as CustomEvent<boolean>).detail
})
systemDark.addEventListener('change',event=>{prefersDark.value=event.matches})
export const darkMode=computed(()=>theme.value==='system'?prefersDark.value:theme.value==='dark')

export const checkUpdates=preference('checkUpdates',raw=>raw!=='false')
export const stopOnClose=preference('stopOnClose',raw=>raw==='true')
export const floatingPanel=preference('debug.floating',raw=>raw!=='false')
export const keyVibration=preference('keyVibration',raw=>raw!=='false')
export const buzzerVolume=preference('buzzerVolume',raw=>{
  const n=Number(raw)
  return raw?.trim() && Number.isInteger(n) && n>=0 && n<=100 ? n : 100
})

function opacity(name:string) {
  return preference('debug.opacity.'+name,raw=>Math.max(10,Math.min(100,Number(raw)||100)))
}
export const activeOpacity=opacity('active')
export const idleOpacity=opacity('idle')

export const debugFontSize=preference('debug.fontSize',raw=>{
  const n=Number(raw)
  return Number.isInteger(n)&&n>=7&&n<=21?n:13
})

// Keep window controls usable at the smallest debugger font size.
export const debugBarScale=computed(()=>Math.max(.75,Math.min(1.25,debugFontSize.value/13)))
