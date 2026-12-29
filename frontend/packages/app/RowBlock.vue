<script setup lang="ts">
import {onBeforeUnmount,onMounted,ref} from 'vue'

// Variable-height rows (wrapped labels and expandable records) share the
// panel's native scrollbar. Keep the measured space when dropping a block.
const props=defineProps<{active:boolean,estimate:number}>()
const root=ref<HTMLElement>()
const near=ref(typeof IntersectionObserver==='undefined')
const height=ref(0)
let observer:IntersectionObserver|undefined
let resize:ResizeObserver|undefined
onMounted(()=>{
  if(typeof IntersectionObserver==='undefined')return
  observer=new IntersectionObserver(([entry])=>{
    near.value=entry.isIntersecting
  },{root:root.value!.closest('[role=tabpanel]'),rootMargin:'400px'})
  observer.observe(root.value!)
  resize=new ResizeObserver(([entry])=>{
    if(near.value && props.active && entry.contentRect.height>0)height.value=entry.contentRect.height
  })
  resize.observe(root.value!)
})
onBeforeUnmount(()=>{observer?.disconnect();resize?.disconnect()})
</script>
<template>
  <div ref="root" style="display:flow-root" :style="{height:active&&near?undefined:(height||estimate)+'px'}">
    <slot v-if="active&&near"/>
  </div>
</template>
