import { nativeBridge, openNativeAuthorization } from '../sdk/transport'

// Only this adapter needs to know which desktop host provides native windows.
function desktopHost(target:Window) {
  try { return nativeBridge(target) }
  catch { return undefined }
}
export function usesNativeWindows() {
  return Boolean(desktopHost(window))
}
export function activatePopup(popup:Window) {
  const host=usesNativeWindows()?desktopHost(popup):undefined
  if(host) host.send('emu-activate')
  else popup.focus()
}

export function guardDesktopClose(guard:()=>boolean) {
  function check(event:Event) {
    if(!guard())event.preventDefault()
  }
  window.addEventListener('emu-before-close',check)
  return ()=>window.removeEventListener('emu-before-close',check)
}

export function setStopOnClose(enabled:boolean) {
  desktopHost(window)?.send(enabled?'emu-stop-on-close':'emu-keep-on-close')
}

export function prepareAuthorization() {
  if(usesNativeWindows()) return {canCancel:true,close:()=>{},open:openNativeAuthorization}
  const popup=window.open('about:blank','_blank')
  return {
    canCancel:false,
    close:()=>popup?.close(),
    async open(url:string) {
      if(popup&&!popup.closed)popup.location.replace(url)
      else if(!popup)location.assign(url)
      return true
    }
  }
}

// A scheme with an opaque browser origin cannot use the ordinary cross-window
// postMessage target. The native host forwards this from its owning view.
export function reportHostLaunch(result:object) {
  if(location.protocol!=='casioemu:')return false
  nativeBridge()?.send('emu-launch-report:'+JSON.stringify(result))
  return true
}
export function hostOwnsPopup(popup:Window) {
  return location.protocol==='casioemu:' && usesNativeWindows() && !popup.closed
}
