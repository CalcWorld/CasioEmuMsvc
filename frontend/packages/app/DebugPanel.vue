<script setup lang="ts">
import { pageParams } from './navigation'
import { activeOpacity, idleOpacity, floatingPanel, debugBarScale } from './preferences'
import DebugWindowBar from './DebugWindowBar.vue'
import {createWindowStack,windowStackKey} from './debugWindows'
import { computed, provide, watch, onBeforeUnmount, onMounted, ref } from 'vue'
import { fitPanel } from './windows'
import { t } from './i18n'

const props = defineProps<{standalone:boolean}>()
defineEmits<{close:[]}>()
const storageKey='casioemu.debug.layout'
const narrow=matchMedia('(orientation:portrait), (max-width:520px)')
const maximized=ref(false)
const bottom=ref(narrow.matches)
const layout={left:innerWidth-376,top:12,width:364,height:530,side:0,below:42}
try {
  const saved=JSON.parse(localStorage.getItem(storageKey)??'{}')
  for(const key of ['left','top','width','height','side','below'] as const)
    if(Number.isFinite(saved[key]))layout[key]=saved[key]
}catch{}
const floating = ref(!props.standalone && pageParams().get('debug')!=='docked' && floatingPanel.value)
const folded = ref(false)
const barHeight=computed(()=>Math.round(40*debugBarScale.value))
const windows=createWindowStack()
provide(windowStackKey,windows)
const panel=ref<HTMLElement>()
function trackFocus(e:Event){
  const main=e.target instanceof Node && !!panel.value?.contains(e.target)
  const detached=e.target instanceof Element?e.target.closest<HTMLElement>('.float-slot'):null
  windows.activate(main?'':detached?.dataset.debugWindow)
  if(main && floating.value && !maximized.value)windows.raise()
}
function unfocus(){windows.setForeground(false)}
function refocus(){windows.setForeground(true)}

// The keyboard reduces the visual viewport. Keep the device and its dock
// slot in layout coordinates, and constrain only the debugger controls.
function visibleHeight(){
  const view=window.visualViewport
  return view && view.scale===1 ? view.height : innerHeight
}
const available=ref(visibleHeight())
const layoutHeight=ref(innerHeight)
function fitFloating(value:typeof layout | ReturnType<typeof fitPanel>) {
  const bar=44
  const rect=fitPanel({...value,top:value.top-bar},innerWidth,Math.max(1,available.value-bar),folded.value,barHeight.value,debugBarScale.value)
  return {...rect,top:rect.top+bar}
}
const rect = ref(fitFloating(layout))
const side=ref(layout.side),below=ref(layout.below)
function save(){
  try{localStorage.setItem(storageKey,JSON.stringify({...layout,side:side.value,below:below.value}))}catch{}
}
const style = computed(()=>{
  const viewport={'--available':available.value+'px','--min-side':260*debugBarScale.value+'px','--min-below':160*debugBarScale.value+'px'}
  if (props.standalone || maximized.value) return viewport
  if (!floating.value) return {...viewport,'--side-size':side.value?side.value+'%':'min(330px,45%)','--bottom-size':below.value,'--unit':layoutHeight.value/100+'px'}
  const {left,top,width,height} = rect.value
  return {zIndex:windows.layer(),opacity:(windows.active()?activeOpacity.value:idleOpacity.value)/100,left:left+'px',top:top+'px',width:width+'px',height:(folded.value?barHeight.value:height)+'px'}
})
function fit() {
  available.value=visibleHeight()
  layoutHeight.value=innerHeight
  bottom.value=narrow.matches
  rect.value = fitFloating(layout)
}
function setFloating(value:boolean) {
  if(props.standalone)return
  maximized.value=false
  if(value)windows.raise()
  floating.value=value
  folded.value=false
  fit()
}
watch(floatingPanel,setFloating)
watch(barHeight,fit)
function toggleDock(){
  setFloating(!floating.value)
  floatingPanel.value=floating.value
}
function maximize(){
  folded.value=false
  maximized.value=!maximized.value
  if(!maximized.value && floating.value)windows.raise()
  fit()
}
function fold() {
  folded.value = !folded.value
  fit()
}
let drag: {id:number,x:number,y:number,start:typeof rect.value,mode:'move'|'resize'|'dock'} | undefined
function begin(e:PointerEvent,mode:'move'|'resize'|'dock'='move') {
  if (maximized.value || (!floating.value && mode!=='dock') || e.button!==0 || drag) return
  const handle = e.currentTarget as HTMLElement
  handle.setPointerCapture(e.pointerId)
  drag = {id:e.pointerId,x:e.clientX,y:e.clientY,start:mode==='dock'?handle.parentElement!.getBoundingClientRect():rect.value,mode}
}
function move(e:PointerEvent) {
  if (!drag || drag.id!==e.pointerId) return
  const {start,x,y,mode} = drag
  const dx=e.clientX-x, dy=e.clientY-y
  if(mode==='dock'){
    const size=bottom.value?start.height-dy:start.width-dx
    const total=bottom.value?innerHeight:innerWidth
    const target=bottom.value?below:side
    target.value=Math.min(85,Math.max(Math.min(45,100*(bottom.value?160:260)*debugBarScale.value/total),100*size/total))
    return
  }
  const next = mode==='resize'
    ? {...start,width:Math.min(innerWidth-start.left,start.width+dx),height:Math.min(available.value-start.top,start.height+dy)}
    : {...start,left:start.left+dx,top:start.top+dy}
  rect.value = fitFloating(next)
}
function end(e:PointerEvent) {
  if (drag?.id!==e.pointerId)return
  if(drag.mode!=='dock')Object.assign(layout,rect.value)
  drag=undefined
  save()
}
onMounted(()=>{
  window.addEventListener('resize',fit)
  window.visualViewport?.addEventListener('resize',fit)
  window.addEventListener('pointerdown',trackFocus,true)
  window.addEventListener('focusin',trackFocus,true)
  window.addEventListener('blur',unfocus)
  window.addEventListener('focus',refocus)
})
onBeforeUnmount(()=>{
  window.removeEventListener('resize',fit)
  window.visualViewport?.removeEventListener('resize',fit)
  window.removeEventListener('pointerdown',trackFocus,true)
  window.removeEventListener('focusin',trackFocus,true)
  window.removeEventListener('blur',unfocus)
  window.removeEventListener('focus',refocus)
})
</script>

