<script setup lang="ts">
import { onMounted,ref } from 'vue'
import { configurePlugin,listPlugins,type ServerPlugin } from '../sdk'
import { pluginText,t } from './i18n'

const items=ref<ServerPlugin[]>([])
const busy=ref(false),failed=ref(false)
const emit=defineEmits<{notify:[key:string,success:boolean]}>()
const baseline=new Map<string,string>()
const config=(item:ServerPlugin)=>JSON.stringify([item.enabled,item.settings])
async function refresh(item?:ServerPlugin) {
  busy.value=true
  try {
    if(item)await configurePlugin(item)
    const list=await listPlugins()
    if(item){
      const updated=list.find(p=>p.id===item.id)
      if(!updated || updated.error)throw Error()
      baseline.set(item.id,config(updated))
      items.value=items.value.map(old=>old.id===item.id?updated:old)
      emit('notify',updated.scope==='instance'?'Web.PluginInstanceSaved':
        updated.pending?'Web.PluginServiceSaved':'Web.Editor.Saved',true)
    } else {
      baseline.clear()
      for(const plugin of list)baseline.set(plugin.id,config(plugin))
      items.value=list
    }
    failed.value=false
  } catch {failed.value=true}
  finally {busy.value=false}
}
onMounted(()=>refresh())
</script>

<template>
  <div class="plugin-manager">
    <button class="tool-action" :disabled="busy" @click="refresh()">{{ t('Button.Refresh') }}</button>
    <span v-if="failed" role="alert">{{ t('Web.Invalid') }}</span>
    <p v-else-if="!busy&&!items.length">{{ t('Web.NoPlugins') }}</p>
    <form v-for="item in items" :key="item.id" @submit.prevent="refresh(item)">
      <div>
        <b :title="item.id">{{pluginText(item,'name',item.id)}}</b> <small>{{item.version}} {{item.author}}</small>
        <p v-if="item.description">{{pluginText(item,item.description)}}</p>
        <small v-if="!item.error">
          {{item.scope==='instance'?t('Web.InstancePlugin'):t('Web.ServicePlugin')}}
          <template v-if="item.running"> · {{t('StatusBar.Running')}}</template>
          <span v-if="item.pending" class="pending" role="img" :aria-label="t('Web.PluginRestart')" :title="t('Web.PluginRestart')">↻</span>
        </small>
        <p v-if="item.error||item.failure" role="alert">{{item.error||item.failure}}</p>
      </div>
      <fieldset v-if="!item.error" :disabled="busy">
        <label v-for="(_,key) in item.settings" :key="key"><input type="checkbox" v-model="item.settings[key]">{{pluginText(item,'settings.'+key,key)}}</label>
        <label><input type="checkbox" v-model="item.enabled">{{t('Web.PluginEnabled')}}</label>
        <button class="tool-action primary" :disabled="config(item)===baseline.get(item.id)">{{t('Button.Save')}}</button>
      </fieldset>
    </form>
  </div>
</template>

<style scoped>
.plugin-manager {display:grid;gap:12px;justify-items:start}
form,fieldset {display:flex;align-items:center;gap:16px;flex-wrap:wrap}
form {width:100%;background:white;border:1px solid #d8e4e1;border-radius:8px;padding:16px;justify-content:space-between}
fieldset {border:0;min-width:0;padding:0;margin:0}
b {margin-right:8px}
p {margin:6px 0;overflow-wrap:anywhere}
small {color:#526b66}
.pending {margin-left:6px;color:#926000;font-size:16px;line-height:1;vertical-align:middle}
button:disabled {cursor:default}
label {width:auto;gap:6px;cursor:pointer;padding:6px 0;border:0;color:inherit}
input {width:16px;height:16px;accent-color:#126e60}
input:focus-visible {outline:2px solid #126e60;outline-offset:2px}
[role=alert] {color:#9c351a}
</style>
