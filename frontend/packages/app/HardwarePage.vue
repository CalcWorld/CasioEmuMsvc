<script setup lang="ts">
import {computed,inject,onBeforeUnmount,ref,shallowRef,watchEffect} from 'vue'
import {activatePopup} from './host'
import {singleWindowHost} from '../sdk/transport'
import {captureKey} from './useCapture'
import type {Frame,Model,Hardware} from '../sdk'
import {type Panel,useStream,useActions} from './debug'
import {t,format} from './i18n'

const p=defineProps<Panel & {frame:Frame,model:Model,id:string}>()
const hw=shallowRef<Hardware>()
const {act,error}=useActions()
const limits=computed(()=>p.caps.limits),nxLimits=computed(()=>limits.value.nx)
const irq=ref(nxLimits.value?.irq[0]??0)
const pdBits=computed(()=>Math.ceil(Math.log2((nxLimits.value?.pd[1]??0)+1)))
const canvas=ref<HTMLCanvasElement>()
const {scale,color,draw,recording,count,stopping,prepare,capture}=inject(captureKey)!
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
void prepare()
watchEffect(()=>{
  const c=canvas.value,other=mirror.value
  if(!draw.value || !c || (!p.visible && !other))return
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
function close(){
  mirror.value?.ownerDocument.defaultView?.close()
}
window.addEventListener('pagehide',close)
onBeforeUnmount(()=>{close();window.removeEventListener('pagehide',close)})
</script>
<template>
<section class="tools" id="panel-hardware" aria-labelledby="tab-hardware" role="tabpanel">
  <div class="bar">
    <button :disabled="!draw" title="F12" @click="capture(false)">{{t('ScreenshotBtn')}}</button>
    <button v-if="!singleWindowHost()" :disabled="!draw" @click="popout">{{t('PopUpScreenBtn')}}</button>
    <button :disabled="!draw||stopping" title="Ctrl+F12" @click="capture(true)">{{t(recording?'RecordStopBtn':'RecordStartBtn')}}</button>
    <span v-if="recording">{{format('RecordStatus',count)}}</span>
  </div>
  <div class="bar">
    <label>{{t('HwController.CaptureScale')}} <input v-memo="[scale,recording]" type="number" min="1" max="12" :disabled="recording" :value="scale" @change="setScale"></label>
    <label>{{t('HwController.CaptureBackground')}} <input type="color" v-model="color"></label>
  </div>
  <canvas ref="canvas" v-show="draw"/>
  <p v-if="error" role="alert">{{t(error)}}</p>
  <template v-if="hw">
    <div class="sliders sub" v-memo="[hw,sliderDraft,limits]">
      <label>{{t('HwController.CPS')}}<input type="range" :min="limits.clockExponent[0]" :max="limits.clockExponent[1]" :value="sliderDraft.cps??Math.log2(hw.cps)" @input="sliderInput('cps',$event)" @change="sliderCommit('cps',$event)" @pointercancel="sliderCancel('cps')">
        <output :title="shownCps()+' CPS'">{{hw.reference?(shownCps()/1e6).toFixed(3)+'×':(shownCps()/1048576).toFixed(6)+' MHz'}}</output>
      </label>
      <template v-if="nxLimits&&hw.threshold!==undefined">
        <label>{{t('HwController.Value1')}}<input type="range" :min="nxLimits.threshold[0]" :max="nxLimits.threshold[1]" :value="sliderDraft.threshold??hw.threshold" @input="sliderInput('threshold',$event)" @change="sliderCommit('threshold',$event)" @pointercancel="sliderCancel('threshold')"><output>{{sliderDraft.threshold??hw.threshold}}</output></label>
        <label>{{t('HwController.Value2')}}<input type="range" :min="nxLimits.brightness[0]*nxLimits.brightnessScale" :max="nxLimits.brightness[1]*nxLimits.brightnessScale" :value="sliderDraft.brightness??Math.round(hw.brightness!*nxLimits.brightnessScale)" @input="sliderInput('brightness',$event)" @change="sliderCommit('brightness',$event)" @pointercancel="sliderCancel('brightness')"><output>{{(sliderDraft.brightness===undefined?hw.brightness!:sliderDraft.brightness/nxLimits.brightnessScale).toFixed(2)}}</output></label>
        <label>{{t('HwController.ScreenBufferSelect')}}<input type="range" :min="nxLimits.buffer[0]" :max="nxLimits.buffer[1]" :value="sliderDraft.buffer??hw.buffer" @input="sliderInput('buffer',$event)" @change="sliderCommit('buffer',$event)" @pointercancel="sliderCancel('buffer')"><output>{{sliderDraft.buffer??hw.buffer}}</output></label>
      </template>
    </div>
    <div v-if="nxLimits&&hw.pd!==undefined" class="bar sub">PD
      <label v-for="n in pdBits" :key="n">{{pdBits-n}}<input type="checkbox" :checked="!!(hw.pd & (1<<(pdBits-n)))" @change="set('pd',hw.pd!^(1<<(pdBits-n)))"></label>
    </div>
    <div class="bar sub">
      <template v-if="nxLimits&&hw.pd!==undefined">
        <label>IRQ<input type="number" :min="nxLimits.irq[0]" :max="nxLimits.irq[1]" v-model.number="irq"></label>
        <button :disabled="!Number.isInteger(irq)||irq<nxLimits.irq[0]||irq>nxLimits.irq[1]" @click="set('irq',irq)">{{t('HwController.Interrupt')}}</button>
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
