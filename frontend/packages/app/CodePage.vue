<script setup lang="ts">
import { download as saveDownload } from '../renderer/capture'
import {computed,ref,shallowRef,watch,onMounted,onBeforeUnmount,nextTick} from 'vue'
import {address,hex,usePage,type Jump,type Panel} from './debug'
import type {CodePage} from '../sdk'
import {t} from './i18n'
import VirtualRows from './VirtualRows.vue'
const p=defineProps<Panel & {jump?:Jump,pc?:number}>()
const codeHex=(n:number)=>hex(n,p.caps.unit==='word'&&!p.caps.trace?4:5)
const emit=defineEmits<{pause:[],go:[string,number,string?,boolean?]}>()
const page=shallowRef<CodePage>(), selected=ref(-1), list=ref<InstanceType<typeof VirtualRows>>()
const input=ref(''), key=ref(''), hexMode=ref(false), search=ref(false), help=ref(false), finder=ref<HTMLInputElement>()
const exporting=ref(0), missing=ref(false), busy=ref(false), rejectedJump=ref<number>()
const emptyLine:CodePage['rows'][number]=[-1,'','',-1,'','']
function line(row:number){
  const pg=page.value
  return pg?.rows[row-pg.index]??emptyLine
}
const scope=computed(()=>{
  const pg=page.value
  if(!pg || first.value<pg.index || first.value>=pg.index+pg.rows.length)return ''
  let [global,local]=pg.scope??['','']
  for(let i=0;i<=first.value-pg.index;i++){
    const label=pg.rows[i]![4]
    if(!label)continue
    if(label.startsWith('.'))local=label
    else {global=label;local=''}
  }
  return [global,local].filter(Boolean).join(' > ')
})
const rowHeight=(row:number)=>line(row)[4]?48:24
function display(row:number,text:string){
  const pg=page.value
  return pg?.display?.[row-pg.index]??text
}
function select(pc:number,text:string){
  selected.value=pc;instruction.value=text;rejectedJump.value=undefined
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
const pcNow=computed(()=>p.frame.paused?page.value?.pc:p.pc??page.value?.pc)
const total=computed(()=>page.value?.total??0)
const count=computed(()=>Math.min(512,Math.max(192,(capacity.value+3)*5)))
let target:number|undefined,follow=true,epoch=0,scheduled=0,disposed=false
const {refresh,act,error}=usePage(p,async()=>{
  const version=epoch
  let destination=target
  if(follow) {
    destination=(await p.client.tool('watch')).pc
    if(version!==epoch)return
  }
  const center=first.value
  const index=destination??Math.max(0,Math.min(total.value-count.value,center-Math.floor(count.value/3)))
  const result=await p.client.tool('code',index,destination!==undefined,count.value,true)
  if(version!==epoch)return
  if(destination===undefined && p.frame.paused && page.value && page.value.pc!==result.pc) {
    current()
    return
  }
  if(destination===undefined && (first.value<result.index||first.value>=result.index+result.rows.length))return
  if(destination!==undefined){
    follow=false
    target=undefined
    const i=result.rows.findIndex(r=>r[0]===destination)
    if(i<0){
      rejectedJump.value=destination
      if(!page.value){
        page.value=result
        await nextTick()
        if(version===epoch)list.value?.reveal(result.index,true)
      }else ensure()
      return
    }
    page.value=result
    select(result.rows[i][0],result.rows[i][2])
    await nextTick()
    // Label rows consume additional height. Resolve the preferred anchor
    // and the actual destination atomically, within this loaded page.
    if(version===epoch)list.value?.reveal(result.index+i,false,result.index+Math.max(0,i-Math.floor(capacity.value/3)))
  } else {
    page.value=result
    if(center!==first.value)ensure()
  }
})
watch([first,capacity],ensure)
function ensure(){
  if(disposed)return
  const pg=page.value
  if(!pg||target!==undefined||follow)return
  const edge=Math.floor(count.value/6)
  if(Math.max(0,first.value-edge)<pg.index ||
      Math.min(total.value,first.value+capacity.value+edge+2)>pg.index+pg.rows.length){
    if(!scheduled)scheduled=requestAnimationFrame(()=>{scheduled=0;void refresh()})
  }
}
onBeforeUnmount(()=>{
  disposed=true;epoch++;findRequest++
  cancelAnimationFrame(scheduled)
})
function move(n:number){
  if(disposed)return
  target=n;follow=false;epoch++
  void refresh()
}
function current(){if(!disposed){target=undefined;follow=true;epoch++;void refresh()}}
watch([()=>p.frame.paused,()=>p.frame.resetId],()=>{if(p.frame.paused)current()})
watch(()=>p.jump,j=>{if(j?.space==='code')move(j.address)},{immediate:true})
const romDestination=computed(()=>{
  const a=selected.value
  if(a<0)return
  const word=p.caps.unit==='word'
  const flash=p.caps.spaces.find(s=>s[0]==='Flash')
  const rom=p.caps.spaces.find(s=>s[0]==='Rom')
  const byte=word?a*2:a
  const flashByte=word?byte:byte-0x80000
  if(flash && flashByte>=flash[1] && flashByte<flash[1]+flash[2])return ['Flash',flashByte] as const
  const romByte=!word && byte>=0x70000 && byte<0x72000?byte-0x12000:byte
  if(rom && romByte>=rom[1] && romByte<rom[1]+rom[2])return ['Rom',romByte] as const
})
function rom(){
  const dest=romDestination.value
  if(dest)emit('go',dest[0],dest[1])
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
let lastHit:number|undefined, findRequest=0
watch([key,hexMode],()=>{lastHit=undefined;findRequest++;missing.value=false})
function find(next=false){
  if(disposed)return
  const request=++findRequest, version=epoch
  const previous=next?lastHit:undefined
  const query=key.value, hex=hexMode.value
  void act(async()=>{
    const result=previous===undefined
      ?await p.client.tool('find',0,query,hex)
      :await p.client.tool('find',previous,query,hex,true)
    if(request!==findRequest || version!==epoch || query!==key.value || hex!==hexMode.value)return
    missing.value=result===null
    if(result!==null){lastHit=result;move(result)}
  })
}
function showSearch(){search.value=true;void nextTick(()=>finder.value?.focus())}
function shortcut(e:KeyboardEvent){
  if(!p.focused)return
  if(!document.querySelector('.debug.standalone') && !(e.target as Element)?.closest?.('.debug,.float-slot'))return
  // The Code window's shortcuts also work in its address and search fields.
  // Let an active IME composition own its navigation keys.
  if(!p.visible || e.isComposing || e.keyCode===229)return
  const k=e.ctrlKey?'Ctrl+'+e.key.toLowerCase():e.key
  const actions:Record<string,()=>void>={F5:()=>control('pause'),F10:()=>control('over'),
    F11:()=>control(e.shiftKey?'out':'step'),'Ctrl+g':current,'Ctrl+f':showSearch,
    F3:()=>search.value?find(true):showSearch,Escape:()=>{search.value=false}}
  if(actions[k]) {e.preventDefault();e.stopPropagation();if(!e.repeat)actions[k]()}
}
onMounted(()=>window.addEventListener('keydown',shortcut,true))
onBeforeUnmount(()=>window.removeEventListener('keydown',shortcut,true))
async function download(){
  if(disposed||exporting.value)return
  exporting.value=1
  await act(async()=>{
    const parts:string[]=[]
    for(let i=0;;i+=4096){
      const block=await p.client.tool('export',i)
      if(disposed)return
      parts.push(block.text)
      if(i+4096>=block.total)break
      exporting.value=Math.ceil(100*(i+4096)/block.total)
    }
    await saveDownload(new Blob(parts,{type:'text/plain'}),'disassembly.txt')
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
    <button title="Ctrl+G" @click="current">PC {{pcNow!==undefined?codeHex(pcNow):''}}</button>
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
    <button v-if="selected>=0" @click="toggle(selected)">{{markers.has(selected)?'●':'○'}} {{codeHex(selected)}}</button>
    <button :disabled="!romDestination" @click="rom()">{{romDestination?.[0]==='Flash'?'Flash':'ROM'}} ↗</button>
    <small v-if="scope" class="code-scope" :title="scope">{{scope}}</small>
    <small v-if="rejectedJump!==undefined" role="status">{{t('Web.Invalid')}} · {{t('AddressWindow.Address')}} 0x{{codeHex(rejectedJump)}}</small>
  </div>
  <div v-if="!page&&!error">{{t('CodeViewer.Loading')}}</div>
  <VirtualRows ref="list" v-model:first="first" :total="total" :row-height-for="rowHeight" @capacity="capacity=$event">
    <template #default="{row}">
    <div v-for="[pc,bytes,text,target,symbol,to] in (p.visible?[line(row)]:[])" :key="0" class="op-group">
      <div v-if="symbol" class="op-label" :title="symbol" @click="select(pc,text)">{{symbol}}:</div>
      <div class="op-line" :style="{visibility:pc<0?'hidden':undefined}" :data-line="row" :title="bytes"
        :class="{chosen:selected===pc,current:pc===pcNow}" @click="select(pc,text)"
        @mouseenter="instruction=text" @contextmenu.prevent="emit('go','points',pc,'execution')">
        <button :class="{dot:markers.get(pc)?.[1]}" :aria-label="'BP '+codeHex(pc)" @click.stop="toggle(pc)">{{markers.has(pc)?'●':'○'}}</button>
        <b>{{codeHex(pc)}}</b><span :title="bytes">{{bytes}}</span>
        <button v-if="target>=0" :title="'0x'+codeHex(target)" :aria-label="'↗ '+(to||'0x'+codeHex(target))" @click.stop="move(target)">↗</button>
        <i v-else aria-hidden="true"></i>
        <code :title="target>=0?display(row,text)+' · 0x'+codeHex(target):display(row,text)">
          <em>{{display(row,text).split(/\s/)[0]}}</em>{{display(row,text).slice(display(row,text).split(/\s/)[0].length)}}
        </code>
      </div>
    </div>
    </template>
  </VirtualRows>
  <small class="compact-bytes">{{page?.rows.find(r=>r[0]===selected)?.[1]}}</small>
  <small v-if="help">{{hint}}</small><p role="alert" v-if="error">{{t(error)}}</p>
</section>
</template>
