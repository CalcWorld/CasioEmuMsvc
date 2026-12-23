<script setup lang="ts">
import { computed,onMounted,ref } from 'vue'
import { ApiError,configurePlugin,instances,listPlugins,restartInstance,restartServicePlugin,type ServerPlugin } from '../sdk'
import { pluginText,t } from './i18n'

const emit=defineEmits<{notify:[key:string,success:boolean,status?:number]}>()
const items=ref<ServerPlugin[]>([])
const busy=ref(false),failed=ref('')
const status=(error:unknown)=>error instanceof ApiError?error.status:undefined
const settings=ref<HTMLDialogElement>(),confirm=ref<HTMLDialogElement>()
const selected=ref<ServerPlugin>()
const draft=ref<ServerPlugin["settings"]>({})
const changed=computed(()=>Object.keys(draft.value).some(key=>draft.value[key]!==selected.value?.settings[key]))
const targets=ref<Awaited<ReturnType<typeof instances>>>([])
const name=(item:ServerPlugin)=>pluginText(item,'name',item.id)

async function refresh(){
  busy.value=true
  try {
    items.value=await listPlugins()
    failed.value=''
  } catch(error) {
    failed.value=t('Web.PluginLoadFailed')+(status(error)?' ('+status(error)+')':'')
  }
  finally {busy.value=false}
}
onMounted(refresh)

function edit(item:ServerPlugin){
  selected.value=item
  draft.value={...item.settings}
  settings.value?.showModal()
}
function ask(item:ServerPlugin,running:typeof targets.value=[]){
  selected.value=item
  targets.value=running
  confirm.value?.showModal()
}
async function save(item:ServerPlugin){
  let saved=false
  const wasEnabled=items.value.find(p=>p.id===item.id)?.enabled
  busy.value=true
  try {
    await configurePlugin(item)
    saved=true
    settings.value?.close()
    items.value=await listPlugins()
    const updated=items.value.find(p=>p.id===item.id)
    if(!updated||updated.error)throw Error()
    if(updated.scope==='service' && updated.pending)return ask(updated)
    if(updated.scope==='instance' && (wasEnabled||updated.enabled)){
      const running=(await instances()).filter(i=>i.state==='running')
      if(running.length)return ask(updated,running)
    }
    emit('notify','Web.Editor.Saved',true)
  } catch(error) {
    settings.value?.close()
    emit('notify',saved?'Web.PluginSyncFailed':'Web.PluginSaveFailed',false,status(error))
  } finally {busy.value=false}
}
async function restart(){
  busy.value=true
  try {
    if(selected.value?.scope==='service'){
      try { await restartServicePlugin(selected.value.id) }
      finally { items.value=await listPlugins() }
      const item=items.value.find(p=>p.id===selected.value?.id)
      if(!item||item.failure||item.error||item.pending)throw Error()
    } else {
      const results=await Promise.allSettled(targets.value.map(i=>restartInstance(i.id)))
      items.value=await listPlugins()
      if(results.some(r=>r.status==='rejected')||items.value.find(p=>p.id===selected.value?.id)?.failure)throw Error()
    }
    emit('notify','Web.RestartDone',true)
  } catch(error) {emit('notify','Web.RestartFailed',false,status(error))}
  finally {
    busy.value=false
    confirm.value?.close()
  }
}
</script>

