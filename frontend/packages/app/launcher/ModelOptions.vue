<script setup lang="ts">
import { nextTick, onUnmounted, ref } from 'vue'
import { t } from '../i18n'

defineProps<{transfer:boolean,actions:string[],running:boolean}>()
const emit=defineEmits<{edit:[trigger:HTMLElement],export:[],shortcut:[],reveal:[],remove:[]}>()
const trigger=ref<HTMLButtonElement>()
const menu=ref<HTMLElement>()
const open=ref(false)

function close() {
  if(!open.value)return
  open.value=false
  document.removeEventListener('pointerdown',outside,true)
  document.removeEventListener('focusin',outside,true)
  window.removeEventListener('scroll',scroll)
  window.removeEventListener('resize',close)
  window.removeEventListener('blur',close)
}
function outside(event:Event) {
  const target=event.target as Node
  if(!menu.value?.contains(target)&&!trigger.value?.contains(target))close()
}
let openedAt=0
function scroll() {
  if(window.scrollY!==openedAt)close()
}
function dismiss() {
  close()
  trigger.value?.focus({preventScroll:true})
}
function move(event:KeyboardEvent) {
  const items=Array.from(menu.value!.querySelectorAll<HTMLButtonElement>('button:not(:disabled)'))
  const index=items.indexOf(document.activeElement as HTMLButtonElement)
  const offset=event.key==='ArrowDown'?1:-1
  items[(index+items.length+offset)%items.length].focus()
}
async function toggle() {
  if(open.value)return close()
  open.value=true
  await nextTick()
  const box=menu.value,button=trigger.value
  if(!box||!button)return
  openedAt=window.scrollY
  const anchor=button.getBoundingClientRect()
  const below=anchor.bottom+5
  box.style.left=Math.max(4,Math.min(anchor.left,document.documentElement.clientWidth-box.offsetWidth-4))+'px'
  box.style.top=Math.max(4,below+box.offsetHeight<=innerHeight-4?below:anchor.top-box.offsetHeight-5)+'px'
  box.querySelector('button')?.focus({preventScroll:true})
  document.addEventListener('pointerdown',outside,true)
  document.addEventListener('focusin',outside,true)
  window.addEventListener('scroll',scroll)
  window.addEventListener('resize',close)
  window.addEventListener('blur',close)
}
onUnmounted(close)
</script>

<template>
  <button ref="trigger" class="tool-action model-options" :aria-expanded="open"
    @click="toggle" @keydown.esc="dismiss">{{t('HexEditor.Options')}}</button>
  <div v-if="open" ref="menu" class="menu model-menu" @click.capture="dismiss"
    @keydown.esc.stop.prevent="dismiss" @keydown.down.prevent="move" @keydown.up.prevent="move">
    <button data-editor-open @click="emit('edit',trigger!)">{{t('StartupUI.Edit')}}</button>
    <button v-if="transfer" @click="emit('export')">{{t('Web.Export')}}</button>
    <button v-if="actions.includes('shortcut')" data-shortcut @click="emit('shortcut')">{{t('StartupUI.CreateShortcut')}}</button>
    <button v-if="actions.includes('reveal')" @click="emit('reveal')">{{t('StartupUI.Reveal')}}</button>
    <button class="remove" :disabled="running" @click="emit('remove')">{{t('Web.DeleteModel')}}</button>
  </div>
</template>

<style scoped>
.model-options::after { content:''; display:inline-block; margin-left:7px; vertical-align:middle; border:4px solid transparent; border-bottom:0; border-top-color:currentColor; }
.model-menu { width:max-content; min-width:150px; max-width:calc(100vw - 16px); border:1px solid var(--line); border-radius:6px; }
.model-menu button { border-radius:4px; overflow-wrap:anywhere; }
.model-menu button.remove { color:var(--danger); }
.model-menu button:focus-visible { outline:2px solid var(--accent); outline-offset:-2px; }
</style>
