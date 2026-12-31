import { computed, ref } from 'vue'
import { catalog, refreshModels, stopInstance, type Entry } from '../../sdk'
import { readRecent, rememberRecent } from '../launch'
import { localBackend } from '../../sdk/transport'
import type { EmulatorWindows } from './useEmulatorWindows'

export function useLocalModels(windows:EmulatorWindows,notify:(key:string)=>void,serviceReady:(id?:number)=>void) {
  const models=ref<Entry[]>([])
  const recent=ref(readRecent()), selected=ref('')
  const ready=ref(new Set<string>())
  const onlineEnabled=ref(false), modelTransferEnabled=ref(false), loaded=ref(false), unavailable=ref(false)
  const stopping=ref(new Set<string>()), stopRequests=ref(new Set<string>())
  const hasStopping=computed(()=>stopping.value.size>0)
  let reading:Promise<void>|undefined, queued=false

  const state=(m:Entry)=>stopping.value.has(m.id)||stopRequests.value.has(m.id)?'closing':m.state
  function finishStop(id:string) {
    stopping.value.delete(id)
    windows.close(id)
    ready.value.delete(id)
  }
  async function readCatalog() {
    try {
      const result=await catalog()
      serviceReady(result.serviceId)
      if(localBackend)for(const m of result.models){
        if(windows.isOpen(m.id))m.state=windows.isOpening(m.id)?'starting':'running'
      }
      models.value=result.models
      selected.value=result.selected
      for(const id of stopping.value) {
        const current=result.models.find(m=>m.id===id)?.state
        if(!current||current==='off') finishStop(id)
      }
      for(const id of ready.value) {
        if(!result.models.some(m=>m.id===id&&(m.state==='running'||m.state==='closing'))) ready.value.delete(id)
      }
      onlineEnabled.value=Boolean(result.onlineModels)
      modelTransferEnabled.value=result.modelTransfer!==false
      loaded.value=true
      unavailable.value=false
    } catch { unavailable.value=true }
  }
  // Timer ticks can join the current request. Mutations need one fresh read
  // afterwards, even if they finished while a previous response was in flight.
  function refresh():Promise<void> {
    if(reading) {
      queued=true
      return reading
    }
    reading=(async()=>{
      do {
        queued=false
        await readCatalog()
      } while(queued)
      reading=undefined
    })()
    return reading
  }
  function poll() {
    if(!reading) void refresh()
  }
  async function rescan() {
    try {
      await refreshModels()
      await refresh()
    } catch { notify('Web.RescanFailed') }
  }
  function open(m:Entry) {
    if(windows.isOpening(m.id)||state(m)==='closing') return
    windows.open(m.activePresentation?{...m,...m.activePresentation}:m,{
      online:false,ready:ready.value.has(m.id),onReadyFocus:()=>{recent.value=rememberRecent(m.id)}
    })
  }
  async function stop(m:Entry) {
    if(state(m)!=='running') return
    stopRequests.value.add(m.id)
    windows.cancelAttempt(m.id)
    try {
      if(localBackend){
        await windows.save(m.id)
        finishStop(m.id)
      }else if(await stopInstance(m.id)) finishStop(m.id)
      else stopping.value.add(m.id)
      await refresh()
    } catch { notify('Web.StopFailed') }
    finally { stopRequests.value.delete(m.id) }
  }
  function confirmReady(id:string) {
    ready.value.add(id)
    recent.value=rememberRecent(id)
  }
  function restoreRecent() { recent.value=readRecent() }

  return {models,recent,selected,ready,onlineEnabled,modelTransferEnabled,loaded,unavailable,hasStopping,
    state,open,stop,refresh,poll,rescan,confirmReady,restoreRecent}
}
