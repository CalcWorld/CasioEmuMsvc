<script setup lang="ts">
import { computed, onMounted, onBeforeUnmount, ref, shallowRef, reactive, nextTick, watchEffect } from 'vue'
import { Client, instances, launchLocal, panelUrl, type Model, type Frame } from '../sdk'
import { BuzzerPlayer } from '../renderer/buzzer'
import { InputState, shortcuts, modifierKey } from '../sdk/input'
import { popupRect } from './windows'
import DebugPanel from './DebugPanel.vue'
import CpuPanel from './CpuPanel.vue'
import { t } from './i18n'
import { reportLaunch, launchReadyTimeout } from './launch'
import { displayRect, drawFace, drawLcd, drawSprites, geometry, panelBackground, position, prepareSprites, statusImage } from '../renderer'

const props = defineProps<{ id: string, debug: boolean }>()
const url = panelUrl(props.id)
const client = new Client()
const launchAttempt=props.debug?'':new URLSearchParams(location.search).get('attempt')??''
let reportedLaunch=false, launchTimer=0
function settleLaunch(ready:boolean) {
  if(reportedLaunch||!launchAttempt) return
  reportedLaunch=true
  clearTimeout(launchTimer)
  reportLaunch(props.id,launchAttempt,ready)
}
const model = shallowRef<Model>()
const frame = shallowRef<Frame>()
const panel = ref<HTMLImageElement>(), face = ref<HTMLCanvasElement>()
const backgroundColor = ref<string>()
let prepared: ReturnType<typeof prepareSprites> = []
const lcd = ref<HTMLCanvasElement>(), sprites = ref<HTMLCanvasElement>()
const error = ref(''), ready = ref(false)
const panelOpen = ref(new URLSearchParams(location.search).get('debug')==='docked')
let debuggerWindow: Window | null = null
const menu = ref<{left:string,top:string}>()
const pressed = reactive(new Set<number>())
const input = new InputState((code, down) => {
  if (down) pressed.add(code)
  else pressed.delete(code)
  client.key(code,down)
})
let lookup = shortcuts([])
let heldModifier:{physical:string,code:number}|undefined
function releaseInputs(clearLocks=false) {
  heldModifier=undefined
  input.release(clearLocks)
}
const display = computed(() => displayRect(model.value!))
const areas = computed(() => model.value?.keys.map(([code,name,bounds,shape]) =>
  ({code,name,bounds,shape:geometry(shape)})))
