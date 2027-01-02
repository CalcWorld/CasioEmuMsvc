<script setup lang="ts">
import { computed, defineAsyncComponent, onMounted, onUnmounted, ref, watch } from 'vue'
import { ApiError, apiFetch, routes, modelPanelUrl, importNativeModelFolder, type Entry } from '../sdk'
import { isVectorPanel, position } from '../renderer'
import { locale, t } from './i18n'
import SettingsPage from './SettingsPage.vue'
import { forgetRecent, consumeSamePageResult, type LaunchResult } from './launch'
import StartupNotices from './StartupNotices.vue'
import ActionMenu from './launcher/ActionMenu.vue'
import { importModelFiles } from './launcher/modelFiles'
import ModelOptions from './launcher/ModelOptions.vue'
import CloseDialog from './CloseDialog.vue'
import { desktopActions, finishNativeClose, modelAction } from './host'
import { consumeBack } from './navigation'
import ModelActions from './launcher/ModelActions.vue'
import { emptyFilters, localFamilies, filterLocalModels, type LauncherTab } from './launcher/modelFilters'
import { useEmulatorWindows } from './launcher/useEmulatorWindows'
import { useLocalModels } from './launcher/useLocalModels'
import { useOnlineModels } from './launcher/useOnlineModels'
import { useEditorNavigation } from './launcher/useEditorNavigation'
import { usePackageManagement } from './launcher/usePackageManagement'
import { localBackend, nativeBridge } from '../sdk/transport'
import icon from '../../../CasioEmuMsvc/icon.ico'

const props=defineProps<{inactive?:boolean}>()
// Keep card geometry and the filter state while the WebView is hidden.
const pageVisible=ref(!document.hidden)
function visibility(){pageVisible.value=!document.hidden}
onMounted(()=>document.addEventListener('visibilitychange',visibility))
// Existing catalogue reads identify the service even if a restart was too
// fast to cause a failed poll. A stable ID never triggers another PUT.
const serviceId=ref<number>()
function serviceReady(id?:number){serviceId.value=id}
if(!localBackend){
  let pending=Promise.resolve()
  watch([serviceId,locale],([service,id])=>{
    if(service===undefined)return
    pending=pending.then(async()=>{
      if(service!==serviceId.value || id!==locale.value)return
      try{await apiFetch(routes.locale,{method:'PUT',body:id})}
      catch{
        // Retry on the next successful read, without dropping newer changes.
        if(service===serviceId.value && id===locale.value)serviceId.value=undefined
      }
    })
  })
}
// Native lazy loading defers the first decode but keeps previously visited
// atlases alive. Retain only nearby thumbnails in the catalogue.
// Even a small library can contain several high-resolution bitmap skins.
const nearby=ref(new Set<string>())
const photos=typeof IntersectionObserver==='undefined'?null:new IntersectionObserver(entries=>{
  for(const entry of entries){
    const id=(entry.target as HTMLElement).dataset.photo!
    if(entry.isIntersecting)nearby.value.add(id)
    else nearby.value.delete(id)
  }
},{rootMargin:'600px'})
const vPhoto={
  mounted(el:HTMLElement){photos?.observe(el)},
  unmounted(el:HTMLElement){photos?.unobserve(el);nearby.value.delete(el.dataset.photo!)}
}
onUnmounted(()=>{
  photos?.disconnect()
  document.removeEventListener('visibilitychange',visibility)
})

