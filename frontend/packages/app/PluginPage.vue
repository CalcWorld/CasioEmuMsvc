<script setup lang="ts">
import { computed, onBeforeUnmount, ref, watch } from 'vue'
import type { Client, PluginTab, PluginView } from '../sdk'
import { locale, pluginText, t } from './i18n'
import { useDocumentVisible } from './debug'
import type { mountCard } from './divkit'

const props=defineProps<{client:Client,plugin:PluginTab,visible:boolean}>()
const pageVisible=useDocumentVisible()
const active=computed(()=>props.visible&&pageVisible.value)
const target=ref<HTMLElement>()
const failed=ref(false)
let card:ReturnType<typeof mountCard>|undefined
let generation=0
let queue=Promise.resolve()
let strings:PluginView['strings']
let opening=false
let stream:PluginView['stream']
let unsubscribe:(()=>void)|undefined

function syncStream(){
  unsubscribe?.()
  unsubscribe=undefined
  if(!active.value||!stream||!card||failed.value)return
  if(!props.plugin.stream)throw Error('Plugin did not declare streaming support')
  const current=card
  unsubscribe=props.client.subscribe('plugin',stream.hz,[props.plugin.id,stream.key],
    variables=>{
      try {current.update(variables)} catch(error){fail(error)}
    },()=>fail(Error('Plugin stream failed')))
}

function translations(){
  return Object.fromEntries(Object.entries(strings??{}).map(([key,id])=>[key,pluginText(props.plugin,id)]))
}
function dispose(){
  ++generation
  opening=false
  stream=undefined
  syncStream()
  card?.destroy()
  card=undefined
  queue=Promise.resolve()
}
function fail(error:unknown){
  console.error('Plugin '+props.plugin.id,error)
  failed.value=true
  syncStream()
}
async function open(){
  dispose()
  failed.value=false
  opening=true
  const token=generation
  const {client,plugin}=props
  const request=(action:string,values:Record<string,unknown>)=>
    client.tool('plugin',plugin.id,JSON.stringify({action,values}))
  try {
    if(plugin.renderer!=='divkit')throw Error('Unsupported renderer: '+plugin.renderer)
    const [{mountCard},view]=await Promise.all([import('./divkit'),request('open',{})])
    if(token!==generation||!target.value)return
    strings=view.strings
    card=mountCard(target.value,plugin.id,view.document,{...view.variables,...translations()},(action,values)=>{
      // Preserve click order and ignore replies belonging to a disposed tab.
      queue=queue.then(async()=>{
        if(token!==generation||failed.value)return
        const reply=await request(action,values)
        if(token!==generation)return
        card?.update(reply.variables??{})
        if(reply.stream!==undefined){
          stream=reply.stream
          syncStream()
        }
      }).catch(error=>{if(token===generation)fail(error)})
    })
    card.visibility(active.value)
    stream=view.stream
    syncStream()
  } catch(error){if(token===generation)fail(error)}
  finally{if(token===generation)opening=false}
}
watch(locale,()=>card?.update(translations()))
watch([()=>props.client,()=>props.plugin],()=>{if(active.value)void open();else dispose()})
watch(active,visible=>{
  if(visible&&!card&&!opening)void open()
  else {
    card?.visibility(visible)
    syncStream()
  }
},{immediate:true})
onBeforeUnmount(dispose)
</script>

<template>
  <section role="tabpanel" :id="'panel-plugin-'+plugin.id" :aria-labelledby="'tab-plugin-'+plugin.id">
    <div ref="target"></div>
    <button v-if="failed" @click="open">{{t('Web.DebugFailed')}} · {{t('Button.Refresh')}}</button>
  </section>
</template>