const vectorIcons = computed(() => model.value?.icons.map(icon => icon?.[2] ? statusImage(icon[2]) : ''))
const defs = computed(() => geometry(model.value?.defs ?? ''))
const ratio = computed(() => model.value ? model.value.face[2]/model.value.face[3] : 1)
function render() {
  if (!frame.value || !model.value || !lcd.value) return
  drawLcd(lcd.value,model.value,frame.value)
  if (sprites.value) drawSprites(sprites.value,model.value,frame.value,prepared)
}
function loadFace() {
  const m = model.value
  if (!m || !panel.value?.naturalWidth) return
  backgroundColor.value = panelBackground(panel.value)
  prepared = prepareSprites(panel.value,m)
  if (face.value) drawFace(face.value,panel.value,m.source,m.face)
  render()
}
watchEffect(()=>{
  const name = model.value?.name ?? 'CasioEmu'
  document.title = props.debug ? name+' · '+t('Web.Debugger') : name
})
const buzzer=new BuzzerPlayer()
let unsubscribeBuzzer:(()=>void)|undefined
let audioReady=false
function stopBuzzer(){
  unsubscribeBuzzer?.()
  unsubscribeBuzzer=undefined
  buzzer.silence()
}
function listenBuzzer(){
  if(!navigator.onLine || !audioReady || props.debug || !model.value?.buzzer || unsubscribeBuzzer)return
  unsubscribeBuzzer=client.subscribe('buzzer',60,[],tone=>buzzer.play(tone),()=>buzzer.silence())
}
function unlockAudio(){
  if(!audioReady && !props.debug && model.value?.buzzer)buzzer.unlock(running=>{
    audioReady=running
    if(running)listenBuzzer()
    else stopBuzzer()
  })
}
client.onModel = m => {
  model.value = m
  listenBuzzer()
  lookup = shortcuts(m.keys)
  nextTick(loadFace)
}
client.onFrame = f => {
  if ((f.paused && !frame.value?.paused) || (frame.value && f.resetId !== frame.value.resetId)) releaseInputs()
  frame.value = f
  ready.value = true
  error.value = ''
  render()
  if(model.value && !reportedLaunch) void nextTick(()=>{ if(ready.value) settleLaunch(true) })
}
client.onDisconnect = async () => {
  stopBuzzer()
  releaseInputs()
  ready.value = false
  error.value = 'Web.Offline'
  try {
    const state = (await instances()).find(m => m.id === props.id)?.state
    if (!ready.value && (!state || state === 'off' || state === 'closing')) {
      client.close()
      error.value = 'Web.Stopped'
      settleLaunch(false)
    }
  } catch { /* retry when the service returns */ }
}
async function connect() {
  if(launchAttempt) launchTimer=window.setTimeout(()=>{
    if(!ready.value) { error.value='Web.StartFailed'; settleLaunch(false) }
  },launchReadyTimeout)
  try {
    const current=(await instances()).find(m=>m.id===props.id)
    if (!current || (!current.online && current.state==='starting')) await launchLocal(props.id)
    client.connect((location.protocol === 'https:'?'wss://':'ws://')+location.host+'/ws?id='+encodeURIComponent(props.id))
  } catch { error.value = 'Web.StartFailed'; settleLaunch(false) }
}
function press(e: PointerEvent, code: number) {
  heldModifier=undefined
  menu.value = undefined
  if (!ready.value || frame.value?.paused) return
  if (e.button!==0) return
  if (input.locked(code)) { input.toggle(code); return }
  const el = e.currentTarget as SVGElement
  el.setPointerCapture(e.pointerId)
  input.down('p'+e.pointerId,code)
}
function release(e: PointerEvent, code: number) {
  const el = e.currentTarget as SVGElement
  if (!el.hasPointerCapture(e.pointerId)) return
  if (e.pointerType==='mouse' && !el.contains(document.elementFromPoint(e.clientX,e.clientY)) && !input.locked(code))
    input.toggle(code)
  input.up('p'+e.pointerId)
}
function keyboard(e: KeyboardEvent) {
  // Do not send a calculator key for a Ctrl/Alt prefix until we know it
  // was pressed on its own. Browser/OS combinations remain untouched.
  if (heldModifier && heldModifier.physical!==e.code) heldModifier=undefined
  if (e.target instanceof HTMLInputElement || (e.target as Element)?.closest?.('.debug')) return
  if (e.key==='Escape' && menu.value) { menu.value=undefined; return }
  if (e.key==='F10' && e.shiftKey) { e.preventDefault(); showMenu(12,12); return }
  if (e.target instanceof HTMLButtonElement && ['Enter',' '].includes(e.key)) return
  if (!ready.value || frame.value?.paused || menu.value || e.isComposing) return
  if(modifierKey(e)) {
    const code=lookup(e.key,e.code,true)
    if(code!==undefined && !e.repeat) heldModifier={physical:e.code,code}
    return
  }
  if(e.ctrlKey || e.altKey || e.metaKey) return
  const code=lookup(e.key,e.code)
  if (code===undefined) return
  e.preventDefault()
  if (!e.repeat) input.down('k'+(e.code || e.key),code)
}
function keyup(e:KeyboardEvent) {
  const source='k'+(e.code || e.key)
  if(heldModifier?.physical===e.code){
    const {code}=heldModifier
    heldModifier=undefined
    if(modifierKey(e) && ready.value && !frame.value?.paused && !menu.value &&
       !(e.target instanceof HTMLInputElement) && !(e.target as Element)?.closest?.('.debug')){
      e.preventDefault()
      input.down(source,code)
    }
  }
  input.up(source)
}
function blur() { releaseInputs(true) }
function contextMenu(e:MouseEvent) {
  heldModifier=undefined
  // Resolve the key and the menu in a single event, even when the browser
  // retargets contextmenu to an ancestor of the SVG path.
  const hit = document.elementFromPoint(e.clientX,e.clientY)
  const key = hit?.closest('[data-key]') ?? (e.target as Element).closest('[data-key]')
  if (key) {
    menu.value = undefined
    if (e.button===2 && (e as PointerEvent).pointerType!=='touch' && ready.value && !frame.value?.paused)
      input.toggle(Number(key.getAttribute('data-key')))
    return
  }
  showMenu(e.clientX,e.clientY)
}
function showMenu(x:number,y:number) {
  menu.value={left:Math.max(4,Math.min(x,innerWidth-264))+'px',top:Math.max(4,y)+'px'}
  nextTick(()=>{
    const box=document.querySelector('.menu')?.getBoundingClientRect()
    if(menu.value && box && box.bottom>innerHeight-4)menu.value.top=Math.max(4,innerHeight-box.height-4)+'px'
  })
}
function pause() { input.release(); client.pause(!frame.value?.paused) }
function reset() { input.release(); client.reset() }
function separate() {
  if (!debuggerWindow || debuggerWindow.closed) {
    const s = screen as Screen & {availLeft?:number,availTop?:number}
    const rect = popupRect({left:screenX,top:screenY,width:outerWidth,height:outerHeight},
      {left:s.availLeft??0,top:s.availTop??0,width:s.availWidth,height:s.availHeight})
    const features = Object.entries(rect).map(([key,value])=>key+'='+Math.round(value)).join(',')
    // Each emulator window owns its popup, even for two views of one instance.
    debuggerWindow = window.open('/debugger/?id='+props.id,'_blank','popup,'+features)
  }
  panelOpen.value = !debuggerWindow
  debuggerWindow?.focus()
}
function closeDebugger() {
  debuggerWindow?.close()
  debuggerWindow = null
}
onMounted(() => {
  connect()
  window.addEventListener('pagehide',closeDebugger)
  window.addEventListener('pagehide',stopBuzzer)
  window.addEventListener('pageshow',listenBuzzer)
  window.addEventListener('offline',stopBuzzer)
  window.addEventListener('online',listenBuzzer)
  window.addEventListener('pointerdown',unlockAudio,true)
  window.addEventListener('pointerup',unlockAudio,true)
  window.addEventListener('keydown',unlockAudio,true)
  window.addEventListener('keydown',keyboard)
  window.addEventListener('keyup',keyup)
  window.addEventListener('blur',blur)
})
onBeforeUnmount(() => {
  clearTimeout(launchTimer)
  window.removeEventListener('pagehide',closeDebugger)
  window.removeEventListener('pagehide',stopBuzzer)
  window.removeEventListener('pageshow',listenBuzzer)
  window.removeEventListener('offline',stopBuzzer)
  window.removeEventListener('online',listenBuzzer)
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
})
</script>

