<script setup lang="ts">
import {computed,nextTick,onMounted,onUnmounted,ref} from 'vue'
import {locale,t} from './i18n'

type Build = {notice:string,licenses:string,tag:string,commit:string}
type Release = {tag:string,title:string,notes:string}
const upstream='https://api.github.com/repos/telecomadm1145/CasioEmuMsvc/releases?per_page=1'
const releaseRoot='https://github.com/telecomadm1145/CasioEmuMsvc/releases/tag/'
const stableTag=/^stable-\d{14}-[A-Fa-f0-9]{7,40}$/
const licenseKey='casioemu.startup.license.day'
const cacheKey='casioemu.startup.upstream-stable.v1'
const updateKey='casioemu.startup.upstream-dismissal.v1'
const zh=computed(()=>locale.value.startsWith('zh'))
const dialog=ref<HTMLDialogElement>()
const build=ref<Build>()
const release=ref<Release>()
const showing=ref<'notice'|'licenses'|'update'|null>(null)
const suppressLicense=ref(false)
let promptedUpdate=false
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
    if(showing.value!==kind||!modal||!modal.isConnected)return
    if(!modal.open)modal.showModal()
    modal.querySelector<HTMLElement>('[autofocus]')?.focus()
  })
}
function maybeUpdate() {
  if(showing.value || !release.value || promptedUpdate)return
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
function valid(value:unknown):value is Release {
  if(!value||typeof value!=='object')return false
  const r=value as Release
  return typeof r.tag==='string' && stableTag.test(r.tag) && typeof r.title==='string' && typeof r.notes==='string'
}
async function readReleaseResponse(res:Response) {
  if(!res.body)return null
  const reader=res.body.getReader(), decoder=new TextDecoder()
  let size=0,json=''
  try {
    while(true) {
      const {value,done}=await reader.read()
      if(done)break
      size+=value.byteLength
      if(size>1024*1024){await reader.cancel();return null}
      json+=decoder.decode(value,{stream:true})
    }
    return JSON.parse(json+decoder.decode())
  }finally{reader.releaseLock()}
}
async function checkUpdate(info:Build) {
  let candidate:Release|undefined
  const remembered=getJson(cacheKey)
  const now=Date.now()
  if(remembered && Number.isFinite(remembered.at) && remembered.at<=now && now-remembered.at<3600000 && valid(remembered.release)) {
    candidate=remembered.release
  } else {
    const request=new AbortController()
    const cancel=()=>request.abort()
    abort.signal.addEventListener('abort',cancel,{once:true})
    const timer=window.setTimeout(cancel,10000)
    try {
      const res=await fetch(upstream,{headers:{Accept:'application/vnd.github+json'},credentials:'omit',redirect:'error',referrerPolicy:'no-referrer',signal:request.signal})
      if(!res.ok)return
      const body=await readReleaseResponse(res)
      if(!Array.isArray(body)||!body.length)return
      const item=body[0]
      const r={tag:item?.tag_name,title:typeof item?.name==='string'?item.name.slice(0,500):'',notes:typeof item?.body==='string'?item.body.slice(0,15000):''}
      if(!valid(r))return
      candidate=r
      set(cacheKey,JSON.stringify({at:now,release:r}))
    }catch{return}
    finally{window.clearTimeout(timer);abort.signal.removeEventListener('abort',cancel)}
  }
  if(abort.signal.aborted||!candidate||candidate.tag===info.tag||(info.commit&&candidate.tag.includes(info.commit)))return
  const skip=getJson(updateKey)
  if(skip?.tag===candidate.tag&&skip.day===today())return
  release.value=candidate
  maybeUpdate()
}
onMounted(async()=>{
  try {
    const res=await fetch('/api/startup',{signal:abort.signal})
    if(!res.ok)return
    const data:Build=await res.json()
    if(abort.signal.aborted || typeof data.notice!=='string'||typeof data.licenses!=='string'||typeof data.tag!=='string'||typeof data.commit!=='string')return
    build.value=data
    if(get(licenseKey)!==today())show('notice')
    void checkUpdate(data)
  }catch{/* Keep launcher usable offline or on an older native build. */}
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
  <dialog ref="dialog" class="startup-dialog" aria-labelledby="startup-heading" @close="closed">
    <h2 id="startup-heading">{{ showing==='update'?(t('StartupUI.UpdateAvailableTitle')):(t('CopyrightWatermark.Licenses')) }}</h2>
    <template v-if="showing==='update' && release">
      <p class="release-tag"><strong>{{ release.tag }}</strong></p>
      <p v-if="release.title && release.title!==release.tag">{{ release.title }}</p>
      <pre v-if="release.notes">{{ release.notes }}</pre>
      <footer>
        <button type="button" autofocus @click="dialog?.close()">{{ t('StartupUI.UpdateLater') }}</button>
        <button type="button" @click="dismissUpdateToday">{{ t('StartupUI.UpdateDismissToday') }}</button>
        <a :href="releaseRoot+release.tag" target="_blank" rel="noopener noreferrer" @click="dialog?.close()">{{ t('StartupUI.OpenReleasePage') }}</a>
      </footer>
    </template>
    <template v-else-if="build && showing">
      <pre>{{ showing==='notice'?build.notice:build.licenses }}</pre>
      <footer>
        <label v-if="showing==='notice' || suppressLicense" class="skip"><input v-model="suppressLicense" type="checkbox">{{ zh?'今日不再显示':'Do not show again today' }}</label>
        <button v-if="showing==='notice'" type="button" @click="show('licenses')">{{ zh?'查看许可证':'View licenses' }}</button>
        <button type="button" autofocus @click="dialog?.close()">{{ zh?'关闭':'Close' }}</button>
      </footer>
    </template>
  </dialog>
</template>

<style scoped>
.launcher-footer { margin-top:auto; padding:16px; justify-content:center; border-top:1px solid #dde5e2; gap:14px; }
.launcher-footer :is(button,a) { display:inline-flex; align-items:center; gap:6px; color:#126e60; padding:5px; }
.launcher-footer :is(button,a):hover { text-decoration:underline; }
.launcher-footer :is(button,a):focus-visible { outline:2px solid #12796b; outline-offset:2px; }
.repo-link svg { flex:none; }
.startup-dialog { width:min(92vw,700px); max-height:90dvh; color:#1c302f; border:1px solid #cfdfd9; border-radius:6px; padding:18px; background:#fff; box-shadow:0 12px 38px #12241e33; }
.startup-dialog::backdrop { background:#17312c70; }
h2 { margin:0 0 12px; }
pre { overflow:auto; max-height:min(58dvh,520px); white-space:pre-wrap; overflow-wrap:anywhere; font:inherit; line-height:1.45; background:#f5f8f7; border:1px solid #dde5e2; padding:10px; margin:0 0 12px; }
footer { display:flex; justify-content:flex-end; align-items:center; flex-wrap:wrap; gap:8px; }
.startup-dialog footer button,.startup-dialog footer a { border:1px solid #d5dfdc; border-radius:4px; padding:7px 10px; background:#f5f8f7; color:#126e60; }
.startup-dialog footer button:focus-visible,.startup-dialog footer a:focus-visible { outline:2px solid #12796b; outline-offset:2px; }
.skip { width:auto; margin-right:auto; padding:4px; border:0; color:inherit; }
.skip input { width:auto; }
.release-tag strong { display:inline; }
@media(max-width:520px){.startup-dialog{padding:12px}.skip{flex-basis:100%;}}
</style>
