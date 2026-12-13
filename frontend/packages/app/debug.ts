import { onMounted,onBeforeUnmount,watch,ref } from 'vue'
import type { Client,Capabilities,Frame,SymbolRow } from '../sdk'
export type Panel = {client:Client, caps:Capabilities, frame:Frame, visible:boolean, symbols:SymbolRow[]}
export type Jump = {space:string,address:number,kind?:string,write?:boolean}
export const hex=(n:number,width=2)=>n.toString(16).toUpperCase().padStart(width,'0')
export function address(text:string,max=0xffffff) {
  if (!/^(0x)?[0-9a-f]+$/i.test(text.trim()) || parseInt(text,16)>max) throw Error('invalid')
  return parseInt(text,16)
}
// Serialize refreshes, retaining a final refresh requested during a round trip.
export function usePage(props:Panel,read:()=>Promise<void>,interval=350) {
  const error=ref('')
  let busy=false, again=false, dead=false, timer:number
  async function refresh() {
    if (!props.visible || document.hidden || dead) return
    if (busy) {again=true;return}
    busy=true
    try { await read(); if(error.value==='Web.DebugFailed')error.value='' } catch {error.value='Web.DebugFailed'}
    finally {busy=false;if(again){again=false;void refresh()}}
  }
  async function act(fn:()=>Promise<unknown>) {
    error.value=''
    try {await fn();await refresh()}
    catch(e) {error.value=e instanceof Error && e.message==='invalid'?'Web.Invalid':'Web.DebugFailed'}
  }
  watch([()=>props.visible,()=>props.caps,()=>props.frame.revision,()=>props.frame.paused,()=>props.frame.resetId],refresh)
  onMounted(()=>{
    void refresh()
    if(interval) timer=window.setInterval(refresh,interval)
    document.addEventListener('visibilitychange',refresh)
  })
  onBeforeUnmount(()=>{dead=true;clearInterval(timer);document.removeEventListener('visibilitychange',refresh)})
  return {refresh,act,error}
}
