<script setup lang="ts">
import {computed,ref,shallowRef,watch,nextTick,onBeforeUnmount} from 'vue'
import {address,hex,useActions,useStream,useHighlights,type Jump,type Panel} from './debug'
import type {Space,LiveData} from '../sdk'
import VirtualRows from './VirtualRows.vue'
import MemoryRow from './MemoryRow.vue'
import type {MemoryCell} from './memory-cells'
import {t} from './i18n'
const p=defineProps<Panel & {space:Space,execution?:LiveData['position'],jump?:Jump,stack?:number}>()
const emit=defineEmits<{go:[string,number,string?,boolean?]}>()
const [name,,,bits,mapped]=p.space
const cols=ref(innerWidth<520?8:16),ascii=ref(innerWidth>=520),grey=ref(true),upper=ref(true)
const hexii=ref(false),preview=ref(true),type=ref('Uint8'),little=ref(true),options=ref(false)
const input=ref(''),draft=ref(''),editing=ref(-1),menu=ref(false)
const grid=ref<InstanceType<typeof VirtualRows>>()
const base=ref(p.space[1]),sel=ref(base.value),first=ref(0),capacity=ref(0)
const end=computed(()=>Math.min(p.space[1]+p.space[2],base.value+(p.stack??p.space[2])))
const total=computed(()=>Math.ceil((end.value-base.value)/cols.value))
const start=computed(()=>base.value+first.value*cols.value)
const canWrite=computed(()=>p.frame.paused||p.caps.liveMemory)
const page=shallowRef<LiveData['memory'] & {at:number}>()
// RAM heat has wall-clock expiry even at a breakpoint. Register highlights
// intentionally still preserve the last step on pause.
const changed=useHighlights<number>(()=>false,1000)
const display=(n:number)=>upper.value?hex(n,bits/4):hex(n,bits/4).toLowerCase()
const char=(b:number)=>b>=32&&b<127?String.fromCharCode(b):'.'
const show=(v:number)=>!hexii.value?display(v):v===0?'  ':v===255?'##':char(v)==='.'?display(v):'.'+char(v)
// Match GetCommonMemLabels declaration order, independent of the viewport.
const spans=computed(()=>p.symbols.filter(l=>
  mapped?l[0]==='Ram'||(l[0]==='SFR'&&l[2]<=512):name==='Rom'&&l[0]==='Code'
).map((l,i)=>{
  const from=mapped?l[1]:romOffset(l[1])
  return {from,end:from+(mapped?l[2]:2),label:l[3],alternate:i%2===1}
}))
function romOffset(addr:number){
  if(p.caps.unit==='word')return addr*2
  if(addr>=0x70000&&addr<0x72000&&p.space[2]===0x60000)return addr-0x12000
  return addr
}
const symbol=(a:number)=>spans.value.find(l=>l.from<=a&&a<l.end)
function byte(a:number){
  const r=page.value
  return r?.data[a-r.at]
}
const pointers=computed(()=>{
  const r=page.value,marks=new Map<number,string>()
  function mark(a:number,label:string){
    const old=marks.get(a)
    marks.set(a,old?old+' · '+label:label)
  }
  if(r&&mapped){
    if(r.sp!==undefined)mark(r.sp,'SP')
    if(r.cursor!==undefined)mark(r.cursor,'▏')
  }
  if(p.execution){
    const r=p.execution
    const shift=name==='Flash'&&!p.caps.advanced?0x80000:0
    if(r.lr!==undefined)mark(romOffset(r.lr)-shift,'LR')
    mark(romOffset(r.pc)-shift,'PC')
  }
  return marks
})
const types=['Uint8','Int8','Uint16','Int16','Uint32','Int32','BigUint64','BigInt64','Float32','Float64']
const number=computed(()=>{
  const r=page.value
  if(!r)return '—'
  const pos=sel.value-r.at,len=Number(type.value.match(/\d+/)?.[0])/8
  if(pos<0||pos+len>r.data.length)return '—'
  const view=new DataView(r.data.buffer,r.data.byteOffset,r.data.byteLength)
  const bytes=Array.from(r.data.slice(pos,pos+len))
  if(little.value)bytes.reverse()
  return String(Reflect.get(view,'get'+type.value).call(view,pos,little.value))+'  ·  '+bytes.map(v=>hex(v)).join('')+'  ·  '+bytes.map(v=>v.toString(2).padStart(8,'0')).join(' ')
})
// Keep an overlapping read window around the visible cells. Never bind a
// response to the current offset; its original address travels with it.
const windowSize=computed(()=>Math.min(4096,Math.max(512,(capacity.value+3)*cols.value*3)))
const {act,error}=useActions()
const windowRange=shallowRef<[string,number,number]>()
let scheduled=0,focusAfterRead=-1
useStream(p.client,'memory',()=>p.focused?60:30,()=>p.visible?windowRange.value:undefined,(r,[,at])=>{
  const previous=page.value,marks=changed.value
  let diff:Map<number,number>|undefined
  // Only clone the highlight map when a value actually changes or leaves the
  // overlapping read window. New addresses are not writes.
  if(previous){
    const now=performance.now(),from=Math.max(at,previous.at)
    const to=Math.min(at+r.data.length,previous.at+previous.data.length)
    for(let a=from;a<to;a++)if(r.data[a-at]!==previous.data[a-previous.at]){
      (diff??=new Map(marks)).set(a,now)
    }
    if(previous.at!==at||previous.data.length!==r.data.length){
      for(const a of marks.keys())if(a<at||a>=at+r.data.length)(diff??=new Map(marks)).delete(a)
    }
  }
  if(diff)changed.value=diff
  page.value={...r,at}
  if(focusAfterRead>=0&&byte(focusAfterRead)!==undefined){
    if(p.visible)focusCell(focusAfterRead)
    focusAfterRead=-1
  }
},error)
function updateRange(){
  scheduled=0
  if(!capacity.value)return
  const length=windowSize.value
  const at=Math.max(base.value,Math.min(start.value-Math.floor(length/3),end.value-length))
  const count=Math.min(end.value-at,length)
  if(count<=0)windowRange.value=undefined
  else if(windowRange.value?.[1]!==at||windowRange.value[2]!==count)windowRange.value=[name,at,count]
}
function ensure(){
  const range=windowRange.value,margin=Math.floor(windowSize.value/6)
  if(!range || Math.max(base.value,start.value-margin)<range[1] ||
      Math.min(end.value,start.value+(capacity.value+2)*cols.value+margin)>range[1]+range[2]){
    if(!scheduled)scheduled=requestAnimationFrame(updateRange)
  }
}
onBeforeUnmount(()=>cancelAnimationFrame(scheduled))
watch(start,ensure)
watch([base,capacity,end,cols],updateRange,{immediate:true})
function focusCell(a:number){
  void nextTick(()=>grid.value?.root?.querySelector<HTMLInputElement>('[data-addr="'+a+'"]')?.focus({preventScroll:true}))
}
function leave(){
  const el=document.activeElement
  if(el instanceof HTMLInputElement && grid.value?.root?.contains(el))el.blur()
  focusAfterRead=-1
}
function move(a:number,focus=false){
  if(a<base.value||a>=end.value){error.value='Web.Invalid';return}
  const row=Math.floor((a-base.value)/cols.value)
  sel.value=a
  if(grid.value)grid.value.reveal(row,!focus)
  else first.value=row
  if(focus){
    if(byte(a)!==undefined)focusCell(a)
    else focusAfterRead=a
  }
  ensure()
}
watch(()=>p.jump,j=>{if(!p.stack&&j?.space===name)move(j.address)},{immediate:true})
watch([()=>p.space[1],editing],([a,edit])=>{
  if(p.stack&&edit<0&&base.value!==a){
    const offset=sel.value-base.value
    base.value=a;sel.value=Math.min(end.value-1,a+offset)
  }
})
watch(cols,(n,old)=>grid.value?.reveal(Math.floor(first.value*old/n),true))
let dirty=false
watch(canWrite,()=>{editing.value=-1;leave()})
function select(e:FocusEvent,a:number){
  sel.value=a
  menu.value=false
  const v=byte(a)
  if(!canWrite.value||v===undefined)return
  dirty=false
  editing.value=a
  draft.value=display(v)
  ;(e.target as HTMLInputElement).select()
}
function finish(a:number){
  if(editing.value!==a)return
  editing.value=-1
  const text=draft.value
  if(!dirty||!canWrite.value||!text || Number.parseInt(text,16)===byte(a))return
  void act(()=>p.client.tool('poke',name,a,address(text,(1<<bits)-1)))
}
function key(e:KeyboardEvent,a:number){
  const delta:Record<string,number>={ArrowUp:-cols.value,ArrowDown:cols.value,ArrowLeft:-1,ArrowRight:1,Enter:1,
    PageDown:capacity.value*cols.value,PageUp:-capacity.value*cols.value,Home:base.value-a,End:end.value-1-a}
  if(e.key==='Escape'){editing.value=-1;(e.target as HTMLInputElement).blur();return}
  if(!(e.key in delta))return
  e.preventDefault()
  finish(a)
  ;(e.target as HTMLInputElement).blur()
  move(Math.min(end.value-1,Math.max(base.value,a+delta[e.key])),true)
}
function edit(e:Event,a:number){
  if(editing.value!==a||!canWrite.value)return
  dirty=true
  const el=e.target as HTMLInputElement
  draft.value=el.value=el.value.replace(/[^a-f0-9]/gi,'')
  if(draft.value.length===bits/4){
    finish(a)
    el.blur()
    if(a+1<end.value)move(a+1,true)
  }
}
// Resolve symbols only when the viewport moves, not on every CPU update.
const visibleSymbols=computed(()=>{
  const from=start.value,to=from+capacity.value*cols.value
  const result=new Map<number,(typeof spans.value)[number]>()
  for(const span of spans.value){
    const last=Math.min(to,span.end)
    for(let a=Math.max(from,span.from);a<last;a++)if(!result.has(a))result.set(a,span)
  }
  return result
})
// A row and its unchanged cells retain identity across incoming snapshots.
// Only the bounded visible rows become VNodes; the read window stays larger
// for smooth scrolling. Keep actual input elements for keyboard/IME editing.
const rows=computed<Map<number,MemoryCell[]>>(previous=>{
  if(!p.visible)return new Map()
  const result=new Map<number,MemoryCell[]>(),raw=page.value,marks=changed.value
  const pm=pointers.value,labels=visibleSymbols.value
  const width=cols.value,format=(upper.value?1:0)|(hexii.value?2:0)
  const selected=sel.value,edit=editing.value,typed=draft.value,limit=end.value
  for(let row=first.value;row<first.value+capacity.value;row++){
    const from=base.value+row*width
    if(from>=limit)break
    const old=previous?.get(row)
    let same=old?.length===width
    const cells=Array.from({length:width},(_,i)=>{
      const a=from+i,valid=a<limit,v=valid&&raw?raw.data[a-raw.at]:undefined
      const marker=pm.get(a),span=labels.get(a),label=span?.label,alternate=span?.alternate
      const chosen=selected===a,dim=grey.value&&v===0,changed=marks.has(a),editing=edit===a?typed:undefined
      const cell=old?.[i]
      if(cell&&cell.a===a&&cell.valid===valid&&cell.v===v&&cell.marker===marker&&cell.label===label&&
        cell.alternate===alternate&&cell.chosen===chosen&&cell.dim===dim&&cell.changed===changed&&
        cell.format===format&&cell.editing===editing)return cell
      same=false
      const addr=hex(a,5),sp=marker?.split(' · ').includes('SP')??false
      return {a,valid,v,marker,label,alternate,chosen,dim,changed,format,editing,sp,addr,
        title:[addr,marker,label].filter(Boolean).join(' · '),text:editing??(v===undefined?'':show(v)),
        character:v===undefined?' ':char(v)}
    })
    result.set(row,same?old!:cells)
  }
  return result
})
function codeAddress(){
  const a=sel.value
  if(name==='Flash'&&!p.caps.advanced)return a+0x80000
  if(name==='Rom'&&!p.caps.advanced&&a>=0x5e000&&a<0x60000)return a+0x12000
  return Math.floor(a/(p.caps.unit==='word'&&!mapped?2:1))
}
function monitor(write:boolean){
  const a=sel.value
  void act(async()=>{
    const points=await p.client.tool('points')
    if(!points.memory.some(b=>b[0]===a&&b[1]===write))await p.client.tool('break',a,write,false,true,false,false,0,255,0)
    menu.value=false;emit('go','points',a,'memory',write)
  })
}
</script>
<template>
<component :is="stack?'div':'section'" :id="stack?undefined:'panel-'+name" :role="stack?undefined:'tabpanel'" :aria-labelledby="stack?undefined:'tab-'+name" class="tools mem-view">
  <div class="bar">
    <template v-if="!stack">
      <form @submit.prevent="act(async()=>move(address(input)))"><input v-model="input" :placeholder="hex(sel,5)" size="7" maxlength="8" :aria-label="t('AddressWindow.Address')"><button>↵</button></form>
    </template>
    <button @click="options=!options">{{t('HexEditor.Options')}}</button>
    <button @click="menu=!menu">{{hex(sel,5)}} ⋯</button>
    <button v-if="!canWrite" @click="client.pause(true)">{{t('WatchWindow.Pause')}}</button>
    <small>{{pointers.get(sel)}} {{symbol(sel)?.label}}</small>
  </div>
  <div v-if="options" class="bar">
    <select v-model="cols"><option v-for="n in 29" :key="n" :value="n+3">{{t('HexEditor.ContextMenu.NCols').replace('%d',String(n+3))}}</option></select>
    <label><input type="checkbox" v-model="ascii">ASCII</label>
    <label><input type="checkbox" v-model="hexii">HexII</label>
    <label><input type="checkbox" v-model="grey">{{t('HexEditor.ContextMenu.GreyOutZeros')}}</label>
    <label><input type="checkbox" v-model="upper">{{t('HexEditor.ContextMenu.UppercaseHex')}}</label>
    <label><input type="checkbox" v-model="preview">{{t('HexEditor.ContextMenu.ShowDataPreview')}}</label>
  </div>
  <div v-if="menu" class="bar sub">
    <template v-if="mapped">
      <button v-if="caps.bitmap" @click="emit('go','bitmap',sel)">{{t('Web.Bitmap')}} ↗</button>
      <button @click="monitor(false)">{{t('HexEditors.ContextMenu.MonitorRead')}}</button>
      <button @click="monitor(true)">{{t('HexEditors.ContextMenu.MonitorWrite')}}</button>
      <button v-if="caps.locks" @click="emit('go','locks',sel)">{{t('Web.Locks')}}</button>
    </template>
    <button @click="emit('go','code',codeAddress())">{{t('Web.Code')}} ↗</button>
    <button v-if="stack" @click="emit('go',name,sel)">{{name}} ↗</button>
  </div>
  <VirtualRows ref="grid" class="hex-view" v-model:first="first" :total="total"
    :editing-row="editing<0?undefined:Math.floor((editing-base)/cols)" @capacity="capacity=$event" @before-move="leave">
    <template #default="{row}">
      <MemoryRow v-if="rows.size" :cells="rows.get(row)??[]" :address="base+row*cols" :name="name" :bits="bits" :ascii="ascii" :can-write="canWrite"
        @select="select" @edit="edit" @finish="finish" @key="key" @context="a=>{sel=a;menu=true}" @move="a=>move(a,true)"/>
    </template>
  </VirtualRows>
  <div v-if="preview" class="bar preview">
    <select v-model="type"><option v-for="v in types" :key="v">{{v}}</option></select>
    <select v-model="little"><option :value="true">LE</option><option :value="false">BE</option></select>
    <code>{{number}}</code>
  </div>
  <p v-if="error" role="alert">{{t(error)}}</p>
</component>
</template>
