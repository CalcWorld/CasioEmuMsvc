<script setup lang="ts">
import { computed, defineAsyncComponent, nextTick, onMounted, onUnmounted, ref } from 'vue'
import { catalog, stopInstance, onlineRequest, modelPanelUrl, type Entry, type OnlineModel } from '../sdk'
import { languages, locale, setLocale, t } from './i18n'
import StartupNotices from './StartupNotices.vue'
import {readRecent, rememberRecent, launchToken, launchReadyTimeout, setSamePageLaunch, consumeSamePageResult, type LaunchTarget} from './launch'
const ModelEditor=defineAsyncComponent(()=>import('./ModelEditor.vue'))
import icon from '../../../CasioEmuMsvc/icon.ico'

const models = ref<Entry[]>([])
const filter = ref('all'), catalogUnavailable = ref(false)
const recent = ref(readRecent())
const selected = ref('')
const readyLocal = ref(new Set<string>()), readyOnline = ref(new Set<string>())
const onlineEnabled=ref(false), signedIn=ref(false)
const onlinePending=ref(new Set<string>())
const onlineAddress=ref(''), savedOnlineAddress=ref('')
const onlineEntries=ref<OnlineModel[]>([])
const online = computed(() => filter.value === 'online')
const localFilters = ref({family:'', kind:'', search:''})
const onlineFilters = ref({family:'', kind:'', search:''})
const currentFilters = computed(() => online.value ? onlineFilters.value : localFilters.value)
const onlineFamilies=computed(()=>[...new Set(onlineEntries.value.map(m=>m.family))].sort())
const actionKey=(op:string,id?:string)=>id?op+':'+id:op
const launchPending=(m:OnlineModel)=>onlinePending.value.has(actionKey('launch',m.id))
const stopPending=(m:OnlineModel)=>onlinePending.value.has(actionKey('stop',m.id))
function matches(filters: typeof localFilters.value, family: string, real: boolean, fields: (string | null | undefined)[]) {
  return (!filters.family || family===filters.family) &&
    (!filters.kind || (real ? 'real' : 'emu')===filters.kind) &&
    fields.join(' ').toLowerCase().includes(filters.search.trim().toLowerCase())
}
const runningFirst=(a:Entry['state'],b:Entry['state'])=>Number(b==='running')-Number(a==='running')
const onlineCards=computed(()=>{
  const order=[...readyOnline.value].reverse()
  const rank=(m:OnlineModel)=>m.instanceId && order.includes(m.instanceId)?order.indexOf(m.instanceId):order.length
  return onlineEntries.value.filter(m=>matches(onlineFilters.value,m.family,m.real,[m.id,m.name,m.family]))
    .sort((a,b)=>runningFirst(a.state,b.state) || rank(a)-rank(b))
})
let authorizationDeadline=0, onlineRead=0, onlineSession=0
const sessionOnly=ref(false)
const reservedOnlineWindows = new Map<string,Window>()
const toast = ref<{key:string,id:number}>()
let toastTimer=0, toastId=0
function dismissToast() {
  clearTimeout(toastTimer)
  toast.value=undefined
}
function notify(key:string) {
  toast.value={key,id:++toastId}
  clearTimeout(toastTimer)
  toastTimer=window.setTimeout(dismissToast,6500)
}
function clearOnline() {
  ++onlineSession
  ++onlineRead
  for(const popup of reservedOnlineWindows.values()) popup.close()
  reservedOnlineWindows.clear()
  for(const m of onlineEntries.value) if(m.instanceId) {
    attempts.delete(m.instanceId)
    windows.get(m.instanceId)?.close()
    windows.delete(m.instanceId)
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
  attempts.delete(id)
  try {
    if (await stopInstance(id)) {
      windows.get(id)?.close()
      windows.delete(id)
      readyOnline.value.delete(id)
    }
    await pollOnline()
  } catch { notify('Web.OnlineStopFailed') }
  finally { onlinePending.value.delete(key) }
}
function enterOnline(m:OnlineModel) {
  if(m.instanceId) openWindow({...m,id:m.instanceId},true)
}
async function onlineAction(op:'login'|'launch'|'logout'|'address'|'refresh',model?:OnlineModel,background=false) {
  const key=actionKey(op,model?.id)
  if (onlinePending.value.has(key)) return
  onlinePending.value.add(key)
  const session=onlineSession
  // Reserve a window in the click handler; opening after a network await
  // loses user activation in browsers with stricter popup blocking.
  const popup=op==='login'?window.open('about:blank','_blank'):
    op==='launch'?window.open('about:blank','_blank',popupSize(model??{})):null
  if(op==='launch'&&model&&popup) reservedOnlineWindows.set(model.id,popup)
  try {
    if(op==='login'){
      const data=await onlineRequest('login')
      if(session!==onlineSession){popup?.close();return}
      authorizationDeadline=Date.now()+600000
      if(popup && !popup.closed) popup.location.replace(data.verificationUrl)
      else if(!popup) location.assign(data.verificationUrl)
    } else if(op==='launch'&&model){
      const data:OnlineModel=await onlineRequest('launch',model.id)
      if(session!==onlineSession){popup?.close();return}
      ++onlineRead
      onlineEntries.value=onlineEntries.value.map(m=>m.id===data.id?data:m)
      if(data.instanceId && !popup?.closed) openWindow({...data,id:data.instanceId},true,popup)
      else popup?.close()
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
    const expired=err instanceof Error && err.message==='expired'
    if (expired && session===onlineSession) clearOnline()
    if (!background && (session===onlineSession || expired || op==='address'))
      notify(expired?'StartupUI.OnlineLoginExpired':'Web.OnlineRequestFailed')
  } finally {
    if(op==='launch'&&model) reservedOnlineWindows.delete(model.id)
    onlinePending.value.delete(key)
  }
}
const pendingPackage = ref<File>(), password = ref(''), needsPassword = ref(false)
const managementStatus = ref(''), managementBusy = ref(false)
function choosePackage(event: Event) {
  const input = event.target as HTMLInputElement
  pendingPackage.value = input.files?.[0]
  input.value = ''
  password.value = ''
  needsPassword.value = false
  managementStatus.value = ''
}
function cancelPackage() {
  pendingPackage.value = undefined
  password.value = ''
  needsPassword.value = false
}
async function importPackage() {
  const file = pendingPackage.value
  if (!file || managementBusy.value) return
  managementBusy.value = true
  managementStatus.value = ''
  try {
    const headers: Record<string,string> = {
      'X-CasioEmu-Local-Manager':'1','Content-Type':'application/octet-stream',
      'X-CasioEmu-Package-Name':file.name.replace(/\.package$/i,'').replace(/[^A-Za-z0-9_-]/g,'_').slice(0,80)
    }
    if (needsPassword.value) headers['X-CasioEmu-Package-Password']=passwordHeader(password.value)
    const res=await fetch('/api/local/import',{method:'POST',body:file,headers})
    if (res.ok) {
      cancelPackage()
      managementStatus.value=t('Web.ImportComplete')
      await refresh()
    } else {
      const code=(await res.json().catch(()=>({}))).error
      needsPassword.value=code==='password-required'||code==='password-invalid'
      if (needsPassword.value) managementStatus.value=t(code==='password-required'?'Web.PasswordRequired':'Web.PackagePasswordInvalid')
      else notify('Web.ImportUnchanged')
    }
  } catch { notify('Web.ImportFailed') }
  finally { password.value=''; managementBusy.value=false }
}
const exportDialog = ref<HTMLDialogElement>()
const exportTarget = ref<Entry>()
const exportPassword = ref('')
const exporting = ref(false)
function openExport(model: Entry) {
  exportTarget.value = model
  exportPassword.value = ''
  managementStatus.value = ''
  exportDialog.value?.showModal()
}
// Fetch accepts byte strings for header values. The desktop packer uses UTF-8 bytes.
function passwordHeader(value: string) {
  return String.fromCharCode(...new TextEncoder().encode(value))
}
async function exportPackage() {
  const m = exportTarget.value
  if (!m || exporting.value) return
  exporting.value = true
  try {
    const headers: Record<string,string> = {'X-CasioEmu-Local-Manager':'1'}
    if (exportPassword.value) headers['X-CasioEmu-Package-Password'] = passwordHeader(exportPassword.value)
    const res=await fetch('/api/local/export/'+encodeURIComponent(m.id),{method:'POST',headers})
    if(!res.ok) {
      const code=(await res.json().catch(()=>({}))).error
      notify(code==='nonportable-path'?'Web.ExportNonportablePath':'Web.ExportFailed')
      return
    }
    const url=URL.createObjectURL(await res.blob())
    const link=document.createElement('a')
    link.href=url
    link.download=m.folder+'.package'
    link.click()
    setTimeout(()=>URL.revokeObjectURL(url),1000)
  } catch { notify('Web.ExportFailed') }
  finally {
    exporting.value = false
    exportDialog.value?.close()
  }
}
async function rescan() {
  try {
    const response = await fetch('/api/local/refresh', {method:'POST',headers:{'X-CasioEmu-Local-Manager':'1'}})
    if (!response.ok) throw Error()
    await refresh()
  } catch { notify('Web.RescanFailed') }
}
const familyOptions = computed(() => [...new Set(models.value.map(m => m.hardware))].sort((a,b)=>a-b))
const sumText = (n: number|null) => n===null?'—':n.toString(16).toUpperCase().padStart(4,'0')
const sumStatus = (status:string) => t('Web.Checksum.'+status)
const families: Record<number,string> = {3:'ES PLUS',4:'ClassWiz',5:'ClassWiz II',6:'5800P',7:'MathPrint',8:'Solar II',9:'EPS6800',10:'EPS6009',11:'EPS9500',12:'EPS6800',13:'MultiView'}
const filters = computed(() => [
  ['recent',t('StartupUI.RecentlyUsed'),models.value.filter(m => recent.value.includes(m.id)).length],
  ['all',t('Web.LocalModels'),models.value.length],
  ...(onlineEnabled.value ? [['online',t('Web.OnlineModels'),null]] : [])
])
const visible = computed(() => models.value.filter(m =>
  (filter.value === 'all' || recent.value.includes(m.id)) &&
  matches(localFilters.value,String(m.hardware),m.real,[m.name,m.folder,families[m.hardware],m.version])
).sort((a,b) => {
  const byState=runningFirst(a.state,b.state)
  if (byState) return byState
  const recentRank=(id:string)=>{
    const rank=recent.value.indexOf(id)
    return rank<0?recent.value.length:rank
  }
  if (filter.value === 'recent') return recentRank(a.id)-recentRank(b.id)
  const order = (m: Entry) => readyLocal.value.has(m.id) ? 0 :
    m.id === selected.value ? 1 : m.name.startsWith('fx-') ? 2 : 3
  return order(a)-order(b) || (order(a)===0?recentRank(a.id)-recentRank(b.id):0)
    || a.name.localeCompare(b.name,'en',{numeric:true})
}))
// Keep this launcher mounted so editor navigation does not reset its filters,
// scroll, focus or local instance windows.
function editParam() {
  const id=new URLSearchParams(location.search).get('edit')
  return id && /^[0-9]{1,20}$/.test(id)?id:null
}
const editing=ref(editParam())
const editor=ref<InstanceType<typeof ModelEditor>>()
let editorScroll=0, editorTrigger:HTMLElement|undefined, skipLeaveConfirmation=false
function editorUrl(id:string|null) {
  const url=new URL(location.href)
  if (id) url.searchParams.set('edit',id)
  else url.searchParams.delete('edit')
  return url
}
function showEditor(id:string,event:MouseEvent) {
  editorScroll=window.scrollY
  editorTrigger=event.currentTarget as HTMLElement
  history.pushState({casioLocalEditor:true,editorScroll},'',editorUrl(id))
  editing.value=id
  void nextTick(()=>window.scrollTo(0,0))
}
function setEditor(id:string|null) {
  editing.value=id
  void nextTick(()=>{
    if (id) window.scrollTo(0,0)
    else {
      window.scrollTo(0,editorScroll)
      if (editorTrigger?.isConnected) editorTrigger.focus({preventScroll:true})
    }
  })
}
function editorNavigation() {
  const next=editParam()
  if (next===editing.value) return
  if (!skipLeaveConfirmation && editing.value && editor.value?.isDirty()
      && !window.confirm(t('Web.Editor.DiscardHint'))) {
    history.pushState({casioLocalEditor:true,editorScroll},'',editorUrl(editing.value))
    return
  }
  skipLeaveConfirmation=false
  if (next) editorScroll=history.state?.editorScroll??window.scrollY
  setEditor(next)
}
function closeEditor() {
  if (history.state?.casioLocalEditor) {
    skipLeaveConfirmation=true
    history.back()
  } else {
    history.replaceState(history.state,'',editorUrl(null))
    setEditor(null)
  }
}

let refreshTimer: number, localRevision=0
const windows = new Map<string,Window>()
const attempts = new Map<string,{token:string,online:boolean,popup:Window,deadline:number}>()
const localPending = ref(new Set<string>()), localStopping = ref(new Set<string>())
const localState=(m:Entry)=>localStopping.value.has(m.id)?'closing':
  localPending.value.has(m.id)?'starting':m.state
const actionLabel=(state:Entry['state'])=>state==='off'?'StartupUI.OnlineLaunch':
  state==='running'?'Web.EnterShort':state==='closing'?'Web.Stopping':'Web.Starting'
async function refresh() {
  const revision=++localRevision
  try {
    const result = await catalog()
    if(revision!==localRevision) return
    models.value = result.models
    selected.value = result.selected
    for (const id of readyLocal.value) {
      if (!result.models.some(m=>m.id===id&&(m.state==='running'||m.state==='closing'))) readyLocal.value.delete(id)
    }
    onlineEnabled.value = Boolean(result.onlineModels)
    if(!onlineEnabled.value && filter.value==='online') filter.value='all'
    catalogUnavailable.value = false
  } catch { if(revision===localRevision) catalogUnavailable.value = true }
}
function selectTab(tab:string) {
  filter.value=tab
  if(tab==='online') void onlineAction('refresh')
  else void refresh()
}
function pollLauncher() {
  for (const [id,attempt] of attempts) {
    if (attempt.popup.closed || Date.now()>=attempt.deadline) {
      attempts.delete(id)
      localPending.value.delete(id)
      if (attempt.popup.closed) windows.delete(id)
      else notify(attempt.online?'Web.OnlineRequestFailed':'Web.StartFailed')
    }
  }
  if (!online.value) return void refresh()
  if (!authorizationDeadline) return void pollOnline()
  if (Date.now()<authorizationDeadline) return void onlineAction('refresh',undefined,true)
  authorizationDeadline=0
  notify('StartupUI.OnlineAuthorizationExpired')
}
function confirmReady(id:string, isOnline:boolean) {
  if(isOnline) { readyOnline.value.delete(id); readyOnline.value.add(id) }
  else {
    readyLocal.value.add(id)
    recent.value=rememberRecent(id)
  }
}
function instanceReady(event:MessageEvent) {
  if(event.origin!==location.origin || event.data?.type!=='casio-launch-result') return
  const {id,token,ready}=event.data
  const attempt=attempts.get(id)
  if(!attempt || attempt.token!==token || attempt.popup!==event.source || attempt.popup.closed) return
  attempts.delete(id)
  localPending.value.delete(id)
  if(ready===true) confirmReady(id,attempt.online)
  else notify(attempt.online?'Web.OnlineRequestFailed':'Web.StartFailed')
  if(attempt.online) void pollOnline()
  else void refresh()
}
function returnToLauncher() {
  recent.value=readRecent()
  const result=consumeSamePageResult()
  if (result?.ready) confirmReady(result.id,result.online)
  else if(result) notify(result.online?'Web.OnlineRequestFailed':'Web.StartFailed')
  if (online.value) void pollOnline()
  void refresh()
}
onMounted(() => {
  window.addEventListener('message',instanceReady)
  window.addEventListener('popstate',editorNavigation)
  window.addEventListener('pageshow',returnToLauncher)
  returnToLauncher()
  refreshTimer = window.setInterval(pollLauncher,2500)
})
onUnmounted(() => {
  window.removeEventListener('message',instanceReady)
  window.removeEventListener('popstate',editorNavigation)
  window.removeEventListener('pageshow',returnToLauncher)
  clearInterval(refreshTimer)
  clearTimeout(toastTimer)
})
function open(m: Entry) {
  if (localPending.value.has(m.id)||localStopping.value.has(m.id)) return
  openWindow(m.activePresentation?{...m,...m.activePresentation}:m,false)
}
function popupDimensions(m:{width?:number,height?:number}) {
  const height=Math.max(100,Math.min(890,screen.availHeight-100))
  const width=m.width && m.height?Math.round(height*m.width/m.height):Math.round(height*0.5)
  return {width,height}
}
function popupSize(m:{width?:number,height?:number}) {
  const {width,height}=popupDimensions(m)
  return 'popup,width='+width+',height='+height
}
function openWindow(m: {id:string, width?:number, height?:number, state?:string}, isOnline:boolean, reserved?:Window|null) {
  const old = windows.get(m.id)
  if(old && !old.closed && attempts.has(m.id)) { reserved?.close(); old.focus(); return }
  if(old && !old.closed && m.state==='running' && (isOnline?readyOnline:readyLocal).value.has(m.id)) {
    reserved?.close()
    if(!isOnline) recent.value=rememberRecent(m.id)
    old.focus()
    return
  }
  const target:LaunchTarget={id:m.id,token:launchToken(),online:isOnline}
  const url = '/emu/?'+new URLSearchParams({id:m.id,attempt:target.token})
  const popup = reserved===undefined?window.open(url,'emu-'+m.id,popupSize(m)):reserved
  if (popup) {
    windows.set(m.id,popup)
    attempts.set(m.id,{token:target.token,online:isOnline,popup,deadline:Date.now()+launchReadyTimeout+1000})
    if(!isOnline) localPending.value.add(m.id)
    if(reserved) {
      const {width,height}=popupDimensions(m)
      popup.resizeTo(width,height)
      popup.location.replace(url)
    }
    popup.focus()
  } else {
    setSamePageLaunch(target)
    location.assign(url)
  }
}
async function stop(m: Entry) {
  if(localStopping.value.has(m.id)) return
  localStopping.value.add(m.id)
  attempts.delete(m.id)
  localPending.value.delete(m.id)
  try {
    const stopped=await stopInstance(m.id)
    if(stopped) {
      windows.get(m.id)?.close()
      windows.delete(m.id)
      readyLocal.value.delete(m.id)
    }
    await refresh()
  } catch { notify('Web.StopFailed') }
  finally { localStopping.value.delete(m.id) }
}
</script>

<template>
  <main v-show="!editing" class="launcher">
    <header><strong><img :src="icon" width="34" height="34" alt="">CasioEmu</strong>
      <select :value="locale" :aria-label="t('Ui.ChangeLang')" @change="setLocale(($event.target as HTMLSelectElement).value)">
        <option v-for="lang in languages" :key="lang.id" :lang="lang.id.replace('_','-')" :value="lang.id">{{ lang.name }}</option>
      </select>
    </header>
    <section class="library">
      <div class="heading">
        <h1>{{ t('StartupUI.ChooseModelHint').replace(/\s*[:：]$/, '') }}</h1>
        <div v-if="!online || signedIn" class="launcher-search">
          <div class="launcher-filters">
            <select v-model="currentFilters.family" :aria-label="t('Web.HardwareFamily')">
              <option value="">{{ t('Web.AllFamilies') }}</option>
              <template v-if="online">
                <option v-for="name in onlineFamilies" :key="name" :value="name">{{ name }}</option>
              </template>
              <template v-else>
                <option v-for="h in familyOptions" :key="h" :value="String(h)">{{ families[h] || h }}</option>
              </template>
            </select>
            <select v-model="currentFilters.kind" :aria-label="t('Web.FirmwareType')">
              <option value="">{{ t('Web.AllFirmware') }}</option><option value="real">REAL</option><option value="emu">EMU</option>
            </select>
          </div>
          <label>
            <svg viewBox="0 0 24 24" width="18" stroke="currentColor" stroke-width="2" fill="none"><circle cx="10" cy="10" r="7"/><path d="M15 15l6 6"/></svg>
            <input v-model="currentFilters.search" type="search" :placeholder="t(online?'StartupUI.SearchBoxHeader':'Web.Search')" :aria-label="t(online?'StartupUI.SearchBoxHeader':'Web.Search')">
          </label>
        </div>
      </div>
      <nav><button v-for="[key,text,count] in filters" :key="String(key)" :class="{chosen:filter===key}" @click="selectTab(String(key))">{{ text }} <small v-if="count!==null">{{ count }}</small></button></nav>
      <section v-if="filter!=='online'" class="launcher-tools" :aria-label="t('Web.ModelManagement')">
        <div class="launcher-operations">
          <label class="package-picker">
            <span>{{ t('Web.Import') }}</span>
            <input type="file" accept=".package" @change="choosePackage"/>
          </label>
          <button class="tool-action" @click="rescan">{{ t('Web.RescanModels') }}</button>
        </div>
        <form v-if="pendingPackage" class="package-form" @submit.prevent="importPackage">
          <span class="package-name">{{ pendingPackage.name }}</span>
          <input v-if="needsPassword" v-model="password" type="password" autocomplete="off" :aria-label="t('Web.PackagePassword')" required/>
          <button class="tool-action primary" :disabled="managementBusy">{{ t('Web.Import') }}</button>
          <button class="tool-action" type="button" :disabled="managementBusy" @click="cancelPackage">{{ t('Button.Negative') }}</button>
        </form>
        <p v-if="managementStatus" class="package-status" role="status">{{ managementStatus }}</p>
      </section>
      <section v-if="onlineEnabled && filter==='online'" class="online-tools">
        <form class="launcher-tools online-address" @submit.prevent="onlineAction('address')">
          <input v-model="onlineAddress" :disabled="signedIn || onlinePending.has('address')" type="text" inputmode="url" autocomplete="off" maxlength="511" :aria-label="t('StartupUI.OnlineApiAddress')" :placeholder="t('StartupUI.OnlineApiAddress')">
          <button class="tool-action" type="submit" :disabled="signedIn||onlinePending.has('address')||onlineAddress.trim()===savedOnlineAddress">{{ t('Button.Save') }}</button>
          <button v-if="!signedIn" class="tool-action primary" type="button" :disabled="onlinePending.has('login')||!savedOnlineAddress" @click="onlineAction('login')">{{ t('StartupUI.OnlineLogin') }}</button>
          <button class="tool-action" type="button" :disabled="onlinePending.has('refresh')||!savedOnlineAddress" @click="onlineAction('refresh')">{{ t('Button.Refresh') }}</button>
          <button v-if="signedIn" class="tool-action" type="button" :disabled="onlinePending.has('logout')" @click="onlineAction('logout')">{{ t('StartupUI.OnlineLogout') }}</button>
        </form>
        <p v-if="signedIn && sessionOnly" role="status">{{ t('StartupUI.OnlineLoginSessionOnly') }}</p>
        <div class="online-grid">
          <article v-for="m in onlineCards" :key="m.id">
            <div>
              <small>{{ m.family }} · {{ m.real ? 'REAL' : 'EMU' }}</small>
              <b>{{ m.name }}</b>
            </div>
            <div v-if="m.instanceId" class="launch-group">
              <button class="tool-action stop" :disabled="stopPending(m)||m.state==='closing'" @click="stopOnline(m)">{{ t('CallAnalysis.Stop') }}</button>
              <button class="tool-action primary" :disabled="m.state!=='running'||stopPending(m)" @click="enterOnline(m)">{{ t(actionLabel(stopPending(m)?'closing':m.state)) }}</button>
            </div>
            <button v-else class="tool-action primary" :disabled="launchPending(m)||m.state!=='off'" @click="onlineAction('launch',m)">{{ t(actionLabel(launchPending(m)?'starting':m.state)) }}</button>
          </article>
          <p v-if="signedIn && !onlineCards.length && !onlinePending.has('refresh')">{{ t('Web.Empty') }}</p>
        </div>
      </section>
      <p v-if="filter!=='online' && catalogUnavailable" role="status">{{ t('Web.Retry') }}</p>
      <p v-else-if="filter!=='online' && !visible.length">{{ t(models.length ? 'Web.Empty' : 'Web.NoModels') }}</p>
      <section v-if="filter!=='online'" class="cards">
        <article v-for="m in visible" :key="m.id" :class="{running:m.state!=='off'}">
          <div class="choose" :title="m.folder">
            <span class="photo">
              <span :style="{aspectRatio:m.width+'/'+m.height}">
                <img loading="lazy" :src="modelPanelUrl(m)" alt="" :class="{board:m.board}">
              </span>
            </span>
            <span class="info">
              <small>{{ families[m.hardware] }} · {{ m.real ? 'REAL' : 'EMU' }}</small>
              <b>{{ m.name }}</b>
              <span class="folder">{{ m.folder }}</span>
              <small v-if="m.version">{{ m.version }}</small>
              <small v-if="m.checksum" :class="{warning:m.checksum.status==='mismatch'}">
                {{ t('StartupUI.RomSum') }}: {{ sumStatus(m.checksum.status) }}
                <template v-if="m.checksum.actual!==null">({{ sumText(m.checksum.actual) }}<template v-if="m.checksum.actual!==m.checksum.expected"> / {{ sumText(m.checksum.expected) }}</template>)</template>
              </small>
            </span>
          </div>
          <div class="card-actions">
          <button class="tool-action" @click="openExport(m)">{{ t('Web.Export') }}</button>
          <button class="tool-action" data-editor-open @click="showEditor(m.id,$event)">{{ t('StartupUI.Edit') }}</button>
          <div class="launch-group">
            <button v-if="localState(m)!=='off'" class="tool-action stop" @click="stop(m)" :disabled="localState(m)==='closing'">{{ t('CallAnalysis.Stop') }}</button>
            <button class="tool-action primary launch-action" @click="open(m)" :disabled="localPending.has(m.id)||localState(m)==='closing'">{{ t(actionLabel(localState(m))) }}</button>
          </div>
          </div>
        </article>
      </section>
    </section>
    <dialog ref="exportDialog" class="export-dialog" aria-labelledby="export-title"
      @cancel="exporting && $event.preventDefault()" @close="exportPassword=''; exportTarget=undefined">
      <form @submit.prevent="exportPackage">
        <h2 id="export-title">{{ t('Web.Export') }}</h2>
        <span class="package-name">{{ exportTarget?.folder }}.package</span>
        <label>
          {{ t('Web.OptionalPackagePassword') }}
          <input v-model="exportPassword" autofocus type="password" autocomplete="new-password"
            pattern="[^ \t](.*[^ \t])?" maxlength="512" :disabled="exporting">
        </label>
        <div>
          <button class="tool-action" type="button" :disabled="exporting" @click="exportDialog?.close()">{{ t('Button.Negative') }}</button>
          <button class="tool-action primary" type="submit" :disabled="exporting">{{ t(exportPassword?'StartupUI.ExportRomPackage':'Web.Export') }}</button>
        </div>
      </form>
    </dialog>
    <StartupNotices :inactive="!!editing"/>
  </main>
  <Teleport to="body">
    <aside v-if="toast" class="operation-toast" :key="toast.id">
      <span role="alert">{{ t(toast.key) }}</span>
      <button type="button" class="tool-action" :aria-label="t('CallAnalysis.Close')" @click="dismissToast">×</button>
    </aside>
  </Teleport>
  <ModelEditor v-if="editing" :key="editing" ref="editor"
    :id="editing" :running="models.some(model=>model.id===editing&&model.state!=='off')" @back="closeEditor" @saved="refresh"/>
</template>

<style scoped>
.launcher { display:flex; flex-direction:column; min-height:100dvh; }
.operation-toast {
  position: fixed;
  z-index: 10;
  inset-inline-end: max(12px, env(safe-area-inset-right));
  bottom: max(12px, env(safe-area-inset-bottom));
  display: flex;
  align-items: center;
  gap: 12px;
  box-sizing: border-box;
  max-width: min(25rem, calc(100vw - 24px));
  padding: 8px 8px 8px 13px;
  color: #64362c;
  background: #fff8f4;
  border: 1px solid #dac0b7;
  border-radius: 6px;
  box-shadow: 0 5px 23px #233c3730;
  overflow-wrap: anywhere;
}
.operation-toast button { min-width: 36px; padding: 3px; flex: none; font-size: 20px; line-height: 1; }
.launcher header select, .launcher-search > label { border-radius: 4px; }
.launcher nav small { border-radius: 3px; }
.cards > article { border-radius: 6px; }
.photo, .photo span, .photo img { border-radius: 0; }
.launcher-tools {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 10px 18px;
  padding: 12px;
  margin: 0 0 18px;
  background: #fff;
  border: 1px solid #dde5e2;
  border-radius: 6px;
}
.launcher-filters, .launcher-operations, .package-form, .card-actions {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
  min-width: 0;
}
.launcher-filters select, .package-picker, .package-form input,
.online-address input {
  width: auto;
  max-width: 100%;
  margin: 0;
  color: #30534e;
  background: #f5f8f7;
  border: 1px solid #d5dfdc;
  border-radius: 4px;
  font: inherit;
  min-height: 38px;
  padding: 7px 11px;
}
.launcher-filters select, .package-picker { cursor: pointer }
.package-picker { position: relative; overflow: hidden }
.package-picker input {
  cursor: pointer;
  position: absolute;
  inset: 0;
  height: 100%;
  opacity: 0;
}
.package-picker:hover, .launcher-filters select:hover {
  border-color: #9db7b1;
  background: #edf4f1;
}
.launcher-filters select:focus-visible, .package-picker:focus-within,
.package-form input:focus-visible, .online-address input:focus-visible {
  outline: 2px solid #12796b;
  outline-offset: 2px;
}
.package-form { flex: 1 1 100%; }
.package-form input { flex: 0 1 190px; }
.package-name { color: #516a66; min-width: 0; overflow-wrap: anywhere; }
.package-status { flex: 1 1 100%; color: #516a66; margin: 0; overflow-wrap: anywhere; }
.export-dialog {
  width: min(390px,92vw);
  border: 1px solid #d5dfdc;
  border-radius: 10px;
  padding: 22px;
  color: inherit;
  box-shadow: 0 16px 60px #12332f22;
}
.export-dialog::backdrop { background: #0d27254d; }
.export-dialog h2 { font-size: 19px; margin: 0 0 6px; }
.export-dialog label { display: block; width: 100%; padding: 0; margin: 20px 0; border: 0; color: #30534e; }
.export-dialog input { display: block; padding: 9px 10px; border: 1px solid #c5d6d2; border-radius: 4px; margin-top: 6px; }
.export-dialog input:focus { outline: 2px solid #12796b; }
.export-dialog form > div { display: flex; justify-content: flex-end; gap: 8px; flex-wrap: wrap; }
.online-address { gap: 8px; }
.online-address input { flex: 0 1 320px; min-width: 0; background: white; }
.online-grid { display: grid; grid-template-columns: repeat(auto-fill,minmax(min(100%,340px),1fr)); gap: 14px; }
.online-grid article {
  display: flex;
  align-items: center;
  justify-content: space-between;
  gap: 12px;
  padding: 16px;
  border-radius: 6px;
  overflow-wrap: anywhere;
}
.online-grid b { display: block; font-size: 16px; }
.online-grid small + b { margin-top: 5px; }
.online-grid .launch-group { flex-shrink: 0; max-width: 100%; }
.online-grid article:has(.launch-group) { flex-wrap: wrap; }
.online-grid small { color: #637773; font-size: 12px; }
@media (max-width: 760px) {
  .online-address input { flex-basis: 100%; }
  .online-address button { flex: 1 1 auto; }
}
.cards > article { display: flex; flex-direction: column; }
.cards .choose { flex: 1; }
.card-actions {
  justify-content: flex-end;
  padding: 8px 12px;
  border-top: 1px solid #edf1ef;
  background: #fbfcfb;
}
.launcher-search { display: flex; align-items: center; flex-wrap: wrap; gap: 8px; min-width: 0; }
.launcher-search > label { width: min(100%,310px); width: clamp(180px,24vw,310px); min-width: 0; }
.launch-group { display: flex; flex-wrap: wrap; align-items: center; gap: 8px; margin-left: auto; }

.info .warning { color: #9e4237; font-weight: 600; }
@media (max-width: 520px) {
  .launcher-tools { gap: 8px; }
  .launcher-search, .launcher-filters, .launcher-operations { width: 100%; }
  .launcher-filters { flex-wrap: nowrap; }
  .launcher-filters select { flex: 1 1 0; width: 0; min-width: 0; }
  .launcher-search > label { width: 100%; }
  .launcher-operations > * { flex: 1 1 125px; min-width: 0; }
  .launcher-filters select, .package-picker { min-height: 42px; }
}
</style>
