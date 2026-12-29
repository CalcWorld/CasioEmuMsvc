<script setup lang="ts">
import {onBeforeUnmount,ref,shallowRef,watchEffect} from 'vue'
import {activatePopup} from './host'
import {singleWindowHost} from '../sdk/transport'
import {prepareDisplay,download} from '../renderer/capture'
import type {Frame,Model,Hardware} from '../sdk'
import {type Panel,useStream,useActions} from './debug'
import {t,format} from './i18n'

const p=defineProps<Panel & {frame:Frame,model:Model,id:string}>()
const hw=shallowRef<Hardware>()
const {act,error}=useActions()
const irq=ref(5),scale=ref(3),color=ref('#d6e3d6')
const canvas=ref<HTMLCanvasElement>(),draw=shallowRef<Awaited<ReturnType<typeof prepareDisplay>>>()
const recording=ref(false),count=ref(0)
const stopping=ref(false)
let recorder:MediaRecorder|undefined,frameTimer=0,stopTimer=0,encoded=0
const mirror=shallowRef<HTMLCanvasElement>()
function set(key:string,value:number){
  void act(()=>p.client.tool('configure',key,value))
}
function setScale(e:Event){
  const input=e.target as HTMLInputElement
  scale.value=Math.min(12,Math.max(1,Math.round(+input.value)))
  input.value=String(scale.value)
}
type SliderKey='cps'|'threshold'|'brightness'|'buffer'
// The thumb and its label follow local input immediately, including touch,
// but only a completed edit sends a command to the emulator. Keep the draft
// through older stream samples and the asynchronous configure acknowledgement.
const sliderDraft=shallowRef<Partial<Record<SliderKey,number>>>({})
const sliderVersion={cps:0,threshold:0,brightness:0,buffer:0}
const hardwareEpoch=ref(0)
let streamEpoch=0
const acknowledged=new Map<SliderKey,number>()
// Native directed replies have priority over coalesced stream snapshots,
// so a queued pre-edit snapshot can follow an ACK. Resubscribe once per
// completed edit to get a fresh generation, never clear a newer drag.
useStream(p.client,'hardware',5,()=>{
  streamEpoch=hardwareEpoch.value
  return p.visible?[]:undefined
},data=>{
  if(streamEpoch!==hardwareEpoch.value)return
  hw.value=data
  for(const [key,generation] of acknowledged){
    if(sliderVersion[key]===generation)clearSlider(key)
    acknowledged.delete(key)
  }
},error)
function clearSlider(key:SliderKey){
  const draft={...sliderDraft.value}
  delete draft[key]
  sliderDraft.value=draft
}
function sliderInput(key:SliderKey,e:Event){
  ++sliderVersion[key]
  sliderDraft.value={...sliderDraft.value,[key]:(e.target as HTMLInputElement).valueAsNumber}
}
function sliderCancel(key:SliderKey){
  ++sliderVersion[key]
  clearSlider(key)
}
async function sliderCommit(key:SliderKey,e:Event){
  const generation=++sliderVersion[key]
  const value=(e.target as HTMLInputElement).valueAsNumber
  sliderDraft.value={...sliderDraft.value,[key]:value}
  let accepted=false
  await act(async()=>{
    await p.client.tool('configure',key,value)
    if(sliderVersion[key]!==generation)return
    accepted=true
    acknowledged.set(key,generation)
    hardwareEpoch.value++
  })
  if(!accepted&&sliderVersion[key]===generation)clearSlider(key)
}
const shownCps=()=>sliderDraft.value.cps===undefined?hw.value!.cps:2**sliderDraft.value.cps
async function reload(){
  error.value=''
  try{await p.client.tool('reload')}catch{error.value='Web.ReloadFailed'}
}
prepareDisplay(p.model,p.id).then(fn=>draw.value=fn).catch(()=>error.value='Web.CaptureFailed')
watchEffect(()=>{
  const c=canvas.value,other=mirror.value
  if(!draw.value || !c || (!p.visible && !other && !recording.value))return
  draw.value(c,p.frame,scale.value,color.value)
  if(other){
    if(!other.ownerDocument.defaultView || other.ownerDocument.defaultView.closed){mirror.value=undefined;return}
    if(other.width!==c.width)other.width=c.width
    if(other.height!==c.height)other.height=c.height
    other.getContext('2d')!.drawImage(c,0,0)
  }
},{flush:'post'})
function popout(){
  const c=canvas.value!
  const win=mirror.value?.ownerDocument.defaultView
  if(win && !win.closed){activatePopup(win);return}
  const w=window.open('','_blank','popup,width='+Math.max(c.width,320)+',height='+Math.max(c.height,140))
  if(!w){error.value='Web.CaptureFailed';return}
  w.document.title=p.model.name+' · LCD'
  w.document.body.style.cssText='margin:0;background:black;overflow:hidden'
  const screen=w.document.createElement('canvas')
  screen.style.cssText='width:100vw;height:100vh;object-fit:contain;image-rendering:pixelated'
  w.document.body.append(screen)
  w.addEventListener('pagehide',()=>{mirror.value=undefined},{once:true})
  mirror.value=screen
}
function screenshot(){
  canvas.value!.toBlob(blob=>{
    if(blob)void download(blob,p.model.name+'-'+Date.now()+'.png').catch(()=>error.value='Web.CaptureFailed')
    else error.value='Web.CaptureFailed'
  })
}
function record(){
  if(recorder){
    if(stopping.value||recorder.state==='inactive')return
    stopping.value=true
    // A cold encoder may still have no output. Repeat the last submitted frame
    // until the first media chunk arrives, with a bound for a stalled encoder.
    if(encoded>1)recorder.stop()
    else stopTimer=window.setTimeout(()=>{if(recorder?.state==='recording')recorder.stop()},2500)
    return
  }
  let stream:MediaStream|undefined
  try{
    const c=canvas.value!
    const manual=typeof CanvasCaptureMediaStreamTrack!=='undefined' && 'requestFrame' in CanvasCaptureMediaStreamTrack.prototype
    const buffer=document.createElement('canvas')
    buffer.width=c.width
    buffer.height=c.height
    const ctx=buffer.getContext('2d')!
    ctx.drawImage(c,0,0)
    stream=buffer.captureStream(manual?0:30)
    const track=stream.getVideoTracks()[0] as CanvasCaptureMediaStreamTrack
    const r=recorder=new MediaRecorder(stream)
    const parts:Blob[]=[]
    encoded=0
    r.ondataavailable=e=>{
      if(!e.data.size)return
      parts.push(e.data)
      encoded+=e.data.size
      if(stopping.value&&encoded>1&&r.state==='recording')r.stop()
    }
    r.onerror=()=>error.value='Web.CaptureFailed'
    r.onstop=()=>{
      clearInterval(frameTimer)
      clearTimeout(stopTimer)
      stopping.value=false
      stream?.getTracks().forEach(track=>track.stop())
      recording.value=false
      recorder=undefined
      if(encoded>1)void download(new Blob(parts,{type:r.mimeType}),p.model.name+'-'+Date.now()+(r.mimeType.includes('mp4')?'.mp4':'.webm')).catch(()=>error.value='Web.CaptureFailed')
      else error.value='Web.CaptureFailed'
    }
    r.start(250)
    recording.value=true
    count.value=0
    // Continue to submit the still LCD when the native frame is unchanged.
    frameTimer=window.setInterval(()=>{
      if(r.state!=='recording')return
      ctx.drawImage(stopping.value?buffer:c,0,0)
      if(manual)track.requestFrame()
      if(!stopping.value)count.value++
    },1000/30)
  }catch{
    stream?.getTracks().forEach(track=>track.stop())
    recorder=undefined
    error.value='Web.CaptureFailed'
  }
}
function close(){
  clearTimeout(stopTimer)
  if(recorder?.state==='recording')recorder.stop()
  mirror.value?.ownerDocument.defaultView?.close()
}
window.addEventListener('pagehide',close)
onBeforeUnmount(()=>{close();window.removeEventListener('pagehide',close)})
</script>
<template>
<section class="tools" id="panel-hardware" aria-labelledby="tab-hardware" role="tabpanel">
  <div class="bar">
    <button :disabled="!draw" @click="screenshot">{{t('ScreenshotBtn')}}</button>
    <button v-if="!singleWindowHost()" :disabled="!draw" @click="popout">{{t('PopUpScreenBtn')}}</button>
    <button :disabled="!draw||stopping" @click="record">{{t(recording?'RecordStopBtn':'RecordStartBtn')}}</button>
    <span v-if="recording">{{format('RecordStatus',count)}}</span>
  </div>
  <div class="bar">
    <label>{{t('HwController.CaptureScale')}} <input v-memo="[scale,recording]" type="number" min="1" max="12" :disabled="recording" :value="scale" @change="setScale"></label>
    <label>{{t('HwController.CaptureBackground')}} <input type="color" v-model="color"></label>
  </div>
  <canvas ref="canvas" v-show="draw"/>
  <p v-if="error" role="alert">{{t(error)}}</p>
  <template v-if="hw">
    <div class="sliders sub" v-memo="[hw,sliderDraft]">
      <label>{{t('HwController.CPS')}}<input type="range" min="1" max="28" :value="sliderDraft.cps??Math.log2(hw.cps)" @input="sliderInput('cps',$event)" @change="sliderCommit('cps',$event)" @pointercancel="sliderCancel('cps')">
        <output :title="shownCps()+' CPS'">{{hw.reference?(shownCps()/1e6).toFixed(3)+'×':(shownCps()/1048576).toFixed(6)+' MHz'}}</output>
      </label>
      <template v-if="hw.threshold!==undefined">
        <label>{{t('HwController.Value1')}}<input type="range" min="0" max="63" :value="sliderDraft.threshold??hw.threshold" @input="sliderInput('threshold',$event)" @change="sliderCommit('threshold',$event)" @pointercancel="sliderCancel('threshold')"><output>{{sliderDraft.threshold??hw.threshold}}</output></label>
        <label>{{t('HwController.Value2')}}<input type="range" min="100" max="800" :value="sliderDraft.brightness??Math.round(hw.brightness!*100)" @input="sliderInput('brightness',$event)" @change="sliderCommit('brightness',$event)" @pointercancel="sliderCancel('brightness')"><output>{{(sliderDraft.brightness===undefined?hw.brightness!:sliderDraft.brightness/100).toFixed(2)}}</output></label>
        <label>{{t('HwController.ScreenBufferSelect')}}<input type="range" min="0" max="2" :value="sliderDraft.buffer??hw.buffer" @input="sliderInput('buffer',$event)" @change="sliderCommit('buffer',$event)" @pointercancel="sliderCancel('buffer')"><output>{{sliderDraft.buffer??hw.buffer}}</output></label>
      </template>
    </div>
    <div v-if="hw.pd!==undefined" class="bar sub">PD
      <label v-for="n in 8" :key="n">{{8-n}}<input type="checkbox" :checked="!!(hw.pd & (1<<(8-n)))" @change="set('pd',hw.pd!^(1<<(8-n)))"></label>
    </div>
    <div class="bar sub">
      <template v-if="hw.pd!==undefined">
        <label>IRQ<input type="number" min="5" max="63" v-model.number="irq"></label>
        <button :disabled="!Number.isInteger(irq)||irq<5||irq>63" @click="set('irq',irq)">{{t('HwController.Interrupt')}}</button>
      </template>
      <button @click="reload">{{t('HwController.HotReload')}}</button>
    </div>
    <div class="bar">
      <label v-if="hw.factory_test!==undefined">
        <input type="checkbox" :checked="hw.factory_test" @change="set('factory_test',Number(($event.target as HTMLInputElement).checked))">
        {{t('HwController.FactoryTest')}}
      </label>
    </div>
  </template>
</section>
</template>
<style scoped>
canvas {max-width:100%;max-height:32vh;object-fit:contain;image-rendering:pixelated;display:block}
.sliders {display:grid;gap:8px;margin-bottom:8px}

.tools input[type=color] {width:3em;padding:0}
</style>
