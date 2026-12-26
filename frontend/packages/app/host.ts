import { nativeBridge, openNativeAuthorization, request, singleWindowHost } from '../sdk/transport'

// Only this adapter needs to know which desktop host provides native windows.
function desktopHost(target:Window) {
  try { return nativeBridge(target) }
  catch { return undefined }
}
export function usesNativeWindows() {
  return Boolean(desktopHost(window)) && !singleWindowHost()
}
export function activatePopup(popup:Window) {
  const host=usesNativeWindows()?desktopHost(popup):undefined
  if(host) host.send('emu-activate')
  else popup.focus()
}

// The first native close event is cancelled while the Vue dialog is open.
// Only a confirmed action may complete the close without another prompt.
export function finishNativeClose(quit=false) {
  desktopHost(window)?.send(quit?'emu-quit':'emu-close')
}

export function setStopOnClose(enabled:boolean) {
  if(usesNativeWindows())desktopHost(window)?.send(enabled?'emu-stop-on-close':'emu-keep-on-close')
}

export function prepareAuthorization() {
  if(desktopHost(window)) return {canCancel:true,close:()=>{},open:openNativeAuthorization}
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

const actionsPath='/api/desktop/actions'
export async function desktopActions():Promise<string[]> {
  if(!desktopHost(window))return []
  const response=await request(actionsPath)
  return response.ok?response.json():[]
}
export async function modelAction(id:string,action:'shortcut'|'pick-icon'|'reveal',details?:{name:string,icon:string}) {
  if(!desktopHost(window))throw Error('No native host')
  const response=await request(actionsPath,{method:'POST',body:JSON.stringify({id,action,...details})})
  if(!response.ok)throw Error(action)
  return response.text()
}

export async function openLogDirectory() {
  if(!usesNativeWindows())throw Error('No desktop host')
  const reply=await request('/api/desktop/logs/open',{method:'POST'})
  if(!reply.ok)throw Error('Log directory unavailable')
}
