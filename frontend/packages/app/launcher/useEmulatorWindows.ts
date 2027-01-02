import { stopOnClose } from '../preferences'
import { navigateMobile, pageParams, pageUrl } from '../navigation'
import { shallowReactive } from 'vue'
import { stopInstance, type Entry, type Presentation } from '../../sdk'
import { stagePreview, launchToken, launchReadyTimeout, setSamePageLaunch, type LaunchResult, type LaunchTarget } from '../launch'
import { localBackend, singleWindowHost } from '../../sdk/transport'
import { activatePopup, hostOwnsPopup, usesNativeWindows } from '../host'
import { emulatorPopupFeatures } from '../windows'

type Target = Pick<Entry,'id'|'width'|'height'|'state'> & Partial<Presentation> & {modelId?:string}
type Popup = {popup:Window,attempt?:{token:string,online:boolean,deadline:number}}
type OpenOptions = {online:boolean,ready:boolean,onReadyFocus?:()=>void}

export function useEmulatorWindows(notify:(key:string)=>void) {
  const closing=new WeakSet<Window>()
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
        if(url.origin===location.origin && (localBackend?url.pathname===location.pathname:/^\/emu\/?$/.test(url.pathname)) && pageParams(url).get('id')===id)
          return record
      }
    } catch { if(hostOwnsPopup(popup))return record /* Native host owns opaque-origin windows. */ }
    popups.delete(id)
  }
  function cancelAttempt(id:string) {
    const record=popups.get(id)
    if(record?.attempt) popups.set(id,{popup:record.popup})
  }
  function close(id:string) {
    const popup=owned(id)?.popup
    if(popup) {
      closing.add(popup)
      if(localBackend)popup.dispatchEvent(new Event('emu-launcher-close'))
      popup.close()
    }
    // Keep ownership until the browser confirms the window has closed.
    if(!popup || popup.closed)popups.delete(id)
  }
  if(localBackend){
    localBackend.modelWindow=id=>owned(id)?.popup
    window.addEventListener('pagehide',()=>{
      for(const id of popups.keys())close(id)
    })
  }
  async function save(id:string){
    const popup=owned(id)?.popup as (Window & {casioEmuCoreTools?:{save?():Promise<void>}})|undefined
    if(popup){
      if(!popup.casioEmuCoreTools?.save)throw Error('Instance not ready')
      await popup.casioEmuCoreTools.save()
    }
  }
  function poll() {
    const count=popups.size
    for(const id of popups.keys()) {
      const attempt=owned(id)?.attempt
      if(!attempt || Date.now()<attempt.deadline) continue
      cancelAttempt(id)
      notify(attempt.online?'Web.OnlineRequestFailed':'Web.StartFailed')
    }
    return count!==popups.size
  }
  function accept(event:MessageEvent):LaunchResult|undefined {
    if(event.origin!==location.origin) return
    if(event.data?.type==='emu-leaving' && stopOnClose.value && !usesNativeWindows()) {
      // pagehide also fires on reload. Only the opener can confirm a real close.
      const {id}=event.data
      const popup=event.source as Window|null
      if(!popup || closing.has(popup) || !/^\d+$/.test(id))return
      window.setTimeout(()=>{
        const current=popups.get(id)
        if(!popup.closed || (current && current.popup!==popup))return
        popups.delete(id)
        void stopInstance(id).catch(()=>notify('Web.StopFailed'))
      },150)
      return
    }
    if(event.data?.type!=='casio-launch-result')return
    const {id,token,ready}=event.data
    const record=owned(id)
    const attempt=record?.attempt
    if(!attempt || attempt.token!==token || record?.popup!==event.source) return
    cancelAttempt(id)
    return {id,token,online:attempt.online,ready:ready===true,limited:event.data.limited===true}
  }
  function acceptHost(event:Event):LaunchResult|undefined {
    const data=(event as CustomEvent).detail
    if(data?.type!=='casio-launch-result')return
    const {id,token,ready,limited}=data
    const attempt=owned(id)?.attempt
    if(!attempt || token!==attempt.token)return
    cancelAttempt(id)
    return {id,token,online:attempt.online,ready:ready===true,limited:limited===true}
  }
  // Call directly from the local click; awaiting before opening can lose
  // browser user activation. An online launch calls this after its response.
  function open(m:Target,{online,ready,onReadyFocus}:OpenOptions) {
    const old=owned(m.id)
    if(old && (localBackend || old.attempt || (m.state==='running' && ready))) {
      if(!old.attempt) onReadyFocus?.()
      activatePopup(old.popup)
      return
    }
    const target:LaunchTarget={id:m.id,token:launchToken(),online}
    stagePreview(target,m)
    const url=pageUrl('/emu/',{id:m.id,attempt:target.token})
    // Never target a former popup by name after it has navigated elsewhere.
    const popup=singleWindowHost()?null:(old?.popup ?? window.open(url,'_blank',emulatorPopupFeatures(m,screen,usesNativeWindows())))
    if(popup) {
      if(old) popup.location.replace(url)
      popups.set(m.id,{popup,attempt:{token:target.token,online,deadline:Date.now()+launchReadyTimeout+1000}})
      popup.focus()
    } else if(localBackend)notify('Web.PopupBlocked')
    else if(!usesNativeWindows()) {
      setSamePageLaunch(target)
      if(singleWindowHost())navigateMobile(url)
      else location.assign(url)
    }
  }

  return {open,close,save,isOpen:(id:string)=>!!owned(id),cancelAttempt,poll,accept,acceptHost,isOpening:(id:string)=>popups.get(id)?.attempt?.online===false}
}

export type EmulatorWindows = ReturnType<typeof useEmulatorWindows>