const PluginManager=import.meta.env.MODE==='wasm'?null:defineAsyncComponent(()=>import('./PluginManager.vue'))
const ModelEditor=defineAsyncComponent(()=>import('./ModelEditor.vue'))
const editor=ref<InstanceType<typeof ModelEditor>>()
const {editing,showEditor,closeEditor,replaceEditor}=useEditorNavigation(()=>editor.value?.isDirty())
// Android Chrome can miss native overflow scrolling while the keyboard pans
// a resizes-visual viewport. Only the visible editor needs layout resizing;
// the retained launcher and emulator must keep their normal viewport policy.
watch(()=>!!editing.value&&!props.inactive,(active,_,cleanup)=>{
  if(!active)return
  const viewport=document.querySelector<HTMLMetaElement>('meta[name="viewport"]')
  if(!viewport)return
  const content=viewport.content
  viewport.content=content.replace('interactive-widget=resizes-visual','interactive-widget=resizes-content')
  cleanup(()=>{
    // Release an editor field before restoring the viewport on exit/hide.
    const focused=document.activeElement
    if(focused instanceof HTMLElement&&focused.closest('.model-editor'))focused.blur()
    viewport.content=content
  })
},{immediate:true,flush:'post'})
const windows=useEmulatorWindows(notify)
const local=useLocalModels(windows,notify,serviceReady)
const remote=useOnlineModels(windows,notify,serviceReady)
const {models,recent,onlineEnabled,modelTransferEnabled,loaded:catalogLoaded,unavailable:catalogUnavailable,refresh,rescan}=local
const {signedIn,sessionOnly,onlinePending,onlineAddress,savedOnlineAddress,onlineFilters,onlineFamilies,onlineCards,
  stopPending,enterOnline,stopOnline,onlineAction,pollOnline,canCancelAuthorization,cancelAuthorization}=remote
const actions=ref<string[]>([])
const filePickerReady=ref(!nativeBridge())
const {pendingPackage,password,managementStatus,managementBusy,nativePicker,chooseNativePackage,choosePackage,cancelPackage,importPackage,
  exportDialog,exportTarget,exportPassword,exporting,openExport,exportPackage,clearExport}=usePackageManagement(refresh,notify,()=>actions.value.includes('native-files'))

const deleteDialog=ref<HTMLDialogElement>()
const deleting=ref(false),confirmation=ref('')
const deleteTarget=ref<Entry>()
const canDelete=computed(()=>{
  const target=deleteTarget.value
  return target && !deleting.value && !!target.folder && confirmation.value===target.folder &&
    models.value.some(m=>m.id===target.id && m.folder===target.folder)
})
function askDelete(m:Entry){
  confirmation.value=''
  deleteTarget.value=m
  deleteDialog.value?.showModal()
}
async function deleteModel(){
  const target=deleteTarget.value
  if(!target || !canDelete.value)return
  deleting.value=true
  try{
    if(!await local.stopForDelete(target)){
      deleteDialog.value?.close()
      notify('Web.StopFailed')
      return
    }
    await apiFetch(routes.deleteModel(target.id),{method:'DELETE'})
    recent.value=forgetRecent(target.id)
    if(editing.value===target.id)replaceEditor(null)
    deleteDialog.value?.close()
    notify('Web.ModelDeleted',true)
  }catch{deleteDialog.value?.close();notify('Web.DeleteFailed')}
  finally{deleting.value=false;await refresh()}
}

const currentModel=computed(()=>models.value.find(m=>m.id===editing.value))
const cloneDialog=ref<HTMLDialogElement>()
const cloning=ref(false),cloneFailed=ref(false)
const clone=ref({folder:'',name:'',saves:false})
const taken=(name:string)=>models.value.some(m=>m.folder.toLowerCase()===name.toLowerCase())
function askClone(){
  const source=currentModel.value
  if(!source)return
  const base=source.folder+' '+t('Web.CopySuffix')
  let folder=base
  for(let i=2;taken(folder);i++)folder=base+' '+i
  clone.value={folder,name:source.name,saves:false}
  cloneFailed.value=false
  cloneDialog.value?.showModal()
}
async function cloneModel(){
  const source=currentModel.value
  if(!source || cloning.value)return
  cloning.value=true
  try{
    const result=await apiFetch(routes.cloneModel(source.id),{
      method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(clone.value)
    })
    const {id}=await result.json()
    await refresh()
    cloneDialog.value?.close()
    replaceEditor(id)
  }catch{cloneFailed.value=true}
  finally{cloning.value=false}
}