<template>
  <div class="plugin-manager">
    <div class="launcher-tools">
      <button class="tool-action" :disabled="busy" @click="refresh">{{ t('Button.Refresh') }}</button>
    </div>
    <span v-if="failed" role="alert">{{ failed }}</span>
    <p v-else-if="!busy&&!items.length">{{ t('Web.NoPlugins') }}</p>
    <div class="plugin-grid">
      <article v-for="item in items" :key="item.id" :data-plugin="item.id">
        <div class="summary">
          <b :title="item.id">{{name(item)}}</b>
          <button v-if="item.pending" class="pending" :disabled="busy" :aria-label="t('Web.PluginRestart')"
            :title="t('Web.PluginRestart')" @click="ask(item)">↻</button>
          <small v-if="!item.error">v{{item.version}} · {{item.author}} · {{t(item.scope==='instance'?'Web.InstancePlugin':'Web.ServicePlugin')}}</small>
          <p v-if="item.description">{{pluginText(item,item.description)}}</p>
          <small v-if="item.activePort">:{{ item.activePort }}/{{ item.endpoint }}</small>
          <p v-if="item.error||item.failure" role="alert">{{item.error||item.failure}}</p>
        </div>
        <div v-if="!item.error" class="card-actions">
          <button v-if="Object.keys(item.settings).length" class="tool-action" :disabled="busy"
            @click="edit(item)">{{t('Web.PluginSettings')}}</button>
          <button class="tool-action toggle" :class="item.enabled?'stop':'primary'" :disabled="busy"
            @click="save({...item,enabled:!item.enabled})">{{t(item.enabled?'Web.PluginDisable':'Web.PluginEnable')}}</button>
        </div>
      </article>
    </div>
    <dialog ref="settings" class="launcher-dialog" aria-labelledby="plugin-settings-title" @cancel="busy&&$event.preventDefault()">
      <form v-if="selected" @submit.prevent="save({...selected,settings:draft})">
        <h2 id="plugin-settings-title">{{name(selected)}} · {{t('Web.PluginSettings')}}</h2>
        <label v-for="(field,key) in selected.schema" :key="key" :class="{field:field.type!=='boolean'}">
          <input v-if="field.type==='boolean'" type="checkbox" v-model="draft[key]" :disabled="busy">
          <span>{{pluginText(selected,'settings.'+key,key)}}</span>
          <select v-if="field.type==='enum'" v-model="draft[key]" :disabled="busy">
            <option v-for="option in field.options" :key="option" :value="option">
              {{pluginText(selected,'settings.'+key+'.'+option,option)}}
            </option>
          </select>
          <input v-else-if="field.type==='string'" type="text" v-model="draft[key]" :disabled="busy">
          <input v-else-if="field.type!=='boolean'" type="number" v-model.number="draft[key]" required
            :min="field.min" :max="field.max" :step="field.type==='integer'?1:'any'" :disabled="busy">
        </label>
        <footer>
          <button type="button" class="tool-action" :disabled="busy" @click="settings?.close()">{{t('Button.Negative')}}</button>
          <button class="tool-action primary" :disabled="busy||!changed">{{t('Button.Save')}}</button>
        </footer>
      </form>
    </dialog>
    <dialog ref="confirm" class="launcher-dialog" aria-labelledby="plugin-restart-title" @cancel="busy&&$event.preventDefault()">
      <template v-if="selected">
        <h2 id="plugin-restart-title">{{name(selected)}}</h2>
        <p>{{t(selected.scope==='service'?'Web.RestartServicePrompt':'Web.RestartInstancesPrompt')}}</p>
        <ul v-if="targets.length"><li v-for="i in targets" :key="i.id">{{i.name}}</li></ul>
        <footer>
          <button class="tool-action" autofocus :disabled="busy" @click="confirm?.close()">{{t('Web.Later')}}</button>
          <button class="tool-action primary" :disabled="busy" :aria-busy="busy" @click="restart">
            <span v-if="busy" class="spinner" aria-hidden="true"></span>{{t('Web.RestartNow')}}
          </button>
        </footer>
      </template>
    </dialog>
  </div>
</template>

<style scoped>
.plugin-grid {display:grid;grid-template-columns:repeat(auto-fill,minmax(min(100%,340px),1fr));gap:16px}
@media (max-width:520px) { .launcher-tools button {flex:1} }
article {display:flex;flex-direction:column;border-radius:8px}
.summary {padding:16px;flex:1;overflow-wrap:anywhere}
b {font-size:17px}
small {display:block;margin-top:4px;color:var(--caption)}
.summary p {margin:12px 0 0}
.toggle {margin-left:auto}
.pending {margin-left:6px;color:var(--warning);font-size:18px;line-height:1}
label {width:100%;gap:8px;cursor:pointer;padding:8px 0;border:0;color:inherit}
.field {display:grid;grid-template-columns:minmax(0,1fr) minmax(0,1fr);align-items:center;cursor:default;white-space:normal}
.field input,.field select {width:100%;min-width:0;height:36px;border:1px solid var(--outline);border-radius:4px;background:var(--surface);color:inherit;padding:0 8px}
input[type=checkbox] {width:16px;height:16px;accent-color:var(--accent)}
input:focus-visible {outline:2px solid var(--accent);outline-offset:2px}
footer {display:flex;flex-wrap:wrap;justify-content:flex-end;gap:8px;margin-top:18px}
.spinner {width:1em;height:1em;margin-right:6px;border:2px solid currentColor;border-right-color:transparent;border-radius:50%;animation:spin .8s linear infinite}
@keyframes spin {to {transform:rotate(360deg)}}
ul {max-height:30vh;overflow:auto;padding-left:20px}
[role=alert] {color:var(--danger);white-space:pre-line}
</style>
