<script setup lang="ts">
import { computed, onMounted, onUnmounted, ref } from 'vue'
import { catalog, instance, type Entry, type OnlineInstance } from '../sdk'
import { languages, locale, setLocale, t } from './i18n'
import StartupNotices from './StartupNotices.vue'
import icon from '../../../CasioEmuMsvc/icon.ico'

const models = ref<Entry[]>([])
const search = ref(''), filter = ref('all'), error = ref('')
const recent = ref<string[]>(JSON.parse(localStorage.getItem('recentModels') || '[]'))
const selected = ref('')
type OnlineModel = {id:string, name:string, family:string, real:boolean}
const onlineEnabled=ref(false), signedIn=ref(false), onlineBusy=ref(false)
const onlineRunning=ref<OnlineInstance[]>([])
async function stopOnline(id:string) {
  try {
    const response=await fetch('/api/instances/'+encodeURIComponent(id),{method:'DELETE'})
    if(!response.ok)throw Error()
    await refresh()
  } catch { onlineStatus.value=t('Web.OnlineStopFailed') }
}
const onlineAddress=ref(''), savedOnlineAddress=ref('')
const onlineStatus=ref(''), onlineSearch=ref(''), onlineEntries=ref<OnlineModel[]>([])
const onlineFamily=ref(''), hideOnlineEmu=ref(false)
const onlineFamilies=computed(()=>[...new Set(onlineEntries.value.map(m=>m.family))].sort())
const onlineVisible=computed(()=>onlineEntries.value.filter(m=>
  (!onlineFamily.value||m.family===onlineFamily.value)&&(!hideOnlineEmu.value||m.real)&&
  [m.id,m.name,m.family].join(' ').toLowerCase().includes(onlineSearch.value.trim().toLowerCase())))
