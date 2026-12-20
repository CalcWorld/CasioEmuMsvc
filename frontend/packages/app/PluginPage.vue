<script setup lang="ts">
import { ref, shallowRef, watch } from 'vue'
import type { Client, PluginControl, PluginTab } from '../sdk'
import { pluginText,t } from './i18n'

const props=defineProps<{client:Client,plugin:PluginTab,visible:boolean}>()
const controls=shallowRef<PluginControl[]>([])
const pending=ref(false), failed=ref(false)
const values=Object.create(null) as Record<string,string>
async function invoke(action:string) {
  if(pending.value)return
  pending.value=true
  try {
    const next=await props.client.tool('plugin',props.plugin.id,JSON.stringify({action,values}))
    for(const control of next)if(control.type==='select')values[control.key]=control.value
    controls.value=next
    failed.value=false
  } catch {failed.value=true}
  finally {pending.value=false}
}
watch(()=>props.visible,visible=>{if(visible)void invoke('open')},{immediate:true})
</script>

<template>
  <section role="tabpanel" :id="'panel-plugin-'+plugin.id" :aria-labelledby="'tab-plugin-'+plugin.id">
    <div class="plugin-controls">
      <template v-for="(item,index) in controls" :key="index">
        <output v-if="item.type==='text'">
          <span v-if="item.label">{{ pluginText(plugin,item.label) }} </span><span>{{ item.text }}</span>
        </output>
        <button v-else-if="item.type==='button'" :disabled="pending" @click="invoke(item.action)">{{ pluginText(plugin,item.label) }}</button>
        <select v-else-if="item.type==='select'" :value="item.value" :disabled="pending" :aria-label="item.label?pluginText(plugin,item.label):item.key"
          @change="values[item.key]=($event.target as HTMLSelectElement).value;invoke(item.action)">
          <option v-for="option in item.options" :key="option">{{ option }}</option>
        </select>
      </template>
      <button v-if="failed" :disabled="pending" @click="invoke('open')">{{t('Web.DebugFailed')}} · {{t('Button.Refresh')}}</button>
    </div>
  </section>
</template>

<style scoped>
.plugin-controls {display:flex;align-items:center;flex-wrap:wrap;gap:10px;padding:12px;overflow:auto}
output {font-family:monospace;white-space:pre-wrap;overflow-wrap:anywhere}
</style>
