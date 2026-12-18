import { computed, ref } from 'vue'
import { ApiError, onlineRequest, stopInstance, type OnlineModel } from '../../sdk'
import { emptyFilters, filterOnlineModels } from './modelFilters'
import type { EmulatorWindows } from './useEmulatorWindows'

export function useOnlineModels(windows:EmulatorWindows,notify:(key:string)=>void) {
  const signedIn=ref(false), sessionOnly=ref(false)
  const onlinePending=ref(new Set<string>())
  const onlineAddress=ref(''), savedOnlineAddress=ref('')
  const onlineEntries=ref<OnlineModel[]>([]), readyOnline=ref(new Set<string>())
  const onlineFilters=ref(emptyFilters())
  const onlineFamilies=computed(()=>[...new Set(onlineEntries.value.map(m=>m.family))].sort())
  const onlineCards=computed(()=>filterOnlineModels(onlineEntries.value,onlineFilters.value,readyOnline.value))
  const actionKey=(op:string,id?:string)=>id?op+':'+id:op
  const stopPending=(m:OnlineModel)=>onlinePending.value.has(actionKey('stop',m.id))
  const cardState=(m:OnlineModel)=>onlinePending.value.has(actionKey('launch',m.id)) ||
    (!m.instanceId && m.state!=='off') ? 'starting' : m.state
  let authorizationDeadline=0, onlineRead=0, onlineSession=0

  function clearOnline() {
    ++onlineSession
    ++onlineRead
    for(const m of onlineEntries.value) if(m.instanceId) {
      windows.cancelAttempt(m.instanceId)
      windows.close(m.instanceId)
    }
    signedIn.value=false
    onlineEntries.value=[]
    readyOnline.value.clear()
    authorizationDeadline=0
  }
  function applyOnline(entries:OnlineModel[]) {
    onlineEntries.value=entries
    if (!onlineFamilies.value.includes(onlineFilters.value.family)) onlineFilters.value.family=''
    for (const id of readyOnline.value) if (!entries.some(m=>m.instanceId===id)) readyOnline.value.delete(id)
  }
  async function pollOnline() {
    if (!signedIn.value) return
    const read=++onlineRead
    try {
      const result=await onlineRequest('models')
      if (read!==onlineRead) return
      if (!result.models.length) {
        const status=await onlineRequest('status')
        if (read!==onlineRead) return
        if (!status.signedIn) return clearOnline()
      }
      applyOnline(result.models)
    } catch { /* Retry on the next poll without an operation toast. */ }
  }
  async function stopOnline(m:OnlineModel) {
    const id=m.instanceId, key=actionKey('stop',m.id)
    if (!id || onlinePending.value.has(key)) return
    onlinePending.value.add(key)
    windows.cancelAttempt(id)
    try {
      if (await stopInstance(id)) {
        windows.close(id)
        readyOnline.value.delete(id)
      }
      await pollOnline()
    } catch { notify('Web.OnlineStopFailed') }
    finally { onlinePending.value.delete(key) }
  }
  function enterOnline(m:OnlineModel) {
    const {instanceId:id,width,height,state}=m
    if(!id || !width || !height) return notify('Web.OnlineRequestFailed')
    windows.open({id,width,height,state},{online:true,ready:readyOnline.value.has(id)})
  }
  async function onlineAction(op:'login'|'launch'|'logout'|'address'|'refresh',model?:OnlineModel,background=false) {
    const key=actionKey(op,model?.id)
    if (onlinePending.value.has(key)) return
    onlinePending.value.add(key)
    const session=onlineSession
    const popup=op==='login'?window.open('about:blank','_blank'):null
    try {
      if(op==='login'){
        const data=await onlineRequest('login')
        if(session!==onlineSession){popup?.close();return}
        authorizationDeadline=Date.now()+600000
        if(popup && !popup.closed) popup.location.replace(data.verificationUrl)
        else if(!popup) location.assign(data.verificationUrl)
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
        const addressChanged=onlineAddress.value===savedOnlineAddress.value||op==='address'
        savedOnlineAddress.value=state.address
        if(addressChanged) onlineAddress.value=state.address
        signedIn.value=Boolean(state.signedIn)
        if (!signedIn.value) {
          if(onlineEntries.value.length) clearOnline()
        } else {
          authorizationDeadline=0
          sessionOnly.value=Boolean(state.sessionOnly)
          const result=await onlineRequest('refresh')
          if(currentSession===onlineSession && read===onlineRead) applyOnline(result.models)
        }
      }
    } catch (err) {
      popup?.close()
      const expired=err instanceof ApiError && err.status===401
      if (expired && session===onlineSession) clearOnline()
      if (!background && (session===onlineSession || expired || op==='address'))
        notify(expired?'StartupUI.OnlineLoginExpired':'Web.OnlineRequestFailed')
    } finally {
      onlinePending.value.delete(key)
    }
  }

  function confirmReady(id:string) {
    readyOnline.value.delete(id)
    readyOnline.value.add(id)
  }
  function tick() {
    if(!authorizationDeadline) return void pollOnline()
    if(Date.now()<authorizationDeadline) return void onlineAction('refresh',undefined,true)
    authorizationDeadline=0
    notify('StartupUI.OnlineAuthorizationExpired')
  }

  return {signedIn,sessionOnly,onlinePending,onlineAddress,savedOnlineAddress,onlineFilters,onlineFamilies,onlineCards,
    stopPending,cardState,enterOnline,stopOnline,onlineAction,pollOnline,confirmReady,tick}
}
