<script setup lang="ts">
import { pageParams } from './navigation'
import { activeOpacity, idleOpacity, floatingPanel, debugBarScale } from './preferences'
import { computed, watch, onBeforeUnmount, onMounted, ref } from 'vue'
import { fitPanel } from './windows'
import { t } from './i18n'

const props = defineProps<{standalone:boolean}>()
defineEmits<{close:[]}>()
const storageKey='casioemu.debug.layout'
const narrow=matchMedia('(max-width:690px)')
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
const panel=ref<HTMLElement>()
const active=ref(true)
function trackFocus(e:Event){
  active.value=e.target instanceof Node && !!panel.value?.contains(e.target)
}
function unfocus(){active.value=false}
function refocus(){active.value=!!panel.value?.contains(document.activeElement)}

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
  const rect=fitPanel({...value,top:value.top-bar},innerWidth,Math.max(1,available.value-bar),folded.value,barHeight.value)
  return {...rect,top:rect.top+bar}
}
const rect = ref(fitFloating(layout))
const side=ref(layout.side),below=ref(layout.below)
function save(){
  try{localStorage.setItem(storageKey,JSON.stringify({...layout,side:side.value,below:below.value}))}catch{}
}
const style = computed(()=>{
  const viewport={'--available':available.value+'px'}
  if (props.standalone) return viewport
  if (!floating.value) return {...viewport,'--side-size':side.value?side.value+'%':'min(330px,45%)','--bottom-size':below.value,'--unit':layoutHeight.value/100+'px'}
  const {left,top,width,height} = rect.value
  return {opacity:(active.value?activeOpacity.value:idleOpacity.value)/100,left:left+'px',top:top+'px',width:width+'px',height:(folded.value?barHeight.value:height)+'px'}
})
function fit() {
  available.value=visibleHeight()
  layoutHeight.value=innerHeight
  bottom.value=narrow.matches
  rect.value = fitFloating(layout)
}
function setFloating(value:boolean) {
  if(props.standalone)return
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
function fold() {
  folded.value = !folded.value
  fit()
}
let drag: {id:number,x:number,y:number,start:typeof rect.value,mode:'move'|'resize'|'dock'} | undefined
function begin(e:PointerEvent,mode:'move'|'resize'|'dock'='move') {
  if ((!floating.value && mode!=='dock') || e.button!==0 || drag) return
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
    target.value=Math.min(85,Math.max(Math.min(45,100*(bottom.value?160:260)/total),100*size/total))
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
  <aside ref="panel" class="debug" @contextmenu.stop :class="{floating,standalone,docked:!floating&&!standalone}" :style="style" :aria-label="t('Web.Debugger')"
    @pointermove="move" @lostpointercapture="end" @pointerup="end" @pointercancel="end">
    <div v-if="!standalone && !floating" class="splitter" role="separator" :aria-orientation="bottom?'horizontal':'vertical'"
      :title="t('Web.Resize')" @pointerdown.prevent="begin($event,'dock')"></div>
    <div v-if="!standalone" class="debug-bar" :style="{zoom:debugBarScale}">
      <button class="bar-icon close-panel" :aria-label="t('Web.ClosePanel')" :title="t('Web.ClosePanel')" @click="$emit('close')">×</button>
      <strong @pointerdown="begin($event)">{{ t('Web.Debugger') }}</strong>
      <button class="toggle-dock" @click="toggleDock">{{ t(floating?'Web.Dock':'Web.Float') }}</button>
      <button v-if="floating" class="bar-icon" :aria-expanded="!folded" :aria-label="t(folded?'Web.Expand':'Web.Collapse')"
        :title="t(folded?'Web.Expand':'Web.Collapse')" @click="fold">
        <svg width="22" height="22" viewBox="0 0 24 24" aria-hidden="true">
          <circle cx="12" cy="12" r="10" fill="none" stroke="currentColor" stroke-width="1.6"/>
          <path :d="folded?'M6.8 9L12 16L17.2 9Z':'M6.8 15L12 8L17.2 15Z'" fill="currentColor"/>
        </svg>
      </button>
    </div>
    <div v-show="!folded" class="debug-body"><slot :folded="folded"/></div>
    <div v-if="floating && !folded" class="grip" :title="t('Web.Resize')" @pointerdown="begin($event,'resize')"></div>
  </aside>
</template>
<style scoped>
.debug-bar {padding:0 4px;gap:4px}
.debug-bar .bar-icon {display:grid;place-items:center;width:36px;height:36px;padding:0;flex:none}
.debug-bar .close-panel {font:24px/1 system-ui,sans-serif}
.standalone,.docked {max-height:var(--available)}
.docked {flex-basis:var(--side-size);position:relative;flex-shrink:0;max-width:85%;min-width:min(260px,45%)}
.splitter {position:absolute;z-index:2;inset:0 auto 0 -5px;width:10px;cursor:col-resize;touch-action:none}
.splitter::after {content:"";position:absolute;inset:calc(50% - 24px) 3px;background:var(--rail);border-radius:3px}
.splitter:hover::after,.splitter:active::after {background:var(--primary)}
@media(max-width:690px){
  .docked {
    --slot:clamp(min(160px,45 * var(--unit)),var(--bottom-size) * var(--unit),85 * var(--unit));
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
