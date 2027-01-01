<script setup lang="ts">
import { localBackend, singleWindowHost } from '../sdk/transport'
import { pointerFeedback,vibrateKey } from './haptics'
import { captureKey,useCapture } from './useCapture'
import { provide, computed, onMounted, onBeforeUnmount, ref, shallowRef, reactive, watch, nextTick, watchEffect } from 'vue'
import { ApiError, Client, transportReachable, watchConnectivity, stopInstance, catalog, instances, launchLocal, panelUrl, type Presentation, type Model, type Frame } from '../sdk'
import { buzzerVolume, stopOnClose } from './preferences'
import { BuzzerPlayer } from '../renderer/buzzer'
import { InputState, shortcuts } from '../sdk/input'
import CloseDialog from './CloseDialog.vue'
import { activatePopup, finishNativeClose, setStopOnClose, usesNativeWindows } from './host'
import { popupRect } from './windows'
import DebugPanel from './DebugPanel.vue'
import { t } from './i18n'
import { panelPicture } from './panelPicture'
import { consumeBack, navigateMobile, finishAttempt, pageParams, pageUrl } from './navigation'
import { takePreview, reportLaunch, launchReadyTimeout } from './launch'
import { displayRect, drawFace, drawLcd, drawSprites, geometry, isVectorPanel, panelBackground, position, prepareSprites, statusImage } from '../renderer'

const props = defineProps<{ id: string, debug: boolean, cpuPanel: typeof import('./CpuPanel.vue')['default'] }>()
const CpuPanel=props.cpuPanel
const client = new Client()
if(!props.debug && usesNativeWindows()) watchEffect(()=>setStopOnClose(stopOnClose.value))
function leavingEmulator(event:PageTransitionEvent) {
  if(!event.persisted && usesNativeWindows())client.close()
  if(!approved && !usesNativeWindows() && needsStop())
    window.opener?.postMessage({type:'emu-leaving',id:props.id},location.origin)
}
const launchAttempt=props.debug?'':pageParams().get('attempt')??''
const initial=takePreview(props.id,launchAttempt)
const preview=shallowRef<Presentation|undefined>(initial?.presentation)
const online=ref(initial?.online??false)
const panelPath=computed(()=>preview.value?.panelRevision
  ?panelUrl(props.id,preview.value.panelRevision,online.value):panelUrl(props.id))
