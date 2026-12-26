<script setup lang="ts">
import {apiFetch,routes} from '../sdk/protocol'
import {nextTick,onMounted,onUnmounted,ref,watch} from 'vue'
import {t} from './i18n'
import {checkUpdates} from './preferences'

const props=defineProps<{inactive?:boolean}>()

type Build = {notice:string,licenses:string,tag:string,commit:string}
type Release = {tag:string,url:string,title:string,notes:string}
const licenseKey='casioemu.startup.license.day'
const updateKey='casioemu.startup.upstream-dismissal.v1'
const dialog=ref<HTMLDialogElement>()
const build=ref<Build>()
const release=ref<Release>()
const showing=ref<'notice'|'licenses'|'update'|null>(null)
const suppressLicense=ref(false)
let promptedUpdate=false, offeredNotice=false
const abort=new AbortController()
function today() {
  const d=new Date()
  return [d.getFullYear(),d.getMonth()+1,d.getDate()].map(x=>String(x).padStart(2,'0')).join('-')
}
function get(key:string):string|null {try{return localStorage.getItem(key)}catch{return null}}
function set(key:string,value:string) {try{localStorage.setItem(key,value)}catch{}}
function getJson(key:string) {try{return JSON.parse(get(key)??'null')}catch{return null}}
function show(kind:'notice'|'licenses'|'update') {
  showing.value=kind
  void nextTick(()=>{
    const modal=dialog.value
    if(props.inactive||showing.value!==kind||!modal||!modal.isConnected)return
    if(!modal.open)modal.showModal()
    modal.querySelector<HTMLElement>('[autofocus]')?.focus()
  })
}
function maybeNotice() {
  if(props.inactive || !build.value || offeredNotice)return
  offeredNotice=true
  if(get(licenseKey)!==today())show('notice')
}
function maybeUpdate() {
  if(!checkUpdates.value || props.inactive || showing.value || !release.value || promptedUpdate)return
  promptedUpdate=true
  show('update')
}
function closed() {
  if(showing.value==='notice' || showing.value==='licenses') {
    if(suppressLicense.value)set(licenseKey,today())
  }
  showing.value=null
  suppressLicense.value=false
  void nextTick(maybeUpdate)
}
function dismissUpdateToday() {
  if(release.value)set(updateKey,JSON.stringify({tag:release.value.tag,day:today()}))
  dialog.value?.close()
}
async function checkUpdate() {
  // The native service queries and validates the upstream release; the browser
  // only waits briefly for its local result and remembers its own dismissal.
  try {
    for(let i=0;i<30&&checkUpdates.value&&!abort.signal.aborted;i++){
      const res=await apiFetch(routes.update,{signal:abort.signal})
      if(res.status===202){await new Promise(resolve=>setTimeout(resolve,400));continue}
      if(res.status===204)return
      const releaseInfo:Release=await res.json()
      const skip=getJson(updateKey)
      if(abort.signal.aborted || (skip?.tag===releaseInfo.tag&&skip.day===today()))return
      release.value=releaseInfo
      maybeUpdate()
      return
    }
  }catch{/* Release checks never block the launcher. */}
}
onMounted(async()=>{
  try {
    const res=await apiFetch(routes.startup,{signal:abort.signal})
    const data:Build=await res.json()
    if(abort.signal.aborted || typeof data.notice!=='string'||typeof data.licenses!=='string'||typeof data.tag!=='string'||typeof data.commit!=='string')return
    build.value=data
    maybeNotice()
    if(checkUpdates.value) void checkUpdate()
  }catch{/* Keep launcher usable offline or on an older native build. */}
})
watch(()=>props.inactive,inactive=>{
  if(inactive)return
  // A retained launcher can be hidden while a notice is pending. Reopen
  // only an undismissed notice when the launcher becomes active again.
  if(showing.value)show(showing.value)
  else {maybeNotice();maybeUpdate()}
})
onUnmounted(()=>abort.abort())
</script>

