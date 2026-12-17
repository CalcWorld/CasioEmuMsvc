<script setup lang="ts">
import { computed, defineAsyncComponent, nextTick, onMounted, onUnmounted, ref } from 'vue'
import { catalog, stopInstance, onlineRequest, panelUrl, type Entry, type OnlineModel } from '../sdk'
import { languages, locale, setLocale, t } from './i18n'
import StartupNotices from './StartupNotices.vue'
const ModelEditor=defineAsyncComponent(()=>import('./ModelEditor.vue'))
import icon from '../../../CasioEmuMsvc/icon.ico'

const models = ref<Entry[]>([])
const filter = ref('all'), error = ref('')
const recent = ref<string[]>(JSON.parse(localStorage.getItem('recentModels') || '[]'))
const selected = ref('')
const onlineEnabled=ref(false), signedIn=ref(false), onlineBusy=ref(false)
let onlineRevision=0
async function stopOnline(m:OnlineModel) {
  const id=m.instanceId
  if (!id || onlineBusy.value) return
  ++onlineRevision
  onlineBusy.value=true
  m.state='closing'
  try {
    if(await stopInstance(id)) {
      windows.get(id)?.close()
      windows.delete(id)
      m.state='off'
      m.instanceId=null
    }
  } catch {
    m.state='running'
    onlineStatus.value=t('Web.OnlineStopFailed')
  } finally {onlineBusy.value=false}
}
const onlineAddress=ref(''), savedOnlineAddress=ref('')
const onlineStatus=ref(''), onlineEntries=ref<OnlineModel[]>([])
const online = computed(() => filter.value === 'online')
const localFilters = ref({family:'', kind:'', search:''})
const onlineFilters = ref({family:'', kind:'', search:''})
const currentFilters = computed(() => online.value ? onlineFilters.value : localFilters.value)
const onlineFamilies=computed(()=>[...new Set(onlineEntries.value.map(m=>m.family))].sort())
function matches(filters: typeof localFilters.value, family: string, real: boolean, fields: (string | null | undefined)[]) {
  return (!filters.family || family===filters.family) &&
    (!filters.kind || (real ? 'real' : 'emu')===filters.kind) &&
    fields.join(' ').toLowerCase().includes(filters.search.trim().toLowerCase())
}
const onlineCards=computed(()=>onlineEntries.value.filter(m=>
  matches(onlineFilters.value,m.family,m.real,[m.id,m.name,m.family]))
  .sort((a,b)=>Number(a.state==='off')-Number(b.state==='off')))
