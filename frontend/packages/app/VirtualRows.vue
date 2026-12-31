<script setup lang="ts">
import {computed,onMounted,onBeforeUnmount,ref,watch} from 'vue'

const p=withDefaults(defineProps<{total:number,rowHeight?:number,inset?:number,rowHeightFor?:(row:number)=>number,editingRow?:number}>(),{rowHeight:24,inset:0})
const first=defineModel<number>('first',{required:true})
const emit=defineEmits<{capacity:[number],beforeMove:[]}>()
const root=ref<HTMLElement>(),rail=ref<HTMLElement>(),viewport=ref<HTMLElement>()
const height=ref(0)
const capacity=computed(()=>Math.max(1,Math.floor((height.value-p.inset)/p.rowHeight)))
// A disassembly instruction may have a separate label line. Keep virtual
// offsets in instruction indices (the API's paging unit), and fit only the
// currently known row groups. Other tables retain their fixed physical slots.
const rowSize=(row:number)=>p.rowHeightFor?.(row)??p.rowHeight
function fit(from:number,direction:number){
  let used=0,count=0
  const available=height.value-p.inset
  for(let i=from;i>=0&&i<p.total&&count<capacity.value;i+=direction){
    const size=rowSize(i)
    if(count&&used+size>available)break
    used+=size;count++
  }
  return count
}
const slots=computed(()=>p.rowHeightFor?fit(first.value,1):Math.min(p.total,capacity.value))
const max=computed(()=>Math.max(0,p.total-(p.rowHeightFor?fit(p.total-1,-1):capacity.value)))
const thumb=computed(()=>Math.min(height.value,Math.max(24,height.value*capacity.value/(p.total||1))))
const travel=computed(()=>height.value-thumb.value)
const y=computed(()=>max.value?travel.value*first.value/max.value:0)