function enterOnline(id:string) {
  const url='/emu/?id='+encodeURIComponent(id)
  if(!window.open(url,'emu-'+id,'popup')) location.assign(url)
}
async function onlineApi(op:string,body?:string) {
  const res=await fetch('/api/local/online/'+op,{method:'POST',headers:{'X-CasioEmu-Local-Manager':'1'},body})
  if(res.status===401){signedIn.value=false;onlineEntries.value=[]}
  if(!res.ok)throw Error()
  return res.status===204?null:await res.json()
}
async function onlineAction(op:string,model?:OnlineModel) {
  if(onlineBusy.value)return
  onlineBusy.value=true
  onlineStatus.value=''
  const popup=(op==='start'||op==='launch')? window.open('about:blank','_blank'):null
  try {
    if(op==='address'){
      await onlineApi('address',onlineAddress.value.trim())
      savedOnlineAddress.value=onlineAddress.value=onlineAddress.value.trim()
      signedIn.value=false;onlineEntries.value=[]
    } else if(op==='start'){
      const data=await onlineApi('start')
      if(popup)popup.location.replace(data.verificationUrl)
      else location.assign(data.verificationUrl)
    } else if(op==='launch'&&model){
      const data=await onlineApi('launch',model.id)
      await refresh()
      const url='/emu/?id='+encodeURIComponent(data.id)
      if(popup)popup.location.replace(url)
      else location.assign(url)
    } else if(op==='logout'){
      await onlineApi('logout');signedIn.value=false;onlineEntries.value=[]
    } else {
      const state=await onlineApi('status')
      savedOnlineAddress.value=onlineAddress.value=state.address
      signedIn.value=Boolean(state.signedIn)
      if(op==='list' && signedIn.value)onlineEntries.value=(await onlineApi('list')).models
    }
  } catch {
    popup?.close()
    onlineStatus.value=t('Web.OnlineRequestFailed')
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
    if (needsPassword.value) headers['X-CasioEmu-Package-Password']=password.value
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
async function exportPackage(m: Entry) {
  try {
    const res=await fetch('/api/local/export/'+encodeURIComponent(m.id),{method:'POST',headers:{'X-CasioEmu-Local-Manager':'1'}})
    if(!res.ok) throw Error()
    const url=URL.createObjectURL(await res.blob())
    const link=document.createElement('a')
    link.href=url
    link.download=m.folder+'.package'
    link.click()
    setTimeout(()=>URL.revokeObjectURL(url),1000)
  } catch { managementStatus.value=t('Web.ExportFailed') }
}
async function rescan() {
  try {
    const response = await fetch('/api/local/rescan', {method:'POST',headers:{'X-CasioEmu-Local-Manager':'1'}})
    if (!response.ok) throw Error()
    await refresh()
  } catch { error.value='Web.Retry' }
}
const family = ref(''), kind = ref('')
const familyOptions = computed(() => [...new Set(models.value.map(m => m.hardware))].sort((a,b)=>a-b))
const sumText = (n: number|null) => n===null?'—':n.toString(16).toUpperCase().padStart(4,'0')
const sumStatus = (status:string) => t('Web.Checksum.'+status)
const families: Record<number,string> = {3:'ES PLUS',4:'ClassWiz',5:'ClassWiz II',6:'5800P',7:'MathPrint',8:'Solar II',9:'EPS6800',10:'EPS6009',11:'EPS9500',12:'EPS6800',13:'MultiView'}
const filters = computed(() => [
  ['all',t('Web.LocalModels'),models.value.length],
  ...(onlineEnabled.value ? [['online',t('Web.OnlineModels'),null]] : []),
  ['recent',t('StartupUI.RecentlyUsed'),models.value.filter(m => recent.value.includes(m.id)).length]
])
const visible = computed(() => models.value.filter(m =>
  (filter.value === 'all' || recent.value.includes(m.id)) &&
  (!family.value || String(m.hardware)===family.value) &&
  (!kind.value || (m.real ? "real" : "emu")===kind.value) &&
  [m.name,m.folder,families[m.hardware],m.version].join(' ').toLowerCase().includes(search.value.trim().toLowerCase())
).sort((a,b) => {
  if (filter.value === 'recent') return recent.value.indexOf(a.id)-recent.value.indexOf(b.id)
  const order = (m: Entry) => m.id === selected.value ? -1 : m.state !== 'off' ? 0 : m.name.startsWith('fx-') ? 1 : 2
  return order(a)-order(b) || a.name.localeCompare(b.name,'en',{numeric:true})
}))
let refreshTimer: number
async function refresh() {
  try {
    const result = await catalog()
    models.value = result.models
    selected.value = result.selected
    onlineEnabled.value = Boolean(result.onlineModels)
    onlineRunning.value=result.onlineInstances??[]
    if(!onlineEnabled.value && filter.value==='online') filter.value='all'
    error.value = ''
  } catch { error.value = 'Web.Retry' }
}
function selectTab(tab:string) {
  filter.value=tab
  if(tab==='online') void onlineAction('list')
}
onMounted(() => { refresh(); refreshTimer = window.setInterval(refresh,2500) })
onUnmounted(() => clearInterval(refreshTimer))
const windows = new Map<string,Window>()
function open(m: Entry) {
  recent.value = [m.id,...recent.value.filter(id => id !== m.id)].slice(0,12)
  localStorage.setItem('recentModels',JSON.stringify(recent.value))
  const old = windows.get(m.id)
  if (old && !old.closed && m.state === 'running') { old.focus(); return }
  const h = Math.min(890,screen.availHeight-100)
  const url = '/emu/?id='+m.id
  const popup = window.open(url,'emu-'+m.id,'popup,width='+Math.round(h*m.width/m.height)+',height='+h)
  if (popup) { windows.set(m.id,popup); popup.focus() }
  else location.assign(url)
}
async function stop(m: Entry) {
  try {
    await instance(m.id,false)
    windows.get(m.id)?.close()
    windows.delete(m.id)
    await refresh()
  } catch { error.value = 'Web.StopFailed' }
}
</script>

<template>
  <main class="launcher">
    <header><strong><img :src="icon" width="34" height="34" alt="">CasioEmu</strong>
      <select :value="locale" :aria-label="t('Ui.ChangeLang')" @change="setLocale(($event.target as HTMLSelectElement).value)">
        <option v-for="lang in languages" :key="lang.id" :lang="lang.id.replace('_','-')" :value="lang.id">{{ lang.name }}</option>
      </select>
    </header>
    <section class="library">
      <div class="heading">
        <h1>{{ t('StartupUI.ChooseModelHint').replace(/\s*[:：]$/, '') }}</h1>
        <div v-if="filter!=='online'" class="launcher-search">
        <div class="launcher-filters">
        <select v-model="family" :aria-label="t('Web.HardwareFamily')">
          <option value="">{{ t('Web.AllFamilies') }}</option>
          <option v-for="h in familyOptions" :key="h" :value="String(h)">{{ families[h] || h }}</option>
        </select>
        <select v-model="kind" :aria-label="t('Web.FirmwareType')">
          <option value="">{{ t('Web.AllFirmware') }}</option><option value="real">REAL</option><option value="emu">EMU</option>
        </select>
        </div>
        <label><svg viewBox="0 0 24 24" width="18" stroke="currentColor" stroke-width="2" fill="none"><circle cx="10" cy="10" r="7"/><path d="M15 15l6 6"/></svg>
          <input v-model="search" type="search" :placeholder="t('Web.Search')" :aria-label="t('Web.Search')">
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
        <div>
          <form class="online-address" @submit.prevent="onlineAction('address')">
            <input v-model="onlineAddress" type="text" inputmode="url" autocomplete="off" maxlength="511" :aria-label="t('StartupUI.OnlineApiAddress')" :placeholder="t('StartupUI.OnlineApiAddress')">
            <button type="submit" :disabled="onlineBusy||onlineAddress.trim()===savedOnlineAddress">{{ t('Button.Save') }}</button>
          </form>
          <button v-if="!signedIn" :disabled="onlineBusy||!savedOnlineAddress" @click="onlineAction('start')">{{ t('StartupUI.OnlineLogin') }}</button>
          <button :disabled="onlineBusy||!savedOnlineAddress" @click="onlineAction('list')">{{ t('Button.Refresh') }}</button>
          <button v-if="signedIn" :disabled="onlineBusy" @click="onlineAction('logout')">{{ t('Web.EndOnlineSession') }}</button>
          <input v-if="signedIn" v-model="onlineSearch" type="search" :aria-label="t('StartupUI.SearchBoxHeader')">
          <div v-if="signedIn" class="launcher-filters">
            <select v-model="onlineFamily" :aria-label="t('Web.HardwareFamily')">
              <option value="">{{ t('Web.AllFamilies') }}</option>
              <option v-for="value in onlineFamilies" :key="value">{{ value }}</option>
            </select>
            <label><input v-model="hideOnlineEmu" type="checkbox" style="width:auto">{{ t('StartupUI.DontShowEmuRom') }}</label>
          </div>
          <ul v-if="signedIn">
            <li v-for="m in onlineVisible" :key="m.id">{{ m.name }} • {{ m.family }}
              <button :disabled="onlineBusy" @click="onlineAction('launch',m)">{{ t('StartupUI.OnlineLaunch') }}</button>
            </li>
          </ul>
          <ul v-if="onlineRunning.length">
            <li v-for="m in onlineRunning" :key="m.id">
              {{ m.name }}
              <button :disabled="m.state!=='running'" @click="enterOnline(m.id)">{{ t('Web.EnterShort') }}</button>
              <button :disabled="m.state==='closing'" @click="stopOnline(m.id)">{{ t(m.state==='closing'?'Web.Stopping':'CallAnalysis.Stop') }}</button>
            </li>
          </ul>
          <p v-if="onlineStatus" role="status">{{ onlineStatus }}</p>
        </div>
      </section>
      <p v-if="filter!=='online' && error" role="alert">{{ t(error) }}</p>
      <p v-else-if="filter!=='online' && !visible.length">{{ t(models.length ? 'Web.Empty' : 'Web.NoModels') }}</p>
      <section v-if="filter!=='online'" class="cards">
        <article v-for="m in visible" :key="m.id" :class="{running:m.state!=='off'}">
          <div class="choose" :title="m.folder">
            <span class="photo">
              <span :style="{aspectRatio:m.width+'/'+m.height}">
                <img loading="lazy" :src="'/panel?id='+m.id" alt="" :class="{board:m.board}">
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
          <button class="tool-action" @click="exportPackage(m)">{{ t('Web.Export') }}</button>
          <div class="launch-group">
            <button v-if="m.state!=='off'" class="tool-action stop" @click="stop(m)" :disabled="m.state==='closing'">{{ t('CallAnalysis.Stop') }}</button>
            <button class="tool-action primary launch-action" @click="open(m)" :disabled="m.state==='closing'">{{ t(m.state==='off'?'Files.Open':m.state==='running'?'Web.EnterShort':m.state==='closing'?'Web.Stopping':'Web.Starting') }}</button>
          </div>
          </div>
        </article>
      </section>
    </section>
    <StartupNotices/>
  </main>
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
.tool-action, .launcher-filters select, .package-picker, .package-form input,
.online-tools input, .online-tools button {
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
.tool-action:hover, .package-picker:hover, .launcher-filters select:hover, .online-tools button:hover {
  border-color: #9db7b1;
  background: #edf4f1;
}
.tool-action:focus-visible, .launcher-filters select:focus-visible, .package-picker:focus-within,
.package-form input:focus-visible, .online-tools :is(input,button):focus-visible {
  outline: 2px solid #12796b;
  outline-offset: 2px;
}
.tool-action.primary { color: #fff; background: #126e60; border-color: #126e60; }
.package-form { flex: 1 1 100%; }
.package-form input { flex: 0 1 190px; }
.package-name { color: #516a66; min-width: 0; overflow-wrap: anywhere; }
.package-status { flex: 1 1 100%; color: #516a66; margin: 0; overflow-wrap: anywhere; }
.online-tools { margin: 0 0 16px; }
.online-tools > div { margin-top: 8px; }
.online-address { display:flex; flex-wrap:nowrap; gap:8px; margin-bottom:8px; }
.online-address input { flex:0 1 320px; min-width:0; }
.online-address button { flex:none; white-space:nowrap; }
.online-tools > div > :is(button,input) { margin: 0 6px 6px 0; }
.cards > article { display: flex; flex-direction: column; }
.cards .choose { flex: 1; }
.card-actions {
  justify-content: flex-end;
  padding: 8px 12px;
  border-top: 1px solid #edf1ef;
  background: #fbfcfb;
}
.card-actions .tool-action { min-height: 34px; padding: 5px 9px; font-size: 13px; }
.card-actions .stop { position: static; color: #923f33; background: #fff1eb; border-color: #eed8d2; }
.launcher-search { display: flex; align-items: center; flex-wrap: wrap; gap: 8px; min-width: 0; }
.launcher-search > label { width: min(100%,310px); width: clamp(180px,24vw,310px); min-width: 0; }
.launch-group { display: flex; align-items: center; gap: 8px; margin-left: auto; }
.card-actions .tool-action.primary:hover { background: #0b5d51; border-color: #0b5d51; }

.info .warning { color: #9e4237; font-weight: 600; }
@media (max-width: 520px) {
  .launcher-tools { gap: 8px; }
  .launcher-search, .launcher-filters, .launcher-operations { width: 100%; }
  .launcher-filters { flex-wrap: nowrap; }
  .launcher-filters select { flex: 1 1 0; width: 0; min-width: 0; }
  .launcher-search > label { width: 100%; }
  .launcher-operations > * { flex: 1 1 125px; min-width: 0; }
  .tool-action, .launcher-filters select, .package-picker { min-height: 42px; }
  .card-actions .tool-action { min-height: 38px; }
}
</style>