// A standalone debugger has no device face. HardwarePage loads its own
// status artwork on demand for LCD preview, screenshots and recording.
const {url,failed:panelFailed}=props.debug?{url:panelPath,failed:ref(false)}:panelPicture(panelPath)
let disposed=false
let connecting:Promise<void>
let launchFailed=false
let reportedLaunch=false, launchTimer=0
function settleLaunch(ready:boolean,limited=false) {
  if(disposed||reportedLaunch||!launchAttempt) return
  reportedLaunch=true
  clearTimeout(launchTimer)
  reportLaunch(props.id,launchAttempt,ready,limited)
  finishAttempt(launchAttempt)
}
const model = shallowRef<Model>()
const connection=ref(0)
const frame = shallowRef<Frame>()
const panel = ref<HTMLImageElement>(), face = ref<HTMLCanvasElement>()
const backgroundColor = ref<string>()
let prepared: ReturnType<typeof prepareSprites> = []
const lcd = ref<HTMLCanvasElement>(), sprites = ref<HTMLCanvasElement>()
const error = ref(''), ready = ref(false)
const panelOpen = ref(pageParams().get('debug')==='docked')
// Embedded panels share the device connection. Standalone windows release
// their share automatically when the transport disconnects.
watch(panelOpen,open=>{
  if(!open)void client.tool('releaseCode').catch(()=>{})
},{flush:'post'}) // Retire the child and its in-flight continuations first.
let debuggerWindow: Window | null = null
const menu=ref(false)
const zooming=ref(false)
const modelId=ref(initial?.modelId ?? props.id)
const zoom=ref(100)
const zoomKey=computed(()=>'casioemu.zoom.'+modelId.value)
watch(zoomKey,key=>{
  try {zoom.value=Math.max(90,Math.min(130,Number(localStorage.getItem(key))||100))}catch{}
},{immediate:true})
function changeZoom(value:number) {
  zoom.value=Math.max(90,Math.min(130,Math.round(value)))
  try {localStorage.setItem(zoomKey.value,String(zoom.value))}catch{}
}
let pinch:{distance:number,scale:number}|undefined
function gesture(e:TouchEvent) {
  if(!zooming.value || e.touches.length!==2){pinch=undefined;return}
  const [a,b]=e.touches
  const distance=Math.hypot(a!.clientX-b!.clientX,a!.clientY-b!.clientY)
  if(!distance)return
  if(!pinch || e.type==='touchstart')pinch={distance,scale:zoom.value}
  else changeZoom(pinch.scale*distance/pinch.distance)
}
function toggleZoom(){
  input.release()
  zooming.value=!zooming.value
  pinch=undefined
}
const decoded=ref(false)
watch(url,()=>{decoded.value=false})
async function decodePanel(e:Event){
  const image=e.target as HTMLImageElement
  const src=image.src
  try {await image.decode()}catch{if(!image.naturalWidth)return}
  if(disposed || image!==panel.value || image.src!==src)return
  loadFace()
  decoded.value=true
}
const pressed = reactive(new Set<number>())
const input = new InputState((code, down) => {
  if (down) pressed.add(code)
  else pressed.delete(code)
  client.key(code,down)
})
let lookup = shortcuts([])
const display = computed(() => displayRect(model.value!))
const areas = computed(() => model.value?.keys.map(([code,name,bounds,shape]) =>
  ({code,name,bounds,shape:geometry(shape)})))
