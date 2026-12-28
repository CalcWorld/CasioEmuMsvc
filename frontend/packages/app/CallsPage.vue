<script setup lang="ts">
import {computed,ref,shallowRef,watch} from 'vue'
import type {DebugTools} from '../sdk'
import {address,hex,useActions,useStream,type Panel} from './debug'
import VirtualRows from './VirtualRows.vue'
import {t} from './i18n'

const p=defineProps<Panel>()
defineEmits<{go:[string,number]}>()
const {act,error}=useActions()
const data=shallowRef<DebugTools['calls']>()
const pc=ref<number|null>(null),first=ref(0),start=ref(0),loaded=ref(0)
const stack=ref<string>(),selected=ref(-1)
const filters=ref([{key:'CallAnalysis.CallerFilter',enabled:false,value:''},{key:'CallAnalysis.CalleeFilter',enabled:false,value:''}])
const symbols=computed(()=>new Map(p.symbols.filter(s=>s[0]==='Code').map(s=>[s[1],s[3]])))
const ti=computed(()=>p.caps.spaces.some(([name])=>name==='WRAM'))
const pair=(v:number)=>ti.value?hex((v&15)|((v>>>8)&15)<<4,4):hex(v&65535,4)
let summaryRow=0
function view(target:number|null){
  if(pc.value===null)summaryRow=first.value
  pc.value=target
  first.value=target===null?summaryRow:0
  start.value=Math.max(0,first.value-64)
  stack.value=undefined
  selected.value=-1
  data.value=undefined
}
watch(first,row=>{
  if(row<start.value+32 || row>=start.value+144)start.value=Math.max(0,row-64)
})
useStream(p.client,'calls',10,()=>p.visible?[pc.value,start.value]:undefined,(d,[target,base])=>{
  if(data.value && d.epoch!==data.value.epoch && target!==null){view(null);return}
  if(d.active){
    const values=[d.caller,d.callee]
    filters.value.forEach((filter,i)=>{
      const n=values[i]
      filter.enabled=n!==null
      if(n!==null)filter.value=hex(n,5)
    })
  }
  data.value=d
  loaded.value=base
},error)
function control(op:string){
  void act(async()=>{
    const args=op==='start'?filters.value.map(f=>f.enabled?address(f.value):null):[]
    await p.client.tool('callControl',op,...args)
    if(op!=='stop' && pc.value!==null)view(null)
  })
}
function showStack(row:number){
  const epoch=data.value!.epoch,target=pc.value!
  selected.value=row
  stack.value=undefined
  void act(async()=>{
    const result=await p.client.tool('callStack',epoch,target,row)
    if(epoch===data.value?.epoch && target===pc.value && row===selected.value)stack.value=result
  })
}
function line(row:number){
  const item=data.value?.rows[row-loaded.value]
  return item?[item]:[]
}
</script>
<template>
<section class="tools analysis-view" role="tabpanel" id="panel-calls" aria-labelledby="tab-calls">
  <div class="bar">
    <button class="primary" :disabled="!data" @click="control(data?.active?'stop':'start')">{{t(data?.active?'CallAnalysis.Stop':'CallAnalysis.StartRec')}}</button>
    <button @click="control('clear')">{{t('CallAnalysis.Clear')}}</button>
    <label v-for="f in filters" :key="f.key">
      <input type="checkbox" v-model="f.enabled" :disabled="data?.active">{{t(f.key)}}
      <input size="7" v-model="f.value" :disabled="!f.enabled || data?.active" placeholder="HEX">
    </label>
  </div>
  <p role="alert" v-if="error||data?.full">{{t(error||'Web.CallFull')}}</p>
  <div class="bar" v-if="pc!==null">
    <button @click="view(null)">← {{t('CallAnalysis.Function')}}</button>
    <button class="addr" @click="$emit('go','code',pc)">{{hex(pc,5)}} ↗</button>
    {{symbols.get(pc)}} · {{data?.count}}
  </div>
  <template v-if="data">
    <div class="summary" v-if="pc===null"><b>{{t('CallAnalysis.Function')}}</b><b>{{t('CallAnalysis.CallCount')}} · {{data.total}}</b></div>
    <VirtualRows v-model:first="first" :total="data.count" :row-height="28">
      <template #default="{row}">
        <template v-for="[a,v] in line(row)" :key="0">
          <div class="summary" v-if="pc===null">
            <button class="addr" @click="$emit('go','code',a)">{{hex(a,5)}} ↗</button>
            <button class="open" @click="view(a)"><strong>{{v}} ›</strong> {{symbols.get(a)}}</button>
          </div>
          <div class="detail" v-else :class="{selected:row===selected}">
            <span>#{{row}}</span>
            <button @click="showStack(row)">{{t('CallAnalysis.Stacktrace')}}</button>
            <button class="addr" :title="t('CallAnalysis.Caller')" @click="$emit('go','code',a)">LR {{hex(a,5)}} ↗</button>
            <span v-if="caps.trace">ACC {{hex(v)}}</span>
            <template v-else>
              <span v-for="i in 4" :key="i">R{{i-1}} {{hex((v>>>((i-1)*8))&255)}}</span>
              <span>{{ti?'P0':'ER0'}} {{pair(v)}}</span><span>{{ti?'P2':'ER2'}} {{pair(v>>>16)}}</span>
            </template>
          </div>
        </template>
      </template>
    </VirtualRows>
  </template>
  <div v-if="stack!==undefined" class="sub">
    <button @click="stack=undefined;selected=-1">{{t('CallAnalysis.Close')}}</button> #{{selected}}
    <pre>{{stack||'—'}}</pre>
  </div>
</section>
</template>
<style scoped>
.summary,.detail {display:flex;gap:10px;align-items:center;height:28px;padding:0 6px}
.summary>*:first-child {min-width:10ch;text-align:left}
.detail>span:first-child {min-width:6ch}
.summary button,.detail button {padding:2px 6px;line-height:19px}
.summary .open {flex:1;text-align:left;background:none}
.summary .open strong {display:inline-block;min-width:8ch;color:var(--accent)}
.summary:has(button):hover {background:var(--subtle)}
.selected {background:var(--selected)}
pre {max-height:22vh}
</style>
