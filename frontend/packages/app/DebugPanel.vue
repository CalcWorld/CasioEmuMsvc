<script setup lang="ts">
import { computed, onBeforeUnmount, onMounted, ref } from 'vue'
import { fitPanel } from './windows'
import { t } from './i18n'

const props = defineProps<{standalone:boolean}>()
defineEmits<{close:[]}>()
const floating = ref(!props.standalone && new URLSearchParams(location.search).get('debug')!=='docked')
const folded = ref(false)
const rect = ref(fitPanel({left:innerWidth-376,top:12,width:364,height:530},innerWidth,innerHeight,false))
const style = computed(()=>{
  if (!floating.value) return
  const {left,top,width,height} = rect.value
  return {left:left+'px',top:top+'px',width:width+'px',height:folded.value?'40px':height+'px'}
})
function fit() {
  rect.value = fitPanel(rect.value,innerWidth,innerHeight,folded.value)
}
function fold() {
  folded.value = !folded.value
  fit()
}
let drag: {id:number,x:number,y:number,start:typeof rect.value,resize:boolean} | undefined
function begin(e:PointerEvent,resize=false) {
  if (!floating.value || e.button!==0 || drag) return
  const handle = e.currentTarget as HTMLElement
  handle.setPointerCapture(e.pointerId)
  drag = {id:e.pointerId,x:e.clientX,y:e.clientY,start:rect.value,resize}
}
function move(e:PointerEvent) {
  if (!drag || drag.id!==e.pointerId) return
  const {start,x,y,resize} = drag
  const dx=e.clientX-x, dy=e.clientY-y
  const next = resize
    ? {...start,width:Math.min(innerWidth-start.left,start.width+dx),height:Math.min(innerHeight-start.top,start.height+dy)}
    : {...start,left:start.left+dx,top:start.top+dy}
  rect.value = fitPanel(next,innerWidth,innerHeight,folded.value)
}
function end(e:PointerEvent) {
  if (drag?.id===e.pointerId) drag=undefined
}
onMounted(()=>window.addEventListener('resize',fit))
onBeforeUnmount(()=>window.removeEventListener('resize',fit))
</script>

<template>
  <aside class="debug" @contextmenu.stop :class="{floating,standalone}" :style="style" :aria-label="t('Web.Debugger')"
    @pointermove="move" @lostpointercapture="end" @pointerup="end" @pointercancel="end">
    <div v-if="!standalone" class="debug-bar">
      <strong @pointerdown="begin($event)">{{ t('Web.Debugger') }}</strong>
      <button v-if="floating" :aria-expanded="!folded" @click="fold">{{ t(folded?'Web.Expand':'Web.Collapse') }}</button>
      <button @click="floating=!floating; folded=false; fit()">{{ t(floating?'Web.Dock':'Web.Float') }}</button>
      <button :aria-label="t('Web.ClosePanel')" @click="$emit('close')">×</button>
    </div>
    <div v-if="!folded" class="debug-body"><slot/></div>
    <div v-if="floating && !folded" class="grip" :title="t('Web.Resize')" @pointerdown="begin($event,true)"></div>
  </aside>
</template>
