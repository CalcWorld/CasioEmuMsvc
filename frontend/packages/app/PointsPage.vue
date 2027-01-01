<script setup lang="ts">
import {ref,shallowRef,watch} from 'vue'
import {address,hex,registerHex,usePage,useStream,type Jump,type Panel} from './debug'
import type {DataPoint,ExecPoint,Hit,PointList} from '../sdk'
import {t} from './i18n'
import RowBlock from './RowBlock.vue'
const p=defineProps<Panel & {jump?:Jump}>()
const emit=defineEmits<{go:[string,number]}>()
const data=shallowRef<PointList>(),hits=shallowRef<Hit[]>([]),selected=ref<DataPoint>()
function hitRegister(name:string,value:number,registers:Record<string,number>){
  // Snapshots omit write masks. Recover the ePS indirect address mode from FSR.
  const ram=name.startsWith('INDF') && (registers['FSR'+name.slice(4)]&128)
  return registerHex(name,value,p.caps,ram?0x7fff:undefined)
}
const expanded=ref(new Set<number>())
watch(()=>[selected.value?.[0],selected.value?.[1]] as const,([a,w],[oldA,oldW])=>{
  if(a!==oldA||w!==oldW)expanded.value.clear()
})
function toggleHit(count:number,event:Event){
  const el=event.currentTarget as HTMLDetailsElement
  if(!el.isConnected)return
  if(el.open)expanded.value.add(count)
  else expanded.value.delete(count)
}
const mode=ref('memory'),input=ref(''),stop=ref(true),cmp=ref(0),sp=ref('')
const {act,refresh,error}=usePage(p,async()=>{
  const b=selected.value
  if(mode.value!=='memory'||!b){hits.value=[];return}
  const rows=await p.client.tool('hits',b[0],b[1])
  if(selected.value?.[0]===b[0]&&selected.value[1]===b[1]){
    hits.value=rows
    if(expanded.value.size){
      const retained=new Set(rows.map(h=>h.count))
      for(const count of expanded.value)if(!retained.has(count))expanded.value.delete(count)
    }
  }
})
useStream(p.client,'points',30,()=>p.visible?[]:undefined,state=>{
  if(data.value?.compare!==state.compare||data.value?.target!==state.target){
    cmp.value=state.compare;sp.value=hex(state.target,4)
  }
  data.value=state
  const prev=selected.value
  const b=state.memory.find(b=>b[0]===prev?.[0]&&b[1]===prev[1])??state.memory[0]
  selected.value=b
  if(b?.[0]!==prev?.[0]||b?.[1]!==prev?.[1]||b?.[8]!==prev?.[8])void refresh()
},error)
watch(()=>p.jump,j=>{
  if(j?.space!=='points')return
  if(j.address>=0)input.value=hex(j.address,5)
  mode.value=j.kind??'memory'
  selected.value=[j.address,!!j.write,true,true,false,0,255,0,0]
  void refresh()
},{immediate:true})
function save(b:DataPoint,remove=false){
  selected.value=b
  return p.client.tool('break',b[0],b[1],remove,b[2],b[3],b[4],b[5],b[6],b[7])
}
function exec(b:ExecPoint,remove=false){return p.client.tool('exec',b[0],remove,b[1],b[2])}
function clearRecords(){
  const b=selected.value
  if(!b)return
  void act(()=>p.caps.advanced?p.client.tool('clear'):p.client.tool('clear',b[0],b[1]))
}
function add(w:boolean){
  void act(async()=>{
    const a=address(input.value)
    if(mode.value==='execution')await exec([a,true,0,0])
    else await save([a,w,true,stop.value,false,0,255,0,0])
  })
}
const value=(e:Event)=>(e.target as HTMLInputElement).value
function skip(b:ExecPoint,e:Event) {
  const n=Number(value(e))
  void act(()=>exec([b[0],b[1],n,0]))
}
function change(b:DataPoint,i:number,e:Event){
  void act(async()=>{
    const copy=Object.assign([...b],{[i]:i<=4?!b[i]:i===7?Number(value(e)):address(value(e),255)}) as DataPoint
    await save(copy)
  })
}
</script>
<template>
<section id="panel-points" role="tabpanel" aria-labelledby="tab-points" class="tools">
  <div class="bar">
    <button v-for="id in caps.locks?['memory','execution','register']:['memory','execution']" :key="id"
      :class="{primary:mode===id}" @click="mode=id;refresh()">{{t('Web.'+id)}}</button>
  </div>
  <form v-if="mode==='register'" class="bar" @submit.prevent="act(()=>client.tool('compare',cmp,address(sp)))">
    {{caps.architecture==='ePS'?'STKPTR':'SP'}}
    <select v-model="cmp"><option v-for="(s,i) in ['—','=','≠','>','<','≥','≤']" :key="i" :value="i">{{s}}</option></select>
    <input size="5" v-model="sp" maxlength="4"><button>↵</button>
  </form>
  <div v-else class="bar">
    <input v-model="input" maxlength="8" size="8" :placeholder="t('AddressWindow.Address')" @keydown.enter="add(false)">
    <template v-if="mode==='memory'">
      <button @click="add(false)">+ {{t('Web.Read')}}</button><button @click="add(true)">+ {{t('Web.Write')}}</button>
      <label><input type="checkbox" v-model="stop">{{t('MemBP.BreakWhenHit')}}</label>
    </template>
    <button v-else @click="add(false)">{{t('MemBP.AddAddr')}}</button>
  </div>
  <template v-if="mode==='execution'">
    <div class="bar sub" v-for="b in data?.exec" :key="b[0]">
      <input type="checkbox" :aria-label="hex(b[0],5)" :checked="b[1]" @change="act(()=>exec([b[0],!b[1],b[2],0]))">
      <button class="addr" @click="emit('go','code',b[0])">{{hex(b[0],5)}} ↗</button>
      <label>{{t('Web.Skip')}}<input type="number" min="0" max="16777215" :value="b[2]" @change="skip(b,$event)"></label>
      × {{b[3]}} <button @click="act(()=>exec(b,true))">{{t('MemBP.Delete')}}</button>
    </div>
  </template>
  <template v-if="mode==='memory'">
    <div v-for="b in data?.memory" :key="b[0]+'-'+b[1]" class="bar sub">
      <input type="checkbox" :checked="b[2]" @change="change(b,2,$event)">
      <button :class="{primary:selected?.[0]===b[0]&&selected[1]===b[1]}" @click="selected=b;refresh()">{{b[1]?'W':'R'}} {{hex(b[0],5)}} × {{b[8]}}</button>
      <button @click="emit('go','data',b[0])">↗</button>
      <label><input type="checkbox" :checked="b[3]" @change="change(b,3,$event)">{{t('MemBP.BreakWhenHit')}}</label>
      <template v-if="caps.advanced">
        <label><input type="checkbox" :checked="b[4]" @change="change(b,4,$event)">{{t('AddressWindow.Value')}}</label>
        <template v-if="b[4]">
          <input size="2" maxlength="2" :value="hex(b[5])" @change="change(b,5,$event)">
          <label>{{t('Web.Mask')}}<input size="2" maxlength="2" :value="hex(b[6])" @change="change(b,6,$event)"></label>
        </template>
      </template>
      <label>{{t('Web.Skip')}}<input type="number" min="0" :value="b[7]" @change="change(b,7,$event)"></label>
      <button @click="act(()=>save(b,true))">{{t('MemBP.Delete')}}</button>
    </div>
    <div v-if="selected" class="bar">{{selected[1]?'W':'R'}} {{hex(selected[0],5)}} <button @click="clearRecords">{{t('MemBP.ClearRec')}}</button></div>
    <RowBlock v-for="n in Math.ceil(hits.length/12)" :key="n" :active="visible"
      :estimate="Math.min(12,hits.length-(n-1)*12)*88">
      <div v-for="h in hits.slice((n-1)*12,n*12)" :key="h.count" class="sub">
        <div class="bar">#{{h.count}} <button class="addr" @click="emit('go','code',h.pc)">PC {{hex(h.pc,5)}} ↗</button>
        <code v-if="h.value!==null">{{hex(h.value)}}</code></div>
        <details v-if="h.registers" :open="expanded.has(h.count)" @toggle="toggleHit(h.count,$event)">
          <summary>{{t('MemBP.ViewCallstack')}}</summary>
          <template v-if="expanded.has(h.count)">
            <pre>{{h.stack}}</pre><code v-for="(v,k) in h.registers" :key="k">{{k}}={{hitRegister(k,v,h.registers)}} </code>
          </template>
        </details>
      </div>
    </RowBlock>
  </template>
  <p v-if="error" role="alert">{{t(error)}}</p>
</section>
</template>
