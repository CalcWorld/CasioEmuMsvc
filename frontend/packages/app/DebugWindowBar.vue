<script setup lang="ts">
import { t } from './i18n'
defineProps<{labelId?:string,title:string,folded:boolean,foldable:boolean}>()
defineEmits<{close:[],fold:[],move:[event:PointerEvent]}>()
</script>

<template>
  <div class="debug-bar">
    <button class="bar-icon close-panel" :aria-label="t('Web.ClosePanel')" :title="t('Web.ClosePanel')" @click="$emit('close')">×</button>
    <strong :id="labelId" @pointerdown="$emit('move',$event)">{{ title }}</strong>
    <slot/>
    <button v-if="foldable" class="bar-icon" :aria-expanded="!folded" :aria-label="t(folded?'Web.Expand':'Web.Collapse')"
      :title="t(folded?'Web.Expand':'Web.Collapse')" @click="$emit('fold')">
      <svg width="22" height="22" viewBox="0 0 24 24" aria-hidden="true">
        <circle cx="12" cy="12" r="10" fill="none" stroke="currentColor" stroke-width="1.6"/>
        <path :d="folded?'M6.8 9L12 16L17.2 9Z':'M6.8 15L12 8L17.2 15Z'" fill="currentColor"/>
      </svg>
    </button>
  </div>
</template>

<style scoped>
.debug-bar {padding:0 4px;gap:4px}
.debug-bar .bar-icon,.debug-bar :slotted(.bar-icon) {display:grid;place-items:center;width:36px;height:36px;padding:0;flex:none}
.debug-bar .close-panel {font:24px/1 system-ui,sans-serif}
.debug-bar strong {display:flex;align-items:center;min-width:0}
</style>
