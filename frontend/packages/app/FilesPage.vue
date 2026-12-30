<script setup lang="ts">
import {copyText} from './clipboard'
import {computed,ref,shallowRef} from 'vue'
import type {DebugTools} from '../sdk'
import {useActions,useStream,hex,type Panel} from './debug'
import {t} from './i18n'

const p=defineProps<Panel>()
defineEmits<{go:[string,number]}>()
const data=shallowRef<DebugTools['files']>()
const path=ref([{at:0,count:0,name:''}])
const dir=computed(()=>path.value[path.value.length-1])
const decoder=new TextDecoder()
const copied=ref(-1)
const {act,error}=useActions()
function navigate(index:number,at?:number,count=0,name=''){
  data.value=undefined
  copied.value=-1
  path.value.splice(index+1)
  if(at)path.value.push({at,count,name})
}
function copy(at:number){
  void act(async()=>{
    await copyText(hex(at,6))
    copied.value=at
    setTimeout(()=>{if(copied.value===at)copied.value=-1},1200)
  })
}
useStream(p.client,'files',5,()=>p.visible?[dir.value.at,dir.value.count]:undefined,value=>data.value=value,error)
</script>
<template>
<section role="tabpanel" class="tools" id="panel-files" aria-labelledby="tab-files">
  <div class="bar">
    <button :disabled="path.length===1" @click="navigate(path.length-2)">← {{t('5800FS.Back')}}</button>
    <button v-for="(folder,i) in path" :key="folder.at" @click="navigate(i)">{{folder.name||'/'}}</button>
    <code v-if="data">{{hex(data.at,6)}}</code>
  </div>
  <p v-if="error" role="alert">{{t(error)}}</p>
  <table class="analysis-table">
    <thead><tr><th>{{t('5800FS.Name')}}</th><th>{{t('5800FS.Length')}}</th><th>{{t('VarWindow.Addr')}}</th><th/></tr></thead>
    <tbody><tr v-for="([name,at,count,folder,valid],i) in data?.rows" :key="i">
      <td><button :disabled="!valid || folder && path.some(d=>d.at===at)" :title="hex(at,6)"
        @click="folder?navigate(path.length-1,at,count,decoder.decode(name)):copy(at)">{{decoder.decode(name)}}{{folder?'/':''}}</button></td>
      <td>{{count}}</td>
      <td><button class="addr" :disabled="!valid" @click="$emit('go','PRam',at)">{{hex(at,6)}} ↗</button></td>
      <td><button :disabled="!valid" @click="copy(at)">{{copied===at?'✓':t('Label.Copy')}}</button></td>
    </tr></tbody>
  </table>
</section>
</template>
