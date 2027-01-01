<script setup lang="ts">
import {ref,shallowRef,computed,watch} from 'vue'
import type {WatchState,Space} from '../sdk'
import {hex,useStream,useActions,type Panel} from './debug'
import {t} from './i18n'
import VirtualRows from './VirtualRows.vue'
import MemoryPage from './MemoryPage.vue'
const p=defineProps<Panel>()
const emit=defineEmits<{go:[string,number,string?,boolean?]}>()
const state=shallowRef<WatchState>(),range=ref(128),show=ref(false),trace=ref(false),offset=ref(0)
const rangeDraft=ref<number|string>(range.value)
watch(range,n=>rangeDraft.value=n)
const records=shallowRef<{at:number,total:number,rows:number[][]}>()
const ram=computed<Space|undefined>(()=>{
  const s=p.caps.spaces.find(s=>s[0]==='Ram')
  const sp=p.caps.architecture==='ePS'?0:state.value?.sp
  if(!s||sp===undefined||sp<s[1]||sp>=s[1]+s[2])return
  return [s[0],sp,s[2]+s[1]-sp,s[3],s[4]]
})
const {act,error}=useActions()
useStream(p.client,'watch',()=>p.focused?60:30,()=>p.visible?[]:undefined,data=>state.value=data,error)
const traceStart=ref(0)
watch(offset,n=>{
  if(n<traceStart.value+32||n>=traceStart.value+208)traceStart.value=Math.max(0,n-96)
})
useStream(p.client,'trace',10,()=>p.visible&&trace.value?[traceStart.value]:undefined,
  (data,[at])=>records.value={at,...data},error)
const emptyTrace=[-1,0,0,0,0,0,0]
function traceRow(i:number){
  const r=records.value
  return r?.rows[i-r.at]??emptyTrace
}
function resizeRange(event:Event){
  const field=event.target as HTMLInputElement
  range.value=Math.min(2048,Math.max(64,Math.round(field.valueAsNumber||128)))
  rangeDraft.value=range.value
}
function record(enabled:boolean,cap:number,clear=false){
  void act(()=>p.client.tool('record',enabled,cap,clear))
}
const ti=computed(()=>p.caps.architecture==='T4x')
const names=computed(()=>new Map(p.symbols.filter(s=>s[0]==='Code').map(s=>[s[1],s[3]])))
</script>
<template>
<div v-if="state" class="tools watch-more">
  <div class="bar">
    <button class="addr" @click="emit('go','code',state.pc)">PC {{hex(state.pc,ti?4:5)}} ↗</button>
    <span>{{state.mode}}</span>
    <span v-if="frame.paused&&state.reason">{{t('Web.'+state.reason)}}</span>
    <span v-if="state.pending!==undefined">IRQ {{hex(state.pending)}}</span>
    <span v-if="state.instructions!==undefined">{{t('CodeViewer.Inst')}} {{state.instructions}} · {{t('Web.Cycles')}} {{state.cycles}}</span>
  </div>
  <details open><summary>{{t('Web.Stack')}} · {{state.stack.length}}</summary>
    <div class="bar sub" v-for="([pc,lr,sp,kind,x,y],i) in state.stack" :key="i">
      {{kind}} <button class="addr" @click="emit('go','code',pc)">{{names.get(pc)}} {{hex(pc,ti?4:5)}} ↗</button>
      <span v-if="lr===0xffffff">{{t('WatchWindow.LrDestroyed')}}</span>
      <button v-else-if="lr!==null" class="addr" @click="emit('go','code',lr)">LR {{hex(lr,ti?4:5)}} ↗</button>
      <code>SP {{hex(sp,ti?2:4)}}</code><code v-if="x!==undefined&&y!==undefined">ER0 {{hex(x,4)}} ER2 {{hex(y,4)}}</code>
    </div>
  </details>
  <details v-if="ram" @toggle="show=($event.target as HTMLDetailsElement).open"><summary>{{t('WatchWindow.StackMemViewRange')}}</summary>
    <div class="bar"><input type="range" min="64" max="2048" step="16" v-model.number="range">
      <input type="number" min="64" max="2048" step="16" :aria-label="t('WatchWindow.StackMemViewRange')" v-model="rangeDraft"
        @change="resizeRange" @keydown.enter="($event.target as HTMLInputElement).blur()"></div>
    <MemoryPage v-if="show" v-bind="p" :space="ram" :stack="range" @go="(s,a,k,w)=>emit('go',s,a,k,w)"/>
  </details>
  <details v-if="caps.limits.traceCapacity" @toggle="trace=($event.target as HTMLDetailsElement).open"><summary>{{t('Web.Trace')}}</summary>
    <div class="bar">
      <input type="checkbox" :checked="state.trace" @change="record(!state.trace,state.capacity)">
      <input type="number" :min="caps.limits.traceCapacity[0]" :max="caps.limits.traceCapacity[1]" :key="state.capacity" :defaultValue="state.capacity" @change="record(state.trace,+($event.target as HTMLInputElement).value)">
      <button @click="offset=0;record(state.trace,state.capacity,true)">{{t('MemBP.ClearRec')}}</button>
      {{records?.total}}
    </div>
    <div class="trace-row"><b>#</b><b>{{t('Web.Cycles')}}</b><b>PC</b><b>OP</b><b>→ PC</b><b>A</b><b>STATUS</b></div>
    <VirtualRows v-model:first="offset" class="trace-list" :total="records?.total??0" :row-height="32">
      <template #default="{row}">
        <div class="trace-row" v-for="[n,c,a,op,b,v,s] in [traceRow(row)]" :key="0"
          :data-line="row" :style="{visibility:n<0?'hidden':undefined}">
            <span>{{n}}</span><span>{{c}}</span><button @click="emit('go','code',a)">{{hex(a,5)}}</button>
            <span>{{hex(op,8)}}</span><button @click="emit('go','code',b)">{{hex(b,5)}}</button>
            <span>{{hex(v)}}</span><span>{{hex(s)}}</span>
        </div>
      </template>
    </VirtualRows>
  </details>
  <p v-if="error" role="alert">{{t(error)}}</p>
</div>
</template>
