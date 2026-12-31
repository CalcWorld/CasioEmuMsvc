import { computed, ref } from 'vue'
import { ApiError, instances, onlineRequest, stopInstance, type OnlineModel } from '../../sdk'
import { emptyFilters, filterOnlineModels } from './modelFilters'
import { prepareAuthorization } from '../host'
import type { EmulatorWindows } from './useEmulatorWindows'

export function useOnlineModels(windows:EmulatorWindows,notify:(key:string)=>void,serviceReady:(id:number)=>void) {
  const signedIn=ref(false), sessionOnly=ref(false)
  const onlinePending=ref(new Set<string>())
  const stopRequests=ref(new Set<string>()), stopping=ref(new Set<string>())
  const onlineAddress=ref(''), savedOnlineAddress=ref('')
  const onlineEntries=ref<OnlineModel[]>([]), readyOnline=ref(new Set<string>())
  const onlineFilters=ref(emptyFilters())
  const onlineFamilies=computed(()=>[...new Set(onlineEntries.value.map(m=>m.family))].sort())
  const onlineCards=computed(()=>filterOnlineModels(onlineEntries.value,onlineFilters.value,readyOnline.value))
  const actionKey=(op:string,id?:string)=>id?op+':'+id:op
  const resettingSession=()=>onlinePending.value.has('logout')||onlinePending.value.has('address')
  const stopPending=({instanceId:id}:OnlineModel)=>!!id&&(stopRequests.value.has(id)||stopping.value.has(id))
  const cardState=(m:OnlineModel)=>onlinePending.value.has(actionKey('launch',m.id)) ||
    (!m.instanceId && m.state!=='off') ? 'starting' : m.state
  const canCancelAuthorization=ref(false)
  let authorizationDeadline=0, onlineRead=0, onlineSession=0
  let activePoll:number|undefined, observingStops:number|undefined

  function clearOnline() {
    ++onlineSession
    ++onlineRead
    const ids=new Set([...stopping.value,...stopRequests.value])
    for(const m of onlineEntries.value) if(m.instanceId) ids.add(m.instanceId)
    for(const id of ids) {
      windows.cancelAttempt(id)
      windows.close(id)
    }
    stopping.value.clear()
    stopRequests.value.clear()
    signedIn.value=false
    onlineEntries.value=[]
    readyOnline.value.clear()
    authorizationDeadline=0
    canCancelAuthorization.value=false
  }
  function applyOnline(entries:OnlineModel[]) {
    onlineEntries.value=entries
    if (!onlineFamilies.value.includes(onlineFilters.value.family)) onlineFilters.value.family=''
    for (const id of readyOnline.value) if (!entries.some(m=>m.instanceId===id)) readyOnline.value.delete(id)
  }
  async function pollOnline() {
    // Cached reads must neither overlap a current cache read nor supersede a
    // provider refresh (including its status check or address change).
    if(onlinePending.value.has('refresh') || resettingSession() || activePoll===onlineRead) return
    if(!signedIn.value&&(authorizationDeadline||onlinePending.value.has('login')))return
    const read=++onlineRead
    activePoll=read
    try {
      // Even a signed-out online tab must see a restarted local service.
      // This status read uses the native cached state, not the provider.
      if(!signedIn.value){
        const status=await onlineRequest('status')
        if(read===onlineRead)serviceReady(status.serviceId)
        return
      }
      const result=await onlineRequest('models')
      if (read!==onlineRead) return
      serviceReady(result.serviceId)
      if (!result.models.length) {
        const status=await onlineRequest('status')
        if (read!==onlineRead) return
        serviceReady(status.serviceId)
        if (!status.signedIn) return clearOnline()
      }
      applyOnline(result.models)
    } catch { /* Retry on the next poll without an operation toast. */ }
    finally { if(activePoll===read) activePoll=undefined }
  }

  function finishStop(id:string) {
    stopping.value.delete(id)
    windows.close(id)
    readyOnline.value.delete(id)
    // Do not leave an exited instance actionable while the catalogue refresh
    // is busy. Never replace a new instance of the same provider model.
    const row=onlineEntries.value.findIndex(m=>m.instanceId===id)
    if(row>=0) onlineEntries.value[row]={...onlineEntries.value[row],instanceId:null,state:'off'}
  }
  async function pollStops() {
    const session=onlineSession
    if(!stopping.value.size || observingStops===session || resettingSession()) return
    observingStops=session
    const watched=[...stopping.value]
    try {
      // /api/instances retains a closing worker until its native exit.
      // This read stays independent of provider refreshes and launcher tabs.
      const active=new Set((await instances()).filter(m=>m.online).map(m=>m.id))
      // An explicit session reset closes its own windows after completion.
      if(session!==onlineSession || resettingSession()) return
      const exited=watched.filter(id=>stopping.value.has(id) && !active.has(id))
      if(!exited.length) return
      ++onlineRead
      for(const id of exited) finishStop(id)
      void pollOnline()
    } catch { /* Unavailable is not proof of exit. Try again next tick. */ }
    finally { if(observingStops===session) observingStops=undefined }
  }
  async function stopOnline(m:OnlineModel) {
    const id=m.instanceId
    if(!id || m.state==='closing' || stopPending(m)) return
    const session=onlineSession
    stopRequests.value.add(id)
    windows.cancelAttempt(id)
    try {
      const exited=await stopInstance(id)
      if(session!==onlineSession) return
      ++onlineRead
      if(exited) finishStop(id)
      else {
        stopping.value.add(id)
        void pollStops()
      }
      await pollOnline()
    } catch { if(session===onlineSession) notify('Web.OnlineStopFailed') }
    finally { if(session===onlineSession) stopRequests.value.delete(id) }
  }
  function enterOnline(m:OnlineModel) {
    if(stopPending(m)) return
    const {instanceId:id,width,height,state}=m
    if(!id || !width || !height) return notify('Web.OnlineRequestFailed')
    windows.open({...m,modelId:m.id,id,width,height,state},{online:true,ready:readyOnline.value.has(id)})
  }
  async function onlineAction(op:'login'|'launch'|'logout'|'address'|'refresh',model?:OnlineModel,background=false) {
    const key=actionKey(op,model?.id)
    if (onlinePending.value.has(key)) return
    onlinePending.value.add(key)
    const session=onlineSession
    let rereadCatalog=false
    const browser=op==='login'?prepareAuthorization():null
    try {
      if(op==='login'){
        const data=await onlineRequest('login')
        if(session!==onlineSession){browser?.close();return}
        authorizationDeadline=Date.now()+600000
        canCancelAuthorization.value=!!browser?.canCancel
        if(!await browser?.open(data.verificationUrl)){
          await cancelAuthorization()
          throw Error('Unable to open authorization')
        }
      } else if(op==='launch'&&model){
        const data:OnlineModel=await onlineRequest('launch',model.id)
        if(session!==onlineSession) return
        ++onlineRead
        onlineEntries.value=onlineEntries.value.map(m=>m.id===data.id?data:m)
        enterOnline(data)
      } else if(op==='logout'){
        await onlineRequest('logout')
        if(session===onlineSession) clearOnline()
      } else {
        const address=onlineAddress.value.trim()
        if(op==='address'){
          await onlineRequest('address',address)
          if(session!==onlineSession)return
          clearOnline()
        }
        // Refresh may overlap launching/stopping; a late list must not undo a
        // newer mutation or bring back a signed-out session.
        const currentSession=onlineSession, read=++onlineRead
        const state=await onlineRequest('status')
        if(currentSession!==onlineSession)return
        serviceReady(state.serviceId)
        const addressChanged=onlineAddress.value===savedOnlineAddress.value||op==='address'
        savedOnlineAddress.value=state.address
        if(addressChanged) onlineAddress.value=state.address
        signedIn.value=Boolean(state.signedIn)
        if (state.authorization==='failed'||state.authorization==='expired') {
          if(authorizationDeadline)notify(state.authorization==='expired'?'StartupUI.OnlineAuthorizationExpired':'Web.OnlineRequestFailed')
          authorizationDeadline=0
          canCancelAuthorization.value=false
        }
        if (!signedIn.value) {
          if(onlineEntries.value.length || stopping.value.size || stopRequests.value.size) clearOnline()
        } else {
          authorizationDeadline=0
          canCancelAuthorization.value=false
          sessionOnly.value=Boolean(state.sessionOnly)
          const result=await onlineRequest('refresh')
          if(currentSession!==onlineSession) return
          if(read===onlineRead) applyOnline(result.models)
          // The provider refresh populated the native cache. If an instance
          // changed meanwhile, read that catalogue with current instance IDs.
          else rereadCatalog=true
        }
      }
    } catch (err) {
      browser?.close()
      const expired=err instanceof ApiError && err.status===401
      if (expired && session===onlineSession) clearOnline()
      if (!background && (session===onlineSession || expired || op==='address'))
        notify(err instanceof ApiError && err.code==='instance-limit'?'Web.InstanceLimit':
          expired?'StartupUI.OnlineLoginExpired':'Web.OnlineRequestFailed')
    } finally {
      onlinePending.value.delete(key)
      if(rereadCatalog) await pollOnline()
    }
  }

  async function cancelAuthorization(){
    authorizationDeadline=0
    canCancelAuthorization.value=false
    ++onlineSession
    ++onlineRead
    await onlineRequest('cancel').catch(()=>{})
  }
  function confirmReady(id:string) {
    readyOnline.value.delete(id)
    readyOnline.value.add(id)
  }
  function tick() {
    if(!authorizationDeadline) return void pollOnline()
    if(Date.now()<authorizationDeadline) return void onlineAction('refresh',undefined,true)
    authorizationDeadline=0
    canCancelAuthorization.value=false
    notify('StartupUI.OnlineAuthorizationExpired')
  }

  return {signedIn,sessionOnly,onlinePending,onlineAddress,savedOnlineAddress,onlineFilters,onlineFamilies,onlineCards,
    stopPending,cardState,enterOnline,stopOnline,onlineAction,pollOnline,pollStops,confirmReady,tick,canCancelAuthorization,cancelAuthorization}
}