const filter=ref<LauncherTab>('all')
const browsing=computed(()=>filter.value!=='plugins' && filter.value!=='settings')
const online=computed(()=>filter.value==='online')
const localFilters=ref(emptyFilters())
const currentFilters=computed(()=>online.value?onlineFilters.value:localFilters.value)
const familyOptions=computed(()=>online.value?onlineFamilies.value:localFamilies(models.value))
watch(familyOptions,valid=>{
  if(!online.value && localFilters.value.family && !valid.includes(localFilters.value.family))localFilters.value.family=''
})
const romLabel=(m:Entry)=>[m.version, m.romNames?.join(' / ')].filter(Boolean).join(' · ')
const sumText=(n:number|null)=>n===null?'—':n.toString(16).toUpperCase().padStart(4,'0')
const sumStatus=(status:string)=>status==='unchecked'||status==='unsupported'?'N/A':t('Web.Checksum.'+status)
function cropThumbnail(event:Event,model:Entry) {
  if(isVectorPanel(model) || !model.source) return
  const [x,y,w,h]=model.source
  if(w<=0 || h<=0) return
  const img=event.currentTarget as HTMLImageElement
  // The panel atlas may contain status sprites outside rsd_interface.
  Object.assign(img.style,position([-x,-y,img.naturalWidth,img.naturalHeight],model.source))
}
const filters=computed(()=>{
  const tabs:[LauncherTab,string,number|null][]=[
    ['recent',t('StartupUI.RecentlyUsed'),models.value.filter(m=>recent.value.includes(m.id)).length],
    ['all',t('Web.LocalModels'),models.value.length]
  ]
  if(onlineEnabled.value) tabs.push(['online',t('Web.OnlineModels'),null])
  if(!localBackend)tabs.push(['plugins',t('Web.Plugins'),null])
  tabs.push(['settings',t('Web.Settings'),null])
  return tabs
})
const visible=computed(()=>filterLocalModels(models.value,localFilters.value,filter.value,recent.value,
  local.ready.value,local.selected.value))
watch(onlineEnabled,enabled=>{if(!enabled && online.value) filter.value='all'},{flush:'sync'})
function selectTab(tab:LauncherTab) {
  filter.value=tab
  if(tab==='online') void onlineAction('refresh')
  else if(browsing.value) void refresh()
}

const toast = ref<{key:string,id:number,success:boolean,status?:number}>()
let toastTimer=0, toastId=0
function dismissToast() {
  clearTimeout(toastTimer)
  toast.value=undefined
}
const packageInput=ref<HTMLInputElement>(),folderInput=ref<HTMLInputElement>(),filesInput=ref<HTMLInputElement>()
const androidPicker=!!nativeBridge()?.mobile
let directoryPaths:string[]=[]
function onDirectory(event:Event){
  directoryPaths=(event as CustomEvent<string[]>).detail
}
if(androidPicker){
  window.addEventListener('emu-directory',onDirectory)
  onUnmounted(()=>window.removeEventListener('emu-directory',onDirectory))
}
async function chooseFolder(){
  if(!nativePicker.value || androidPicker){folderInput.value?.click();return}
  if(managementBusy.value)return
  managementBusy.value=true
  try{
    if(!await importNativeModelFolder())return
    cancelPackage()
    await refresh()
    notify('Web.ImportComplete',true)
  }catch(error){notify(error instanceof ApiError && error.code==='model-storage-unavailable'?'Web.ModelStorageUnavailable':'Web.ImportFailed')}
  finally{managementBusy.value=false}
}
async function importFolder(event:Event) {
  const input=event.target as HTMLInputElement
  const files=Array.from(input.files??[])
  input.value=''
  if(!files.length || managementBusy.value)return
  cancelPackage()
  managementBusy.value=true
  try {
    await importModelFiles(files,input===folderInput.value?directoryPaths:[])
    await refresh()
    notify('Web.ImportComplete',true)
  } catch(error) {console.error(error);notify(error instanceof ApiError && error.code==='model-storage-unavailable'?'Web.ModelStorageUnavailable':'Web.ImportFailed')}
  finally {managementBusy.value=false}
}
function notify(key:string,success=false,status?:number) {
  toast.value={key,id:++toastId,success,status}
  clearTimeout(toastTimer)
  toastTimer=window.setTimeout(dismissToast,6500)
}
function applyLaunchResult(result:LaunchResult) {
  if(result.ready) {
    if(result.online) remote.confirmReady(result.id)
    else local.confirmReady(result.id)
  } else notify(result.limited?'Web.InstanceLimit':result.online?'Web.OnlineRequestFailed':'Web.StartFailed')
}
function settleLaunchResult(result:LaunchResult|undefined) {
  if(!result)return
  applyLaunchResult(result)
  if(result.online) void pollOnline()
  else void refresh()
}
function instanceReady(event:MessageEvent) { settleLaunchResult(windows.accept(event)) }
function nativeInstanceReady(event:Event) { settleLaunchResult(windows.acceptHost(event)) }
function returnToLauncher() {
  local.restoreRecent()
  const result=consumeSamePageResult()
  if(result) applyLaunchResult(result)
  if(online.value) void pollOnline()
  void refresh()
}
function restoreLauncher(event:PageTransitionEvent) {
  if(event.persisted) returnToLauncher()
}
function pollLauncher() {
  if(!localBackend && location.pathname.startsWith('/emu'))return
  const closed=windows.poll()
  if(localBackend){if(closed)local.poll();return}
  void remote.pollStops()
  if(!online.value) {
    if(canCancelAuthorization.value) remote.tick()
    return local.poll()
  }
  if(local.hasStopping.value) local.poll()
  remote.tick()
}

