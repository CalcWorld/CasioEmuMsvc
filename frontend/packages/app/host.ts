// Only this adapter needs to know which desktop host provides native windows.
function desktopHost(target:Window) {
  return (target as Window & {chrome?:{webview?:{postMessage:(command:string)=>void}}}).chrome?.webview
}
export function usesNativeWindows() {
  return Boolean(desktopHost(window))
}
export function activatePopup(popup:Window) {
  const host=usesNativeWindows()?desktopHost(popup):undefined
  if(host) host.postMessage('emu-activate')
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
  desktopHost(window)?.postMessage(enabled?'emu-stop-on-close':'emu-keep-on-close')
}
