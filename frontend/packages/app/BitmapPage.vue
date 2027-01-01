<script setup lang="ts">
import {computed,ref,watch,watchEffect,shallowRef} from 'vue'
import {address,hex,useStream,type Jump,type Panel} from './debug'
import VirtualRows from './VirtualRows.vue'
import {t} from './i18n'

const p=defineProps<Panel & {jump?:Jump}>()
const limits=computed(()=>p.caps.limits.bitmap!)
const width=ref(16),scale=ref(10),first=ref(0),phase=ref(0),capacity=ref(1)
const canvas=ref<HTMLCanvasElement>(),error=ref('')
const top=computed(()=>first.value*width.value+phase.value)
const at=computed(()=>top.value>>>3)
const offset=computed(()=>top.value&7)
const rows=computed(()=>Math.min(capacity.value,4096,Math.floor((limits.value.maxBytes*8-offset.value)/width.value)))
const total=computed(()=>Math.ceil(((limits.value.addressMask+1)*8-phase.value)/width.value)+capacity.value-1)
const ruler=computed(()=>scale.value>3?20:0)
function seek(bit:number){
  first.value=Math.floor(bit/width.value)
  phase.value=bit%width.value
}
watch(()=>p.jump,j=>{if(j?.space==='bitmap')seek(j.address*8)},{immediate:true})
const draft=ref<Record<string,string>>({})
function edit(e:Event,key:string){
  draft.value[key]=(e.target as HTMLInputElement).value
}
function setAddress(e:Event,decimal=false){
  const el=e.target as HTMLInputElement
  const key=decimal?'dec':'hex'
  if(!(key in draft.value))return
  delete draft.value[key]
  try{
    const n=decimal?Number(el.value):address(el.value,limits.value.addressMask)
    if(!el.value || !Number.isInteger(n) || n<0 || n>limits.value.addressMask)throw Error()
    seek(n*8+offset.value)
    error.value=''
  }catch{error.value='Web.Invalid'}
  el.value=decimal?String(at.value):hex(at.value,5)
}
function adjust(e:Event,key:string){
  const el=e.target as HTMLInputElement
  delete draft.value[key]
  const n=Math.max(+el.min,Math.min(+el.max,Math.round(+el.value)))
  el.value=String(n)
  if(key==='Width'){
    const bit=top.value
    width.value=n
    seek(bit)
  }else if(key==='PixelSize')scale.value=n
  else seek(at.value*8+n)
}
const options=computed(()=>({Width:width.value,PixelSize:scale.value,BitOffset:offset.value}))
const bytes=shallowRef<Uint8Array>()
const length=computed(()=>Math.ceil((offset.value+width.value*rows.value)/8))
useStream(p.client,'bitmap',30,()=>p.visible?[at.value,length.value]:undefined,data=>bytes.value=data,error)
watchEffect(()=>{
  const c=canvas.value,b=bytes.value
  if(!c||!b||!p.visible)return
  const w=width.value,h=rows.value
  if(c.width!==w)c.width=w
  if(c.height!==h)c.height=h
  const ctx=c.getContext('2d')!
  const image=ctx.createImageData(w,h)
  const pixels=new Uint32Array(image.data.buffer)
  for(let i=0,bit=offset.value;i<pixels.length;i++,bit++)
    pixels[i]=b[bit>>3]&(128>>(bit&7))?0xffffffff:0xff262626
  ctx.putImageData(image,0,0)
},{flush:'post'})
</script>
<template>
<section class="tools analysis-view" role="tabpanel" id="panel-bitmap" aria-labelledby="tab-bitmap">
  <div class="bar" @keydown.enter.prevent="($event.target as HTMLInputElement).blur()">
    <label>{{t('BitmapViewer.Address')}}<input size="6" :value="draft.hex??hex(at,5)" @input="edit($event,'hex')" @blur="setAddress($event)"></label>
    <label>{{t('BitmapViewer.Address_2')}}<input type="number" min="0" :max="limits.addressMask" :value="draft.dec??at" @input="edit($event,'dec')" @blur="setAddress($event,true)"></label>
  </div>
  <div class="bar sliders">
    <label v-for="(val,key) in options" :key="key">{{t('BitmapViewer.'+key)}}
      <input type="range" :min="key==='BitOffset'?0:1" :max="key==='BitOffset'?7:256" :value="val" @input="adjust($event,key)">
      <input type="number" :min="key==='BitOffset'?0:1" :max="key==='BitOffset'?7:256" :value="draft[key]??val" @input="edit($event,key)" @blur="adjust($event,key)" @keydown.enter.prevent="($event.target as HTMLInputElement).blur()">
    </label>
  </div>
  <p v-if="error" role="alert">{{t(error)}}</p>
  <VirtualRows v-model:first="first" :total="total" :row-height="scale" :inset="ruler" @capacity="capacity=$event">
    <template #surface>
      <canvas ref="canvas" :style="{width:width*scale+'px',height:rows*scale+'px',marginTop:ruler+'px'}"/>
      <template v-if="ruler">
        <span v-for="n in Math.ceil(width/8)" :key="'x'+n" :style="{left:(n-1)*8*scale+'px',top:0}">{{hex((n-1)*8)}}</span>
        <span v-for="n in Math.ceil(rows/8)" :key="'y'+n" :style="{left:width*scale+4+'px',top:ruler+(n-1)*8*scale+'px'}">{{hex((at+(n-1)*width)&limits.addressMask,6)}}</span>
      </template>
    </template>
  </VirtualRows>
</section>
</template>
<style scoped>
canvas {image-rendering:pixelated;display:block;max-width:none}
span {position:absolute;color:var(--muted);font:12px/18px monospace}
.tools .sliders label {display:grid;grid-template-columns:minmax(0,max-content) minmax(60px,1fr) 5em;flex:1 1 260px;min-width:0}
.tools .sliders label input[type=range] {width:100%;max-width:none;min-width:0;margin:0}
.tools .bar label input[type=number] {width:9em}
.tools .bar label input[type=range]+input {width:5em}
</style>
