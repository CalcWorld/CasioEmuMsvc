<script setup lang="ts">
import {computed,ref,shallowRef,watch,onMounted,onBeforeUnmount,nextTick} from 'vue'
import {address,hex,usePage,useStream,type Jump,type Panel} from './debug'
import type {CodePage} from '../sdk'
import {t} from './i18n'
import VirtualRows from './VirtualRows.vue'
const p=defineProps<Panel & {jump?:Jump}>()
const emit=defineEmits<{pause:[],go:[string,number,string?,boolean?]}>()
const page=shallowRef<CodePage>(), selected=ref(-1), list=ref<InstanceType<typeof VirtualRows>>()
const input=ref(''), key=ref(''), hexMode=ref(false), search=ref(false), help=ref(false), finder=ref<HTMLInputElement>()
const exporting=ref(0), missing=ref(false), busy=ref(false)
const emptyLine:CodePage['rows'][number]=[-1,'','',-1,'','']
function line(row:number){
  const pg=page.value
  return pg?.rows[row-pg.index]??emptyLine
}
const markers=computed(()=>new Map(page.value?.breaks.map(b=>[b[0],b])))
const instruction=ref('')
const hint=computed(()=>{
  const [mnemonic,...args]=instruction.value.trim().toUpperCase().split(/\s+/)
  const help=(id:string)=>t('CodeViewer.Help.'+id)
  let text=help(mnemonic)
  if(/^B(GE|LT|GT|LE|GES|LTS|GTS|LES|NE|EQ|NV|OV|PS|NS)$/.test(mnemonic))
    text=help('BCond')+' ('+help('Cond'+mnemonic.slice(1))+')'
  if(text.startsWith('CodeViewer.Help.'))text=help('NoHelp')
  const ops=args.join('')
  const bracket=ops.indexOf('['),reg=ops.indexOf('ER')
  let mode=''
  if(bracket>=0)mode=ops.includes('[EA+]')?'EAPlus':ops.includes('[EA]')?'EA':
    reg<0?'Abs':reg<bracket?'RegDisp':'RegInd'
  else if(['L','ST'].includes(mnemonic)&&ops.includes(',')&&!ops.split(',')[1].includes('R'))mode='ImmOrAbs'
  return text+(mode?' · '+help('AddrTitle')+' '+help('Addr'+mode):'')
})
const first=ref(0),capacity=ref(20)
const livePC=ref<number>()
const pcNow=computed(()=>p.frame.paused?page.value?.pc:livePC.value??page.value?.pc)
const total=computed(()=>page.value?.total??0)
const count=computed(()=>Math.min(512,Math.max(192,(capacity.value+3)*5)))
let target:number|undefined,follow=true,epoch=0,scheduled=0
const {refresh,act,error}=usePage(p,async()=>{
  const version=epoch
  let destination=target
  if(follow) {
    destination=(await p.client.tool('watch')).pc
    if(version!==epoch)return
  }
  const center=first.value
  const index=destination??Math.max(0,Math.min(total.value-count.value,center-Math.floor(count.value/3)))
  const result=await p.client.tool('code',index,destination!==undefined,count.value)
  if(version!==epoch)return
  if(destination===undefined && p.frame.paused && page.value && page.value.pc!==result.pc) {
    current()
    return
  }
  if(destination===undefined && (first.value<result.index||first.value>=result.index+result.rows.length))return
  page.value=result
  if(destination===undefined&&center!==first.value)ensure()
  if(destination!==undefined){
    follow=false
    target=undefined
    const found=result.rows.findIndex(r=>r[0]>=destination!)
    const i=found<0?result.rows.length-1:found
    selected.value=result.rows[i]?.[0]??-1
    instruction.value=result.rows[i]?.[2]??''
    await nextTick()
    if(version===epoch)list.value?.reveal(result.index+Math.max(0,i-Math.floor(capacity.value/3)),true)
  }
})
useStream(p.client,'position',30,()=>p.visible?[]:undefined,data=>livePC.value=data.pc,error)
watch([first,capacity],ensure)
function ensure(){
  const pg=page.value
  if(!pg||target!==undefined||follow)return
  const edge=Math.floor(count.value/6)
  if(Math.max(0,first.value-edge)<pg.index ||
      Math.min(total.value,first.value+capacity.value+edge+2)>pg.index+pg.rows.length){
    if(!scheduled)scheduled=requestAnimationFrame(()=>{scheduled=0;void refresh()})
  }
}
onBeforeUnmount(()=>cancelAnimationFrame(scheduled))
function move(n:number){
  target=n;follow=false;epoch++
  void refresh()
}
function current(){target=undefined;follow=true;epoch++;void refresh()}
watch([()=>p.frame.paused,()=>p.frame.resetId],()=>{if(p.frame.paused)current()})
watch(()=>p.jump,j=>{if(j?.space==='code')move(j.address)},{immediate:true})
function rom(){
  const a=selected.value
  const flash=p.caps.spaces.find(s=>s[0]==='Flash')
  if(flash && a>=0x80000 && !p.caps.advanced)emit('go','Flash',a-0x80000)
  else if(!p.caps.advanced && a>=0x70000 && a<0x72000)emit('go','Rom',a-0x12000)
  else emit('go','Rom',a*(p.caps.unit==='word'?2:1))
}
function toggle(a:number){
  void act(()=>p.client.tool('exec',a,markers.value.has(a),true,0))
}
async function control(action:string){
  if(busy.value)return
  if(action==='pause'){emit('pause');return}
  if(!p.frame.paused)return
  busy.value=true
  await act(async()=>{
    if(action==='step'){
      const r=await p.client.debug('step')
      if(r.error)throw Error(r.error)
    }else await p.client.tool('run',action,Math.max(0,selected.value))
    current()
  })
  busy.value=false
}
function find(next=false){
  const request=++epoch
  void act(async()=>{
    const pg=page.value
    const start=pg && next?pg.index+Math.max(0,pg.rows.findIndex(l=>l[0]===selected.value))+1:0
    const result=await p.client.tool('find',start,key.value,hexMode.value)
    if(request!==epoch)return
    missing.value=result===null
    if(result!==null)move(result)
  })
}
function showSearch(){search.value=true;void nextTick(()=>finder.value?.focus())}
function shortcut(e:KeyboardEvent){
  if(!p.focused)return
  if(!document.querySelector('.debug.standalone') && !(e.target as Element)?.closest?.('.debug'))return
  if(!p.visible || (!e.ctrlKey && e.target instanceof HTMLInputElement && !['Escape','F3'].includes(e.key)))return
  const k=e.ctrlKey?'Ctrl+'+e.key.toLowerCase():e.key
  const actions:Record<string,()=>void>={F5:()=>control('pause'),F10:()=>control('over'),
    F11:()=>control(e.shiftKey?'out':'step'),'Ctrl+g':current,'Ctrl+f':showSearch,
    F3:()=>search.value?find(true):showSearch,Escape:()=>{search.value=false}}
  if(actions[k]) {e.preventDefault();e.stopPropagation();if(!e.repeat)actions[k]()}
}
onMounted(()=>window.addEventListener('keydown',shortcut,true))
onBeforeUnmount(()=>window.removeEventListener('keydown',shortcut,true))
async function download(){
  if(exporting.value)return
  exporting.value=1
  await act(async()=>{
    const parts:string[]=[]
    for(let i=0;;i+=4096){
      const block=await p.client.tool('export',i)
      parts.push(block.text)
      if(i+4096>=block.total)break
      exporting.value=Math.ceil(100*(i+4096)/block.total)
    }
    const a=document.createElement('a')
    a.href=URL.createObjectURL(new Blob(parts,{type:'text/plain'}))
    a.download='disassembly.txt';a.click();setTimeout(()=>URL.revokeObjectURL(a.href),1000)
  })
  exporting.value=0
}
</script>
<template>
<section id="panel-code" role="tabpanel" aria-labelledby="tab-code" class="tools code-view">
  <div class="bar">
    <button class="primary" title="F5" @click="control('pause')">{{t(frame.paused?'WatchWindow.Continue':'WatchWindow.Pause')}}</button>
    <button v-for="[action,name,shortcut] in [['step','CodeViewer.Step','F11'],['over','Web.Over','F10'],['out','CodeViewer.JumpOut','Shift+F11']]"
      :key="action" :disabled="!frame.paused||busy" :title="shortcut" @click="control(action)">{{t(name)}}</button>
    <template v-if="caps.advanced">
      <button :disabled="!frame.paused" @click="control('free')">{{t('Web.Free')}}</button>
      <button :disabled="!frame.paused||selected<0" @click="control('to')">{{t('Web.ToCursor')}}</button>
    </template>
    <button title="Ctrl+G" @click="current">PC {{pcNow!==undefined?hex(pcNow,5):''}}</button>
    <button @click="emit('go','points',selected,'execution')">BP {{page?.breaks.length}}</button>
    <small v-if="frame.paused && page?.reason">{{t('Web.'+page.reason)}}</small>
  </div>
  <div class="bar">
    <form @submit.prevent="act(async()=>move(address(input)))"><input v-model="input" size="7" maxlength="8" :placeholder="t('AddressWindow.Address')"><button>↵</button></form>
    <button title="Ctrl+F" @click="search=!search;if(search)showSearch()">{{t('CodeViewer.Find')}}</button>
    <button :disabled="!!exporting" @click="download">{{exporting?exporting+'%':t('CodeViewer.Export')}}</button>
    <label><input type="checkbox" v-model="help">{{t('CodeViewer.ShowHelp')}}</label>
  </div>
  <form v-if="search" class="bar" @submit.prevent="find()">
    <input ref="finder" v-model="key" maxlength="30" size="14" @input="missing=false">
    <select v-model="hexMode"><option :value="false">{{t('CodeViewer.Inst')}}</option><option :value="true">{{t('CodeViewer.Hex')}}</option></select>
    <button>{{t('CodeViewer.Find')}}</button><button type="button" title="F3" @click="find(true)">{{t('CodeViewer.Next')}}</button>
    <small v-if="missing">{{t('Web.NotFound')}}</small>
  </form>
  <div v-if="page" class="bar pager">
    <button v-if="selected>=0" @click="toggle(selected)">{{markers.has(selected)?'●':'○'}} {{hex(selected,5)}}</button>
    <button :disabled="selected<0" @click="rom()">ROM ↗</button>
  </div>
  <div v-if="!page&&!error">{{t('CodeViewer.Loading')}}</div>
  <VirtualRows ref="list" v-model:first="first" :total="total" @capacity="capacity=$event">
    <template #default="{row}">
    <div v-for="[pc,bytes,text,target,symbol,to] in [line(row)]" :key="0" class="op-line" :style="{visibility:pc<0?'hidden':undefined}" :data-line="row" :title="bytes"
      :class="{chosen:selected===pc,current:pc===pcNow}" @click="selected=pc;instruction=text"
      @mouseenter="instruction=text" @contextmenu.prevent="emit('go','points',pc,'execution')">
      <button :class="{dot:markers.get(pc)?.[1]}" :aria-label="'BP '+hex(pc)" @click.stop="toggle(pc)">{{markers.has(pc)?'●':'○'}}</button>
      <b>{{hex(pc,5)}}</b><span :title="bytes">{{bytes}}</span>
      <code :title="text"><em>{{text.split(/\s/)[0]}}</em>{{text.slice(text.split(/\s/)[0].length)}}</code>
      <button :class="{empty:target<0}" :title="to" @click.stop="move(target)">{{target>=0?'↗ '+(to||hex(target)):''}}</button>
      <strong>{{symbol}}</strong>
    </div>
    </template>
  </VirtualRows>
  <small class="compact-bytes">{{page?.rows.find(r=>r[0]===selected)?.[1]}}</small>
  <small v-if="help">{{hint}}</small><p role="alert" v-if="error">{{t(error)}}</p>
</section>
</template>