<template>
  <main class="workspace" @pointerdown="menu=undefined" @contextmenu.prevent="contextMenu">
    <div v-if="!model" class="message">{{ t(error || 'Web.Starting') }} <a href="/">{{ t('Web.Models') }}</a></div>
    <template v-else>
      <div v-if="error" class="message connection-message">{{ t(error) }}</div>
      <section v-if="!debug" class="stage" :style="{backgroundColor}">
        <div class="machine" :style="{aspectRatio:String(ratio),width:'min(100cqw, '+ratio*100+'cqh)'}">
          <img ref="panel" :src="url" @load="loadFace" v-show="model.board" draggable="false" alt="">
          <canvas v-if="!model.board" ref="face" :width="model.face[2]" :height="model.face[3]"/>
          <canvas ref="lcd" v-show="display[2] && display[3]" class="lcd" :style="position(display,model.face)"
            :width="model.board?model.width:display[2]" :height="model.board?model.height:display[3]"/>
          <canvas ref="sprites" :width="model.face[2]" :height="model.face[3]"/>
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
        </div>
      </section>
      <DebugPanel v-if="debug || panelOpen" :standalone="debug" @close="panelOpen=false">
        <CpuPanel v-if="frame" :client="client" :frame="frame" :model="model" :id="id" :standalone="debug"
          @pause="pause" @reset="reset" @separate="separate"/>
      </DebugPanel>
      <div v-if="menu" class="menu" :style="menu" @pointerdown.stop @click="menu=undefined">
        <a href="/" target="_blank">{{ t('Web.Models') }}</a>
        <button @click="input.release()">{{ t('Web.Release') }}</button>
        <template v-if="!debug">
          <button @click="panelOpen=!panelOpen">{{ t(panelOpen?'Web.HidePanel':'Web.ShowPanel') }}</button>
          <button @click="separate">{{ t('Web.DebugWindow') }}</button>
        </template>
      </div>
    </template>
  </main>
</template>
