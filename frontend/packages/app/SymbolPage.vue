<script setup lang="ts">
import {ref,shallowRef,computed,watch} from 'vue'
import type {LockRow} from '../sdk'
import {address,hex,useStream,useActions,type Jump,type Panel} from './debug'
import {t} from './i18n'
import RowBlock from './RowBlock.vue'
const p=defineProps<Panel & {tab:string,jump?:Jump}>()
const emit=defineEmits<{go:[string,number]}>()
const rows=shallowRef<LockRow[]>([]),filter=ref(''),editing=ref(-1),draft=ref(''),copied=ref(-1)
const groups=computed(()=>{
  const key=filter.value.trim().toLowerCase()
  return ['Code','Ram','SFR'].map(id=>({id,items:p.symbols.filter(([s,a,,name])=>id===s&&
    (hex(a).toLowerCase().includes(key)||name.toLowerCase().includes(key))).sort((a,b)=>a[1]-b[1])}))
})
const {act,error}=useActions()
useStream(p.client,'locks',30,()=>p.visible&&p.tab==='locks'?[]:undefined,data=>rows.value=data,error)
watch(()=>p.jump,j=>{if(j?.space===p.tab)filter.value=hex(j.address)},{immediate:true})
function change(a:number,action:string,v=0){
  void act(()=>p.client.tool('lock',a,action,v))
}
function finish(a:number,v:number){
  if(editing.value!==a)return
  editing.value=-1
  if(draft.value===hex(v))return
  void act(()=>p.client.tool('lock',a,'write',address(draft.value,255)))
}
async function copy(a:number){
  try{await navigator.clipboard.writeText(hex(a));copied.value=a}
  catch{error.value='Web.DebugFailed'}
}
</script>
<template>
<section role="tabpanel" :id="'panel-'+tab" :aria-labelledby="'tab-'+tab" class="tools">
  <template v-if="tab==='labels'">
    <div class="bar"><input v-model="filter" :placeholder="t('CodeViewer.Search')" type="search"></div>
    <template v-for="{id,items} in groups" :key="id">
      <details v-if="items.length" open>
        <summary>{{id==='Code'?t('Web.Code'):id==='SFR'?'SFR':t('Label.GeneralHeader')}} · {{items.length}}</summary>
        <RowBlock v-for="n in Math.ceil(items.length/24)" :key="n" :active="visible"
          :estimate="Math.min(24,items.length-(n-1)*24)*52">
          <div v-for="([,a,,name],i) in items.slice((n-1)*24,n*24)" :key="i" class="bar sub">
            <button class="addr" @click="emit('go',id==='Code'?'code':'data',a)">{{hex(a,5)}} ↗</button>
            <span>{{name}}</span>
            <button @click="copy(a)">{{copied===a?'✓':t('Label.Copy')}}</button>
            <button @click="emit('go',id==='Code'?'data':'code',a)">{{id==='Code'?t('Web.memory'):t('Web.Code')}} ↗</button>
          </div>
        </RowBlock>
      </details>
    </template>
  </template>
  <template v-else>
    <form class="bar" @submit.prevent="act(()=>client.tool('lock',address(filter),'add'))">
      <input v-model="filter" maxlength="8" :placeholder="t('AddressWindow.Address')"><button>{{t('AddressWindow.AddBtn')}}</button>
    </form>
    <div v-for="[a,v,locked] in rows" :key="a" class="bar sub">
      <button class="addr" @click="emit('go','data',a)">{{hex(a,5)}} ↗</button>
      <input :value="editing===a?draft:hex(v)" maxlength="2" size="2" @focus="editing=a;draft=hex(v);($event.target as HTMLInputElement).select()"
        @input="draft=($event.target as HTMLInputElement).value" @blur="finish(a,v)" @keydown.enter="($event.target as HTMLInputElement).blur()"
        @keydown.esc="editing=-1;($event.target as HTMLInputElement).blur()">
      <label><input type="checkbox" :checked="locked" @change="change(a,locked?'track':'freeze',v)">{{t('AddressWindow.Fixed')}}</label>
      <button @click="change(a,'delete')">{{t('MemBP.Delete')}}</button>
    </div>
  </template>
  <p v-if="error" role="alert">{{t(error)}}</p>
</section>
</template>
