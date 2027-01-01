import { onMounted,onBeforeUnmount,watch,ref,shallowRef } from 'vue'
import type { Client,Capabilities,Frame,SymbolRow,LiveData,StreamArgs } from '../sdk'
export type PanelFrame = Pick<Frame,'paused'|'resetId'|'revision'>
export type Panel = {client:Client, caps:Capabilities, frame:PanelFrame, visible:boolean, focused:boolean, symbols:SymbolRow[]}
export type Jump = {space:string,address:number,kind?:string,write?:boolean}
export const hex=(n:number,width=2)=>n.toString(16).toUpperCase().padStart(width,'0')
// A zero write mask means read-only, not an 8-bit display (notably ER0–ER14).
export function registerHex(name:string,value:number,caps?:Capabilities,mask?:number){
  if(caps?.architecture==='ePS'){
    if(name==='PC'||name==='LCDAR')return hex(value,5)
    if(name==='STKPTR')return hex(value,4)
    if(/^INDF\d+$/.test(name))return hex(value,(mask??value)>127?5:2)
  }
  if(caps?.architecture==='T4x'){
    if(/^R\d+$/.test(name))return hex(value,1)
    if(name==='SP')return hex(value,2)
  }
  return hex(value,/^(?:ER\d+|ELR\d+|PC|SP|EA|LR)$/.test(name)?4:2)
}
export function address(text:string,max=0xffffff) {
  if (!/^(0x)?[0-9a-f]+$/i.test(text.trim()) || parseInt(text,16)>max) throw Error('invalid')
  return parseInt(text,16)
}
export function useDocumentVisible(){
  const visible=ref(!document.hidden)
  const update=()=>visible.value=!document.hidden
  document.addEventListener('visibilitychange',update)
  onBeforeUnmount(()=>document.removeEventListener('visibilitychange',update))
  return visible
}

// Scope each subscription to the visible panel and release its slot on change.
export function useStream<K extends keyof LiveData>(client:Client,name:K,hz:number|(()=>number),
  source:()=>StreamArgs<K>|undefined,receive:(value:LiveData[K],args:StreamArgs<K>)=>void,
  error:{value:string}){
  const visible=useDocumentVisible()
  watch([()=>visible.value?source():undefined,()=>typeof hz==='number'?hz:hz()],([args,rate],_,cleanup)=>{
    if(!args)return
    const fail=()=>{error.value='Web.DebugFailed'}
    try {
      cleanup(client.subscribe(name,rate,args,data=>{
        if(error.value==='Web.DebugFailed')error.value=''
        receive(data,args)
      },fail))
    } catch(e) {
      if(!(e instanceof RangeError)) throw e
      fail()
    }
  },{immediate:true})
}

// Unchanged snapshots are suppressed. Highlights need their own expiry
// even when no more packets arrive. Paused values stay marked for inspection.
export function useHighlights<K>(paused:()=>boolean,duration:number){
  const marks=shallowRef(new Map<K,number>())
  let timer=0
  function expire(){
    clearTimeout(timer)
    if(paused()||!marks.value.size)return
    const now=performance.now()
    let next=Infinity
    const active=new Map<K,number>()
    for(const [key,time] of marks.value){
      if(time+duration<=now)continue
      active.set(key,time)
      next=Math.min(next,time+duration)
    }
    if(active.size!==marks.value.size)marks.value=active
    if(active.size)timer=window.setTimeout(expire,next-now+1)
  }
  watch([marks,paused],expire)
  onBeforeUnmount(()=>clearTimeout(timer))
  return marks
}

export function useActions(refresh?:()=>Promise<void>){
  const error=ref('')
  async function act(fn:()=>Promise<unknown>){
    error.value=''
    try {await fn();await refresh?.()}
    catch(e) {error.value=e instanceof Error && e.message==='invalid'?'Web.Invalid':'Web.DebugFailed'}
  }
  return {act,error}
}

// Serialize refreshes, retaining a final refresh requested during a round trip.
export function usePage(props:Panel,read:()=>Promise<void>) {
  const {act,error}=useActions(refresh)
  let busy=false, again=false, dead=false
  async function refresh() {
    if (!props.visible || document.hidden || dead) return
    if (busy) {again=true;return}
    busy=true
    try { await read(); if(error.value==='Web.DebugFailed')error.value='' } catch {error.value='Web.DebugFailed'}
    finally {busy=false;if(again){again=false;void refresh()}}
  }
  watch([()=>props.visible,()=>props.caps,()=>props.frame.revision,()=>props.frame.paused,()=>props.frame.resetId],refresh)
  onMounted(()=>{
    void refresh()
    document.addEventListener('visibilitychange',refresh)
  })
  onBeforeUnmount(()=>{dead=true;document.removeEventListener('visibilitychange',refresh)})
  return {refresh,act,error}
}