// SVG-only status indicators have their own image elements. Skip the
// full-size transparent bitmap and its per-frame clear in that case.
const rasterIcons=computed(()=>model.value?.icons.some(icon=>icon&&!icon[2]&&icon[0][2]>0&&icon[0][3]>0))
const vectorIcons = computed(() => model.value?.icons.map(icon => icon?.[2] ? statusImage(icon[2]) : ''))
const defs = computed(() => geometry(model.value?.defs ?? ''))
const layout = computed(()=>model.value ?? (preview.value?.face ? preview.value : undefined))
const vectorPanel=computed(()=>layout.value && isVectorPanel(layout.value))
const ratio = computed(()=>layout.value ? layout.value.face[2]/layout.value.face[3] : 1)
// Docking the debugger resizes the stage without resizing the window.
const stage=ref<HTMLElement>()
const stageSize=shallowRef({width:0,height:0})
watch(stage,(el,_,onCleanup)=>{
  if(!el)return
  const observer=new ResizeObserver(([entry])=>{stageSize.value=entry.contentRect})
  observer.observe(el)
  onCleanup(()=>observer.disconnect())
})
const machineWidth=computed(()=>Math.min(stageSize.value.width,stageSize.value.height*ratio.value)+'px')
const screenCapture=useCapture(model,frame,props.id)
provide(captureKey,screenCapture)
const {capture,recording,stopping,error:captureError}=screenCapture
watch(captureError,(message,_,cleanup)=>{
  if(message){
    const timer=setTimeout(()=>captureError.value='',3000)
    cleanup(()=>clearTimeout(timer))
  }
})
const notice=computed(()=>error.value || captureError.value || (panelFailed.value?'Web.Editor.PanelError':!ready.value?'Web.Starting':''))
type PaintedPlane={canvas:HTMLCanvasElement,model:Model,width:number,height:number,alpha:Uint8Array}
let paintedLcd:PaintedPlane|undefined
let paintedSprites:(PaintedPlane & {art:typeof prepared})|undefined
function dirty(plane:PaintedPlane|undefined,canvas:HTMLCanvasElement,m:Model,alpha:Uint8Array){
  if(!plane||plane.canvas!==canvas||plane.model!==m||plane.width!==canvas.width||plane.height!==canvas.height||
     plane.alpha.length!==alpha.length)return true
  if(plane.alpha===alpha)return false
  for(let i=0;i<alpha.length;i++)if(plane.alpha[i]!==alpha[i])return true
  return false
}
function painted(canvas:HTMLCanvasElement,m:Model,alpha:Uint8Array):PaintedPlane{
  return {canvas,model:m,width:canvas.width,height:canvas.height,alpha}
}
function render() {
  const f=frame.value,m=model.value,c=lcd.value
  if (!f || !m || !c) return
  // Every frame still updates the live input/debug/UI state. Only avoid
  // repainting an identical alpha plane; status-only changes and debugger
  // revisions no longer upload the other plane or clear the whole atlas.
  if(dirty(paintedLcd,c,m,f.pixels)){
    drawLcd(c,m,f)
    paintedLcd=painted(c,m,f.pixels)
  }
  const status=sprites.value
  if(status){
    if(paintedSprites?.art!==prepared||dirty(paintedSprites,status,m,f.icons)){
      drawSprites(status,m,f,prepared)
      paintedSprites={...painted(status,m,f.icons),art:prepared}
    }
  }else paintedSprites=undefined
}
function loadFace() {
  const m=layout.value
  if (!m || !panel.value?.naturalWidth) return
  panelFailed.value=false
  backgroundColor.value = panelBackground(panel.value)
  if (face.value) drawFace(face.value,panel.value,m.source,m.face)
  if (model.value) {
    prepared=prepareSprites(panel.value,model.value)
    render()
  }
}
watchEffect(()=>{
  const name = layout.value?.name ?? 'CasioEmu'
  document.title = props.debug ? name+' · '+t('Web.Debugger') : name
})
const buzzer=new BuzzerPlayer()
watchEffect(()=>buzzer.setVolume(buzzerVolume.value))
let unsubscribeBuzzer:(()=>void)|undefined
let audioReady=false
let mobileVisible=true
function stopBuzzer(){
  unsubscribeBuzzer?.()
  unsubscribeBuzzer=undefined
  buzzer.silence()
}
function listenBuzzer(){
  if(!mobileVisible || !transportReachable() || !audioReady || props.debug || !model.value?.buzzer || unsubscribeBuzzer)return
  unsubscribeBuzzer=client.subscribe('buzzer',60,[],tone=>buzzer.play(tone),()=>buzzer.silence())
}
function unlockAudio(e:Event){
  if(mobileVisible && e.isTrusted && !audioReady && !props.debug && model.value?.buzzer)buzzer.unlock(running=>{
    audioReady=running
    if(running)listenBuzzer()
    else stopBuzzer()
  })
}
client.onModel = m => {
  paintedLcd=undefined;paintedSprites=undefined
  connection.value++
  m.panelUrl=panelPath.value
  model.value = m
  if(!props.debug && m.buzzer){
    buzzer.prepare()
    listenBuzzer()
  } else stopBuzzer()
  lookup = shortcuts(m.keys)
  nextTick(loadFace)
}
client.onFrame = f => {
  if ((f.paused && !frame.value?.paused) || (frame.value && f.resetId !== frame.value.resetId)) input.release()
  frame.value = f
  ready.value = true
  error.value = ''
  render()
  if(model.value && !reportedLaunch) void nextTick(()=>{ if(ready.value) settleLaunch(true) })
}
client.onDisconnect = async () => {
  stopBuzzer()
  input.release()
  ready.value = false
  if (error.value!=='Web.Stopping') error.value = 'Web.Offline'
  try {
    const current = (await instances()).find(m => m.id === props.id)
    if (ready.value) return
    if (!current || current.state==='off' || (current.online && current.state==='closing')) {
      client.close()
      error.value = 'Web.Stopped'
      settleLaunch(false)
      if(!props.debug && !disposed && usesNativeWindows()) window.close()
    } else if (current.state==='closing') {
      error.value = 'Web.Stopping'
    }
  } catch { /* retry when the service returns */ }
}
async function connect() {
  if(localBackend && props.debug){client.connect(props.id);return}
  if(launchAttempt) launchTimer=window.setTimeout(()=>{
    if(!ready.value) { error.value='Web.StartFailed'; settleLaunch(false) }
  },launchReadyTimeout)
  try {
    if(initial) {
      if(!initial.online) await launchLocal(props.id)
    } else {
      const current=(await instances()).find(m=>m.id===props.id)
      if(disposed) return
      if(current) {
        modelId.value=current.modelId || props.id
        online.value=current.online
        preview.value=current
        if(!current.online && current.state==='starting') await launchLocal(props.id)
      } else if(singleWindowHost()) {
        // A restored online instance may no longer exist after process death.
        const {models}=await catalog()
        if(disposed)return
        preview.value=models.find(m=>m.id===props.id)
        if(!preview.value) {
          error.value='Web.Stopped'
          settleLaunch(false)
          navigateMobile('/')
          return
        }
        await launchLocal(props.id)
      } else {
        const metadata=catalog().then(({models})=>{
          preview.value=models.find(m=>m.id===props.id)
        }).catch(()=>{})
        await Promise.all([launchLocal(props.id),metadata])
      }
    }
    if(!disposed) client.connect(props.id)
  } catch (err) {
    launchFailed=true
    const limited=err instanceof ApiError && err.code==='instance-limit'
    error.value=limited?'Web.InstanceLimit':'Web.StartFailed'
    settleLaunch(false,limited)
  }
}
function press(e: PointerEvent, code: number) {
  menu.value = false
  if (!ready.value || frame.value?.paused) return
  if (e.button!==0) return
  pointerFeedback(e)
  if (input.locked(code)) { input.toggle(code); return }
  const el = e.currentTarget as SVGElement
  el.setPointerCapture(e.pointerId)
  input.down('p'+e.pointerId,code)
}
function release(e: PointerEvent, code: number) {
  const el = e.currentTarget as SVGElement
  if (!el.hasPointerCapture(e.pointerId) || !input.hasSource('p'+e.pointerId)) return
  if (!el.contains(document.elementFromPoint(e.clientX,e.clientY)) && !input.locked(code))
    input.toggle(code)
  input.up('p'+e.pointerId)
}
function keyboard(e: KeyboardEvent) {
  if (document.querySelector('.close-dialog[open]'))return
  if (e.isComposing || (e.target as Element)?.closest?.('input,textarea,select,[contenteditable]'))return
  if(e.key==='F12' && !e.altKey && !e.metaKey && !e.shiftKey && ready.value && frame.value){
    e.preventDefault()
    if(!e.repeat)void capture(e.ctrlKey)
    return
  }
  if ((e.target as Element)?.closest?.('.debug,.float-slot')) return
  if (e.key==='Escape' && menu.value) { menu.value=false; return }
  if(e.key==='Escape' && zooming.value){toggleZoom();return}
  if (e.target instanceof HTMLButtonElement && ['Enter',' '].includes(e.key)) return
  if (!ready.value || frame.value?.paused || menu.value || e.isComposing) return
  if(e.metaKey || e.getModifierState('AltGraph')) return
  // Only consume Ctrl/Alt combinations when the modifier itself is bound.
  const modifier=/^(Control|Alt)(Left|Right)$/.test(e.code)
  if (e.ctrlKey && e.key!=='Control' && !input.hasSource('kControlLeft') && !input.hasSource('kControlRight')) return
  if (e.altKey && e.key!=='Alt' && !input.hasSource('kAltLeft') && !input.hasSource('kAltRight')) return
  const code=lookup(e.key,e.code,modifier)
  if (code===undefined) return
  e.preventDefault()
  if (!e.repeat) { input.down('k'+(e.code || e.key),code); vibrateKey() }
}
function keyup(e:KeyboardEvent) { input.up('k'+(e.code || e.key)) }
function blur() { input.release(true) }
function contextMenu(e:MouseEvent) {
  // Preserve right-click key locking when the browser retargets the SVG event.
  const hit = document.elementFromPoint(e.clientX,e.clientY)
  const key = hit?.closest('[data-key]') ?? (e.target as Element).closest('[data-key]')
  if (key && !zooming.value) {
    menu.value = false
    if (e.button===2 && (e as PointerEvent).pointerType!=='touch' && ready.value && !frame.value?.paused)
      input.toggle(Number(key.getAttribute('data-key')))
    return
  }
}
let approved=false, leaving=false
function needsStop(){
  return !props.debug && (Boolean(localBackend) || stopOnClose.value) && !launchFailed && error.value!=='Web.Stopped' && error.value!=='Web.Stopping'
}
const stopDialog=ref<InstanceType<typeof CloseDialog>>()
function beforeUnload(event:BeforeUnloadEvent) {
  if(!approved && needsStop()){
    event.preventDefault()
    event.returnValue=''
  }
}
function allowLauncherClose(){approved=true}
function guardClose(event:Event){
  if(!needsStop() || event.defaultPrevented)return
  event.preventDefault()
  stopDialog.value?.open()
}
function windowFocusLauncher(){
  if(window.opener && !window.opener.closed)window.opener.focus()
  else window.open(location.pathname,'_blank')
}
function goBack(){
  if(needsStop())stopDialog.value?.open()
  else void leave()
}
async function leave(){
  if(leaving)return
  if(usesNativeWindows()){finishNativeClose();return}
  approved=true
  leaving=true
  input.release()
  if(localBackend && !props.debug){
    try{await localBackend.save?.()}
    catch{approved=false;leaving=false;alert(t('Web.SaveFailed'));return}
  } else if(needsStop()) {
    await connecting
    try {if(needsStop())await stopInstance(props.id)}
    catch {approved=false;leaving=false;alert(t('Web.StopFailed'));return}
  }
  if(singleWindowHost())navigateMobile('/')
  else if(window.opener && !window.opener.closed){window.opener.focus();window.close()}
  else location.replace(localBackend?location.pathname:'/')
}
function pause() { input.release(); client.pause(!frame.value?.paused) }
function reset() { input.release(); client.reset() }
function separate() {
  if(singleWindowHost()){panelOpen.value=true;return}
  const url=pageUrl('/debugger/',{id:props.id})
  if (debuggerWindow && !debuggerWindow.closed) {
    panelOpen.value=false
    activatePopup(debuggerWindow)
    return
  }
  const s = screen as Screen & {availLeft?:number,availTop?:number}
  const rect = popupRect({left:screenX,top:screenY,width:outerWidth,height:outerHeight},
    {left:s.availLeft??0,top:s.availTop??0,width:s.availWidth,height:s.availHeight})
  const features = Object.entries(rect).map(([key,value])=>key+'='+Math.round(value)).join(',')
  // Each emulator window owns its popup, even for two views of one instance.
  debuggerWindow = window.open(url,'_blank','popup,'+features)
  panelOpen.value = !debuggerWindow && !usesNativeWindows()
  debuggerWindow?.focus()
}
function mobileBack(event:Event) {
  if(event.defaultPrevented)return
  if(menu.value){consumeBack(event,'device.menu');menu.value=false}
  else if(zooming.value){consumeBack(event,'device.zoom');toggleZoom()}
  else if(panelOpen.value){consumeBack(event,'device.panel');panelOpen.value=false}
  else {consumeBack(event,'device.leave');void goBack()}
}
function mobileBackground(){mobileVisible=false;input.release();stopBuzzer()}
function mobileForeground(){mobileVisible=true;listenBuzzer()}
let removeConnectivity: (()=>void)|undefined
function closeDebugger() {
  debuggerWindow?.close()
  debuggerWindow = null
}
onMounted(() => {
  if(localBackend && !props.debug)window.addEventListener('emu-launcher-close',allowLauncherClose)
  connecting=connect()
  window.addEventListener('emu-before-close',guardClose)
  if(!usesNativeWindows() && !singleWindowHost())window.addEventListener('beforeunload',beforeUnload)
  window.addEventListener('pagehide',leavingEmulator)
  window.addEventListener('pagehide',closeDebugger)
  window.addEventListener('pagehide',stopBuzzer)
  window.addEventListener('pageshow',listenBuzzer)
  removeConnectivity=watchConnectivity(listenBuzzer,stopBuzzer)
  window.addEventListener('pointerdown',unlockAudio,true)
  window.addEventListener('pointerup',unlockAudio,true)
  window.addEventListener('keydown',unlockAudio,true)
  window.addEventListener('keydown',keyboard)
  window.addEventListener('keyup',keyup)
  window.addEventListener('blur',blur)
  window.addEventListener('emu-back',mobileBack)
  window.addEventListener('emu-background',mobileBackground)
  window.addEventListener('emu-foreground',mobileForeground)
})
onBeforeUnmount(() => {
  disposed=true
  window.removeEventListener('emu-launcher-close',allowLauncherClose)
  window.removeEventListener('emu-before-close',guardClose)
  window.removeEventListener('beforeunload',beforeUnload)
  clearTimeout(launchTimer)
  window.removeEventListener('pagehide',leavingEmulator)
  window.removeEventListener('pagehide',closeDebugger)
  window.removeEventListener('pagehide',stopBuzzer)
  window.removeEventListener('pageshow',listenBuzzer)
  removeConnectivity?.()
  window.removeEventListener('pointerdown',unlockAudio,true)
  window.removeEventListener('pointerup',unlockAudio,true)
  window.removeEventListener('keydown',unlockAudio,true)
  stopBuzzer()
  buzzer.close()
  closeDebugger()
  input.release()
  client.close()
  window.removeEventListener('keydown',keyboard)
  window.removeEventListener('keyup',keyup)
  window.removeEventListener('blur',blur)
  window.removeEventListener('emu-back',mobileBack)
  window.removeEventListener('emu-background',mobileBackground)
  window.removeEventListener('emu-foreground',mobileForeground)
})
</script>

