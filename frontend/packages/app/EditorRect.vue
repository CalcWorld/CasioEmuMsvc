<script setup lang="ts">
import type { Rect } from '../sdk'
const props=defineProps<{rect:Rect,label:string}>()
const emit=defineEmits<{update:[Rect]}>()
const labels=['X','Y','W','H'] as const
function update(i:number,e:Event) {
  const input=e.currentTarget as HTMLInputElement
  const result=[...props.rect] as Rect
  result[i]=input.valueAsNumber
  emit('update',result)
}
</script>
<template>
  <fieldset class="coordinates">
    <legend>{{ label }}</legend>
    <label v-for="(axis,i) in labels" :key="axis">{{ axis }}
      <input type="number" step="1" :min="i>1?1:undefined" :value="Number.isFinite(rect[i])?rect[i]:''"
        :aria-label="label+' '+axis" @input="update(i,$event)">
    </label>
  </fieldset>
</template>
<style scoped>
.coordinates { display:grid; grid-template-columns:repeat(4,minmax(0,1fr)); gap:8px; border:0; padding:0; margin:0; min-width:0; }
.coordinates legend { padding:0; margin:0 0 8px; color:#38514d; font-weight:600; }
.coordinates label { display:block; width:auto; padding:0; background:none; border:0; color:#596c69; font-size:13px; }
.coordinates input { width:100%; display:block; margin-top:4px; padding:8px 9px; min-height:42px; border:1px solid #d5dfdc; border-radius:4px; background:#fff; color:#1c302f; font:14px ui-monospace,monospace; }
.coordinates input:focus-visible { outline:2px solid #12796b; outline-offset:1px; }
</style>
