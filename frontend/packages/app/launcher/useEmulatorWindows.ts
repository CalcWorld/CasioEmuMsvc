import { pageUrl } from '../navigation'
import { ref } from 'vue'
import type { Entry, Presentation } from '../../sdk'
import { stagePreview, launchToken, launchReadyTimeout, setSamePageLaunch, type LaunchResult, type LaunchTarget } from '../launch'
import { emulatorPopupFeatures } from '../windows'

type Target = Pick<Entry,'id'|'width'|'height'|'state'> & Partial<Presentation>
type Attempt = {token:string,online:boolean,popup:Window,deadline:number}
type OpenOptions = {online:boolean,ready:boolean,onReadyFocus?:()=>void}

export function useEmulatorWindows(notify:(key:string)=>void) {
  const popups=new Map<string,Window>()
  const attempts=new Map<string,Attempt>()
  const localPending=ref(new Set<string>())

  function cancelAttempt(id:string) {
    attempts.delete(id)
    localPending.value.delete(id)
  }
  function close(id:string) {
    popups.get(id)?.close()
    popups.delete(id)
  }
  function poll() {
    for(const [id,attempt] of attempts) {
      if(!attempt.popup.closed && Date.now()<attempt.deadline) continue
      cancelAttempt(id)
      if(attempt.popup.closed) popups.delete(id)
      else notify(attempt.online?'Web.OnlineRequestFailed':'Web.StartFailed')
    }
  }
  function accept(event:MessageEvent):LaunchResult|undefined {
    if(event.origin!==location.origin || event.data?.type!=='casio-launch-result') return
    const {id,token,ready}=event.data
    const attempt=attempts.get(id)
    if(!attempt || attempt.token!==token || attempt.popup!==event.source || attempt.popup.closed) return
    cancelAttempt(id)
    return {id,token,online:attempt.online,ready:ready===true}
  }
  // Call directly from the local click; awaiting before opening can lose
  // browser user activation. An online launch calls this after its response.
  function open(m:Target,{online,ready,onReadyFocus}:OpenOptions) {
    const old=popups.get(m.id)
    if(old && !old.closed && attempts.has(m.id)) { old.focus(); return }
    if(old && !old.closed && m.state==='running' && ready) {
      onReadyFocus?.()
      old.focus()
      return
    }
    const target:LaunchTarget={id:m.id,token:launchToken(),online}
    stagePreview(target,m)
    const url=pageUrl('/emu/',{id:m.id,attempt:target.token})
    const popup=window.open(url,'emu-'+m.id,emulatorPopupFeatures(m,screen))
    if(popup) {
      popups.set(m.id,popup)
      attempts.set(m.id,{token:target.token,online,popup,deadline:Date.now()+launchReadyTimeout+1000})
      if(!online) localPending.value.add(m.id)
      popup.focus()
    } else {
      setSamePageLaunch(target)
      location.assign(url)
    }
  }

  return {open,close,cancelAttempt,poll,accept,isOpening:(id:string)=>localPending.value.has(id)}
}

export type EmulatorWindows = ReturnType<typeof useEmulatorWindows>