<template>
  <CloseDialog v-if="!debug" ref="stopDialog" message="Web.ConfirmStop" @confirm="leave"/>
  <main class="workspace" @pointerdown="menu=false" @contextmenu.prevent="contextMenu">
    <div v-if="notice" class="message connection-message" role="status">
      {{ t(notice) }}
      <template v-if="error && !model">
        <button v-if="localBackend" @click="windowFocusLauncher">{{ t('Web.Models') }}</button>
        <a v-else href="/" :target="usesNativeWindows()?'_blank':undefined">{{ t('Web.Models') }}</a>
      </template>
    </div>
    <div v-if="!debug" class="device-shell">
      <div class="device-bar">
        <button :aria-label="t('Files.Back')" @click="goBack">
          <svg viewBox="0 0 24 24"><path d="M20 12H4m7-7-7 7 7 7"/></svg>
        </button>
        <strong>{{layout?.name ?? 'CasioEmu'}}</strong>
        <button v-if="recording" :disabled="stopping" :aria-label="t('RecordStopBtn')" :title="t('RecordStopBtn')" @click="capture(true)">
          <svg viewBox="0 0 24 24"><circle cx="12" cy="12" r="7" fill="#dc3535" stroke="none"/></svg>
        </button>
        <button class="device-menu" :aria-label="t('Web.Menu')" :aria-expanded="menu" :disabled="!model"
          @pointerdown.stop @click="menu=!menu">
          <svg viewBox="0 0 24 24"><path d="M3 5h18M3 12h18M3 19h18"/></svg>
        </button>
      </div>
      <section v-if="layout" ref="stage" class="stage" :style="{backgroundColor}" :class="{zooming}"
        @touchstart="gesture" @touchmove="gesture" @touchend="gesture" @touchcancel="gesture">
      <div class="machine" :style="{transform:zoom===100?undefined:'scale('+zoom/100+')',visibility:decoded?'visible':'hidden',aspectRatio:String(ratio),width:machineWidth}">
        <img ref="panel" :src="url || undefined" @load="decodePanel" v-show="vectorPanel" @error="panelFailed=true" draggable="false" alt="">
        <canvas v-if="!vectorPanel" ref="face" :width="layout.face[2]" :height="layout.face[3]"/>
        <template v-if="model">
          <canvas ref="lcd" v-show="display[2] && display[3]" class="lcd" :style="position(display,model.face)"
            :width="model.board?model.width:display[2]" :height="model.board?model.height:display[3]"/>
          <canvas v-if="rasterIcons" ref="sprites" :width="model.face[2]" :height="model.face[3]"/>
          <template v-for="(src,i) in vectorIcons" :key="i">
            <img v-if="src" :src="src" :style="{...position(model.icons[i]![1],model.face),opacity:(frame?.icons[i]??0)/255}" alt="">
          </template>
          <svg class="keypad" :viewBox="model.face.join(' ')" preserveAspectRatio="none">
            <defs v-if="defs" v-html="defs"/>
            <g v-for="(key,i) in areas" :key="i" class="key" role="button" :data-key="key.code"
              :aria-label="key.name || t('Web.Key')+' '+key.code" :aria-pressed="pressed.has(key.code)"
              @pointerdown.stop.prevent="press($event,key.code)" @pointerup="release($event,key.code)"
              @pointercancel="input.up('p'+$event.pointerId)" @lostpointercapture="input.up('p'+$event.pointerId)">
              <g v-if="key.shape" v-html="key.shape" />
              <rect v-else :x="key.bounds[0]" :y="key.bounds[1]" :width="key.bounds[2]" :height="key.bounds[3]"/>
            </g>
          </svg>
        </template>
      </div>
      </section>
      <!-- A same-tick selection can precede Vue's bubbling listener timestamp. -->
      <div v-if="menu" class="menu" @pointerdown.stop @click.self="menu=false">
        <button v-if="localBackend" @click="menu=false; windowFocusLauncher()">{{ t('Web.Models') }}</button>
        <a v-else-if="!singleWindowHost()" href="/" target="_blank" @click="menu=false">{{ t('Web.Models') }}</a>
        <button v-if="!debug" @click="menu=false; toggleZoom()">{{ t(zooming?'Web.CloseZoom':'Web.Zoom') }}</button>
        <button @click="menu=false; input.release()">{{ t('Web.Release') }}</button>
        <template v-if="!debug">
          <button :aria-expanded="panelOpen" @click="menu=false; panelOpen=!panelOpen">{{ t(panelOpen?'Web.HidePanel':'Web.ShowPanel') }}</button>
          <button v-if="!singleWindowHost()" @click="menu=false; separate()">{{ t('Web.DebugWindow') }}</button>
        </template>
      </div>
      <div v-if="zooming" class="zoom-controls">
        <input type="range" min="90" max="130" :aria-label="t('Web.Zoom')" :value="zoom" @input="changeZoom(Number(($event.target as HTMLInputElement).value))">
        <output>{{zoom}}%</output>
        <button :aria-label="t('Web.CloseZoom')" @click="toggleZoom">✓</button>
      </div>
    </div>
    <template v-if="model">
      <DebugPanel v-if="debug || panelOpen" v-slot="{folded}" :standalone="debug" @close="panelOpen=false">
        <CpuPanel v-if="frame" :folded="folded" :key="connection" :client="client" :frame="frame" :model="model" :id="id" :standalone="debug"
          @pause="pause" @reset="reset" @separate="separate"/>
      </DebugPanel>
    </template>
  </main>
</template>
