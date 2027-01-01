<script setup lang="ts">
import { computed, nextTick, onBeforeUnmount, ref, useId, watch } from 'vue'
import { t } from './i18n'

const value=defineModel<string>({required:true})
const props=defineProps<{options:string[],invalid:boolean}>()
const emit=defineEmits<{finish:[]}>()
const root=ref<HTMLElement>(), input=ref<HTMLInputElement>(), list=ref<HTMLElement>()
const opened=ref(false), query=ref(''), active=ref(-1), composing=ref(false)
const position=ref({left:'0px',top:'0px',bottom:'auto',width:'0px',maxHeight:'0px'})
const listId=useId(), errorId=useId()
const matches=computed(()=>props.options.filter(key=>key.toLowerCase().includes(query.value.toLowerCase())))
const visible=computed(()=>opened.value && !composing.value && matches.value.length>0)
const optionId=(index:number)=>listId+'-'+index

function place() {
  const rect=input.value?.getBoundingClientRect()
  if(!rect) return
  const view=window.visualViewport
  const left=view?.offsetLeft??0, top=view?.offsetTop??0
  const right=left+(view?.width??document.documentElement.clientWidth), bottom=top+(view?.height??window.innerHeight)
  if(rect.bottom<top || rect.top>bottom){close();return}
  const width=Math.max(0,Math.min(Math.max(rect.width,240),right-left-8))
  const x=Math.max(left+4,Math.min(rect.left,right-width-4))
  const below=Math.max(0,bottom-rect.bottom-8), above=Math.max(0,rect.top-top-8)
  const contentHeight=Math.min(240,matches.value.length*(matchMedia('(pointer:coarse)').matches?44:33)+10)
  const flip=below<contentHeight && above>below
  const height=Math.min(contentHeight,flip?above:below)
  const next={left:x+'px',top:flip?'auto':rect.bottom+4+'px',
    bottom:flip?document.documentElement.clientHeight-rect.top+4+'px':'auto',width:width+'px',maxHeight:height+'px'}
  const old=position.value
  if(old.left!==next.left||old.top!==next.top||old.bottom!==next.bottom||
      old.width!==next.width||old.maxHeight!==next.maxHeight)position.value=next
}
function outside(event:Event) {
  if(event.target instanceof Node && !root.value?.contains(event.target)) close()
}
function followScroll(event:Event) {
  // Moving within the list must not reposition the fixed popup.
  if(!(event.target instanceof Node&&list.value?.contains(event.target))) place()
}
function listen(enable:boolean) {
  const action=enable?'addEventListener':'removeEventListener'
  document[action]('pointerdown',outside,true)
  window[action]('resize',place)
  window[action]('scroll',followScroll,true)
  window.visualViewport?.[action]('resize',place)
  window.visualViewport?.[action]('scroll',place)
}
watch(visible,show=>{
  listen(show)
  if(show) void nextTick(place)
},{flush:'post'})
watch(matches,()=>{
  active.value=-1
  if(visible.value) void nextTick(place)
})
onBeforeUnmount(()=>listen(false))
function show() {
  if(opened.value || composing.value) return
  query.value=''
  active.value=-1
  opened.value=true
}
function close() {
  opened.value=false
  active.value=-1
}
function search(event:Event) {
  if(composing.value || (event instanceof InputEvent && event.isComposing)) return
  query.value=(event.target as HTMLInputElement).value
  active.value=-1
  opened.value=true
}
function compositionStart() {
  composing.value=true
  close()
}
function compositionEnd(event:CompositionEvent) {
  composing.value=false
  search(event)
}
function finish() {
  close()
  emit('finish')
}
function choose(key:string) {
  value.value=key
  finish()
}
function navigate(event:KeyboardEvent) {
  if(composing.value || event.isComposing || event.keyCode===229) return
  if(event.key==='Escape' && opened.value) {
    event.preventDefault()
    event.stopPropagation()
    close()
  } else if(event.key==='ArrowDown' || event.key==='ArrowUp') {
    if(!opened.value) show()
    const count=matches.value.length
    if(!count) return
    event.preventDefault()
    event.stopPropagation()
    const next=event.key==='ArrowDown'?active.value+1:active.value<0?count-1:active.value-1
    active.value=(next+count)%count
    void nextTick(()=>list.value?.querySelector('[aria-selected=true]')?.scrollIntoView({block:'nearest'}))
  } else if(event.key==='Enter') {
    event.preventDefault()
    if(visible.value && active.value>=0 && matches.value[active.value]!==undefined)
      choose(matches.value[active.value]!)
    else finish()
  }
}
</script>

<template>
  <div ref="root" class="extra-key">
    <input ref="input" v-model="value" role="combobox" aria-autocomplete="list"
      :aria-label="t('Web.Editor.Param')" :placeholder="t('Web.Editor.Param')"
      :aria-expanded="visible" :aria-controls="visible?listId:undefined"
      :aria-activedescendant="visible&&active>=0?optionId(active):undefined"
      :aria-invalid="invalid||undefined" :aria-describedby="invalid?errorId:undefined"
      spellcheck="false" autocomplete="off" @focus="show" @click="show" @blur="finish"
      @input="search" @keydown="navigate" @compositionstart="compositionStart" @compositionend="compositionEnd">
    <div v-if="visible" :id="listId" ref="list" role="listbox" class="extra-options" :aria-label="t('Web.Editor.Param')" :style="position">
      <button v-for="(key,index) in matches" :id="optionId(index)" :key="key" type="button" role="option"
        tabindex="-1" :aria-selected="index===active" @mousedown.prevent @click="choose(key)">{{ key }}</button>
    </div>
    <small v-if="invalid" :id="errorId" class="extra-key-error" role="status">{{ t('Web.Editor.ExtraError') }}</small>
  </div>
</template>

<style scoped>
.extra-key { min-width:0; }
.extra-key input[aria-invalid=true] { border-color:var(--danger-line); }
.extra-key-error { display:block; color:var(--danger); font-size:12px; font-weight:400; margin:4px 0 0; }
.extra-options { position:fixed; z-index:4; overflow-y:auto; overflow-x:hidden; overscroll-behavior-y:contain; touch-action:pan-y; background:var(--surface);
  border:1px solid var(--outline); border-radius:6px; padding:4px; box-shadow:0 4px 20px #0003; }
.extra-options button { display:block; width:100%; min-height:33px; padding:7px 9px; border-radius:4px; text-align:left;
  font:13px ui-monospace,monospace; overflow-wrap:anywhere; }
.extra-options button:hover,.extra-options button[aria-selected=true] { background:var(--hover); color:var(--accent); }
@media (pointer:coarse) { .extra-options button { min-height:44px; } }
</style>