<template>
  <aside ref="panel" class="debug" @contextmenu.stop :class="{maximized,floating:floating&&!maximized,standalone,docked:!floating&&!standalone&&!maximized}" :style="style" :aria-label="t('Web.Debugger')"
    @pointermove="move" @lostpointercapture="end" @pointerup="end" @pointercancel="end">
    <div v-if="!standalone && !floating && !maximized" class="splitter" role="separator" :aria-orientation="bottom?'horizontal':'vertical'"
      :title="t('Web.Resize')" @pointerdown.prevent="begin($event,'dock')"></div>
    <DebugWindowBar v-if="!standalone" :title="t('Web.Debugger')" :folded="folded" :foldable="floating && !maximized"
      :style="floating && !maximized?{zoom:debugBarScale}:undefined"
      @close="$emit('close')" @move="begin" @fold="fold">
      <button class="bar-icon maximize" :title="t(maximized?'Web.Restore':'Web.Maximize')" :aria-label="t(maximized?'Web.Restore':'Web.Maximize')"
        :aria-pressed="maximized" @click="maximize">
        <svg width="20" height="20" viewBox="0 0 20 20" fill="none" stroke="currentColor" stroke-width="1.5" aria-hidden="true">
          <template v-if="maximized">
            <path d="M7 7V3.5A1.5 1.5 0 0 1 8.5 2h8A1.5 1.5 0 0 1 18 3.5v8A1.5 1.5 0 0 1 16.5 13H13"/>
            <rect x="2" y="7" width="11" height="11" rx="1.5"/>
          </template>
          <path v-else stroke-linecap="round" d="M3 7.5V4.5A1.5 1.5 0 0 1 4.5 3H7.5M12.5 3H15.5A1.5 1.5 0 0 1 17 4.5V7.5M17 12.5V15.5A1.5 1.5 0 0 1 15.5 17H12.5M7.5 17H4.5A1.5 1.5 0 0 1 3 15.5V12.5"/>
        </svg>
      </button>
      <button v-if="!maximized" class="bar-icon toggle-dock" :title="t(floating?'Web.Dock':'Web.Float')"
        :aria-label="t(floating?'Web.Dock':'Web.Float')" @click="toggleDock">
        <svg width="20" height="20" viewBox="0 0 20 20" fill="none" stroke="currentColor" stroke-width="1.5" aria-hidden="true">
          <template v-if="floating">
            <rect x="2" y="3" width="16" height="14" rx="2"/>
            <rect :x="bottom?4:11" :y="bottom?11:5" :width="bottom?12:5" :height="bottom?4:10" rx=".8" fill="currentColor" stroke="none"/>
          </template>
          <template v-else>
            <path d="M6 13H3.5A1.5 1.5 0 0 1 2 11.5v-7A1.5 1.5 0 0 1 3.5 3h9A1.5 1.5 0 0 1 14 4.5V7"/>
            <rect x="6" y="7" width="12" height="10" rx="1.5"/>
          </template>
        </svg>
      </button>
    </DebugWindowBar>
    <div v-show="!folded" class="debug-body"><slot :folded="folded"/></div>
    <div v-if="floating && !maximized && !folded" class="grip" :title="t('Web.Resize')" @pointerdown="begin($event,'resize')"></div>
  </aside>
</template>
<style scoped>
.debug.maximized {position:fixed;inset:0 0 auto;z-index:3;width:100%;height:var(--available)}
.docked,.standalone {isolation:isolate}
.docked .debug-bar,.maximized .debug-bar {flex-basis:44px}
.standalone,.docked {max-height:var(--available)}
.docked {flex-basis:var(--side-size);position:relative;flex-shrink:0;max-width:85%;min-width:min(var(--min-side),45%)}
.splitter {position:absolute;z-index:2;inset:0 auto 0 -5px;width:10px;cursor:col-resize;touch-action:none}
.splitter::after {content:"";position:absolute;inset:calc(50% - 24px) 3px;background:var(--rail);border-radius:3px}
.splitter:hover::after,.splitter:active::after {background:var(--primary)}
@media (orientation:portrait), (max-width:520px){
  .docked {
    --slot:clamp(min(var(--min-below),45 * var(--unit)),var(--bottom-size) * var(--unit),85 * var(--unit));
    --height:min(var(--slot),max(0px,calc(var(--available) - 44px)));
    flex-basis:var(--height);max-width:none;
    margin-bottom:calc(var(--slot) - var(--height));
    /* Keep the original slot in the flex layout even for a tall dock. */
    bottom:calc(100 * var(--unit) - var(--available) - var(--slot) + var(--height));
  }
  .splitter {inset:-5px 0 auto;width:auto;height:10px;cursor:row-resize}
  .splitter::after {inset:3px calc(50% - 24px)}
}
</style>
