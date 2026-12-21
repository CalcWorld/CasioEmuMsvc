import { pageParams, pageUrl } from '../navigation'
import { shallowReactive } from 'vue'
import type { Entry, Presentation } from '../../sdk'
import { stagePreview, launchToken, launchReadyTimeout, setSamePageLaunch, type LaunchResult, type LaunchTarget } from '../launch'
import { emulatorPopupFeatures, usesNativeWindows } from '../windows'

type Target = Pick<Entry,'id'|'width'|'height'|'state'> & Partial<Presentation>
type Popup = {popup:Window,attempt?:{token:string,online:boolean,deadline:number}}
type OpenOptions = {online:boolean,ready:boolean,onReadyFocus?:()=>void}

export function useEmulatorWindows(notify:(key:string)=>void) {
  const popups=shallowReactive(new Map<string,Popup>())

  // A WindowProxy survives navigation, including changes to the instance hash.
  function owned(id:string) {
    const record=popups.get(id)
    if(!record) return
    const {popup,attempt}=record
    try {
      if(!popup.closed) {
        const url=popup.location
        if(attempt && url.href==='about:blank') return record
        if(url.origin===location.origin && /^\/emu\/?$/.test(url.pathname) && pageParams(url).get('id')===id)
          return record
      }
    } catch { /* The popup navigated to another origin. */ }
    popups.delete(id)
  }
  function cancelAttempt(id:string) {
    const record=popups.get(id)
    if(record?.attempt) popups.set(id,{popup:record.popup})
  }
  function close(id:string) {
    owned(id)?.popup.close()
    popups.delete(id)
  }
  function poll() {
    for(const id of popups.keys()) {
      const attempt=owned(id)?.attempt
      if(!attempt || Date.now()<attempt.deadline) continue
      cancelAttempt(id)
      notify(attempt.online?'Web.OnlineRequestFailed':'Web.StartFailed')
    }
  }
  function accept(event:MessageEvent):LaunchResult|undefined {
    if(event.origin!==location.origin || event.data?.type!=='casio-launch-result') return
    const {id,token,ready}=event.data
    const record=owned(id)
    const attempt=record?.attempt
    if(!attempt || attempt.token!==token || record?.popup!==event.source) return
    cancelAttempt(id)
    return {id,token,online:attempt.online,ready:ready===true,limited:event.data.limited===true}
  }
  // Call directly from the local click; awaiting before opening can lose
  // browser user activation. An online launch calls this after its response.
  function open(m:Target,{online,ready,onReadyFocus}:OpenOptions) {
    const old=owned(m.id)
    if(old && (old.attempt || (m.state==='running' && ready))) {
      if(!old.attempt) onReadyFocus?.()
      // WebView2 needs the host to restore a minimized HWND. Its popup handler
      // recognizes the instance URL and activates the existing window.
      if(usesNativeWindows() && !old.attempt) window.open(pageUrl('/emu/',{id:m.id}),'_blank','popup')
      else old.popup.focus()
      return
    }
    const target:LaunchTarget={id:m.id,token:launchToken(),online}
    stagePreview(target,m)
    const url=pageUrl('/emu/',{id:m.id,attempt:target.token})
    // Never target a former popup by name after it has navigated elsewhere.
    const popup=old?.popup ?? window.open(url,'_blank',emulatorPopupFeatures(m,screen))
    if(popup) {
      if(old) popup.location.replace(url)
      popups.set(m.id,{popup,attempt:{token:target.token,online,deadline:Date.now()+launchReadyTimeout+1000}})
      popup.focus()
    } else if(!usesNativeWindows()) {
      setSamePageLaunch(target)
      location.assign(url)
    }
  }

  return {open,close,cancelAttempt,poll,accept,isOpening:(id:string)=>popups.get(id)?.attempt?.online===false}
}

export type EmulatorWindows = ReturnType<typeof useEmulatorWindows>