<template>
  <footer class="launcher-footer">
    <button v-if="build" class="license-link" type="button" @click="show('licenses')">{{ t('CopyrightWatermark.Licenses') }}</button>
    <a class="repo-link" href="https://github.com/telecomadm1145/CasioEmuMsvc" target="_blank" rel="noopener noreferrer">
      <svg viewBox="0 0 16 16" width="17" height="17" fill="currentColor" aria-hidden="true">
        <path d="M8 0a8 8 0 0 0-2.53 15.59c.4.07.55-.17.55-.38v-1.49c-2.23.48-2.7-.95-2.7-.95-.36-.92-.89-1.16-.89-1.16-.73-.5.06-.49.06-.49.8.06 1.22.82 1.22.82.71 1.22 1.87.87 2.32.66.07-.52.28-.87.51-1.07-1.78-.2-3.65-.89-3.65-3.96 0-.87.31-1.59.82-2.15-.08-.2-.36-1.02.08-2.12 0 0 .67-.22 2.2.82A7.7 7.7 0 0 1 8 3.85c.68 0 1.36.09 2 .27 1.53-1.04 2.2-.82 2.2-.82.44 1.1.16 1.92.08 2.12.51.56.82 1.28.82 2.15 0 3.08-1.87 3.76-3.66 3.96.29.25.54.74.54 1.49v2.19c0 .21.15.46.55.38A8 8 0 0 0 8 0Z"/>
      </svg>
      CasioEmuMsvc
    </a>
  </footer>
  <!-- Hiding an ancestor does not remove a modal from the browser top layer. -->
  <dialog v-if="!inactive" ref="dialog" class="startup-dialog" aria-labelledby="startup-heading" @close="closed">
    <h2 id="startup-heading">{{ showing==='update'?(t('StartupUI.UpdateAvailableTitle')):(t('CopyrightWatermark.Licenses')) }}</h2>
    <template v-if="showing==='update' && release">
      <p class="release-tag"><strong>{{ release.tag }}</strong></p>
      <p v-if="release.title && release.title!==release.tag">{{ release.title }}</p>
      <pre v-if="release.notes">{{ release.notes }}</pre>
      <footer>
        <button class="tool-action" type="button" autofocus @click="dialog?.close()">{{ t('StartupUI.UpdateLater') }}</button>
        <button class="tool-action" type="button" @click="dismissUpdateToday">{{ t('StartupUI.UpdateDismissToday') }}</button>
        <a class="tool-action primary" :href="release.url" target="_blank" rel="noopener noreferrer" @click="dialog?.close()">{{ t('StartupUI.OpenReleasePage') }}</a>
      </footer>
    </template>
    <template v-else-if="build && showing">
      <pre>{{ showing==='notice'?build.notice:build.licenses }}</pre>
      <footer>
        <label v-if="showing==='notice' || suppressLicense" class="skip"><input v-model="suppressLicense" type="checkbox">{{ t('CopyrightWatermark.HideToday') }}</label>
        <button class="tool-action" v-if="showing==='notice'" type="button" @click="show('licenses')">{{ t('CopyrightWatermark.ViewLicenses') }}</button>
        <button class="tool-action" type="button" autofocus @click="dialog?.close()">{{ t('CallAnalysis.Close') }}</button>
      </footer>
    </template>
  </dialog>
</template>

<style scoped>
.launcher-footer { margin-top:auto; padding:16px; justify-content:center; border-top:1px solid var(--line); gap:14px; }
.launcher-footer :is(button,a) { display:inline-flex; align-items:center; gap:6px; color:var(--accent); padding:5px; }
.launcher-footer :is(button,a):hover { text-decoration:underline; }
.launcher-footer :is(button,a):focus-visible { outline:2px solid var(--accent); outline-offset:2px; }
.repo-link svg { flex:none; }
.startup-dialog { width:min(92vw,700px); max-height:90dvh; color:var(--text); border:1px solid var(--line); border-radius:6px; padding:18px; background:var(--surface); box-shadow:0 12px 38px #12241e33; }
.startup-dialog::backdrop { background:#17312c70; }
h2 { margin:0 0 12px; }
pre { overflow:auto; max-height:min(58dvh,520px); white-space:pre-wrap; overflow-wrap:anywhere; font:inherit; line-height:1.45; background:var(--field); border:1px solid var(--line); padding:10px; margin:0 0 12px; }
footer { display:flex; justify-content:flex-end; align-items:center; flex-wrap:wrap; gap:8px; }
.skip { width:auto; margin-right:auto; padding:4px; border:0; color:inherit; }
.skip input { width:auto; }
.release-tag strong { display:inline; }
@media(max-width:520px){.startup-dialog{padding:12px}.skip{flex-basis:100%;}}
</style>