// Slot indices are physical rows. Only the data offset changes during scrolling.
function seek(index:number,notify=true){
  const row=Math.min(max.value,Math.max(0,Math.round(index)))
  if(row===first.value)return
  if(notify)emit('beforeMove')
  first.value=row
}
function reveal(row:number,align=false,anchor=first.value){
  // Compute the final viewport in one seek. A v-model write is not visible
  // through the child's props until Vue updates it on the next tick.
  const from=Math.min(max.value,Math.max(0,anchor))
  if(align || row<from)seek(row)
  else if(row>=from+(p.rowHeightFor?fit(from,1):capacity.value))
    seek(row-(p.rowHeightFor?fit(row,-1):capacity.value)+1)
  else seek(from)
}
defineExpose({reveal,root})
const observer=new ResizeObserver(([entry])=>{
  if(entry.contentRect.height>0)height.value=entry.contentRect.height
})
// A native horizontal bar takes space inside the viewport on desktop.
// Observe its content box, not the outer listing, so rows and rail fit it.
onMounted(()=>observer.observe(viewport.value!))
onBeforeUnmount(()=>observer.disconnect())
// Resize can hide the active editor when the keyboard opens. Shift the
// viewport and overlapping physical slots together to keep its byte visible.
// Ordinary scrolling still recycles the same physical slots.
const slotOffset=ref(0)
watch(capacity,n=>{
  const row=p.editingRow
  if(row!==undefined){
    const next=Math.max(0,Math.min(max.value,Math.max(first.value,row-n+1)))
    slotOffset.value+=next-first.value
    first.value=next
  }
  emit('capacity',n)
})
watch(max,(value,old)=>{
  // A new page can reveal labels near the end, changing how many
  // instructions actually fit there. Preserve an explicit seek to End.
  if(height.value)seek(p.rowHeightFor&&old>0&&first.value===old?value:first.value,p.editingRow===undefined)
})
function key(e:KeyboardEvent){
  if(e.target instanceof HTMLInputElement || e.defaultPrevented)return
  const row=first.value
  const positions:Record<string,number>={Home:0,End:max.value,ArrowUp:row-1,ArrowDown:row+1,
    PageUp:row-(p.rowHeightFor?Math.max(1,fit(row-1,-1)):capacity.value),PageDown:row+slots.value}
  if(e.key in positions){e.preventDefault();seek(positions[e.key])}
}
// High-resolution wheels can deliver many sub-row deltas per gesture.
let remainder=0,lastWheel=-Infinity,lastDelta=0
function wheel(e:WheelEvent){
  if(e.ctrlKey)return
  if(e.shiftKey || Math.abs(e.deltaX)>Math.abs(e.deltaY)){
    viewport.value!.scrollLeft+=(e.deltaX||e.deltaY)/scale()
  }else if(e.deltaY){
    const pixels=e.deltaMode===1?e.deltaY*p.rowHeight:e.deltaMode===2?e.deltaY*capacity.value*p.rowHeight:e.deltaY/scale()
    if(e.timeStamp-lastWheel>250 || pixels*lastDelta<0)remainder=0
    lastWheel=e.timeStamp
    lastDelta=pixels
    const sum=pixels+remainder
    const steps=Math.sign(sum)*Math.round(Math.abs(sum)/p.rowHeight)
    if(steps)seek(first.value+steps)
    remainder=(pixels<0&&first.value===0)||(pixels>0&&first.value===max.value)?0:sum-steps*p.rowHeight
  }
  e.preventDefault()
}
// Pointer coordinates are viewport pixels, virtual rows use local CSS pixels.
function scale(){
  const el=root.value
  return el?.offsetHeight?el.getBoundingClientRect().height/el.offsetHeight:1
}
let drag:{id:number,origin:number,start:number}|undefined
function begin(e:PointerEvent){
  if(e.button!==0)return
  e.preventDefault()
  const el=rail.value!
  el.setPointerCapture(e.pointerId)
  if(e.target===el)seek(((e.clientY-el.getBoundingClientRect().top)/scale()-thumb.value/2)*max.value/travel.value)
  drag={id:e.pointerId,origin:e.clientY,start:first.value}
}
function slide(e:PointerEvent){
  if(drag?.id===e.pointerId && travel.value)seek(drag.start+(e.clientY-drag.origin)/scale()*max.value/travel.value)
}
let touch:{x:number,y:number,top:number,left:number}|undefined
function startTouch(e:TouchEvent){
  const t=e.touches[0]
  touch=e.touches.length===1?{x:t.clientX,y:t.clientY,top:first.value,left:viewport.value!.scrollLeft}:undefined
}
function pan(e:TouchEvent){
  if(!touch || e.touches.length!==1)return
  const t=e.touches[0]
  if(e.cancelable)e.preventDefault()
  viewport.value!.scrollLeft=touch.left+(touch.x-t.clientX)/scale()
  seek(touch.top+(touch.y-t.clientY)/scale()/p.rowHeight)
}
</script>
<template>
  <div ref="root" class="listing virtual" tabindex="0" @keydown="key" @wheel="wheel">
    <div class="virtual-window" ref="viewport" @touchstart.passive="startTouch" @touchmove="pan">
      <slot v-if="$slots.surface" name="surface" :count="capacity"/>
      <div v-else class="virtual-rows">
        <div v-for="n in slots" :key="n+slotOffset" :style="{height:rowSize(first+n-1)+'px'}">
          <slot v-if="first+n<=total" :row="first+n-1"/>
        </div>
      </div>
      <slot name="overlay"/>
    </div>
    <div v-show="max>0" ref="rail" class="virtual-rail" role="scrollbar" aria-orientation="vertical"
      :style="{height:height+'px'}" :aria-valuemin="0" :aria-valuemax="max" :aria-valuenow="first" @pointerdown="begin" @pointermove="slide"
      @lostpointercapture="drag=undefined" @pointerup="drag=undefined" @pointercancel="drag=undefined">
      <div :style="{height:thumb+'px',transform:'translateY('+y+'px)'}"></div>
    </div>
  </div>
</template>
<style scoped>
.tools .listing.virtual {position:relative;overflow:hidden;flex:1 1 0;min-height:72px;overscroll-behavior:contain}
.virtual-window {position:absolute;inset:0 14px 0 0;overflow-x:auto;overflow-y:hidden;touch-action:none}
.listing:not(.hex-view) .virtual-window {scrollbar-width:none}
.listing:not(.hex-view) .virtual-window::-webkit-scrollbar {display:none}
.virtual-rows {width:max-content;min-width:100%}
.virtual-rail {position:absolute;inset:0 0 auto auto;width:14px;touch-action:none;background:var(--subtle);cursor:pointer}
.virtual-rail div {margin:0 2px;border-radius:8px;background:var(--rail);cursor:grab}
.virtual-rail:hover div,.virtual-rail:active div {background:var(--rail-hover)}
.virtual-rail:active div {cursor:grabbing}
</style>