const shortcutDialog=ref<HTMLDialogElement>()
const shortcut=ref({id:'',name:'',icon:''})
const shortcutBusy=ref(false)
const shortcutError=ref(false)
function openShortcut(model:Entry) {
  shortcut.value={id:model.id,name:model.name.replace(/[\\/:*?"<>|]/g,'_').trim(),icon:''}
  shortcutError.value=false
  shortcutDialog.value?.showModal()
}
async function shortcutAction(action:'pick-icon'|'shortcut') {
  if(shortcutBusy.value)return
  shortcutBusy.value=true
  shortcutError.value=false
  try {
    const {id,name,icon}=shortcut.value
    const path=await modelAction(id,action,{name:name.trim(),icon:icon.trim()})
    if(action==='pick-icon') {
      if(path)shortcut.value.icon=path
    } else {
      shortcutDialog.value?.close()
      if(path!=='pending')notify('StartupUI.ShortcutCreated',true)
    }
  } catch { shortcutError.value=true }
  finally { shortcutBusy.value=false }
}
function reveal(id:string) {
  void modelAction(id,'reveal').catch(()=>notify('Web.RevealFailed'))
}

const exitDialog=ref<InstanceType<typeof CloseDialog>>()
let quitApplication=false
function confirmExit(event:Event) {
  if(event.defaultPrevented)return
  if(event.type==='emu-back')consumeBack(event,'launcher.exit')
  else event.preventDefault()
  if(editor.value?.isSaving())return
  quitApplication=event.type==='emu-before-quit'
  exitDialog.value?.open()
}
function exitConfirmed(){
  if(editor.value?.isSaving())return
  editor.value?.discardOnClose()
  finishNativeClose(quitApplication)
}
function mobileBack(event:Event) {
  if(event.defaultPrevented || location.pathname.startsWith('/emu'))return
  if(!editing.value){confirmExit(event);return}
  consumeBack(event,'launcher.editor')
  editor.value?.requestBack()
}
let refreshTimer:number
onMounted(()=>{
  void desktopActions().then(value=>actions.value=value).catch(()=>{}).finally(()=>filePickerReady.value=true)
  window.addEventListener('message',instanceReady)
  window.addEventListener('casio-launch-result',nativeInstanceReady)
  window.addEventListener('pageshow',restoreLauncher)
  window.addEventListener('emu-back',mobileBack)
  window.addEventListener('emu-return',returnToLauncher)
  window.addEventListener('emu-before-quit',confirmExit)
  window.addEventListener('emu-before-close',confirmExit)
  returnToLauncher()
  refreshTimer=window.setInterval(pollLauncher,localBackend?150:2500)
  if(localBackend)window.addEventListener('focus',pollLauncher)
})
onUnmounted(()=>{
  window.removeEventListener('message',instanceReady)
  window.removeEventListener('casio-launch-result',nativeInstanceReady)
  window.removeEventListener('pageshow',restoreLauncher)
  window.removeEventListener('emu-back',mobileBack)
  window.removeEventListener('emu-return',returnToLauncher)
  window.removeEventListener('emu-before-quit',confirmExit)
  window.removeEventListener('emu-before-close',confirmExit)
  clearInterval(refreshTimer)
  window.removeEventListener('focus',pollLauncher)
  clearTimeout(toastTimer)
})
</script>

<template>
  <CloseDialog ref="exitDialog" message="Web.ConfirmExit" :discard="editor?.isDirty()" @confirm="exitConfirmed"/>
  <main v-show="!editing" class="launcher">
    <header><strong><img :src="icon" width="34" height="34" alt="">CasioEmu</strong></header>
    <section class="library">
      <div class="heading">
        <h1>
          <span :class="{hidden:!browsing}">{{ t('StartupUI.ChooseModelHint').replace(/\s*[:：]$/, '') }}</span>
          <span :class="{hidden:filter!=='settings'}">{{ t('Web.Settings') }}</span>
          <span :class="{hidden:filter!=='plugins'}">{{ t('Web.Plugins') }}</span>
        </h1>
        <div v-if="browsing && (!online || signedIn)" class="launcher-search">
          <div class="launcher-filters">
            <select v-model="currentFilters.family" :aria-label="t('Web.HardwareFamily')">
              <option value="">{{ t('Web.AllFamilies') }}</option>
              <option v-for="name in familyOptions" :key="name" :value="name">{{ name }}</option>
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
        <nav><button v-for="[key,text,count] in filters" :key="key" :class="{chosen:filter===key}" @click="selectTab(key)">{{ text }} <small v-if="count!==null">{{ count }}</small></button></nav>
      </div>
      <SettingsPage v-if="filter==='settings'" :native-files="nativePicker" :file-picker-ready="filePickerReady" @error="notify"/>
      <PluginManager v-else-if="PluginManager && filter==='plugins'" @notify="notify"/>
      <template v-else>
      <section v-if="filter!=='online'" class="launcher-tools" :aria-label="t('Web.ModelManagement')">
        <div class="launcher-operations">
          <template v-if="modelTransferEnabled">
            <ActionMenu button-class="package-picker" :label="t('Web.Import')+'…'" :disabled="managementBusy||!filePickerReady">
              <button @click="nativePicker?chooseNativePackage():packageInput?.click()">{{ t('Web.ImportPackage') }}</button>
              <button @click="chooseFolder">{{ t('Web.ImportFolder') }}</button>
              <button @click="filesInput?.click()">{{ t('Web.ImportFiles') }}</button>
            </ActionMenu>
            <input v-if="!nativePicker" ref="packageInput" hidden type="file" accept=".package" @change="choosePackage"/>
            <input ref="folderInput" hidden type="file" multiple :webkitdirectory="androidPicker?undefined:''"
              :accept="androidPicker?'application/x-emu-model-directory':undefined" @change="importFolder"/>
            <input ref="filesInput" hidden type="file" multiple @change="importFolder"/>
          </template>
          <button class="tool-action" @click="rescan">{{ t('Web.RescanModels') }}</button>
        </div>
        <form v-if="modelTransferEnabled && pendingPackage" class="package-form" @submit.prevent="importPackage(pendingPackage)">
          <span class="package-name">{{ pendingPackage.name }}</span>
          <input v-model="password" type="password" autocomplete="off" :aria-label="t('Web.PackagePassword')" :disabled="managementBusy" required/>
          <button class="tool-action primary" :disabled="managementBusy">{{ t('Web.Import') }}</button>
          <button class="tool-action" type="button" :disabled="managementBusy" @click="cancelPackage">{{ t('Button.Negative') }}</button>
        </form>
        <p v-if="modelTransferEnabled && managementStatus" class="package-status" role="status">{{ managementStatus }}</p>
      </section>
      <section v-if="onlineEnabled && filter==='online'" class="online-tools">
        <form class="launcher-tools online-address" @submit.prevent="onlineAction('address')">
          <input v-model="onlineAddress" :disabled="signedIn || onlinePending.has('address')" type="text" inputmode="url" autocomplete="off" maxlength="511" :aria-label="t('StartupUI.OnlineApiAddress')" :placeholder="t('StartupUI.OnlineApiAddress')">
          <button class="tool-action" type="submit" :disabled="signedIn||onlinePending.has('address')||onlineAddress.trim()===savedOnlineAddress">{{ t('Button.Save') }}</button>
          <button v-if="!signedIn" class="tool-action primary" type="button" :disabled="onlinePending.has('login')||!savedOnlineAddress" @click="onlineAction('login')">{{ t('StartupUI.OnlineLogin') }}</button>
          <button v-if="canCancelAuthorization" class="tool-action" type="button" @click="cancelAuthorization">{{ t('Button.Negative') }}</button>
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
            <ModelActions bare-launch :state="remote.cardState(m)" :stop-pending="stopPending(m)"
              @launch="onlineAction('launch',m)" @stop="stopOnline(m)" @enter="enterOnline(m)"/>
          </article>
          <p v-if="signedIn && !onlineCards.length && !onlinePending.has('refresh')">{{ t('Web.Empty') }}</p>
        </div>
      </section>
      <p v-if="filter!=='online' && catalogUnavailable" role="status">{{ t('Web.Retry') }}</p>
      <p v-else-if="filter!=='online' && catalogLoaded && !visible.length">{{ t(models.length ? 'Web.Empty' : 'Web.NoModels') }}</p>
      <section v-if="filter!=='online'" class="cards">
        <article v-for="m in visible" :key="m.id" :class="{running:m.state!=='off'}">
          <div class="choose" :title="m.folder">
            <span class="photo" v-photo :data-photo="m.id">
              <span :style="{aspectRatio:m.width+'/'+m.height}">
                <img v-if="pageVisible&&!inactive&&(!photos||nearby.has(m.id))"
                  :key="isVectorPanel(m)?'svg':m.source?.join(',')" loading="lazy" :src="modelPanelUrl(m)" alt=""
                  @load="cropThumbnail($event,m)">
              </span>
            </span>
            <span class="info">
              <small>{{ m.family }} · {{ m.real ? 'REAL' : 'EMU' }}</small>
              <b>{{ m.name }}</b>
              <span class="folder">{{ m.folder }}</span>
              <small v-if="m.version" :title="romLabel(m)">{{ romLabel(m) }}</small>
              <small v-if="m.checksum" :class="{warning:m.checksum.status==='mismatch'}">
                {{ t('StartupUI.RomSum') }}: {{ sumStatus(m.checksum.status) }}
                <template v-if="m.checksum.actual!==null">({{ sumText(m.checksum.actual) }}<template v-if="m.checksum.actual!==m.checksum.expected"> / {{ sumText(m.checksum.expected) }}</template>)</template>
              </small>
            </span>
          </div>
          <div class="card-actions">
            <ModelOptions @remove="askDelete(m)" :transfer="modelTransferEnabled" :actions="actions" @edit="showEditor(m.id,$event)"
              @export="openExport(m)" @shortcut="openShortcut(m)" @reveal="reveal(m.id)"/>
            <ModelActions :state="local.state(m)" :opening="windows.isOpening(m.id)"
              @launch="local.open(m)" @enter="local.open(m)" @stop="local.stop(m)"/>
          </div>
        </article>
      </section>
      </template>
    </section>
    <dialog v-if="actions.includes('shortcut')" ref="shortcutDialog" class="model-dialog launcher-dialog shortcut-dialog"
      aria-labelledby="shortcut-title" @cancel="shortcutBusy && $event.preventDefault()">
      <form @submit.prevent="shortcutAction('shortcut')">
        <h2 id="shortcut-title">{{t('StartupUI.CreateShortcutTitle')}}</h2>
        <label>{{t('StartupUI.ShortcutNameHint')}}
          <input v-model="shortcut.name" name="shortcutName" autofocus required maxlength="240" :disabled="shortcutBusy">
        </label>
        <label for="shortcut-icon">{{t('StartupUI.ShortcutIconHint')}}</label>
        <div class="icon-path">
          <input id="shortcut-icon" v-model="shortcut.icon" :disabled="shortcutBusy" :placeholder="t('StartupUI.ShortcutIconOptional')">
          <button type="button" class="tool-action" :aria-label="t('Files.Open')" :disabled="shortcutBusy" @click="shortcutAction('pick-icon')">…</button>
        </div>
        <p v-if="shortcutError" role="alert" class="warning">{{t('StartupUI.ShortcutFailed')}}</p>
        <div>
          <button type="button" class="tool-action" :disabled="shortcutBusy" @click="shortcutDialog?.close()">{{t('Button.Negative')}}</button>
          <button type="submit" class="tool-action primary" :disabled="shortcutBusy||!shortcut.name.trim()">{{t('Button.Positive')}}</button>
        </div>
      </form>
    </dialog>
    <dialog v-if="modelTransferEnabled" ref="exportDialog" class="model-dialog export-dialog launcher-dialog" aria-labelledby="export-title"
      @cancel="exporting && $event.preventDefault()" @close="clearExport">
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
          <button class="tool-action primary" type="submit" :disabled="exporting||!filePickerReady">{{ t(exportPassword?'StartupUI.ExportRomPackage':'Web.Export') }}</button>
        </div>
      </form>
    </dialog>
    <StartupNotices :inactive="inactive||!!editing"/>
  </main>
  <Teleport to="body">
    <dialog ref="deleteDialog" class="model-dialog launcher-dialog export-dialog" aria-labelledby="delete-title"
      @cancel="deleting && $event.preventDefault()" @close="deleteTarget=undefined">
      <form @submit.prevent="deleteModel">
        <h2 id="delete-title">{{t('Web.DeleteModel')}}</h2>
        <label>{{t(localBackend?'Web.DeleteStoredHint':'Web.DeleteFolderHint')}}
          <strong class="package-name confirm-folder">{{deleteTarget?.folder}}</strong>
          <input v-model="confirmation" name="confirmFolder" autofocus autocomplete="off" spellcheck="false" :disabled="deleting">
        </label>
        <div>
          <button class="tool-action" type="button" :disabled="deleting" @click="deleteDialog?.close()">{{t('Button.Negative')}}</button>
          <button class="tool-action stop" type="submit" :disabled="!canDelete">{{t('SnapshotWindow.Delete')}}</button>
        </div>
      </form>
    </dialog>
    <dialog ref="cloneDialog" class="model-dialog launcher-dialog" aria-labelledby="clone-title"
      @cancel="cloning && $event.preventDefault()">
      <form @submit.prevent="cloneModel" @input="cloneFailed=false">
        <h2 id="clone-title">{{t('Web.CloneModel')}}</h2>
        <label>{{t('Web.FolderName')}}
          <input v-model="clone.folder" name="folder" required autofocus autocomplete="off" :disabled="cloning">
        </label>
        <label>{{t('ModelEditor.Name')}}
          <input v-model="clone.name" name="name" required autocomplete="off" :disabled="cloning">
        </label>
        <label class="copy-saves"><input type="checkbox" v-model="clone.saves" :disabled="cloning">{{t('Web.CloneSaves')}}</label>
        <p v-if="cloneFailed" role="alert">{{t('Web.CloneFailed')}}</p>
        <div>
          <button class="tool-action" type="button" :disabled="cloning" @click="cloneDialog?.close()">{{t('Button.Negative')}}</button>
          <button class="tool-action primary" type="submit" :disabled="cloning||!clone.name.trim()||!clone.folder.trim()||taken(clone.folder)">{{t('Web.CloneModel')}}</button>
        </div>
      </form>
    </dialog>
    <aside v-if="toast" class="operation-toast" :class="{success:toast.success}" :key="toast.id">
      <span :role="toast.success?'status':'alert'">{{ t(toast.key) }}{{toast.status?' ('+toast.status+')':''}}</span>
      <button type="button" class="tool-action" :aria-label="t('CallAnalysis.Close')" @click="dismissToast">×</button>
    </aside>
  </Teleport>
  <ModelEditor v-if="editing" :key="editing" ref="editor"
    :id="editing" :rom-names="currentModel?.romNames" :actions="actions"
    @remove="currentModel && askDelete(currentModel)" @reveal="reveal(editing)" @clone="askClone"
    :running="models.some(model=>model.id===editing&&model.state!=='off')" @back="closeEditor" @saved="refresh" @reloaded="notify('Web.Editor.Reloaded',true)"/>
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
  color: var(--danger);
  background: var(--danger-bg);
  border: 1px solid var(--danger-line);
  border-radius: 6px;
  box-shadow: 0 5px 23px #233c3730;
  overflow-wrap: anywhere;
}
.operation-toast.success { color: var(--accent); background: var(--hover); border-color: var(--outline-hover); }
.operation-toast button { min-width: 36px; padding: 3px; flex: none; font-size: 20px; line-height: 1; }
.launcher-search > label { border-radius: 4px; }
.launcher nav small { border-radius: 3px; }
.cards > article { border-radius: 6px; }
.photo, .photo span, .photo img { border-radius: 0; }
.launcher-filters, .launcher-operations, .package-form {
  display: flex;
  align-items: center;
  flex-wrap: wrap;
  gap: 8px;
  min-width: 0;
}
.launcher-filters select, .package-form input,
.online-address input {
  width: auto;
  max-width: 100%;
  margin: 0;
  color: var(--secondary);
  background: var(--field);
  border: 1px solid var(--outline);
  border-radius: 4px;
  font: inherit;
  min-height: 38px;
  padding: 7px 11px;
}
.launcher-filters select { cursor: pointer }
.launcher-filters select:hover {
  border-color: var(--outline-hover);
  background: var(--hover);
}
.launcher-filters select:focus-visible,
.package-form input:focus-visible, .online-address input:focus-visible {
  outline: 2px solid var(--accent);
  outline-offset: 2px;
}
.package-form { flex: 1 1 100%; }
.package-form input { flex: 0 1 190px; }
.package-name { color: var(--muted); min-width: 0; overflow-wrap: anywhere; }
.confirm-folder { display:block; margin-top:10px; white-space:pre-wrap; user-select:text; }
.package-status { flex: 1 1 100%; color: var(--muted); margin: 0; overflow-wrap: anywhere; }
.model-dialog label { display: block; width: 100%; padding: 0; margin: 20px 0; border: 0; color: var(--secondary); }
.model-dialog input { display: block; padding: 9px 10px; border: 1px solid var(--outline); border-radius: 4px; margin-top: 6px; }
.model-dialog .copy-saves { display:flex; gap:8px; align-items:center; }
.model-dialog .copy-saves input { width:auto; margin:0; }
.model-dialog [role=alert] { color:var(--danger); margin-bottom:12px; }
.model-dialog input:focus { outline: 2px solid var(--accent); }
.model-dialog form > div { display: flex; justify-content: flex-end; gap: 8px; flex-wrap: wrap; }
.shortcut-dialog label[for] { margin-bottom:6px; }
.shortcut-dialog .icon-path { margin-bottom:20px; flex-wrap:nowrap; }
.shortcut-dialog .icon-path input { margin:0; min-width:0; flex:1; }
.online-address { gap: 8px; }
.online-address input { flex: 0 1 320px; min-width: 0; background: var(--surface); }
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
.online-grid small { color: var(--caption); font-size: 12px; }
@media (max-width: 760px) {
  .online-address input { flex-basis: 100%; }
  .online-address button { flex: 1 1 auto; }
}
.cards > article { display: flex; flex-direction: column; }
.cards .choose { flex: 1; }
.heading { display:grid; grid-template-columns:auto minmax(0,1fr); grid-template-rows:minmax(44px,auto) auto; column-gap:18px; }
.heading h1 { display:grid; }
.heading h1 span { grid-area:1/1; }
.heading .hidden { visibility:hidden; }
.heading nav { grid-area:2/1/3/-1; min-width:0; flex-wrap:nowrap; overflow-x:auto; scrollbar-width:thin; }
.heading nav button { flex:none; white-space:nowrap; }
.launcher-search { justify-self:end; display: flex; align-items: center; flex-wrap: wrap; gap: 8px; min-width: 0; }
.launcher-search > label { width: min(100%,310px); width: clamp(180px,24vw,310px); min-width: 0; }

.info .warning { color: var(--danger); font-weight: 600; }
@media (max-width: 1100px) {
  .heading { grid-template-columns:minmax(0,1fr); grid-template-rows:auto auto auto; }
  .launcher-search { grid-row:3; justify-self:start; margin-bottom:16px; }
}
@media (max-width: 520px) {
  .heading nav { gap:0 12px; }
  .launcher-search, .launcher-filters, .launcher-operations { width: 100%; }
  .launcher-filters { flex-wrap: nowrap; }
  .launcher-filters select { flex: 1 1 0; width: 0; min-width: 0; }
  .launcher-search > label { width: 100%; }
  .launcher-operations > * { flex: 1 1 125px; min-width: 0; }
  .launcher-filters select { min-height: 42px; }
}
</style>
