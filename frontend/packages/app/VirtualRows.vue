<script setup lang="ts">
import {computed,onMounted,onBeforeUnmount,ref,watch} from 'vue'

const p=withDefaults(defineProps<{total:number,rowHeight?:number}>(),{rowHeight:24})
const first=defineModel<number>('first',{required:true})
const emit=defineEmits<{capacity:[number],beforeMove:[]}>()
const root=ref<HTMLElement>(),rail=ref<HTMLElement>(),viewport=ref<HTMLElement>()
const height=ref(0),fraction=ref(0)
const capacity=computed(()=>Math.max(1,Math.floor(height.value/p.rowHeight)))
const max=computed(()=>Math.max(0,p.total*p.rowHeight-height.value))
const offset=computed(()=>first.value*p.rowHeight+fraction.value)
const thumb=computed(()=>Math.min(height.value,Math.max(24,height.value**2/(p.total*p.rowHeight||1))))
const travel=computed(()=>height.value-thumb.value)
const y=computed(()=>max.value?travel.value*offset.value/max.value:0)
const slots=computed(()=>Math.min(p.total,Math.ceil(height.value/p.rowHeight)+1))
function seek(px:number){
  const pos=Math.min(max.value,Math.max(0,px))
  const row=Math.floor(pos/p.rowHeight)
  if(row!==first.value)emit('beforeMove')
  first.value=row
  fraction.value=pos%p.rowHeight
}
function reveal(row:number,align=false){
  const pos=row*p.rowHeight
  if(align || pos<offset.value)seek(pos)
  else if(pos+p.rowHeight>offset.value+height.value)seek(pos+p.rowHeight-height.value)
}
defineExpose({reveal,root})
const observer=new ResizeObserver(([entry])=>{
  if(entry.contentRect.height>0)height.value=entry.contentRect.height
})
onMounted(()=>observer.observe(root.value!))
onBeforeUnmount(()=>observer.disconnect())
watch(capacity,n=>emit('capacity',n))
watch([height,()=>p.total],()=>{if(height.value)seek(offset.value)})
function key(e:KeyboardEvent){
  if(e.target instanceof HTMLInputElement || e.defaultPrevented)return
  const h=p.rowHeight
  const positions:Record<string,number>={Home:0,End:max.value,ArrowUp:offset.value-h,ArrowDown:offset.value+h,
    PageUp:offset.value-capacity.value*h,PageDown:offset.value+capacity.value*h}
  if(e.key in positions){e.preventDefault();seek(positions[e.key])}
}
function wheel(e:WheelEvent){
  if(e.ctrlKey)return
  const dx=e.shiftKey?e.deltaY:e.deltaX
  if(dx)viewport.value!.scrollLeft+=dx
  if(!e.shiftKey&&e.deltaY)seek(offset.value+e.deltaY*(e.deltaMode===1?p.rowHeight:e.deltaMode===2?height.value:1))
  e.preventDefault()
}
let drag:{id:number,origin:number,start:number}|undefined
function begin(e:PointerEvent){
  if(e.button!==0)return
  e.preventDefault()
  const el=rail.value!
  el.setPointerCapture(e.pointerId)
  if(e.target===el)seek((e.clientY-el.getBoundingClientRect().top-thumb.value/2)*max.value/travel.value)
  drag={id:e.pointerId,origin:e.clientY,start:offset.value}
}
function slide(e:PointerEvent){
  if(drag?.id===e.pointerId && travel.value)seek(drag.start+(e.clientY-drag.origin)*max.value/travel.value)
}
let touch:{x:number,y:number,top:number,left:number}|undefined
function startTouch(e:TouchEvent){
  const t=e.touches[0]
  touch=e.touches.length===1?{x:t.clientX,y:t.clientY,top:offset.value,left:viewport.value!.scrollLeft}:undefined
}
function pan(e:TouchEvent){
  if(!touch || e.touches.length!==1)return
  const t=e.touches[0]
  if(e.cancelable)e.preventDefault()
  viewport.value!.scrollLeft=touch.left+touch.x-t.clientX
  seek(touch.top+touch.y-t.clientY)
}
</script>
<template>
  <div ref="root" class="listing virtual" tabindex="0" @keydown="key" @wheel="wheel">
    <div class="virtual-window" ref="viewport" @touchstart.passive="startTouch" @touchmove="pan">
      <div class="virtual-rows" :style="{transform:'translateY('+-fraction+'px)'}">
        <div v-for="n in slots" :key="n" :style="{height:rowHeight+'px'}">
          <slot v-if="first+n<=total" :row="first+n-1"/>
        </div>
      </div>
    </div>
    <div v-show="max>0" ref="rail" class="virtual-rail" role="scrollbar" aria-orientation="vertical"
      :aria-valuemin="0" :aria-valuemax="max" :aria-valuenow="offset" @pointerdown="begin" @pointermove="slide"
      @lostpointercapture="drag=undefined" @pointerup="drag=undefined" @pointercancel="drag=undefined">
      <div :style="{height:thumb+'px',transform:'translateY('+y+'px)'}"></div>
    </div>
  </div>
</template>
<style scoped>
.tools .listing.virtual {position:relative;overflow:hidden;flex:1 1 0;min-height:72px;overscroll-behavior:contain}
.virtual-window {position:absolute;inset:0 14px 0 0;overflow-x:auto;overflow-y:hidden;scrollbar-width:none;touch-action:none}
.virtual-window::-webkit-scrollbar {display:none}
.virtual-rows {width:max-content;min-width:100%}
.virtual-rail {position:absolute;inset:0 0 0 auto;width:14px;touch-action:none;background:#eef4f2;cursor:pointer}
.virtual-rail div {margin:0 2px;border-radius:8px;background:#9ab8b0;cursor:grab}
.virtual-rail:hover div,.virtual-rail:active div {background:#538c80}
.virtual-rail:active div {cursor:grabbing}
</style>