let authorizationDeadline=0
const sessionOnly=ref(false)
function clearOnline() {
  for(const m of onlineEntries.value) if(m.instanceId) {
    windows.get(m.instanceId)?.close()
    windows.delete(m.instanceId)
  }
  signedIn.value=false
  onlineEntries.value=[]
  authorizationDeadline=0
}
async function pollOnline() {
  if (onlineBusy.value || !signedIn.value) return
  const revision=++onlineRevision
  try {
    const result=await onlineRequest('models')
    if (revision!==onlineRevision) return
    if (!result.models.length) {
      const status=await onlineRequest('status')
      if (revision!==onlineRevision) return
      if (!status.signedIn) return clearOnline()
    }
    onlineEntries.value=result.models
  } catch { /* Retry on the next poll. */ }
}
function enterOnline(m:OnlineModel, fallback=true) {
  if(m.instanceId) openWindow({...m,id:m.instanceId},fallback)
}
async function onlineAction(op:'login'|'launch'|'logout'|'address'|'refresh',model?:OnlineModel) {
  if(onlineBusy.value)return
  ++onlineRevision
  onlineBusy.value=true
  onlineStatus.value=''
  const popup=op==='login'? window.open('about:blank','_blank'):null
  try {
    if(op==='login'){
      const data=await onlineRequest('login')
      authorizationDeadline=Date.now()+600000
      if(popup)popup.location.replace(data.verificationUrl)
      else location.assign(data.verificationUrl)
    } else if(op==='launch'&&model){
      model.state='starting'
      const data:OnlineModel=await onlineRequest('launch',model.id)
      Object.assign(model,data)
      enterOnline(model,false)
    } else if(op==='logout'){
      await onlineRequest('logout')
      clearOnline()
    } else {
      if(op==='address'){
        await onlineRequest('address',onlineAddress.value.trim())
        authorizationDeadline=0
      }
      const state=await onlineRequest('status')
      savedOnlineAddress.value=onlineAddress.value=state.address
      signedIn.value=Boolean(state.signedIn)
      if (!signedIn.value) onlineEntries.value=[]
      else {
        authorizationDeadline=0
        sessionOnly.value=Boolean(state.sessionOnly)
        onlineEntries.value=(await onlineRequest('refresh')).models
        if (!onlineFamilies.value.includes(onlineFilters.value.family)) onlineFilters.value.family=''
      }
    }
  } catch (err) {
    if(model?.state==='starting') model.state='off'
    if(err instanceof Error && err.message==='expired') clearOnline()
    popup?.close()
    onlineStatus.value=t(err instanceof Error && err.message==='expired'?'StartupUI.OnlineLoginExpired':'Web.OnlineRequestFailed')
  } finally {onlineBusy.value=false}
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
      managementStatus.value=code==='password-required'?(t('Web.PasswordRequired')):
        code==='password-invalid'?(t('Web.PackagePasswordInvalid')):
        (t('Web.ImportUnchanged'))
    }
  } catch { managementStatus.value=t('Web.ImportFailed') }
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
      managementStatus.value=t(code==='nonportable-path'?'Web.ExportNonportablePath':'Web.ExportFailed')
      return
    }
    const url=URL.createObjectURL(await res.blob())
    const link=document.createElement('a')
    link.href=url
    link.download=m.folder+'.package'
    link.click()
    setTimeout(()=>URL.revokeObjectURL(url),1000)
  } catch { managementStatus.value=t('Web.ExportFailed') }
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
  } catch { error.value='Web.Retry' }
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
  if (filter.value === 'recent') return recent.value.indexOf(a.id)-recent.value.indexOf(b.id)
  const order = (m: Entry) => m.id === selected.value ? -1 : m.state !== 'off' ? 0 : m.name.startsWith('fx-') ? 1 : 2
  return order(a)-order(b) || a.name.localeCompare(b.name,'en',{numeric:true})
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
async function refresh() {
  try {
    const revision=++localRevision
    const result = await catalog()
    if(revision!==localRevision) return
    models.value = result.models
    selected.value = result.selected
    onlineEnabled.value = Boolean(result.onlineModels)
    if(!onlineEnabled.value && filter.value==='online') filter.value='all'
    error.value = ''
  } catch { error.value = 'Web.Retry' }
}
function selectTab(tab:string) {
  filter.value=tab
  if(tab==='online') void onlineAction('refresh')
  else void refresh()
}
function pollLauncher() {
  if (!online.value) return void refresh()
  if (!authorizationDeadline) return void pollOnline()
  if (Date.now()<authorizationDeadline) return void onlineAction('refresh')
  authorizationDeadline=0
  onlineStatus.value=t('StartupUI.OnlineAuthorizationExpired')
}
function instanceReady(event:MessageEvent) {
  if(event.origin===location.origin && event.data?.type==='instance-ready' && windows.get(event.data.id)===event.source)
    void refresh()
}
onMounted(() => {
  window.addEventListener('message',instanceReady)
  window.addEventListener('popstate',editorNavigation)
  refresh()
  refreshTimer = window.setInterval(pollLauncher,2500)
})
onUnmounted(() => {
  window.removeEventListener('message',instanceReady)
  window.removeEventListener('popstate',editorNavigation)
  clearInterval(refreshTimer)
})
const windows = new Map<string,Window>()
function open(m: Entry) {
  recent.value = [m.id,...recent.value.filter(id => id !== m.id)].slice(0,12)
  localStorage.setItem('recentModels',JSON.stringify(recent.value))
  if(m.state==='off') {
    ++localRevision
    m.state='starting'
  }
  openWindow(m)
}
function openWindow(m: {id:string, width?:number, height?:number, state?:string}, fallback=true) {
  const old = windows.get(m.id)
  if (old && !old.closed && m.state === 'running') { old.focus(); return }
  const h = Math.min(890,screen.availHeight-100)
  const url = '/emu/?id='+m.id
  const width = m.width && m.height ? Math.round(h*m.width/m.height) : Math.round(h*0.5)
  const popup = window.open(url,'emu-'+m.id,'popup,width='+width+',height='+h)
  if (popup) { windows.set(m.id,popup); popup.focus() }
  else if (fallback) location.assign(url)
}
async function stop(m: Entry) {
  try {
    await stopInstance(m.id)
    windows.get(m.id)?.close()
    windows.delete(m.id)
    await refresh()
  } catch { error.value = 'Web.StopFailed' }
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
          <input v-model="onlineAddress" :disabled="signedIn || onlineBusy" type="text" inputmode="url" autocomplete="off" maxlength="511" :aria-label="t('StartupUI.OnlineApiAddress')" :placeholder="t('StartupUI.OnlineApiAddress')">
          <button class="tool-action" type="submit" :disabled="signedIn||onlineBusy||onlineAddress.trim()===savedOnlineAddress">{{ t('Button.Save') }}</button>
          <button v-if="!signedIn" class="tool-action primary" type="button" :disabled="onlineBusy||!savedOnlineAddress" @click="onlineAction('login')">{{ t('StartupUI.OnlineLogin') }}</button>
          <button class="tool-action" type="button" :disabled="onlineBusy||!savedOnlineAddress" @click="onlineAction('refresh')">{{ t('Button.Refresh') }}</button>
          <button v-if="signedIn" class="tool-action" type="button" :disabled="onlineBusy" @click="onlineAction('logout')">{{ t('StartupUI.OnlineLogout') }}</button>
        </form>
        <p v-if="onlineStatus" role="status">{{ onlineStatus }}</p>
        <p v-else-if="signedIn && sessionOnly" role="status">{{ t('StartupUI.OnlineLoginSessionOnly') }}</p>
        <div class="online-grid">
          <article v-for="m in onlineCards" :key="m.id">
            <div>
              <small>{{ m.family }} · {{ m.real ? 'REAL' : 'EMU' }}</small>
              <b>{{ m.name }}</b>
            </div>
            <div v-if="m.instanceId" class="launch-group">
              <button class="tool-action stop" :disabled="onlineBusy||m.state==='closing'" @click="stopOnline(m)">{{ t('CallAnalysis.Stop') }}</button>
              <button class="tool-action primary" :disabled="m.state!=='running'" @click="enterOnline(m)">{{ t(m.state==='running'?'Web.EnterShort':m.state==='closing'?'Web.Stopping':'Web.Starting') }}</button>
            </div>
            <button v-else class="tool-action primary" :disabled="onlineBusy||m.state!=='off'" @click="onlineAction('launch',m)">{{ t(m.state==='starting'?'Web.Starting':'StartupUI.OnlineLaunch') }}</button>
          </article>
          <p v-if="signedIn && !onlineCards.length && !onlineBusy && !onlineStatus">{{ t('Web.Empty') }}</p>
        </div>
      </section>
      <p v-if="filter!=='online' && error" role="alert">{{ t(error) }}</p>
      <p v-else-if="filter!=='online' && !visible.length">{{ t(models.length ? 'Web.Empty' : 'Web.NoModels') }}</p>
      <section v-if="filter!=='online'" class="cards">
        <article v-for="m in visible" :key="m.id" :class="{running:m.state!=='off'}">
          <div class="choose" :title="m.folder">
            <span class="photo">
              <span :style="{aspectRatio:m.width+'/'+m.height}">
                <img loading="lazy" :src="panelUrl(m.id)" alt="" :class="{board:m.board}">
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
            <button v-if="m.state!=='off'" class="tool-action stop" @click="stop(m)" :disabled="m.state==='closing'">{{ t('CallAnalysis.Stop') }}</button>
            <button class="tool-action primary launch-action" @click="open(m)" :disabled="m.state==='closing'">{{ t(m.state==='off'?'Files.Open':m.state==='running'?'Web.EnterShort':m.state==='closing'?'Web.Stopping':'Web.Starting') }}</button>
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
  <ModelEditor v-if="editing" :key="editing" ref="editor"
    :id="editing" :running="models.some(model=>model.id===editing&&model.state!=='off')" @back="closeEditor" @saved="refresh"/>
</template>

<style scoped>
.launcher { display:flex; flex-direction:column; min-height:100dvh; }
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
